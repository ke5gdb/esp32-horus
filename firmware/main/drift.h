#pragma once
#include <stdint.h>

// Points of a drift curve, every 1/8 s from the start of the packet.
#define DRIFT_POINTS 33
#define DRIFT_BINS 31  // whole 1/8 s bins in a 3.92 s packet

// The usual drift, in Hz, for a chip that starts at this temperature. Measured at 5.8 GHz;
// it is scaled down for 2.4 GHz.
void drift_table(float celsius, double frequency_hz, float hz[DRIFT_POINTS]);

// The drift measured with GPS pulses. gained_ns: how much the crystal's clock had gained,
// averaged over each bin. The result is the table plus a smooth correction (parabola),
// which keeps the noise of the pulses out.
void drift_fit(const float gained_ns[DRIFT_BINS], float celsius, double frequency_hz, float hz[DRIFT_POINTS]);

// Follows the drift during a packet. The curve given at the start is the expectation;
// the tracker adds what the GPS pulses show on top of it, as a slow change.
typedef struct {
    const float *expected_hz;  // DRIFT_POINTS values
    float ns_per_s_per_hz;
    float start_ppb;           // error before the packet
    float time, expected_ns;   // up to the last update
    float phase_ns, rate_ppb;
    float square_sum;          // of the prediction errors, to judge the pulses
    int updates, jumps;
} drift_tracker;

float drift_at(const float hz[DRIFT_POINTS], float seconds);
void drift_track_start(drift_tracker *t, const float expected_hz[DRIFT_POINTS], float start_ppb, double frequency_hz);
// gained_ns: average gain of the crystal's clock since the start, seconds: when. Returns
// what to add to the expected curve now, in Hz.
float drift_track(drift_tracker *t, float gained_ns, float seconds);
