#include "input.h"

#include <algorithm>
#include "game_save.h"

static uint32_t s_lastInputUs = 0;
static const uint32_t INPUT_POLL_PERIOD_MS = 32;
constexpr int64_t INPUT_POLL_PERIOD_US = 1000 * INPUT_POLL_PERIOD_MS;

static volatile bool s_quitRequested = false;

namespace share
{
    bool shouldPollInput()
    {
        uint32_t now = esp_timer_get_time();
        if (now - s_lastInputUs < INPUT_POLL_PERIOD_US) {
            return false;
        }
        s_lastInputUs = now;
        return true;
    }

    static inline bool key(char c) {
        return M5Cardputer.Keyboard.isKeyPressed(c);
    }

    void checkCommonInput(const Keyboard_Class::KeysState& status)
    {
        // Mantener G0 (BtnA física) 1s = pedir salida LIMPIA del emulador.
        // (El proyecto original aquí hace esp_restart(); aquí solo marcamos
        // el flag para que run_gbc_embedded() pueda devolver el control
        // al firmware sin reiniciar el ESP32.)
        if (M5Cardputer.BtnA.pressedFor(1000)) {
            while (gameIsSaving()) {
                delay(1);
            }
            s_quitRequested = true;
        }

        // Volumen +
        if (key(CARDPUTER_VOL_UP_1) || (status.fn && key(CARDPUTER_VOL_UP_2))) {
            int v = M5Cardputer.Speaker.getVolume();
            M5Cardputer.Speaker.setVolume(std::min(v + 3, 255));
        }

        // Volumen -
        if (key(CARDPUTER_VOL_DOWN_1) || (status.fn && key(CARDPUTER_VOL_DOWN_2))) {
            int v = M5Cardputer.Speaker.getVolume();
            M5Cardputer.Speaker.setVolume(std::max(v - 3, 0));
        }

        // Brillo +
        if (key(CARDPUTER_BRIGHT_UP)) {
            int b = M5Cardputer.Display.getBrightness();
            M5Cardputer.Display.setBrightness(std::min(b + 2, 255));
        }

        // Brillo - (evita conflicto si arriba+izquierda se solapan en Cardputer ADV)
        if (key(CARDPUTER_BRIGHT_DOWN) && !key(CARDPUTER_UP_1)) {
            int b = M5Cardputer.Display.getBrightness();
            M5Cardputer.Display.setBrightness(std::max(b - 2, 0));
        }
    }

    bool quitWasRequested() { return s_quitRequested; }
    void resetQuitFlag()    { s_quitRequested = false; }
}
