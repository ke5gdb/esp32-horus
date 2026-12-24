#pragma once
#include <stdint.h>

// Battery voltage through a divider on IO1.
void battery_start(void);
uint16_t battery_read_mv(void);  // at the battery; 0 if the ADC failed
