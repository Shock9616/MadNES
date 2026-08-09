/**
 * controller.c - Emulation of a standard NES controller's strobe/shift-
 * register protocol. Deliberately has no SDL dependency (matching ppu.c) -
 * translating real keyboard input into an NES_BUTTON_* bitmask happens in
 * video.c, which is the only file that touches SDL directly.
 */
#include "controller.h"

#include <string.h>

/**
 * Put a controller into its power-up state (nothing held, not strobed).
 */
void controllerInit(Controller* controller) {
    memset(controller, 0, sizeof(*controller));
}

/**
 * Update the controller's real-time button state.
 */
void controllerSetButtons(Controller* controller, uint8_t buttons) {
    controller->live_buttons = buttons;
}

/**
 * Handle a CPU write to $4016.
 */
void controllerWrite(Controller* controller, uint8_t val) {
    controller->strobe = (val & 0x01) != 0;

    // While strobe is held high, the shift register continuously reloads
    // from the live button state (which is how real hardware makes reads
    // during that window always return button A's current value). Once
    // strobe goes low, whatever's loaded right now is what gets shifted out
    // one bit at a time on subsequent reads - so keep it loaded up until
    // the falling edge actually happens, rather than only refreshing it at
    // the moment of a write.
    if (controller->strobe) {
        controller->shift_register = controller->live_buttons;
    }
}

/**
 * Handle a CPU read from this controller's port.
 */
uint8_t controllerRead(Controller* controller) {
    if (controller->strobe) {
        // Still strobed: always report button A's current live state
        return controller->live_buttons & 0x01;
    }

    uint8_t bit = controller->shift_register & 0x01;
    // Shift the next bit into position, filling in with 1s from the top -
    // real controllers report a constant 1 once all 8 real buttons have
    // been read, which is what lets games detect standard (vs. other)
    // controller types by reading extra bits.
    controller->shift_register = (uint8_t)((controller->shift_register >> 1) | 0x80);
    return bit;
}
