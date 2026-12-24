#include "horus_v3.h"

#include <string.h>

#include "horus_l2.h"
#include "horus_packet_v3.h"

#define PREAMBLE_BYTE 0xE4
#define PREAMBLE_LENGTH 4

size_t horus_v3_encode(const horus_v3_fix *fix, uint8_t frame[HORUS_V3_MAX_FRAME])
{
    telemetry_data data = {
        .battery_voltage_millivolts = fix->battery_mv,
        .internal_temperature_celsius_100 = (int32_t) (fix->temperature_c * 100),
        .callsign = fix->callsign,
        .sequence = fix->sequence,
        .trim_ppb = fix->trim_ppb,
        .pps_age_s = fix->pps_age_s,
        .trim_state = fix->trim_state,
        .gps = {
            .hours = fix->time_of_day_seconds / 3600 % 24,
            .minutes = fix->time_of_day_seconds / 60 % 60,
            .seconds = fix->time_of_day_seconds % 60,
            .latitude_degrees_10000000 = fix->latitude_e7,
            .longitude_degrees_10000000 = fix->longitude_e7,
            .altitude_mm = fix->altitude_m * 1000,
            .ground_speed_cm_per_second = fix->ground_speed_cm_s,
            .climb_cm_per_second = fix->climb_cm_s,
            .satellites_visible = fix->satellites,
        },
    };

    uint8_t packet[HORUS_UNCODED_BUFFER_SIZE] = {0};
    size_t length = horus_packet_v3_create(packet, &data);
    if (length == 0 || PREAMBLE_LENGTH + horus_l2_get_num_tx_data_bytes(length) > HORUS_V3_MAX_FRAME) {
        return 0;
    }
    memset(frame, PREAMBLE_BYTE, PREAMBLE_LENGTH);
    return PREAMBLE_LENGTH + horus_l2_encode_tx_packet(frame + PREAMBLE_LENGTH, packet, length);
}
