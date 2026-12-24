#include "drift.h"

#include <math.h>
#include <stddef.h>

// Hz from the start of the packet, every 1/8 s, for attenuation 50 and a 30 s interval;
// made with tools/drift_table.py.
static const int16_t drift_5g_hz[] = {
    0, -197, -278, -358, -440, -518, -593, -662, -729, -791, -847, -899, -946, -986, -1020, -1045,
    -1066, -1084, -1096, -1103, -1104, -1098, -1091, -1081, -1063, -1044, -1023, -1003, -977, -948, -916, -881, -866,
};
// Change of the curve per 10 C of starting temperature, relative to 55 C.
static const int16_t drift_5g_slope[] = {
    0, -23, -47, -100, -140, -171, -193, -209, -215, -220, -226, -223, -228, -231, -215, -197,
    -171, -149, -120, -86, -53, -8, 30, 69, 110, 152, 203, 251, 303, 350, 400, 459, 482,
};
#define DRIFT_MIN_C 50  // limits of the measurements, with a little margin
#define DRIFT_MAX_C 62
#define PACKET_S 3.92
#define TERMS 4

void drift_table(float celsius, double frequency_hz, float hz[DRIFT_POINTS])
{
    float difference = fminf(fmaxf(celsius, DRIFT_MIN_C), DRIFT_MAX_C) - 55;
    // The same crystal error is fewer Hz at 2.4 GHz, where the chip also heats up less.
    float scale = frequency_hz < 5e9 ? 0.25f : 1;
    for (int i = 0; i < DRIFT_POINTS; i++) {
        hz[i] = scale * (drift_5g_hz[i] + drift_5g_slope[i] * difference / 10);
    }
}

void drift_fit(const float gained_ns[DRIFT_BINS], float celsius, double frequency_hz, float hz[DRIFT_POINTS])
{
    drift_table(celsius, frequency_hz, hz);

    // Least squares of a cubic through what the table does not explain. The gain is the
    // integral of the frequency error, so its slope is the correction.
    double a[TERMS][TERMS + 1] = {0}, table_ns = 0;
    for (int bin = 0; bin < DRIFT_BINS; bin++) {
        double left = hz[bin] / frequency_hz * 1e9 / 8, right = hz[bin + 1] / frequency_hz * 1e9 / 8;
        double y = gained_ns[bin] - (table_ns + (2 * left + right) / 6);  // average over the bin
        table_ns += (left + right) / 2;
        double x = (bin + 0.5) / 16 - 1, power[TERMS] = {1, x, x * x, x * x * x};
        for (int i = 0; i < TERMS; i++) {
            for (int j = 0; j < TERMS; j++) {
                a[i][j] += power[i] * power[j];
            }
            a[i][TERMS] += power[i] * y;
        }
    }
    for (int i = 0; i < TERMS; i++) {  // positive definite, so no pivoting
        for (int row = 0; row < TERMS; row++) {
            if (row != i) {
                double factor = a[row][i] / a[i][i];
                for (int j = i; j <= TERMS; j++) {
                    a[row][j] -= factor * a[i][j];
                }
            }
        }
    }
    double c1 = a[1][TERMS] / a[1][1], c2 = a[2][TERMS] / a[2][2], c3 = a[3][TERMS] / a[3][3];
    for (int i = 0; i < DRIFT_POINTS; i++) {
        double x = fmin(i / 8.0, PACKET_S) / 2 - 1;
        hz[i] += (c1 + 2 * c2 * x + 3 * c3 * x * x) / 2 * frequency_hz / 1e9;  // ns/s to Hz
    }
}

float drift_at(const float hz[DRIFT_POINTS], float seconds)
{
    float position = fmaxf(seconds * 8, 0);
    int point = position;
    if (point >= DRIFT_POINTS - 1) {
        return hz[DRIFT_POINTS - 1];
    }
    return hz[point] + (hz[point + 1] - hz[point]) * (position - point);
}

void drift_track_start(drift_tracker *t, const float expected_hz[DRIFT_POINTS], float start_ppb, double frequency_hz)
{
    *t = (drift_tracker) {.expected_hz = expected_hz, .start_ppb = start_ppb, .ns_per_s_per_hz = 1e9 / frequency_hz};
}

#ifndef TRACK_SPEED
#define TRACK_SPEED 5.0f  // 1/s; higher follows faster but lets more pulse noise through
#endif
#ifndef TRACK_JUMP_NS
#define TRACK_JUMP_NS 8.0f
#endif
float drift_track(drift_tracker *t, float gained_ns, float seconds)
{
    float dt = seconds - t->time;
    if (dt > 0) {
        t->time = seconds;
        t->expected_ns += (drift_at(t->expected_hz, seconds - dt / 2) * t->ns_per_s_per_hz + t->start_ppb) * dt;
        t->phase_ns += t->rate_ppb * dt;
        float error = gained_ns - t->expected_ns - t->phase_ns;
        if (fabsf(error) > TRACK_JUMP_NS) {
            // The GPS module moves its pulses once a second. Real drift is slower.
            t->phase_ns += error;
            t->jumps++;
            error = 0;
        }
        float k = TRACK_SPEED * dt;
        t->phase_ns += 2 * k * error;
        t->rate_ppb += k * TRACK_SPEED * error;
        t->square_sum += error * error;
        t->updates++;
    }
    return t->rate_ppb / t->ns_per_s_per_hz;
}
