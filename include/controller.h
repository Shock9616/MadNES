#ifndef CONTROLLER_H
#define CONTROLLER_H

#include <stdbool.h>
#include <stdint.h>

// Standard NES controller buttons, as bits in the order the controller's
// shift register reports them on successive reads (LSB first): A, B,
// Select, Start, Up, Down, Left, Right.
#define NES_BUTTON_A (0x01)
#define NES_BUTTON_B (0x02)
#define NES_BUTTON_SELECT (0x04)
#define NES_BUTTON_START (0x08)
#define NES_BUTTON_UP (0x10)
#define NES_BUTTON_DOWN (0x20)
#define NES_BUTTON_LEFT (0x40)
#define NES_BUTTON_RIGHT (0x80)

/**
 * Emulates a single standard NES controller, including the write-triggered
 * strobe/shift-register behavior games rely on to read it a bit at a time
 * over $4016 (or $4017 for a second controller).
 */
typedef struct {
    uint8_t live_buttons;    // Real-time button state, set once per frame from actual input
    uint8_t shift_register;  // Snapshot serially shifted out a bit at a time while strobe is low
    bool strobe;              // Current state of the strobe line (bit 0 of the last $4016 write)
} Controller;

/**
 * Put a controller into its power-up state (nothing held, not strobed).
 *
 * @param controller - The controller to initialize
 */
void controllerInit(Controller* controller);

/**
 * Update the controller's real-time button state - call this once per
 * frame with the current input state, e.g. from a keyboard poll.
 *
 * @param controller - The controller to update
 * @param buttons - The new button state, as an OR of NES_BUTTON_* bits
 */
void controllerSetButtons(Controller* controller, uint8_t buttons);

/**
 * Handle a CPU write to $4016 (which also reaches every controller's strobe
 * line simultaneously on real hardware, since they're wired together).
 *
 * @param controller - The controller being written to
 * @param val - The byte the CPU wrote; only bit 0 (the strobe line) matters
 */
void controllerWrite(Controller* controller, uint8_t val);

/**
 * Handle a CPU read from this controller's port ($4016 for controller 1,
 * $4017 for controller 2).
 *
 * @param controller - The controller being read from
 *
 * @returns The next bit of button state (0 or 1) in bit 0, matching what
 *          games check for via `AND #$01`
 */
uint8_t controllerRead(Controller* controller);

#endif
