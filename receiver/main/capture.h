// ESP32-C5 raw receiver capture. The registers and the start-up sequence come from
// ESP-SDR (https://github.com/ESPARGOS/esp-sdr, GPL-3.0-or-later).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define CAPTURE_RATE_HZ 4000000
#define CAPTURE_MAX 16380
#define CAPTURE_BUFFER ((const uint32_t *) 0x40830000)  // I bits 0-9, -Q bits 10-19

typedef struct {
    uint32_t trigger, done;  // CPU cycles
} capture_times;

void capture_init(void);                            // starts the radio, receive only
void capture_tune(unsigned mhz, int khz, int gain); // gain index, -1 = automatic
void capture_gain(int gain);
void capture_filter(unsigned code);  // until the next capture_tune()
void capture_begin(unsigned samples, capture_times *times);
bool capture_finish(unsigned samples, capture_times *times);
bool capture_run(unsigned samples, capture_times *times);
