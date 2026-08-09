/**
 * video.c - Thin SDL3 wrapper responsible for taking the PPU's rendered
 * framebuffer and putting it on screen. Deliberately kept separate from
 * ppu.c so the actual graphics pipeline (nametable/pattern-table/sprite
 * rendering) has no dependency on SDL and can be tested headlessly.
 */
#include "video.h"

#include "logger.h"
#include "ppu.h"

/**
 * Create the output window, renderer, and streaming texture used to display
 * PPU frames.
 */
int videoInit(Video* video, const char* title) {
    video->window = NULL;
    video->renderer = NULL;
    video->texture = NULL;

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        printLog("PPU", SDL_GetError(), "ERROR");
        return -1;
    }

    video->window = SDL_CreateWindow(title, PPU_FRAME_WIDTH * VIDEO_SCALE,
                                      PPU_FRAME_HEIGHT * VIDEO_SCALE, 0);
    if (video->window == NULL) {
        printLog("PPU", SDL_GetError(), "ERROR");
        return -1;
    }

    video->renderer = SDL_CreateRenderer(video->window, NULL);
    if (video->renderer == NULL) {
        printLog("PPU", SDL_GetError(), "ERROR");
        return -1;
    }

    // Keep pixel art crisp when scaled up rather than blurring it
    SDL_SetRenderLogicalPresentation(video->renderer, PPU_FRAME_WIDTH, PPU_FRAME_HEIGHT,
                                      SDL_LOGICAL_PRESENTATION_LETTERBOX);

    // Optional: sync presentation to the display's own refresh rate for
    // smoother/tear-free output. This is a nice-to-have, not the source of
    // truth for game speed - the frame pacing in nes.c's main loop (based on
    // wall-clock time, targeting NTSC's ~60.0988Hz) is what keeps the
    // emulator running at real NES speed regardless of the host display's
    // actual refresh rate. Not fatal if unsupported.
    SDL_SetRenderVSync(video->renderer, 1);

    video->texture = SDL_CreateTexture(video->renderer, SDL_PIXELFORMAT_RGBA32,
                                        SDL_TEXTUREACCESS_STREAMING, PPU_FRAME_WIDTH,
                                        PPU_FRAME_HEIGHT);
    if (video->texture == NULL) {
        printLog("PPU", SDL_GetError(), "ERROR");
        return -1;
    }
    SDL_SetTextureScaleMode(video->texture, SDL_SCALEMODE_NEAREST);

    return 0;
}

/**
 * Upload a freshly rendered PPU frame and present it to the window.
 */
void videoPresentFrame(Video* video, const uint8_t* framebuffer) {
    SDL_UpdateTexture(video->texture, NULL, framebuffer, PPU_FRAME_WIDTH * 4);

    SDL_RenderClear(video->renderer);
    SDL_RenderTexture(video->renderer, video->texture, NULL, NULL);
    SDL_RenderPresent(video->renderer);
}

/**
 * Pump the SDL event queue (checking for quit requests) and read the
 * current keyboard state into an NES-format controller button mask.
 */
bool videoPollInput(Video* video, uint8_t* out_buttons) {
    (void)video;  // Events/keyboard state are process-global in SDL, not per-window

    bool should_quit = false;

    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_QUIT) {
            should_quit = true;
        }
        if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
            should_quit = true;
        }
    }

    const bool* keys = SDL_GetKeyboardState(NULL);
    uint8_t buttons = 0;
    if (keys[SDL_SCANCODE_J]) {
        buttons |= NES_BUTTON_A;
    }
    if (keys[SDL_SCANCODE_K]) {
        buttons |= NES_BUTTON_B;
    }
    if (keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]) {
        buttons |= NES_BUTTON_SELECT;
    }
    if (keys[SDL_SCANCODE_RETURN]) {
        buttons |= NES_BUTTON_START;
    }
    if (keys[SDL_SCANCODE_W]) {
        buttons |= NES_BUTTON_UP;
    }
    if (keys[SDL_SCANCODE_S]) {
        buttons |= NES_BUTTON_DOWN;
    }
    if (keys[SDL_SCANCODE_A]) {
        buttons |= NES_BUTTON_LEFT;
    }
    if (keys[SDL_SCANCODE_D]) {
        buttons |= NES_BUTTON_RIGHT;
    }

    *out_buttons = buttons;
    return should_quit;
}

/**
 * Tear down the window, renderer, and texture created by videoInit.
 */
void videoDestroy(Video* video) {
    if (video->texture) {
        SDL_DestroyTexture(video->texture);
        video->texture = NULL;
    }
    if (video->renderer) {
        SDL_DestroyRenderer(video->renderer);
        video->renderer = NULL;
    }
    if (video->window) {
        SDL_DestroyWindow(video->window);
        video->window = NULL;
    }
    SDL_Quit();
}
