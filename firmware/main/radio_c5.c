// ESP32-C5 carrier generation using undocumented functions in Espressif's PHY
// library. Prototypes were recovered by disassembling the library shipped with
// ESP-IDF v5.5.7 (esp-phy-lib 5695f4f); recheck them when changing IDF version.
#include "radio_c5.h"

#include "esp_phy_cert_test.h"
#include "esp_rom_sys.h"

extern void phy_set_rf_freq_offset(int xtal_code, int freq_mhz, int offset_khz);
extern void phy_wait_rfpll_cal_end_new(int freq_mhz);
extern void phy_write_rfpll_sdm(const uint8_t sdm[4]);  // little-endian
extern uint8_t phy_i2c_readReg(uint8_t block, uint8_t host, uint8_t reg);
extern void phy_txcal_debuge_mode_new(void);  // powers up the TX chain
extern void phy_pbus_debugmode(void);
extern void phy_pbus_xpd_rx_off(void);
extern void phy_txcal_work_mode(void);        // and returns it to normal
extern void phy_i2c_writeReg(uint8_t block, uint8_t host, uint8_t reg, uint8_t value);
// Switches band, tunes and calibrates. Takes a channel number or a frequency.
extern void phy_set_channel_rfpll_freq_new(int freq_mhz, int xtal_code, int offset_khz);
extern void phy_start_tx_tone_step(int en1, int step1, int att1, int en2, int step2, int att2);

#define XTAL_CODE_48MHZ 3
#define RFPLL_BLOCK 0x63
#define RFPLL_HOST 1
#define RFPLL_REG_SDM_LOW 0x05  // higher bytes are in the registers below it
#define RFPLL_REG_CALIBRATION 0x0B

static uint32_t base_sdm, written_sdm;

// frequency = (sdm + 2^24) * reference / 2^18. The oscillator runs at 3 times the
// carrier at 2.4 GHz, and at 4/3 of it at 5 GHz, from the 48 MHz crystal.
#define BAND_5G_FROM_HZ 4000000000ULL
#define REFERENCE_2G4_HZ 16000000ULL
#define REFERENCE_5G_HZ 36000000ULL
static uint64_t reference_hz = REFERENCE_2G4_HZ;
#define IDLE_HZ 2412000000ULL

static bool tx_chain_on;

// Fine tuning in units of 2^-16 of the smallest working step (two SDM units).
static int32_t fine_target;
static uint64_t base_hz;
static int32_t correction_millihz;
static uint32_t fine_residue;
static int32_t fine_step;

static uint32_t frequency_to_sdm(uint64_t hz)
{
    return (uint32_t) (((hz << 18) + reference_hz / 2) / reference_hz - (1u << 24));
}

// Full write, needed after a calibration. The library holds the synthesizer during
// it, which kicks the carrier phase by up to about half a cycle.
static void load_sdm(uint32_t sdm)
{
    const uint8_t bytes[4] = {sdm, sdm >> 8, sdm >> 16, sdm >> 24};
    phy_write_rfpll_sdm(bytes);
    written_sdm = sdm;
}

// Small moves write only the changed low bytes, which take effect at once and
// leave the phase undisturbed.
static void write_sdm(uint32_t sdm)
{
    uint32_t changed = sdm ^ written_sdm;
    if (changed >> 16) {
        load_sdm(sdm);
        return;
    }
    if (changed & 0xFF00) {
        phy_i2c_writeReg(RFPLL_BLOCK, RFPLL_HOST, RFPLL_REG_SDM_LOW - 1, sdm >> 8);
    }
    if (changed & 0xFF) {
        phy_i2c_writeReg(RFPLL_BLOCK, RFPLL_HOST, RFPLL_REG_SDM_LOW, sdm);
    }
    written_sdm = sdm;
}

void radio_c5_init(void)
{
    esp_wifi_power_domain_on();
    esp_phy_rftest_config(1);
    esp_phy_rftest_init();
    // The amplifier bias survives a USB or software reset, so clear it here in
    // case the last run was reset while transmitting.
    tx_chain_on = true;
    radio_c5_carrier_off();
}

