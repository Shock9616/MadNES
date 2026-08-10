/**
 * apu.c - Emulation of the NES APU's pulse, triangle, and noise channels.
 * No SDL dependency (matching ppu.c) - audio.c is the only file that
 * actually talks to SDL's audio API.
 */
#include "apu.h"

#include <string.h>

// clang-format off
static const uint8_t DUTY_TABLE[4][8] = {
    {0, 1, 0, 0, 0, 0, 0, 0},
    {0, 1, 1, 0, 0, 0, 0, 0},
    {0, 1, 1, 1, 1, 0, 0, 0},
    {1, 0, 0, 1, 1, 1, 1, 1},
};

static const uint8_t LENGTH_TABLE[32] = {
    10, 254, 20, 2, 40, 4, 80, 6, 160, 8, 60, 10, 14, 12, 26, 14,
    12, 16, 24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30,
};

static const uint16_t NOISE_PERIOD_TABLE[16] = {
    4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068,
};

static const uint8_t TRIANGLE_SEQUENCE[32] = {
    15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0,
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
};
// clang-format on

/**
 * Put the APU into its power-up state.
 */
void apuInit(APU* apu) {
    memset(apu, 0, sizeof(*apu));
    apu->pulse2.is_pulse2 = true;

    // The noise channel's 15-bit LFSR must not start at zero.  Zero is a
    // locked state: shifting it forever produces zero feedback, so the
    // register never changes and the noise channel becomes a constant DC
    // level whenever its output bit is active.  The NES powers up with the
    // LFSR in a nonzero state (commonly modeled as 1).
    apu->noise.shift_register = 1;
}

static void pulseClockEnvelope(ApuPulse* p) {
    if (p->envelope_start) {
        p->envelope_start = false;
        p->envelope_decay = 15;
        p->envelope_divider = p->volume;
    } else if (p->envelope_divider == 0) {
        p->envelope_divider = p->volume;
        if (p->envelope_decay > 0) {
            p->envelope_decay--;
        } else if (p->halt) {
            p->envelope_decay = 15;
        }
    } else {
        p->envelope_divider--;
    }
}

static void noiseClockEnvelope(ApuNoise* n) {
    if (n->envelope_start) {
        n->envelope_start = false;
        n->envelope_decay = 15;
        n->envelope_divider = n->volume;
    } else if (n->envelope_divider == 0) {
        n->envelope_divider = n->volume;
        if (n->envelope_decay > 0) {
            n->envelope_decay--;
        } else if (n->halt) {
            n->envelope_decay = 15;
        }
    } else {
        n->envelope_divider--;
    }
}

static uint16_t pulseTargetPeriod(const ApuPulse* p) {
    uint16_t change = p->timer_period >> p->sweep_shift;
    if (p->sweep_negate) {
        int32_t target = (int32_t)p->timer_period - change - (p->is_pulse2 ? 0 : 1);
        return target < 0 ? 0 : (uint16_t)target;
    }
    return (uint16_t)(p->timer_period + change);
}

static bool pulseSweepMuting(const ApuPulse* p) {
    return p->timer_period < 8 || pulseTargetPeriod(p) > 0x7FF;
}

static void pulseClockSweep(ApuPulse* p) {
    if (p->sweep_divider == 0 && p->sweep_enabled && p->sweep_shift > 0 && !pulseSweepMuting(p)) {
        p->timer_period = pulseTargetPeriod(p);
    }
    if (p->sweep_divider == 0 || p->sweep_reload) {
        p->sweep_divider = p->sweep_period;
        p->sweep_reload = false;
    } else {
        p->sweep_divider--;
    }
}

static void clockQuarterFrame(APU* apu) {
    pulseClockEnvelope(&apu->pulse1);
    pulseClockEnvelope(&apu->pulse2);
    noiseClockEnvelope(&apu->noise);

    ApuTriangle* t = &apu->triangle;
    if (t->linear_reload_flag) {
        t->linear_counter = t->linear_reload_value;
    } else if (t->linear_counter > 0) {
        t->linear_counter--;
    }
    if (!t->control) {
        t->linear_reload_flag = false;
    }
}

