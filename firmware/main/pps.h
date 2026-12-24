#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "drift.h"

// Crystal error measured against the GPS time pulse. The radio uses the same crystal,
// so its frequency error is the same.
typedef struct {
    uint32_t pulses, rejected;
    float seconds_since_pulse;  // -1 if there has been none
    bool valid;                 // a fresh measurement is available
    double error_ppm;           // positive when the crystal runs fast
    float residual_ns;          // scatter of the pulses around the fit
    int fit_pulses;
    double resolution_hz;
} pps_state;

// Records what the crystal's clock gains during a packet, averaged over each 1/8 s. Needs
// the 1 kHz pulses that gps.c asks for.
void pps_record_start(void);
bool pps_record_stop(float gained_ns[DRIFT_BINS]);  // false if pulses were missing

// Crystal error in ppb over the first 0.5 s of the recording, before a packet.
bool pps_record_rate(float *ppb);
// Average of the pulses since the last call: gain since the start, and when. For use
// during the recording. False if there were too few.
bool pps_record_take(float *gained_ns, float *seconds);

void pps_start(int gpio);
pps_state pps_get(void);
