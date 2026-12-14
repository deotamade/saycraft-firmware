/* SPDX-License-Identifier: Apache-2.0 */
#include "js_sound.h"

#include <math.h>

static const float pi = 3.14159265358979323846f;

/* A 7 ms damped mechanical tick, the shared feedback for taps and light beats. */
static const int16_t tick_pcm[] = {
    0, 3067, 6835, 7556, 6700, 5958, 4746, 2324, -96, -660, 494, 1163,
    -292, -3074, -5087, -5337, -4557, -3683, -2572, -620, 1856, 3555, 3587, 2460,
    1423, 1089, 1055, 771, 317, 129, 215, 58, -681, -1638, -2115, -1838,
    -1159, -545, -85, 389, 874, 1104, 905, 478, 207, 241, 381, 375,
    206, 28, -86, -223, -452, -667, -686, -466, -158, 59, 151, 200,
    252, 265, 197, 97, 60, 108, 164, 144, 49, -54, -117, -153,
    -188, -206, -170, -77, 20, 68, 67, 52, 52, 58, 52, 38,
    35, 49, 56, 34, -9, -48, -64, -62, -56, -47, -30, -3,
    19, 25, 17, 9, 10, 17, 21, 19, 0, 0, 0, 0,
    0, 0, 0, 0,
};

/**
 * Appends one decaying sine segment.
 * @param out Receives the samples starting at offset.
 * @param capacity Number of samples available in out.
 * @param offset First sample to write.
 * @param hz Segment frequency in hertz.
 * @param ms Segment length in milliseconds.
 * @param peak Highest amplitude as a fraction of full scale.
 * @param decay How many segment lengths the envelope takes to fall to 1/e.
 * @returns The offset after the segment, or the unchanged offset when it does not fit.
 */
static unsigned append_tone(int16_t *out, unsigned capacity, unsigned offset, unsigned hz,
                            unsigned ms, float peak, float decay)
{
    const unsigned samples = ms * JS_SOUND_RATE / 1000;
    if (samples > capacity - offset) return offset;
    const float length = ms / 1000.0f;
    const float tau = length / decay;
    for (unsigned i = 0; i < samples; i++) {
        const float t = (float)i / JS_SOUND_RATE;
        const float attack = i < 32 ? i / 32.0f : 1.0f;
        const float release = samples - i < 64 ? (samples - i) / 64.0f : 1.0f;
        const float value = peak * attack * release * expf(-t / tau) * sinf(2.0f * pi * hz * t);
        out[offset + i] = (int16_t)(value * 32767.0f);
    }
    return offset + samples;
}

unsigned js_sound_render(const js_sound_t *sound, int16_t *out, unsigned capacity)
{
    if (!out || !capacity) return 0;
    switch (sound->kind) {
    case JS_SOUND_NONE:
        return 0;
    case JS_SOUND_TICK: {
        const unsigned samples = sizeof(tick_pcm) / sizeof(tick_pcm[0]);
        if (samples > capacity) return 0;
        for (unsigned i = 0; i < samples; i++) out[i] = tick_pcm[i];
        return samples;
    }
    case JS_SOUND_ACCENT:
        return append_tone(out, capacity, 0, 1046, 90, 0.55f, 3.0f);
    case JS_SOUND_CHIME: {
        const unsigned first = append_tone(out, capacity, 0, 880, 90, 0.45f, 3.0f);
        if (first == 0) return 0;
        return append_tone(out, capacity, first, 1318, 120, 0.45f, 3.0f);
    }
    case JS_SOUND_COUNTDOWN:
        return append_tone(out, capacity, 0, 660, 50, 0.4f, 4.0f);
    case JS_SOUND_ERROR:
        return append_tone(out, capacity, 0, 196, 160, 0.45f, 2.5f);
    case JS_SOUND_KNOCK: {
        enum { SAMPLES = 64 * JS_SOUND_RATE / 1000 };
        if (capacity < SAMPLES) return 0;
        for (unsigned i = 0; i < SAMPLES; i++) {
            const float t = (float)i / JS_SOUND_RATE;
            const float attack = i < 24 ? i / 24.0f : 1.0f;
            const float release = i >= SAMPLES - 128 ? (SAMPLES - 1 - i) / 127.0f : 1.0f;
            const float body = 0.15f * expf(-t * 70) * sinf(2 * pi * 570 * t);
            const float rim = 0.05f * expf(-t * 145) * sinf(2 * pi * 1067 * t);
            out[i] = (int16_t)(32767 * attack * release * (body + rim));
        }
        return SAMPLES;
    }
    case JS_SOUND_TONE:
        return append_tone(out, capacity, 0, sound->hz, sound->ms, 0.5f, 3.0f);
    }
    return 0;
}

void js_rain_render(js_rain_t *rain, int16_t *out, unsigned count)
{
    for (unsigned i = 0; i < count; i++) {
        rain->seed = 1664525u * rain->seed + 1013904223u;
        const int32_t white = (int32_t)(rain->seed >> 19) - 4096;
        rain->filtered += (white - rain->filtered) / 5;
        out[i] = (int16_t)((rain->filtered * 3 + white) / 5);
    }
}
