/**
 * audio.c - Thin SDL3 wrapper responsible for taking the APU's generated
 * samples and playing them. Deliberately kept separate from apu.c so the
 * actual audio synthesis has no dependency on SDL and can be tested
 * headlessly, matching the video/ppu split.
 */
#include "audio.h"

#include "apu.h"
#include "logger.h"

/**
 * Open the default playback device, but deliberately leave it paused - see
 * audioQueueSamples for why.
 */
int audioInit(Audio* audio) {
    audio->stream = NULL;
    audio->device_resumed = false;

    // Unlike SDL2, SDL3 does not implicitly initialize the audio subsystem
    // just because a device is opened - it has to be requested explicitly,
    // separately from video.c's own SDL_Init(SDL_INIT_VIDEO) call. Skipping
    // this made SDL_OpenAudioDeviceStream below fail silently (there's no
    // sound at all, but nothing crashes either), which is exactly the
    // symptom this fixes.
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        printLog("APU", SDL_GetError(), "ERROR");
        return -1;
    }

    const SDL_AudioSpec spec = {
        .format = SDL_AUDIO_F32,
        .channels = 1,
        .freq = APU_SAMPLE_RATE,
    };

    audio->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (audio->stream == NULL) {
        printLog("APU", SDL_GetError(), "ERROR");
        return -1;
    }

    // Deliberately *not* calling SDL_ResumeAudioDevice() here - see
    // audioQueueSamples, which starts playback itself once a small lead
    // buffer has built up. Starting immediately, with nothing queued yet,
    // means playback begins already starved.
    return 0;
}

/**
 * Queue freshly generated samples for playback.
 */
void audioQueueSamples(Audio* audio, const float* samples, size_t count) {
    if (audio->stream == NULL || count == 0) {
        return;
    }

    // If something makes the emulator briefly run far ahead of real-time,
    // avoid letting queued audio pile up into a growing, ever-increasing
    // playback delay - cap it well above the lead-buffer target below so
    // normal jitter never triggers this, but a genuine runaway still gets
    // reined in rather than accumulating latency forever.
    const int MAX_QUEUED_BYTES = (int)(APU_SAMPLE_RATE * sizeof(float) / 2);  // ~500ms
    if (SDL_GetAudioStreamQueued(audio->stream) > MAX_QUEUED_BYTES) {
        SDL_ClearAudioStream(audio->stream);
        audio->device_resumed = false;
    }

    SDL_PutAudioStreamData(audio->stream, samples, (int)(count * sizeof(float)));

    // Hold playback off until a few frames' worth of audio has actually
    // been queued, then start it, and then just leave it running from then
    // on. Pushing exactly one frame's worth of samples right before each
    // frame's paced sleep, with the device already running, leaves *zero*
    // margin for timing jitter (a slightly-slow present call, scheduling
    // delays, an occasional missed vblank under compositor load, etc.) - a
    // ~120ms cushion is enough to absorb several frames' worth of that
    // kind of variance before it can ever run dry, while still being
    // imperceptible as added latency for just playing a game.
    //
    // NOTE: this used to also *pause* playback and rebuild the cushion from
    // scratch any time the queue ran low, on the theory that a single
    // underrun click would otherwise recur every following frame. In
    // practice that pause/rebuild cycle takes about as long as the cushion
    // itself to refill (since a paused stream isn't being drained, so
    // refilling it back up to the cushion size takes roughly one real-time
    // frame per queued frame) - which produced an audible ~50ms mute *every
    // time* it triggered, i.e. exactly the kind of stuttering it was meant
    // to prevent, just in a different shape. Now that a genuinely empty
    // queue plays back as true silence with no discontinuity (see apu.c's
    // mixer - it no longer maps "no channels playing" to a nonzero DC
    // offset), an occasional brief underrun is inaudible on its own, so
    // there's no need to actively intervene when one happens - just keep
    // the cushion generous enough that it's rare in the first place.
    const int LEAD_BUFFER_BYTES = (int)(APU_SAMPLE_RATE * sizeof(float) * 0.12);  // ~120ms
    if (!audio->device_resumed && SDL_GetAudioStreamQueued(audio->stream) >= LEAD_BUFFER_BYTES) {
        if (SDL_ResumeAudioDevice(SDL_GetAudioStreamDevice(audio->stream))) {
            audio->device_resumed = true;
        }
    }
}

/**
 * Tear down the audio stream/device created by audioInit.
 */
void audioDestroy(Audio* audio) {
    if (audio->stream) {
        SDL_DestroyAudioStream(audio->stream);
        audio->stream = NULL;
    }
}
