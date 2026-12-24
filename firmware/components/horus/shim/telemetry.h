// The subset of RS41ng's telemetry structures used by the Horus v3 encoder.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "config.h"

typedef enum { NO_EXT_SENSOR = 0, SENSOR_BMP280 } sensor_type;

typedef struct {
    uint8_t seconds, minutes, hours;
    int32_t latitude_degrees_10000000;
    int32_t longitude_degrees_10000000;
    int32_t altitude_mm;
    uint32_t ground_speed_cm_per_second;
    int32_t climb_cm_per_second;
    uint8_t satellites_visible;
    uint8_t power_safe_mode_state;
} gps_data;

typedef struct {
    const char *callsign;
    uint16_t sequence;
    uint16_t battery_voltage_millivolts;
    int32_t internal_temperature_celsius_100;
    int32_t temperature_celsius_100;
    uint32_t pressure_mbar_100;
    uint32_t humidity_percentage_100;
    sensor_type ext_sensor_type;
    // The values of the "cal" field.
    int32_t trim_ppb, pps_age_s;
    uint8_t trim_state;
    gps_data gps;
} telemetry_data;
