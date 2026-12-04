#pragma once
#include <M5Cardputer.h>

// Mapeo de teclas tomado tal cual del proyecto Cardputer-Game-Station-Emulators
// (geo-tp), que ya está pensado para el teclado reducido del Cardputer.
#define CARDPUTER_LEFT_1       'a'
#define CARDPUTER_LEFT_2       ','

#define CARDPUTER_RIGHT_1      'd'
#define CARDPUTER_RIGHT_2      '/'

#define CARDPUTER_UP_1         'e'
#define CARDPUTER_UP_2         ';'

#define CARDPUTER_DOWN_1       's'
#define CARDPUTER_DOWN_2       '.'
#define CARDPUTER_DOWN_3       'z'

#define CARDPUTER_BTN_A_1      'l'
#define CARDPUTER_BTN_A_2      'j'

#define CARDPUTER_BTN_B        'k'

#define CARDPUTER_BTN_START    '1'
#define CARDPUTER_BTN_SELECT   '2'

#define CARDPUTER_SCREEN_TOGGLE '\\'

#define CARDPUTER_ZOOM_PLUS    '/' // FN + flecha derecha
#define CARDPUTER_ZOOM_MINUS   ',' // FN + flecha izquierda

#define CARDPUTER_VOL_UP_1          '='
#define CARDPUTER_VOL_UP_2          ';'

#define CARDPUTER_VOL_DOWN_1        '-'
#define CARDPUTER_VOL_DOWN_2        '.'

#define CARDPUTER_BRIGHT_UP         ']'
#define CARDPUTER_BRIGHT_DOWN       '['

namespace share
{
    // true una sola vez por cada medio-segundo transcurrido (limita el polling)
    bool shouldPollInput();

    // Procesa salir del juego (G0 mantenido) + volumen/brillo.
    // A diferencia del proyecto original, NO reinicia el dispositivo:
    // solo marca un flag que run_gbc_embedded() comprueba para devolver
    // el control limpiamente al firmware/menú que llamó al emulador.
    void checkCommonInput(const Keyboard_Class::KeysState& status);

    bool quitWasRequested();
    void resetQuitFlag();
}
