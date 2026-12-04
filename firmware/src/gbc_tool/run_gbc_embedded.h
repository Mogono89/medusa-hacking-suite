#pragma once
#include <Arduino.h>

// Ejecuta una ROM de Game Boy / Game Boy Color ya cargada en memoria
// (normalmente un buffer en PSRAM) de forma NATIVA, sin flashear ningún
// firmware aparte ni reiniciar el ESP32.
//
// Bloquea hasta que el usuario sale del juego (mantener G0 1s). Al volver:
//  - el core GnuBoy, el audio y la tarea de vídeo quedan apagados,
//  - la partida (SRAM) ya se ha guardado en /sd/gbc_saves/<rom>.sav,
//  - el buffer de la ROM sigue siendo responsabilidad de quien llamó
//    (run_gbc_embedded NO lo libera: libéralo tú después de la llamada).
//
// romData / romLen: puntero y tamaño del archivo .gb/.gbc completo.
// romPathOrName: usado solo para detectar ".gbc" y para nombrar el .sav.
void run_gbc_embedded(const uint8_t* romData, size_t romLen, const char* romPathOrName);
