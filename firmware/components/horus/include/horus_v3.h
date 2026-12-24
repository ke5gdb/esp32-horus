#pragma once
#include <stddef.h>
#include <stdint.h>

#define HORUS_V3_MAX_FRAME 300

typedef enum {
    HORUS_TRIM_NONE = 0,  // off, or never measured
    HORUS_TRIM_HELD = 1,  // using an earlier measurement
    HORUS_TRIM_LIVE = 2,  // measured just before this packet
} horus_trim_state;

typedef struct {
    const char *callsign;  // 1 to 15 letters, digits, '-' or '/'
    uint16_t sequence;
    uint32_t time_of_day_seconds;
    int32_t latitude_e7, longitude_e7;
    int32_t altitude_m;
    uint32_t ground_speed_cm_s;
    int32_t climb_cm_s;
    uint8_t satellites;
    float temperature_c;
    uint16_t battery_mv;
    // Sent as "cal", in this order.
    int32_t trim_ppb;           // crystal error being corrected; positive = runs fast
    int32_t pps_age_s;          // since the last GPS time pulse, -1 if none
    horus_trim_state trim_state;
} horus_v3_fix;

// Build a complete frame, preamble included, ready to send as 4FSK symbols with
// the most significant bit pair first. Returns the byte count, or 0 on failure.
size_t horus_v3_encode(const horus_v3_fix *fix, uint8_t frame[HORUS_V3_MAX_FRAME]);