static void clockHalfFrame(APU* apu) {
    if (!apu->pulse1.halt && apu->pulse1.length_counter > 0) {
        apu->pulse1.length_counter--;
    }
    if (!apu->pulse2.halt && apu->pulse2.length_counter > 0) {
        apu->pulse2.length_counter--;
    }
    if (!apu->triangle.control && apu->triangle.length_counter > 0) {
        apu->triangle.length_counter--;
    }
    if (!apu->noise.halt && apu->noise.length_counter > 0) {
        apu->noise.length_counter--;
    }

    pulseClockSweep(&apu->pulse1);
    pulseClockSweep(&apu->pulse2);
}

/**
 * Advance the APU's frame sequencer, which periodically clocks envelopes/
 * the triangle's linear counter (every "quarter frame") and length counters/
 * sweep units (every "half frame"). Cycle counts here match the standard
 * NTSC APU frame sequencer timing. The frame IRQ itself isn't wired up to
 * the CPU (most games, including simple ones like Super Mario Bros, don't
 * depend on it - they drive their music/timing off the PPU's NMI instead).
 */
static void stepFrameSequencer(APU* apu) {
    apu->frame_cycle++;

    if (apu->frame_mode == 0) {
        switch (apu->frame_cycle) {
            case 7457:
                clockQuarterFrame(apu);
                break;
            case 14913:
                clockQuarterFrame(apu);
                clockHalfFrame(apu);
                break;
            case 22371:
                clockQuarterFrame(apu);
                break;
            case 29829:
                clockQuarterFrame(apu);
                clockHalfFrame(apu);
                apu->frame_cycle = 0;
                break;
            default:
                break;
        }
    } else {
        switch (apu->frame_cycle) {
            case 7457:
                clockQuarterFrame(apu);
                break;
            case 14913:
                clockQuarterFrame(apu);
                clockHalfFrame(apu);
                break;
            case 22371:
                clockQuarterFrame(apu);
                break;
            case 37281:
                clockQuarterFrame(apu);
                clockHalfFrame(apu);
                apu->frame_cycle = 0;
                break;
            default:
                break;
        }
    }
}

static void stepPulse(ApuPulse* p) {
    if (p->timer_value == 0) {
        p->timer_value = p->timer_period;
        p->duty_step = (p->duty_step + 1) & 0x07;
    } else {
        p->timer_value--;
    }
}

static void stepNoise(ApuNoise* n) {
    if (n->timer_value == 0) {
        n->timer_value = n->timer_period;
        uint16_t tap_bit = n->mode ? ((n->shift_register >> 6) & 1) : ((n->shift_register >> 1) & 1);
        uint16_t feedback = (n->shift_register & 1) ^ tap_bit;
        n->shift_register = (uint16_t)((n->shift_register >> 1) | (feedback << 14));
    } else {
        n->timer_value--;
    }
}

static void stepTriangle(ApuTriangle* t) {
    if (t->timer_value == 0) {
        t->timer_value = t->timer_period;
        if (t->length_counter > 0 && t->linear_counter > 0) {
            t->sequence_step = (t->sequence_step + 1) & 0x1F;
        }
    } else {
        t->timer_value--;
    }
}

static float pulseOutput(const ApuPulse* p) {
    if (!p->enabled || p->length_counter == 0 || p->timer_period < 8 || pulseSweepMuting(p)) {
        return 0.0f;
    }
    if (!DUTY_TABLE[p->duty][p->duty_step]) {
        return 0.0f;
    }
    return (float)(p->constant_volume ? p->volume : p->envelope_decay);
}

static float triangleOutput(const ApuTriangle* t) {
    // Real hardware keeps outputting the sequencer's current value even
    // when silenced (it just stops advancing), rather than dropping to 0 -
    // dropping straight to 0 would produce an audible click.
    return (float)TRIANGLE_SEQUENCE[t->sequence_step];
}

