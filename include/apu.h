#ifndef APU_H
#define APU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Output sample rate for the mixed audio this module generates
#define APU_SAMPLE_RATE (44100)

// Ring buffer capacity for generated samples, drained by the SDL audio layer
#define APU_BUFFER_CAPACITY (8192)

typedef struct {
    bool enabled;
    uint8_t duty;
    bool halt;  // doubles as the envelope's "loop" flag
    bool constant_volume;
    uint8_t volume;  // constant volume, or envelope period, depending on constant_volume
    bool sweep_enabled;
    uint8_t sweep_period;
    bool sweep_negate;
    uint8_t sweep_shift;
    bool sweep_reload;
    uint8_t sweep_divider;
    uint16_t timer_period;
    uint16_t timer_value;
    uint8_t duty_step;
    uint8_t length_counter;
    uint8_t envelope_divider;
    uint8_t envelope_decay;
    bool envelope_start;
    bool is_pulse2;  // pulse 1 vs pulse 2 negate one bit differently in their sweep math
} ApuPulse;

typedef struct {
    bool enabled;
    bool control;  // doubles as the linear counter's "halt length counter" flag
    uint8_t linear_reload_value;
    uint8_t linear_counter;
    bool linear_reload_flag;
    uint16_t timer_period;
    uint16_t timer_value;
    uint8_t sequence_step;
    uint8_t length_counter;
} ApuTriangle;

typedef struct {
    bool enabled;
    bool halt;
    bool constant_volume;
    uint8_t volume;
    uint8_t envelope_divider;
    uint8_t envelope_decay;
    bool envelope_start;
    bool mode;
    uint16_t timer_period;
    uint16_t timer_value;
    uint16_t shift_register;
    uint8_t length_counter;
} ApuNoise;

/**
 * Emulates the NES APU's pulse (x2), triangle, and noise channels - the
 * ones responsible for the vast majority of any NES game's music and sound
 * effects. The DMC (delta modulation / sample playback) channel isn't
 * implemented; writes to its registers are safely ignored.
 */
typedef struct {
    ApuPulse pulse1;
    ApuPulse pulse2;
    ApuTriangle triangle;
    ApuNoise noise;

    uint8_t frame_mode;  // 0 = 4-step sequence, 1 = 5-step sequence
    bool irq_inhibit;
    uint32_t frame_cycle;
    bool odd_cycle;


    // State for the NES analog output filters. The real APU's nonlinear DAC
    // output is not sent directly to the speaker; the console output stage
    // AC-couples and low-pass filters it. Keeping these states here is
    // essential because channel enable/length changes otherwise become
    // instantaneous discontinuities in the digital sample stream.
    float filter_input_1;
    float filter_output_1;
    float filter_output_3;
    float anti_alias_output[4];
    double resample_phase;
    double resample_accum;

    // Ring buffer of generated samples, waiting to be handed off to SDL
    float sample_buffer[APU_BUFFER_CAPACITY];
    size_t buffer_head;
    size_t buffer_tail;
    size_t buffer_count;
} APU;

/**
 * Put the APU into its power-up state (silent, nothing enabled).
 *
 * @param apu - The APU to initialize
 */
void apuInit(APU* apu);

/**
 * Advance the APU by a single CPU clock cycle. Internally paces itself to
 * emit one output sample every ~1789773/APU_SAMPLE_RATE CPU cycles.
 *
 * @param apu - The APU to step
 */
void apuStep(APU* apu);

/**
 * Handle a CPU write to one of the APU's registers ($4000-$4013, $4015, or
 * $4017).
 *
 * @param apu - The APU being written to
 * @param addr - The full CPU memory address written to
 * @param val - The byte the CPU wrote
 */
void apuWriteRegister(APU* apu, uint16_t addr, uint8_t val);

/**
 * Handle a CPU read from $4015 (channel status/length-counter-active bits).
 *
 * @param apu - The APU being read from
 *
 * @returns The status byte the CPU should see
 */
uint8_t apuReadStatus(APU* apu);

/**
 * Pull generated samples out of the APU's internal buffer.
 *
 * @param apu - The APU to pull samples from
 * @param out - Destination buffer
 * @param max_samples - Maximum number of samples to copy into `out`
 *
 * @returns The number of samples actually copied
 */
size_t apuGetSamples(APU* apu, float* out, size_t max_samples);

#endif
