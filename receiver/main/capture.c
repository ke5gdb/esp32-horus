#include "capture.h"

#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_event.h"
#include "esp_private/esp_modem_clock.h"
#include "esp_rom_sys.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "heap_memory_layout.h"
#include "soc/soc.h"

SOC_RESERVE_MEMORY_REGION(0x40820000, 0x40840000, capture_memory);

#define SRAM_OWNER 0x60095004
#define DUMP_CONTROL 0x600a9004
#define DUMP_DONE (1u << 18)
#define DUMP_TRIGGER (1u << 19)
#define DUMP_ENABLE (1u << 31)
#define RATE_CODE_4M 5
#define XTAL_CODE_48MHZ 3

extern void adctrig(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
extern void phy_set_chanfreq(unsigned mhz, unsigned mode);
extern void phy_set_channel_rfpll_freq_new(int mhz, int xtal_code, int khz);
extern void phy_stop_tx_tone(unsigned);
extern void phy_pbus_workmode(void);
extern void phy_pbus_xpd_rx_on(unsigned);
extern void phy_pbus_xpd_tx_off(void);
extern void phy_set_rxclk_en(unsigned);
extern unsigned phy_chip_i2c_readReg(unsigned, unsigned, unsigned);
extern void phy_i2c_writeReg(unsigned, unsigned, unsigned, unsigned);
extern void force_rx_gain(unsigned, unsigned, unsigned);

// The RF test library expects this from an application with a command shell.
int cmd_parse(char *cmd, char *name, int *argc, char **argv)
{
    return -1;
}

void capture_init(void)
{
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&config));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_NULL));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));
    ESP_ERROR_CHECK(esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE));
    // adctrig touches a Bluetooth register, which stalls unless this clock runs.
    modem_clock_module_enable(PERIPH_BT_MODULE);
}

// Analog low pass: 0 is about 23 MHz wide, 60 about 11 MHz (ESP-SDR measurements).
void capture_filter(unsigned code)
{
    for (unsigned reg = 6; reg <= 7; reg++) {
        phy_i2c_writeReg(0x67, 1, reg, (phy_chip_i2c_readReg(0x67, 1, reg) & ~63u) | (code & 63));
    }
}

void capture_gain(int gain)
{
    if (gain >= 0) {  // a new index is only taken over on a clear off-to-on change
        force_rx_gain(0, gain, 0);
        esp_rom_delay_us(2);
    }
    force_rx_gain(gain >= 0, gain >= 0 ? gain : 0, 0);
}

void capture_tune(unsigned mhz, int khz, int gain)
{
    phy_set_chanfreq(mhz, 0);
    if (khz) {
        phy_set_channel_rfpll_freq_new(mhz, XTAL_CODE_48MHZ, khz);
    }
    phy_stop_tx_tone(1);
    phy_pbus_workmode();
    phy_pbus_xpd_tx_off();
    phy_pbus_xpd_rx_on(1);
    phy_set_rxclk_en(1);
    capture_filter(60);  // narrowest: 1 to 2 dB less noise folds into the 4 MS/s
    capture_gain(gain);
    adctrig(255, 0, 0, RATE_CODE_4M * 2, 0, 0, 0, 0, 0);  // sets clock, source and format
}

static uint32_t owner;

// Only the trigger needs interrupts off. The capture stops by itself, so a late
// capture_finish() makes the gap longer but loses nothing else.
IRAM_ATTR void capture_begin(unsigned samples, capture_times *times)
{
    static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    uint32_t control = DUMP_ENABLE | samples;
    owner = REG_READ(SRAM_OWNER);
    REG_WRITE(SRAM_OWNER, (owner & ~0xf00u) | 0x10200);
    portENTER_CRITICAL(&lock);
    REG_WRITE(DUMP_CONTROL, control);
    (void) REG_READ(DUMP_CONTROL);  // finish the writes, so the trigger time is exact
    times->trigger = esp_cpu_get_cycle_count();
    REG_WRITE(DUMP_CONTROL, control | DUMP_TRIGGER);
    REG_WRITE(DUMP_CONTROL, control);
    portEXIT_CRITICAL(&lock);
}

// The CPU cannot read the buffer until this returns.
IRAM_ATTR bool capture_finish(unsigned samples, capture_times *times)
{
    uint32_t limit = samples * 60 + 24000;  // cycles, 0.1 ms margin
    bool done, late;
    do {
        late = esp_cpu_get_cycle_count() - times->trigger > limit;
        done = REG_READ(DUMP_CONTROL) & DUMP_DONE;
    } while (!done && !late);
    times->done = esp_cpu_get_cycle_count();
    REG_WRITE(DUMP_CONTROL, 0);
    REG_WRITE(SRAM_OWNER, owner);
    (void) REG_READ(SRAM_OWNER);
    return done;
}

IRAM_ATTR bool capture_run(unsigned samples, capture_times *times)
{
    capture_begin(samples, times);
    return capture_finish(samples, times);
}