static float noiseOutput(const ApuNoise* n) {
    if (!n->enabled || n->length_counter == 0 || (n->shift_register & 1)) {
        return 0.0f;
    }
    return (float)(n->constant_volume ? n->volume : n->envelope_decay);
}

static void pushSample(APU* apu, float sample) {
    if (apu->buffer_count >= APU_BUFFER_CAPACITY) {
        // Buffer full (consumer isn't draining fast enough) - drop the
        // oldest sample rather than growing unbounded or blocking
        apu->buffer_head = (apu->buffer_head + 1) % APU_BUFFER_CAPACITY;
        apu->buffer_count--;
    }
    apu->sample_buffer[apu->buffer_tail] = sample;
    apu->buffer_tail = (apu->buffer_tail + 1) % APU_BUFFER_CAPACITY;
    apu->buffer_count++;
}

static float highPassStep(float input, float* previous_input, float* previous_output,
                          float cutoff_hz, float sample_rate) {
    const float dt = 1.0f / sample_rate;
    const float rc = 1.0f / (2.0f * 3.14159265358979323846f * cutoff_hz);
    const float alpha = rc / (rc + dt);
    const float output = alpha * (*previous_output + input - *previous_input);
    *previous_input = input;
    *previous_output = output;
    return output;
}

static float lowPassStep(float input, float* previous_output, float cutoff_hz, float sample_rate) {
    const float dt = 1.0f / sample_rate;
    const float rc = 1.0f / (2.0f * 3.14159265358979323846f * cutoff_hz);
    const float alpha = dt / (rc + dt);
    *previous_output += alpha * (input - *previous_output);
    return *previous_output;
}

static float mixOutput(const APU* apu) {
    float pulse_sum = pulseOutput(&apu->pulse1) + pulseOutput(&apu->pulse2);
    float pulse_out = pulse_sum > 0 ? 95.88f / (8128.0f / pulse_sum + 100.0f) : 0.0f;

    // The triangle DAC keeps its current sequencer value when its length
    // counter is cleared. This matches the hardware and prevents an
    // artificial discontinuity at $4015.
    float triangle = triangleOutput(&apu->triangle);
    float noise = noiseOutput(&apu->noise);
    float tnd = (triangle / 8227.0f) + (noise / 12241.0f);
    float tnd_out = tnd > 0 ? 159.79f / (1.0f / tnd + 100.0f) : 0.0f;

    return pulse_out + tnd_out;
}

static float filterCpuSample(APU* apu, float sample) {
    // The APU's digital wave generators are effectively clocked at the CPU
    // rate (~1.79 MHz), not at the eventual 44.1 kHz host-audio rate. Doing
    // the analog filtering at 44.1 kHz means the square/noise harmonics have
    // already aliased into the audible band before the low-pass can remove
    // them. This is the main reason the previous version sounded harsher
    // than hardware and mature emulators.
    const float cpu_rate = 1789773.0f;

    // AC coupling / DC blocking from the NES output stage.
    sample = highPassStep(sample, &apu->filter_input_1, &apu->filter_output_1,
                          90.0f, cpu_rate);

    // A modest digital anti-aliasing filter before decimation. Four cascaded
    // first-order sections are inexpensive because apuStep already runs at
    // the CPU rate, and substantially suppress ultrasonic pulse/noise energy
    // that would otherwise fold down into the audible band when converted
    // to 44.1 kHz. The actual output-stage 14 kHz roll-off is applied after
    // resampling below.
    for (int i = 0; i < 4; i++) {
        sample = lowPassStep(sample, &apu->anti_alias_output[i], 20000.0f, cpu_rate);
    }

    return sample;
}

static float filterOutputSample(APU* apu, float sample) {
    // Final approximation of the NES output-stage low-pass at the host
    // sample rate. This also keeps the resulting 44.1 kHz signal comfortably
    // inside the audible bandwidth.
    return lowPassStep(sample, &apu->filter_output_3, 14000.0f, APU_SAMPLE_RATE);
}

