#ifndef VIDEO_H
#define VIDEO_H

#include <stdbool.h>
#include <stdint.h>

#include <SDL3/SDL.h>

#include "controller.h"

// The output window is the PPU's 256x240 picture scaled up by this factor,
// since a 1:1 window is tiny on modern displays.
#define VIDEO_SCALE (3)

typedef struct {
    SDL_Window* window;
    SDL_Renderer* renderer;
    SDL_Texture* texture;
} Video;

/**
 * Create the output window, renderer, and streaming texture used to display
 * PPU frames.
 *
 * @param video - The video context to initialize
 * @param title - The window title
 *
 * @returns 0 on success, -1 on failure (SDL_GetError() will have details)
 */
int videoInit(Video* video, const char* title);

/**
 * Upload a freshly rendered PPU frame and present it to the window.
 *
 * @param video - The video context to draw with
 * @param framebuffer - 256*240*4 bytes of RGBA pixel data, as produced by the PPU
 */
void videoPresentFrame(Video* video, const uint8_t* framebuffer);

/**
 * Pump the SDL event queue (checking for quit requests) and read the
 * current keyboard state into an NES-format controller button mask. Doing
 * both together in one call keeps this the single place that pumps SDL's
 * event queue each frame, since SDL_GetKeyboardState needs that to have
 * just happened to return fresh results.
 *
 * Key mapping:
 *   W/A/S/D    - D-pad Up/Left/Down/Right
 *   J          - A
 *   K          - B
 *   Return     - Start
 *   Left/Right Shift - Select
 *   Escape     - Quit
 *
 * @param video - The video context to poll events for
 * @param out_buttons - Set to the current NES button bitmask (see controller.h)
 *
 * @returns true if the emulator should stop running
 */
bool videoPollInput(Video* video, uint8_t* out_buttons);

/**
 * Tear down the window, renderer, and texture created by videoInit.
 *
 * @param video - The video context to destroy
 */
void videoDestroy(Video* video);

#endif