void radio_c5_carrier_on(uint8_t attenuation_qdb)
{
    if (!tx_chain_on) {
        phy_txcal_debuge_mode_new();
        tx_chain_on = true;
    }
    if (attenuation_qdb > RADIO_C5_MAX_ATTENUATION) {
        attenuation_qdb = RADIO_C5_MAX_ATTENUATION;
    }
    phy_start_tx_tone_step(1, 0, attenuation_qdb, 0, 0, 0);
}

void radio_c5_carrier_off(void)
{
    phy_start_tx_tone_step(0, 0, 0, 0, 0, 0);
    // Without this the power amplifier stays biased and overheats the chip.
    if (tx_chain_on) {
        phy_txcal_work_mode();
        tx_chain_on = false;
    }
}

uint64_t radio_c5_get_frequency(void)
{
    return base_hz;
}

void radio_c5_set_frequency(uint64_t frequency_hz)
{
    int mhz = frequency_hz / 1000000, khz = (frequency_hz % 1000000) / 1000;
    uint64_t reference = frequency_hz >= BAND_5G_FROM_HZ ? REFERENCE_5G_HZ : REFERENCE_2G4_HZ;
    radio_c5_carrier_off();
    if (reference != reference_hz || reference == REFERENCE_5G_HZ) {
        reference_hz = reference;
        phy_set_channel_rfpll_freq_new(mhz, XTAL_CODE_48MHZ, khz);
    } else {
        phy_set_rf_freq_offset(XTAL_CODE_48MHZ, mhz, khz);
        phy_wait_rfpll_cal_end_new(mhz);
    }
    base_hz = frequency_hz;
    base_sdm = frequency_to_sdm(frequency_hz);
    load_sdm(base_sdm);
    fine_step = INT32_MIN;
    esp_rom_delay_us(100);
}

void radio_c5_set_offset_steps(int32_t steps)
{
    write_sdm(base_sdm + steps);
    fine_step = INT32_MIN;  // the next tick must write
}

void radio_c5_set_offset_millihz(int32_t millihz)
{
    // millihertz * 2^16 / (2 * reference / 2^18)
    fine_target = (((int64_t) millihz + correction_millihz) << 33) / (int64_t) (reference_hz * 1000);
}

void radio_c5_set_crystal_error(double ppm)
{
    // Also makes up for the part of the frequency that whole steps cannot reach.
    double wanted = base_hz / (1 + ppm * 1e-6);
    double base = ((base_sdm & ~1u) + (double) (1u << 24)) * reference_hz / (1u << 18);
    correction_millihz = (wanted - base) * 1000;
}

void radio_c5_tick(void)
{
    // First-order sigma-delta: the phase error never exceeds one step for one tick.
    fine_residue += fine_target & 0xFFFF;
    int32_t step = (fine_target >> 16) + (int32_t) (fine_residue >> 16);
    fine_residue &= 0xFFFF;
    if (step != fine_step) {
        fine_step = step;
        write_sdm((base_sdm & ~1u) + step * 2);
    }
}

void radio_c5_idle(void)
{
    if (reference_hz != REFERENCE_2G4_HZ) {
        radio_c5_set_frequency(IDLE_HZ);
    }
    radio_c5_carrier_off();
    phy_pbus_debugmode();
    phy_pbus_xpd_rx_off();
    base_hz = 0;  // the caller must tune again
}

uint8_t radio_c5_read_calibration(void)
{
    return phy_i2c_readReg(RFPLL_BLOCK, RFPLL_HOST, RFPLL_REG_CALIBRATION);
}

uint32_t radio_c5_get_sdm(void)
{
    return base_sdm;
}

uint8_t radio_c5_read_reg(uint8_t reg)
{
    return phy_i2c_readReg(RFPLL_BLOCK, RFPLL_HOST, reg);
}

void radio_c5_write_reg(uint8_t reg, uint8_t value)
{
    phy_i2c_writeReg(RFPLL_BLOCK, RFPLL_HOST, reg, value);
}