static void emitResampledSample(APU* apu, float sample) {
    const double cycles_per_sample = 1789773.0 / (double)APU_SAMPLE_RATE;

    // Treat the CPU-rate signal as piecewise constant for each CPU cycle and
    // integrate it over the exact fractional interval corresponding to one
    // host-audio sample. This is a proper area-average rather than simply
    // taking whichever CPU-cycle happens to coincide with the output sample.
    const double remaining = cycles_per_sample - apu->resample_phase;
    if (remaining > 1.0) {
        apu->resample_accum += sample;
        apu->resample_phase += 1.0;
        return;
    }

    apu->resample_accum += sample * remaining;
    float output = (float)(apu->resample_accum / cycles_per_sample);
    output = filterOutputSample(apu, output);

    // Leave the unused fraction of this CPU cycle in the next integration
    // window. This keeps the long-term sample rate exact instead of rounding
    // 1789773/44100 to 40 or 41 cycles.
    const double leftover = 1.0 - remaining;
    apu->resample_phase = leftover;
    apu->resample_accum = sample * leftover;

    // Keep most of the available host-audio headroom without returning to the
    // previous 2x gain, which could drive strong mixes into hard clipping.
    output *= 1.75f;
    if (output > 1.0f) {
        output = 1.0f;
    } else if (output < -1.0f) {
        output = -1.0f;
    }
    pushSample(apu, output);
}

/**
 * Advance the APU by a single CPU clock cycle.
 */
void apuStep(APU* apu) {
    stepFrameSequencer(apu);

    // The triangle channel's timer is clocked at the full CPU rate; pulse
    // and noise are clocked at half that (once every 2 CPU cycles) - a real
    // quirk of the hardware, not an approximation.
    stepTriangle(&apu->triangle);
    if (apu->odd_cycle) {
        stepPulse(&apu->pulse1);
        stepPulse(&apu->pulse2);
        stepNoise(&apu->noise);
    }
    apu->odd_cycle = !apu->odd_cycle;

    float sample = filterCpuSample(apu, mixOutput(apu));
    emitResampledSample(apu, sample);
}

/**
 * Handle a CPU write to an APU register.
 */
