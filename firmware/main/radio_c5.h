#pragma once
#include <stdbool.h>
#include <stdint.h>

// One step of the synthesizer's fractional divider is 61.0 Hz at 2.4 GHz and 137.3 Hz
// at 5 GHz. The lowest bit has no effect in hardware, so only even steps move the
// carrier.

void radio_c5_init(void);

// Start an unmodulated carrier. Attenuation is in 0.25 dB steps, 0 = full power.
// Values from about 140 wrap round to full power, so larger ones are limited here.
#define RADIO_C5_MAX_ATTENUATION 120
void radio_c5_carrier_on(uint8_t attenuation_qdb);
void radio_c5_carrier_off(void);

// Lowest-power state between packets: receiver off, and tuned to 2.4 GHz because the
// 5 GHz synthesizer runs hotter. The next radio_c5_set_frequency() ends it.
void radio_c5_idle(void);

// Retune with a full VCO calibration, changing band if needed. Turns the carrier off.
// Ranges: about 2304-2500 and 5150-5925 MHz. Lock cannot be confirmed in software:
// 2300-2303 MHz often fails with a normal-looking calibration value.
void radio_c5_set_frequency(uint64_t frequency_hz);
uint64_t radio_c5_get_frequency(void);

// Shift the carrier from the calibrated frequency, without recalibrating.
void radio_c5_set_offset_steps(int32_t steps);

// Set an offset in 1/1000 Hz, finer than one step. The synthesizer is switched
// between neighbouring steps so that the average is exact, which only works while
// radio_c5_tick() is called at a steady rate. Call both from the same task.
void radio_c5_set_offset_millihz(int32_t millihz);
void radio_c5_tick(void);

// Cancel a known crystal error, positive when it runs fast. Applies from the next
// radio_c5_set_offset_millihz(); the raw step function ignores it.
void radio_c5_set_crystal_error(double ppm);

// Raw VCO calibration result, for diagnostics only.
uint8_t radio_c5_read_calibration(void);
uint32_t radio_c5_get_sdm(void);

// Raw access to the RF PLL's internal registers.
uint8_t radio_c5_read_reg(uint8_t reg);
void radio_c5_write_reg(uint8_t reg, uint8_t value);
