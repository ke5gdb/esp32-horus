// Settings the RS41ng encoder reads from its own config.h.
#pragma once

#define HORUS_UNCODED_BUFFER_SIZE 128

#define HORUS_V3_PAYLOAD_CALLSIGN "4FSKTEST"
#define HORUS_V3_CALLSIGN_SUFFIX ""
#define HORUS_V3_NOHUB false  // decoders may upload

#define GPS_POWER_SAVING_ENABLE false
#define SENSOR_RADSENS_ENABLE false
#define PULSE_COUNTER_ENABLE false
#define SENSOR_BME_6XX_GAS_MEASUREMENT false
// Send the "cal" field; include/horus_v3.h explains its values.
#define DFM17
#define TX_DFM_ADDITIONAL_TELEM true
