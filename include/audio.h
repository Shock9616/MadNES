#ifndef AUDIO_H
#define AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <SDL3/SDL.h>

typedef struct {
    SDL_AudioStream* stream;
    bool device_resumed;  // See audioQueueSamples: playback is deliberately
                           // held off until a small lead buffer has built up
} Audio;

/**
 * Open the default playback device and start an audio stream at the APU's
 * sample rate (see apu.h), ready to receive samples via audioQueueSamples.
 *
 * @param audio - The audio context to initialize
 *
 * @returns 0 on success, -1 on failure (SDL_GetError() will have details)
 */
int audioInit(Audio* audio);

/**
 * Queue freshly generated samples for playback.
 *
 * @param audio - The audio context to queue samples on
 * @param samples - Mono float samples in roughly -1.0..1.0 range
 * @param count - Number of samples in `samples`
 */
void audioQueueSamples(Audio* audio, const float* samples, size_t count);

/**
 * Tear down the audio stream/device created by audioInit.
 *
 * @param audio - The audio context to destroy
 */
void audioDestroy(Audio* audio);

#endif
