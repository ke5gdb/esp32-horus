#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool connected;    // position messages are arriving
    bool airborne;     // airborne mode has been read back
    bool time_valid;
    bool fix_3d;       // the position fields are only meaningful when this is set
    uint8_t fix_type;  // 0 none, 2 = 2D, 3 = 3D
    uint8_t satellites;
    uint32_t time_of_day_seconds;
    int32_t latitude_e7, longitude_e7;
    int32_t altitude_mm;  // above mean sea level
    int32_t ground_speed_mm_s, down_mm_s;
    uint32_t accuracy_mm;
} gps_state;

void gps_start(void);
gps_state gps_get(void);
void gps_print(void);  // signal strengths, PPS and module version