void apuWriteRegister(APU* apu, uint16_t addr, uint8_t val) {
    switch (addr) {
        case 0x4000:
            apu->pulse1.duty = (val >> 6) & 0x03;
            apu->pulse1.halt = (val & 0x20) != 0;
            apu->pulse1.constant_volume = (val & 0x10) != 0;
            apu->pulse1.volume = val & 0x0F;
            break;
        case 0x4001:
            apu->pulse1.sweep_enabled = (val & 0x80) != 0;
            apu->pulse1.sweep_period = (val >> 4) & 0x07;
            apu->pulse1.sweep_negate = (val & 0x08) != 0;
            apu->pulse1.sweep_shift = val & 0x07;
            apu->pulse1.sweep_reload = true;
            break;
        case 0x4002:
            apu->pulse1.timer_period = (uint16_t)((apu->pulse1.timer_period & 0x0700) | val);
            break;
        case 0x4003:
            apu->pulse1.timer_period =
                (uint16_t)((apu->pulse1.timer_period & 0x00FF) | ((val & 0x07) << 8));
            if (apu->pulse1.enabled) {
                apu->pulse1.length_counter = LENGTH_TABLE[(val >> 3) & 0x1F];
            }
            apu->pulse1.duty_step = 0;
            apu->pulse1.envelope_start = true;
            break;

        case 0x4004:
            apu->pulse2.duty = (val >> 6) & 0x03;
            apu->pulse2.halt = (val & 0x20) != 0;
            apu->pulse2.constant_volume = (val & 0x10) != 0;
            apu->pulse2.volume = val & 0x0F;
            break;
        case 0x4005:
            apu->pulse2.sweep_enabled = (val & 0x80) != 0;
            apu->pulse2.sweep_period = (val >> 4) & 0x07;
            apu->pulse2.sweep_negate = (val & 0x08) != 0;
            apu->pulse2.sweep_shift = val & 0x07;
            apu->pulse2.sweep_reload = true;
            break;
        case 0x4006:
            apu->pulse2.timer_period = (uint16_t)((apu->pulse2.timer_period & 0x0700) | val);
            break;
        case 0x4007:
            apu->pulse2.timer_period =
                (uint16_t)((apu->pulse2.timer_period & 0x00FF) | ((val & 0x07) << 8));
            if (apu->pulse2.enabled) {
                apu->pulse2.length_counter = LENGTH_TABLE[(val >> 3) & 0x1F];
            }
            apu->pulse2.duty_step = 0;
            apu->pulse2.envelope_start = true;
            break;

        case 0x4008:
            apu->triangle.control = (val & 0x80) != 0;
            apu->triangle.linear_reload_value = val & 0x7F;
            break;
        case 0x400A:
            apu->triangle.timer_period = (uint16_t)((apu->triangle.timer_period & 0x0700) | val);
            break;
        case 0x400B:
            apu->triangle.timer_period =
                (uint16_t)((apu->triangle.timer_period & 0x00FF) | ((val & 0x07) << 8));
            if (apu->triangle.enabled) {
                apu->triangle.length_counter = LENGTH_TABLE[(val >> 3) & 0x1F];
            }
            apu->triangle.linear_reload_flag = true;
            break;

        case 0x400C:
            apu->noise.halt = (val & 0x20) != 0;
            apu->noise.constant_volume = (val & 0x10) != 0;
            apu->noise.volume = val & 0x0F;
            break;
        case 0x400E:
            apu->noise.mode = (val & 0x80) != 0;
            apu->noise.timer_period = NOISE_PERIOD_TABLE[val & 0x0F];
            break;
        case 0x400F:
            if (apu->noise.enabled) {
                apu->noise.length_counter = LENGTH_TABLE[(val >> 3) & 0x1F];
            }
            apu->noise.envelope_start = true;
            break;

        case 0x4015:
            apu->pulse1.enabled = (val & 0x01) != 0;
            apu->pulse2.enabled = (val & 0x02) != 0;
            apu->triangle.enabled = (val & 0x04) != 0;
            apu->noise.enabled = (val & 0x08) != 0;
            if (!apu->pulse1.enabled) {
                apu->pulse1.length_counter = 0;
            }
            if (!apu->pulse2.enabled) {
                apu->pulse2.length_counter = 0;
            }
            if (!apu->triangle.enabled) {
                apu->triangle.length_counter = 0;
            }
            if (!apu->noise.enabled) {
                apu->noise.length_counter = 0;
            }
            break;

        case 0x4017:
            apu->frame_mode = (val & 0x80) ? 1 : 0;
            apu->irq_inhibit = (val & 0x40) != 0;
            apu->frame_cycle = 0;
            if (apu->frame_mode == 1) {
                // Writing the 5-step mode immediately clocks both units once
                clockQuarterFrame(apu);
                clockHalfFrame(apu);
            }
            break;

        default:
            // Includes the DMC registers ($4010-$4013), which aren't
            // implemented - safely ignored rather than affecting anything.
            break;
    }
}

/**
 * Handle a CPU read from $4015.
 */
uint8_t apuReadStatus(APU* apu) {
    uint8_t status = 0;
    if (apu->pulse1.length_counter > 0) {
        status |= 0x01;
    }
    if (apu->pulse2.length_counter > 0) {
        status |= 0x02;
    }
    if (apu->triangle.length_counter > 0) {
        status |= 0x04;
    }
    if (apu->noise.length_counter > 0) {
        status |= 0x08;
    }
    return status;
}

/**
 * Pull generated samples out of the APU's internal buffer.
 */
size_t apuGetSamples(APU* apu, float* out, size_t max_samples) {
    size_t n = 0;
    while (n < max_samples && apu->buffer_count > 0) {
        out[n++] = apu->sample_buffer[apu->buffer_head];
        apu->buffer_head = (apu->buffer_head + 1) % APU_BUFFER_CAPACITY;
        apu->buffer_count--;
    }
    return n;
}
