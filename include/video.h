#ifndef VIDEO_H
#define VIDEO_H

#include <stdbool.h>
#include <stdint.h>

#include <SDL3/SDL.h>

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
 * Pump the SDL event queue and report whether the user has asked to close
 * the window (or otherwise quit).
 *
 * @param video - The video context to poll events for
 *
 * @returns true if the emulator should stop running
 */
bool videoPollQuit(Video* video);

/**
 * Tear down the window, renderer, and texture created by videoInit.
 *
 * @param video - The video context to destroy
 */
void videoDestroy(Video* video);

#endif
