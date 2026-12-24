// Turns repeated captures into one I/Q stream, centred 1 MHz above the tuned
// frequency. Sample numbers follow the CPU clock, so the short gaps between captures
// do not disturb timing or phase.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define STREAM_FRAME_SAMPLES 128
#define IQS_FRAME_BYTES 1024

typedef struct __attribute__((packed)) {
    char magic[4];        // "HRX1"
    uint32_t sequence;
    uint32_t first;       // number of the first sample, wraps
    uint16_t listening;   // time actually received since the last frame, 1/1000
    uint16_t peak;        // largest receiver sample seen, 0..512; 511 or more is clipping
    int16_t iq[STREAM_FRAME_SAMPLES][2];
    uint32_t crc;         // CRC32 (zlib) of everything before it
} stream_frame;

// The frame of ESP-SDR's ESP32-S3 stream (its docs/iq-stream.md). As there, the second
// value is -Q.
typedef struct __attribute__((packed)) {
    char magic[4];    // "IQS1"
    uint32_t sequence;
    uint64_t first;   // number of the first sample
    uint16_t samples;
    uint8_t bits;     // 8 or 16
    uint8_t flags;    // bit 1: frames were dropped before this one
    uint16_t decimation;
    uint8_t gain;
    uint8_t shift;    // the samples were divided by 2^shift
    uint8_t iq[IQS_FRAME_BYTES + 4];  // CRC32 of everything before it at the end
} iqs_frame;

typedef struct {
    uint32_t captures, frames, dropped;
    uint64_t received;  // samples at 4 MS/s
} stream_totals;

typedef bool (*stream_send)(const void *data, unsigned size);  // false: dropped

void stream_shift(int hz);  // moves the centre up by this much, within about 50 kHz
void stream_start(void);  // 50 kS/s in stream_frame
void stream_start_iqs(unsigned bits, unsigned shift, unsigned decimation, unsigned gain);  // 62.5 kS/s
// One capture. Calls send() for every finished frame.
void stream_step(stream_send send);
stream_totals stream_total(void);
