// run_gbc_embedded.cpp
//
// Adaptado de run_gbc.cpp (proyecto Cardputer-Game-Station-Emulators,
// geo-tp, licencia MIT) para poder llamarse como una herramienta más
// dentro de OTRO firmware, en vez de ser el firmware completo.
//
// Cambios respecto al original:
//  1) Ya no asume ROM mapeada por XIP desde una partición de flash:
//     simplemente recibe un puntero+tamaño (pensado para un buffer
//     en PSRAM que tú reservas antes de llamar a esta función).
//  2) Al salir del juego (G0 mantenido 1s) YA NO reinicia el ESP32:
//     apaga vídeo/audio, fuerza el guardado y hace "return", para que
//     tu propio loop()/menú recupere el control normalmente.
//
// El core GnuBoy (gnuboy_*) sigue bajo GPLv2 (ver lib/gnuboy_core/COPYING).
#include "run_gbc_embedded.h"

// PlatformIO añade lib/gnuboy_core/ al include path automáticamente
// (es una "library" bajo lib/), así que basta con el nombre del header.
extern "C" {
  #include "gnuboy.h"
}

#include "gbc_display.h"
#include "gbc_sound.h"
#include "gbc_input.h"
#include "gbc_save.h"
#include "share/utils.h"
#include "share/emu_log_cpp.h"
#include "share/input.h"

static uint16_t* s_gbFramebuf = nullptr;
static int16_t*  s_audioBuf   = nullptr;
extern int gbc_sampleRate;

static void gbc_video_callback(void *buffer)
{
    (void)buffer;
    gbc_display_submit_frame(s_gbFramebuf, GB_WIDTH, GB_WIDTH, GB_HEIGHT);
}

void gbc_audio_callback(void *buffer, size_t length)
{
    if (!buffer || length == 0) return;
    gbc_sound_submit((const int16_t*)buffer, length);
}

static bool gbc_allocate_buffers()
{
    size_t fbSize = GB_WIDTH * GB_HEIGHT * sizeof(uint16_t);
    s_gbFramebuf = (uint16_t*)heap_caps_malloc(fbSize, MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    if (!s_gbFramebuf) {
        EMU_LOG("[GBC] FATAL: framebuffer alloc failed\n");
        return false;
    }
    memset(s_gbFramebuf, 0, fbSize);

    s_audioBuf = (int16_t*)heap_caps_malloc(2048 * sizeof(int16_t), MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
    if (!s_audioBuf) {
        EMU_LOG("[GBC] FATAL: audio buffer alloc failed\n");
        heap_caps_free(s_gbFramebuf);
        s_gbFramebuf = nullptr;
        return false;
    }
    memset(s_audioBuf, 0, 2048 * sizeof(int16_t));
    return true;
}

static void gbc_free_buffers()
{
    if (s_gbFramebuf) { heap_caps_free(s_gbFramebuf); s_gbFramebuf = nullptr; }
    if (s_audioBuf)   { heap_caps_free(s_audioBuf);   s_audioBuf   = nullptr; }
}

static bool isGbcGame(const char* filename)
{
    if (!filename) return false;
    size_t len = strlen(filename);
    if (len < 4) return false;
    return (strcasecmp(filename + (len - 4), ".gbc") == 0);
}

void run_gbc_embedded(const uint8_t* romData, size_t romLen, const char* romPathOrName)
{
    share::resetQuitFlag();

    gbc_display_init();
    gbc_display_start();
    gbc_sound_init(gbc_sampleRate);

    if (!gbc_allocate_buffers()) {
        gbc_display_stop();
        return;
    }

    int ret = gnuboy_init(
        gbc_sampleRate,
        GB_AUDIO_MONO_S16,
        GB_PIXEL_565_LE,
        &gbc_video_callback,
        &gbc_audio_callback
    );
    EMU_LOG("[GBC] gnuboy_init => %d\n", ret);
    if (ret < 0) { gbc_free_buffers(); gbc_display_stop(); return; }

    gnuboy_set_framebuffer(s_gbFramebuf);
    gnuboy_set_soundbuffer(s_audioBuf, 2048);

    // A diferencia del original (gnuboy_load_rom_file + XIP), aquí la ROM
    // ya está completa en memoria (p.ej. PSRAM) y solo se referencia.
    // IMPORTANTE: ese buffer debe seguir siendo válido mientras se juegue,
    // porque GnuBoy guarda punteros a sus bancos directamente sobre él.
    ret = gnuboy_load_rom(romData, romLen);
    EMU_LOG("[GBC] gnuboy_load_rom => %d\n", ret);
    if (ret < 0) { gbc_free_buffers(); gbc_display_stop(); gbc_sound_shutdown(); return; }

    gnuboy_reset(true);
    gnuboy_set_pad(0);
    gbc_save_init(romPathOrName);
    gbc_save_load();

    uint32_t frameCount = 0;
    uint32_t lastFpsMs  = millis();

    const int targetFps     = 60;
    const uint32_t frame_us = 1000000u / (uint32_t)targetFps;
    uint64_t next_frame_us  = esp_timer_get_time();
    bool drawFrame          = true;
    bool gbcGame            = isGbcGame(romPathOrName);
    gbPalette               = gbcGame ? -1 : gbPalette;
    int lastPalette         = -1;

    EMU_LOG("[GBC] starting main loop @ %d FPS (%s)\n", targetFps, gbcGame ? "CGB" : "DMG");

    while (!share::quitWasRequested()) {
        if (!gbcGame && lastPalette != gbPalette) {
            lastPalette = gbPalette;
            gnuboy_set_palette((gb_palette_t)gbPalette);
        }

        bool doDraw = drawFrame && ((frameCount & 1) == 0);
        gnuboy_run(doDraw);

        int pad = gbc_input_poll();   // también llama a share::checkCommonInput()
        if (pad >= 0) {
            gnuboy_set_pad(pad);
        }

        gbc_save_tick();

        frameCount++;
        uint32_t nowMs = millis();
        if (nowMs - lastFpsMs >= 1000) {
            float fps = (frameCount * 1000.0f) / (nowMs - lastFpsMs);
            EMU_LOG("[GBC] FPS: %.2f | HEAP %u\n", fps, (unsigned)esp_get_free_heap_size());
            frameCount = 0;
            lastFpsMs  = nowMs;
        }

        next_frame_us += frame_us;
        int64_t now = (int64_t)esp_timer_get_time();
        int64_t lateness = now - (int64_t)next_frame_us;

        if (lateness > 0) {
            drawFrame = false;
            if (lateness > (int64_t)frame_us) {
                next_frame_us = (uint64_t)now;
            }
        } else {
            drawFrame = true;
            share::sleep_until_us(next_frame_us);
        }
    }

    // --- Salida limpia: nada de esp_restart() ---
    EMU_LOG("[GBC] saliendo del emulador (sin reiniciar)\n");
    gbc_save_force_flush();
    gnuboy_free_rom();
    gbc_sound_shutdown();
    gbc_display_stop();
    gbc_free_buffers();
    share::resetQuitFlag();
}
