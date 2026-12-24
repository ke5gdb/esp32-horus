// Horus Binary v3 tracker. Transmits from power-up; the console is for tests.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/temperature_sensor.h"
#include "esp_console.h"
#include "esp_phy_cert_test.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "battery.h"
#include "drift.h"
#include "gps.h"
#include "horus_v3.h"
#include "pps.h"
#include "radio_c5.h"

// For the manual test commands; Horus uses the slots below.
static uint64_t frequency_hz = 2305100000;
static uint8_t attenuation = 80;  // 0.25 dB steps

// Horus transmissions, sent one after another. Changed with 'slot' and kept in flash.
#define SLOT_COUNT 2
typedef struct {
    uint64_t frequency_hz;  // USB dial frequency; 0 = unused
    char callsign[16];
    uint8_t attenuation;
} horus_slot;
static horus_slot slots[SLOT_COUNT] = {
    {2305100000, "4FSKTEST", 28},
    {5762000000, "4FSKTEST", 50},
};
static uint16_t slot_sequence[SLOT_COUNT];
static volatile bool carrier;
static bool radio_ready;

// Safety limits: a crashed test script must not leave the transmitter running.
#define MAX_START_TEMPERATURE_C 70  // do not start transmitting above this
#define MAX_TEMPERATURE_C 80        // stop at once above this
#define DEFAULT_ON_SECONDS 30
#define MAX_ON_SECONDS 600
static volatile int64_t carrier_deadline_us;
static const char *volatile stop_reason = "none";
static esp_timer_handle_t guard_timer;

static temperature_sensor_handle_t temperature_sensor;

// Fine tuning tick. Fast switching between synthesizer steps gives tone spacings
// that are not a multiple of 122 Hz.
#define TICK_HZ 8000
#define TICK_US (1000000 / TICK_HZ)
static esp_timer_handle_t tick_timer;
static int32_t tone_base_millihz, tone_spacing_millihz = 270000;
static uint32_t ticks_per_symbol, symbol_ticks;
static volatile uint32_t symbol_index;

// The crystal slows, then partly recovers, as the amplifier heats the chip. At 5.8 GHz
// that moves the carrier by several tone spacings, but almost the same way every time,
// so the expected drift is cancelled as a smooth ramp (under 1 Hz per tick, no jumps).
// See drift.c.
#define DRIFT_POINT_TICKS (TICK_HZ / 8)
static bool trim_enabled = true;
static int32_t trim_ppb;
static bool drift_enabled = true;
static bool drift_active;
static int32_t drift_millihz[DRIFT_POINTS];  // for the packet being sent
static int32_t tone_millihz;
static int64_t tick_due_us;
static uint32_t tick_count, tick_late_us, tick_busy_us;  // timing check

// Same 4FSK test bytes as mfsk_test_bits() in RS41ng.
static const uint8_t test_bytes[] = {
    0x1b, 0x1b, 0x1b, 0x1b, 0xd8, 0x2c, 0xa2, 0x56, 0x3f, 0x4c, 0x08, 0xa2, 0xba, 0x6f, 0x84,
    0x07, 0x6d, 0x82, 0xca, 0x25, 0x63, 0xf4, 0xc0, 0x8a, 0x2b, 0xa6, 0xf8, 0x40, 0x76,
};

// Horus frame being sent; the RF test pattern is used when frame_symbols is 0.
#define HORUS_BAUD 100
#define HORUS_TONE_SPACING_MILLIHZ 270000
// The lowest tone is 1 kHz above frequency_hz, so a receiver in USB mode is tuned to
// the round number and hears the tones from 1 kHz up.
#define HORUS_AUDIO_OFFSET_MILLIHZ 1000000
static uint8_t frame[HORUS_V3_MAX_FRAME];
static size_t frame_length;
static volatile uint32_t frame_symbols;
static TaskHandle_t horus_task;
static volatile uint32_t packets_remaining;
static uint32_t packet_interval_ms;
#define TRACKER_INTERVAL_S 30  // for all slots; two slots make a packet every 15 s
#define PACKETS_FOREVER UINT32_MAX

// Short carriers between packets, once a second on each slot's frequency in turn, to
// follow on a waterfall. They sit on the lowest Horus tone.
#define PIP_PERIOD_MS 1000
#define PIP_MAX_MS 200
#define PIP_QUIET_MS 1000           // none this long before a packet: the crystal is measured then
#define PIP_AFTER_PACKET_MS 300
#define PIP_MAX_TEMPERATURE_C 60    // packets go first
static uint8_t pip_ms = 100;        // 0 = off; changed with 'pip' and kept in flash
static volatile bool pip_active;
static uint32_t pips_sent, pips_hot, pip_tune_max_us;

static int frame_symbol(uint32_t i)
{
    return (frame[i / 4] >> (6 - 2 * (i % 4))) & 3;
}

static int test_symbol(uint32_t i)
{
    i %= sizeof(test_bytes) * 4;
    return (test_bytes[i / 4] >> (6 - 2 * (i % 4))) & 3;
}

// Drift measured in the last packets with the GPS pulses, relative to the start of the
// packet. It replaces the table, which does not fit every thermal situation.
#define LEARNED_MAX_AGE_US (10 * 60 * 1000000LL)
#define DRIFT_LIMIT_HZ 5000
static struct {
    float hz[DRIFT_POINTS];
    int64_t time_us;
    uint64_t frequency_hz;  // 0 if nothing was learned
} learned[SLOT_COUNT];

static bool learned_usable(int index, uint64_t frequency)
{
    return learned[index].frequency_hz == frequency && esp_timer_get_time() - learned[index].time_us < LEARNED_MAX_AGE_US;
}

static bool learn_drift(int index, uint64_t frequency, float celsius)
{
    float gained_ns[DRIFT_BINS], hz[DRIFT_POINTS];
    if (!pps_record_stop(gained_ns)) {
        return false;
    }
    drift_fit(gained_ns, celsius, frequency, hz);
    float start = hz[0];
    for (size_t i = 0; i < DRIFT_POINTS; i++) {
        hz[i] -= start;
        if (!(fabsf(hz[i]) < DRIFT_LIMIT_HZ)) {
            return false;
        }
    }
    bool average = learned_usable(index, frequency);
    for (size_t i = 0; i < DRIFT_POINTS; i++) {
        learned[index].hz[i] = average ? (learned[index].hz[i] + hz[i]) / 2 : hz[i];
    }
    learned[index].frequency_hz = frequency;
    learned[index].time_us = esp_timer_get_time();
    return true;
}

// The live correction: every 10 ms the GPS pulses show what the expected curve missed,
// and that is steered out as a ramp over the next 10 ms, at most 1 Hz per 0.5 ms.
#define TRACK_TICKS (TICK_HZ / 100)
#define TRACK_RAMP_STEPS (TRACK_TICKS / 4)
#define TRACK_MAX_STEP_MILLIHZ 1000
static bool live_enabled = true, live_active;
// What the pulses showed and what was corrected in the last packet, for tests.
static struct { float seconds, gained_ns, corrected_hz; } trace[400];
static int trace_length;

static drift_tracker tracker;
static float expected_hz[DRIFT_POINTS];
static int32_t live_millihz, live_step_millihz, live_steps_left;
static int32_t live_min_millihz, live_max_millihz;

// The table alone is applied at 65 %: the decoder copes with some natural drift but not
// with overcorrection (see NOTES.md).
#define TABLE_SHARE 0.65f
static void prepare_drift(int index, uint64_t frequency, float celsius, bool live, float start_ppb)
{
    bool use_learned = learned_usable(index, frequency);
    drift_table(celsius, frequency, expected_hz);
    float start_hz = live ? (start_ppb - (trim_enabled ? trim_ppb : 0)) * (frequency / 1e9f) : 0;
    for (size_t i = 0; i < DRIFT_POINTS; i++) {
        expected_hz[i] = use_learned ? learned[index].hz[i] : TABLE_SHARE * expected_hz[i];
        drift_millihz[i] = 1000 * (start_hz + expected_hz[i]);
    }
    drift_track_start(&tracker, expected_hz, start_ppb, frequency);
    live_millihz = live_step_millihz = live_steps_left = live_min_millihz = live_max_millihz = 0;
    live_active = live;
    trace_length = 0;
}

static int32_t expected_drift_millihz(uint32_t tick)
{
    uint32_t point = tick / DRIFT_POINT_TICKS;
    if (point >= DRIFT_POINTS - 1) {
        return drift_millihz[DRIFT_POINTS - 1];
    }
    int32_t from = drift_millihz[point], to = drift_millihz[point + 1];
    return from + (to - from) * (int32_t) (tick % DRIFT_POINT_TICKS) / DRIFT_POINT_TICKS;
}

static void update_live(void)
{
    float gained_ns, seconds;
    if (!pps_record_take(&gained_ns, &seconds)) {
        return;  // keeps the last correction
    }
    if (trace_length < 400) {
        trace[trace_length].seconds = seconds;
        trace[trace_length].gained_ns = gained_ns;
        trace[trace_length++].corrected_hz = (expected_drift_millihz(tick_count) + live_millihz) / 1000.0f;
    }
    float hz = drift_track(&tracker, gained_ns, seconds);
    if (!(fabsf(hz) < DRIFT_LIMIT_HZ)) {
        live_active = false;
        return;
    }
    int32_t step = ((int32_t) (hz * 1000) - live_millihz) / TRACK_RAMP_STEPS;
    step = step > TRACK_MAX_STEP_MILLIHZ ? TRACK_MAX_STEP_MILLIHZ : step;
    live_step_millihz = step < -TRACK_MAX_STEP_MILLIHZ ? -TRACK_MAX_STEP_MILLIHZ : step;
    live_steps_left = TRACK_RAMP_STEPS;
}

static int32_t live_correction_millihz(void)
{
    if (live_steps_left > 0) {
        live_steps_left--;
        live_millihz += live_step_millihz;
        live_min_millihz = live_millihz < live_min_millihz ? live_millihz : live_min_millihz;
        live_max_millihz = live_millihz > live_max_millihz ? live_millihz : live_max_millihz;
    }
    return live_millihz;
}

static void on_tick(void *arg)
{
    int64_t start = esp_timer_get_time();
    uint32_t late = start - tick_due_us;
    tick_due_us += TICK_US;
    if (tick_count++ > 0 && late > tick_late_us) {
        tick_late_us = late;
    }
    if (ticks_per_symbol > 0 && ++symbol_ticks >= ticks_per_symbol) {
        symbol_ticks = 0;
        uint32_t next = ++symbol_index;
        if (frame_symbols > 0 && next >= frame_symbols) {
            esp_timer_stop(tick_timer);
            xTaskNotifyGive(horus_task);
            return;
        }
        int symbol = frame_symbols > 0 ? frame_symbol(next) : test_symbol(next);
        tone_millihz = tone_base_millihz + symbol * tone_spacing_millihz;
        if (!drift_active) {
            radio_c5_set_offset_millihz(tone_millihz);
        }
    }
    if (live_active && drift_active && tick_count % TRACK_TICKS == 2) {  // not when a symbol changes
        update_live();
    }
    if (drift_active && tick_count % 4 == 0) {
        radio_c5_set_offset_millihz(tone_millihz - expected_drift_millihz(tick_count) - live_correction_millihz());
    }
    radio_c5_tick();
    uint32_t busy = esp_timer_get_time() - start;
    if (busy > tick_busy_us) {
        tick_busy_us = busy;
    }
}

// Runs the fine tuning, and changes symbols if ticks_per_symbol is not 0.
static void start_ticks(int32_t offset_millihz, uint32_t symbol_length_ticks)
{
    ticks_per_symbol = symbol_length_ticks;
    symbol_ticks = symbol_index = 0;
    tick_count = tick_late_us = tick_busy_us = 0;
    tone_millihz = offset_millihz;
    radio_c5_set_offset_millihz(offset_millihz - (drift_active ? drift_millihz[0] : 0));
    tick_due_us = esp_timer_get_time() + TICK_US;
    ESP_ERROR_CHECK(esp_timer_start_periodic(tick_timer, TICK_US));
}

static void stop_fsk(void)
{
    if (esp_timer_is_active(tick_timer)) {
        esp_timer_stop(tick_timer);
        radio_c5_set_offset_steps(0);
    }
}

static void carrier_stop(const char *reason)
{
    stop_fsk();
    radio_c5_carrier_off();
    carrier = false;
    stop_reason = reason;
}

static float read_temperature(void)
{
    float celsius = 999;  // a failed reading counts as too hot
    temperature_sensor_get_celsius(temperature_sensor, &celsius);
    return celsius;
}

static void on_guard(void *arg)
{
    if (!carrier) {
        return;
    }
    if (read_temperature() > MAX_TEMPERATURE_C) {
        carrier_stop("hot");
    } else if (esp_timer_get_time() > carrier_deadline_us) {
        carrier_stop("timeout");
    }
}

static void radio_prepare(void)
{
    if (!radio_ready) {
        radio_c5_init();
        radio_ready = true;
    }
    if (radio_c5_get_frequency() != frequency_hz) {
        radio_c5_set_frequency(frequency_hz);  // Horus may have left it elsewhere
    }
}

// Frequency correction from the GPS time pulse. The last good value is kept when the
// GPS drops out, and in flash so that the first packets after a restart are close.
static int32_t saved_trim_ppb;
static bool trim_known;

static void load_trim(void)
{
    nvs_handle_t handle;
    if (nvs_open("radio", NVS_READONLY, &handle) == ESP_OK) {
        trim_known = nvs_get_i32(handle, "trim_ppb", &saved_trim_ppb) == ESP_OK;
        nvs_close(handle);
    }
    trim_ppb = saved_trim_ppb;
}

static void load_settings(void)
{
    nvs_handle_t handle;
    horus_slot saved[SLOT_COUNT];
    size_t size = sizeof(saved);
    if (nvs_open("radio", NVS_READONLY, &handle) == ESP_OK) {
        nvs_get_u8(handle, "pip_ms", &pip_ms);
        if (nvs_get_blob(handle, "slots", saved, &size) == ESP_OK && size == sizeof(saved)) {
            memcpy(slots, saved, sizeof(slots));
        }
        nvs_close(handle);
    }
}

static bool save_settings(void)
{
    nvs_handle_t handle;
    if (nvs_open("radio", NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    bool ok = nvs_set_blob(handle, "slots", slots, sizeof(slots)) == ESP_OK &&
              nvs_set_u8(handle, "pip_ms", pip_ms) == ESP_OK && nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    return ok;
}

static void save_trim(void)
{
    nvs_handle_t handle;
    if (nvs_open("radio", NVS_READWRITE, &handle) == ESP_OK) {
        if (nvs_set_i32(handle, "trim_ppb", trim_ppb) == ESP_OK && nvs_commit(handle) == ESP_OK) {
            saved_trim_ppb = trim_ppb;
        }
        nvs_close(handle);
    }
}

// Called only before a transmission: the decoder cannot follow jumps within a packet.
static pps_state update_trim(void)
{
    pps_state pps = pps_get();
    if (pps.valid) {
        trim_ppb = lround(pps.error_ppm * 1000);
        trim_known = true;
        if (abs(trim_ppb - saved_trim_ppb) > 500) {  // not every packet, to spare the flash
            save_trim();
        }
    }
    radio_c5_set_crystal_error(trim_enabled ? trim_ppb / 1000.0 : 0);
    return pps;
}

static bool horus_busy(void)
{
    if (packets_remaining > 0 || frame_symbols > 0 || pip_active) {
        printf("ERR sending Horus packets; use 'off' first\n");
        return true;
    }
    return false;
}

static bool valid_frequency(uint64_t hz)
{
    return (hz >= 2200000000 && hz <= 2500000000) || (hz >= 5150000000 && hz <= 5925000000);
}

static int cmd_freq(int argc, char **argv)
{
    if (horus_busy()) {
        return 1;
    }
    uint64_t hz = argc > 1 ? strtoull(argv[1], NULL, 10) : 0;
    if (!valid_frequency(hz)) {
        printf("ERR usage: freq <Hz>, 2200000000..2500000000 or 5150000000..5925000000\n");
        return 1;
    }
    radio_prepare();
    stop_fsk();
    radio_c5_carrier_off();
    radio_c5_set_frequency(hz);
    frequency_hz = hz;
    if (carrier) {
        radio_c5_carrier_on(attenuation);
    }
    printf("OK freq=%.0f cal=0x%02x sdm=0x%07lx\n", (double) hz,
           radio_c5_read_calibration(), (unsigned long) radio_c5_get_sdm());
    return 0;
}

static int cmd_on(int argc, char **argv)
{
    if (horus_busy()) {
        return 1;
    }
    if (argc > 1) {
        attenuation = strtoul(argv[1], NULL, 10);
    }
    int seconds = argc > 2 ? atoi(argv[2]) : DEFAULT_ON_SECONDS;
    if (seconds < 1 || seconds > MAX_ON_SECONDS) {
        printf("ERR seconds must be 1..%d\n", MAX_ON_SECONDS);
        return 1;
    }
    float celsius = read_temperature();
    if (celsius > MAX_START_TEMPERATURE_C) {
        printf("ERR too hot: %.0f C\n", celsius);
        return 1;
    }
    radio_prepare();
    carrier_deadline_us = esp_timer_get_time() + seconds * 1000000LL;
    radio_c5_carrier_on(attenuation);
    carrier = true;
    stop_reason = "none";
    printf("OK on att=%u seconds=%d\n", attenuation, seconds);
    return 0;
}

static int cmd_idle(int argc, char **argv)
{
    if (horus_busy()) {
        return 1;
    }
    carrier_stop("command");
    radio_c5_idle();
    printf("OK idle\n");
    return 0;
}

static void wait_for_pip(void)
{
    for (int i = 0; i < 20 && pip_active; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));  // it ends by itself
    }
}

static int cmd_off(int argc, char **argv)
{
    packets_remaining = 0;
    wait_for_pip();
    if (radio_ready) {
        carrier_stop("command");
    }
    for (int i = 0; i < 20 && frame_symbols > 0; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));  // let the packet task finish
    }
    printf("OK off\n");
    return 0;
}

static int cmd_step(int argc, char **argv)
{
    if (horus_busy()) {
        return 1;
    }
    radio_prepare();
    int steps = argc > 1 ? atoi(argv[1]) : 0;
    stop_fsk();
    radio_c5_set_offset_steps(steps);
    printf("OK step=%d\n", steps);
    return 0;
}

static int cmd_tone(int argc, char **argv)
{
    if (horus_busy()) {
        return 1;
    }
    radio_prepare();
    double hz = argc > 1 ? strtod(argv[1], NULL) : 0;
    if (hz < -100000 || hz > 100000) {
        printf("ERR usage: tone <offset Hz>, within 100000\n");
        return 1;
    }
    stop_fsk();
    update_trim();
    start_ticks(hz * 1000, 0);
    printf("OK tone=%.3f\n", hz);
    return 0;
}

static int cmd_fsk(int argc, char **argv)
{
    if (horus_busy()) {
        return 1;
    }
    int baud = argc > 1 ? atoi(argv[1]) : 100;
    double spacing = argc > 2 ? strtod(argv[2], NULL) : 270;
    if (baud < 1 || baud > 1000 || TICK_HZ % baud != 0 || spacing < 0 || spacing > 10000) {
        printf("ERR usage: fsk [baud, a divisor of %d up to 1000] [spacing Hz]\n", TICK_HZ);
        return 1;
    }
    radio_prepare();
    stop_fsk();
    update_trim();
    tone_base_millihz = 0;
    tone_spacing_millihz = spacing * 1000;
    start_ticks(test_symbol(0) * tone_spacing_millihz, TICK_HZ / baud);
    printf("OK fsk baud=%d spacing=%.3f\n", baud, spacing);
    return 0;
}

// Synthesizer registers, for debugging lock problems.
static int cmd_reg(int argc, char **argv)
{
    if (horus_busy()) {
        return 1;
    }
    radio_prepare();
    if (argc == 3) {
        radio_c5_write_reg(strtoul(argv[1], NULL, 16), strtoul(argv[2], NULL, 16));
    }
    printf("OK regs");
    for (int i = 0; i < 0x20; i++) {
        printf(" %02x", radio_c5_read_reg(i));
    }
    printf("\n");
    return 0;
}

// Power references from Espressif's certification library, for comparison with
// our own carrier. Packets are limited in number so transmission always ends.
static int cmd_ref(int argc, char **argv)
{
    if (horus_busy()) {
        return 1;
    }
    if (argc < 3 || read_temperature() > MAX_START_TEMPERATURE_C) {
        printf("ERR usage: ref <tone|packets> <wifi channel>, below %d C\n", MAX_START_TEMPERATURE_C);
        return 1;
    }
    radio_prepare();
    carrier_stop("command");
    int channel = atoi(argv[2]);
    printf("OK ref %s %d\n", argv[1], channel);
    fflush(stdout);
    if (argv[1][0] == 't') {
        esp_phy_wifi_tx_tone(1, channel, 0);
        vTaskDelay(pdMS_TO_TICKS(3000));
        esp_phy_wifi_tx_tone(0, channel, 0);
    } else {
        esp_phy_test_start_stop(3);
        esp_phy_wifi_tx(channel, PHY_RATE_1M, 0, 1000, 1000, 300);
        esp_phy_test_start_stop(0);
    }
    printf("DONE ref\n");
    return 0;
}

static bool send_horus_packet(int index)
{
    const horus_slot slot = slots[index];
    float celsius = read_temperature();
    if (celsius > MAX_START_TEMPERATURE_C) {
        printf("HORUS skipped, too hot: %.0f C\n", celsius);
        return false;
    }
    uint16_t battery_mv = battery_read_mv(), battery_tx_mv = 0;
    gps_state gps = gps_get();
    if (radio_c5_get_frequency() != slot.frequency_hz) {
        radio_c5_set_frequency(slot.frequency_hz);
    }
    pps_state pps = update_trim();
    horus_v3_fix fix = {
        .callsign = slot.callsign,
        .sequence = ++slot_sequence[index],
        .time_of_day_seconds = gps.time_valid ? gps.time_of_day_seconds : 0,
        .satellites = gps.satellites,
        .temperature_c = celsius,
        .battery_mv = battery_mv,
        .trim_ppb = trim_enabled ? trim_ppb : 0,
        .pps_age_s = fminf(pps.seconds_since_pulse, 9999),
        .trim_state = !trim_enabled || !trim_known ? HORUS_TRIM_NONE
                      : pps.valid                  ? HORUS_TRIM_LIVE
                                                   : HORUS_TRIM_HELD,
    };
    if (gps.fix_3d) {  // otherwise the position stays 0, 0
        fix.latitude_e7 = gps.latitude_e7;
        fix.longitude_e7 = gps.longitude_e7;
        fix.altitude_m = gps.altitude_mm / 1000;
        fix.ground_speed_cm_s = gps.ground_speed_mm_s / 10;
        fix.climb_cm_s = -gps.down_mm_s / 10;
    }
    size_t length = horus_v3_encode(&fix, frame);
    frame_length = length;
    if (length == 0) {
        printf("HORUS encoding failed\n");
        return false;
    }

    // The frequency just before the packet, so that it starts right and stays there.
    float start_ppb = 0;
    bool live = false;
    if (live_enabled && drift_enabled) {
        pps_record_start();
        vTaskDelay(pdMS_TO_TICKS(520));
        live = pps_record_rate(&start_ppb);
    }

    uint32_t duration_ms = length * 4 * 1000 / HORUS_BAUD;
    frame_symbols = length * 4;
    tone_base_millihz = HORUS_AUDIO_OFFSET_MILLIHZ;
    tone_spacing_millihz = HORUS_TONE_SPACING_MILLIHZ;
    carrier_deadline_us = esp_timer_get_time() + (duration_ms + 1000) * 1000LL;
    ulTaskNotifyTake(pdTRUE, 0);
    radio_c5_carrier_on(slot.attenuation);
    carrier = true;
    stop_reason = "none";
    const bool from_learned = learned_usable(index, slot.frequency_hz);
    prepare_drift(index, slot.frequency_hz, celsius, live, start_ppb);
    pps_record_start();
    drift_active = drift_enabled;
    start_ticks(tone_base_millihz + frame_symbol(0) * tone_spacing_millihz, TICK_HZ / HORUS_BAUD);
    bool sent = false;
    while (!sent && carrier) {  // the guard timer or 'off' can end it early
        sent = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20)) != 0;
        if (battery_tx_mv == 0 && tick_count > duration_ms * (TICK_HZ / 1000) / 2) {
            battery_tx_mv = battery_read_mv();  // under load, for the console
        }
    }
    if (sent) {
        carrier_stop("sent");
    }
    bool measured = false;
    if (sent) {
        measured = learn_drift(index, slot.frequency_hz, celsius);
    }
    const char *drift_source = !drift_active ? "none" : from_learned ? "learned" : "table";
    const bool stayed_live = live_active;
    live_active = false;
    drift_active = false;
    radio_c5_idle();
    frame_symbols = 0;
    printf("HORUS %s %s %.3f MHz bytes=%u ms=%lu temp=%.0f->%.0f fix=%d sats=%u trim=%.3f%s battery=%u->%u mV drift=%s%s live=%d start=%.0f moved=%.0f..%.0f Hz noise=%.1f ns jumps=%d\n", sent ? "sent" : "aborted",
           slot.callsign, slot.frequency_hz / 1e6, (unsigned) length, (unsigned long) duration_ms, celsius, read_temperature(), gps.fix_3d, gps.satellites,
           trim_ppb / 1000.0, trim_enabled ? "" : "(off)", battery_mv, battery_tx_mv, drift_source, measured ? " measured" : "",
           stayed_live, drift_millihz[0] / 1000.0, live_min_millihz / 1000.0, live_max_millihz / 1000.0,
           tracker.updates > 0 ? sqrtf(tracker.square_sum / tracker.updates) : 0, tracker.jumps);
    return sent;
}

static void wait_until(TickType_t start, uint32_t ms)
{
    while (packets_remaining > 0 && xTaskGetTickCount() - start < pdMS_TO_TICKS(ms)) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void send_pip(int index)
{
    const horus_slot slot = slots[index];
    if (read_temperature() > PIP_MAX_TEMPERATURE_C) {
        pips_hot++;
        return;
    }
    pip_active = true;
    int64_t tune_start = esp_timer_get_time();
    if (radio_c5_get_frequency() != slot.frequency_hz) {
        radio_c5_set_frequency(slot.frequency_hz);
    }
    uint32_t tune_us = esp_timer_get_time() - tune_start;
    pip_tune_max_us = tune_us > pip_tune_max_us ? tune_us : pip_tune_max_us;
    update_trim();
    // On frequency before the carrier starts, so that the pip does not begin with a jump.
    radio_c5_set_offset_millihz(HORUS_AUDIO_OFFSET_MILLIHZ);
    radio_c5_tick();
    carrier_deadline_us = esp_timer_get_time() + (pip_ms + 500) * 1000LL;
    radio_c5_carrier_on(slot.attenuation);
    carrier = true;
    stop_reason = "none";
    start_ticks(HORUS_AUDIO_OFFSET_MILLIHZ, 0);
    vTaskDelay(pdMS_TO_TICKS(pip_ms));
    // Not carrier_stop(): it moves the frequency back before switching off.
    esp_timer_stop(tick_timer);  // fails harmlessly if the guard stopped it
    radio_c5_carrier_off();
    if (carrier) {
        carrier = false;
        stop_reason = "sent";
        pips_sent++;
    }
    radio_c5_idle();
    pip_active = false;
}

// Waits like wait_until(), with pips. The pips keep to a fixed grid of the clock, so
// they stay in step across packets, and each slot has its own part of the second.
static void wait_with_pips(TickType_t start, uint32_t ms, int used)
{
    const TickType_t period = pdMS_TO_TICKS(PIP_PERIOD_MS);
    vTaskDelay(pdMS_TO_TICKS(PIP_AFTER_PACKET_MS));
    while (pip_ms > 0 && used > 0 && packets_remaining > 0) {
        // The next pip of any slot
        TickType_t now = xTaskGetTickCount(), wait = period;
        int next = -1;
        for (int i = 0, position = 0; i < SLOT_COUNT; i++) {
            if (slots[i].frequency_hz == 0) {
                continue;
            }
            TickType_t due = (period * position++ / used + period - 1 - now % period) % period + 1;
            if (next < 0 || due < wait) {
                next = i;
                wait = due;
            }
        }
        if (next < 0 || now + wait - start + pdMS_TO_TICKS(pip_ms + PIP_QUIET_MS) > pdMS_TO_TICKS(ms)) {
            break;
        }
        vTaskDelay(wait);
        if (packets_remaining > 0 && slots[next].frequency_hz != 0) {
            send_pip(next);
        }
    }
    wait_until(start, ms);
}

static void horus_task_main(void *arg)
{
    while (true) {
        if (packets_remaining == 0) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        // Slots in use are spread evenly over the interval, to let the chip cool.
        int used = 0, sent = 0;
        for (int i = 0; i < SLOT_COUNT; i++) {
            used += slots[i].frequency_hz != 0;
        }
        TickType_t start = xTaskGetTickCount();
        for (int i = 0; i < SLOT_COUNT; i++) {
            if (slots[i].frequency_hz != 0 && packets_remaining > 0) {
                send_horus_packet(i);
                sent++;
                wait_with_pips(start, (uint64_t) packet_interval_ms * sent / (used > sent ? used : sent), used);
            }
        }
        if (used == 0) {
            wait_until(start, 1000);
        }
        if (packets_remaining > 0 && packets_remaining != PACKETS_FOREVER) {
            packets_remaining--;
        }
    }
}

static int cmd_horus(int argc, char **argv)
{
    int count = argc > 1 ? atoi(argv[1]) : 1;
    int seconds = argc > 2 ? atoi(argv[2]) : 10;
    if (count < 0 || seconds < 1) {
        printf("ERR usage: horus [rounds, 0 to stop] [interval seconds]\n");
        return 1;
    }
    if (count > 0 && packets_remaining == 0) {
        wait_for_pip();
        carrier_stop("command");  // ends any RF test in progress
    }
    packet_interval_ms = seconds * 1000;
    packets_remaining = count;
    printf("OK horus rounds=%d interval=%d\n", count, seconds);
    return 0;
}

// Takes effect from the next packet.
static int cmd_slot(int argc, char **argv)
{
    if (argc > 1) {
        int index = atoi(argv[1]) - 1;
        horus_slot slot = {0};
        if (index < 0 || index >= SLOT_COUNT || argc < 3) {
            printf("ERR usage: slot [1..%d] [Hz, 0 to disable] [callsign] [attenuation]\n", SLOT_COUNT);
            return 1;
        }
        slot = slots[index];
        slot.frequency_hz = strtoull(argv[2], NULL, 10);
        if (slot.frequency_hz != 0 && !valid_frequency(slot.frequency_hz)) {
            printf("ERR frequency out of range\n");
            return 1;
        }
        if (argc > 3) {
            size_t length = strlen(argv[3]);
            const char *allowed = "-/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
            if (length == 0 || length > 15 || strspn(argv[3], allowed) != length) {
                printf("ERR callsign must be 1 to 15 letters, digits, - or /\n");
                return 1;
            }
            strcpy(slot.callsign, argv[3]);
        }
        if (argc > 4) {
            slot.attenuation = strtoul(argv[4], NULL, 10);
        }
        slots[index] = slot;
        if (!save_settings()) {
            printf("ERR could not save\n");
            return 1;
        }
    }
    printf("OK slots");
    for (int i = 0; i < SLOT_COUNT; i++) {
        printf(" | %d: %.0f %s att=%u", i + 1, (double) slots[i].frequency_hz, slots[i].callsign, slots[i].attenuation);
    }
    printf("\n");
    return 0;
}

static int cmd_pip(int argc, char **argv)
{
    if (argc > 1) {
        int ms = atoi(argv[1]);
        if (ms < 0 || ms > PIP_MAX_MS || (ms > 0 && ms < 20)) {
            printf("ERR usage: pip [length in ms, 20..%d, or 0 for none]\n", PIP_MAX_MS);
            return 1;
        }
        pip_ms = ms;
        if (!save_settings()) {
            printf("ERR could not save\n");
            return 1;
        }
    }
    printf("OK pip ms=%u sent=%lu skipped_hot=%lu longest_tune=%lu us\n", pip_ms, (unsigned long) pips_sent,
           (unsigned long) pips_hot, (unsigned long) pip_tune_max_us);
    return 0;
}

static int cmd_frame(int argc, char **argv)
{
    printf("OK frame ");
    for (size_t i = 0; i < frame_length; i++) {
        printf("%02x", frame[i]);
    }
    printf("\n");
    return 0;
}

static int cmd_drift(int argc, char **argv)
{
    if (argc > 1) {
        drift_enabled = argv[1][0] != '0';
        live_enabled = argv[1][0] == '2';
    }
    printf("OK drift cancelling=%d live=%d, from the next packet\n", drift_enabled, live_enabled);
    return 0;
}

static int cmd_trace(int argc, char **argv)
{
    for (int i = 0; i < trace_length; i++) {
        printf("T %.4f %.1f %.1f\n", trace[i].seconds, trace[i].gained_ns, trace[i].corrected_hz);
    }
    printf("OK trace points=%d trim=%ld\n", trace_length, (long) trim_ppb);
    return 0;
}

static int cmd_trim(int argc, char **argv)
{
    if (argc > 1) {
        trim_enabled = argv[1][0] == '1';
    }
    printf("OK trim enabled=%d ppm=%.3f shift=%.0f Hz, from the next packet or tone\n", trim_enabled,
           trim_ppb / 1000.0, -(double) frequency_hz * trim_ppb * 1e-9);
    return 0;
}

static int cmd_gps(int argc, char **argv)
{
    gps_state gps = gps_get();
    gps_print();
    if (gps.fix_3d) {
        printf("position %.5f, %.5f, altitude %.0f m, accuracy %.0f m\n", gps.latitude_e7 / 1e7,
               gps.longitude_e7 / 1e7, gps.altitude_mm / 1e3, gps.accuracy_mm / 1e3);
    }
    printf("OK gps connected=%d airborne=%d fix=%u usable=%d sats=%u time=%02lu:%02lu:%02lu%s\n",
           gps.connected, gps.airborne, gps.fix_type, gps.fix_3d, gps.satellites,
           (unsigned long) gps.time_of_day_seconds / 3600,
           (unsigned long) gps.time_of_day_seconds / 60 % 60,
           (unsigned long) gps.time_of_day_seconds % 60, gps.time_valid ? "" : " (not valid)");
    return 0;
}

static int cmd_status(int argc, char **argv)
{
    printf("OK freq=%.0f att=%u carrier=%d cal=0x%02x fsk=%d temp=%.1f stop=%s late=%lu busy=%lu battery=%u mV\n",
           (double) frequency_hz, attenuation, carrier, radio_ready ? radio_c5_read_calibration() : 0,
           esp_timer_is_active(tick_timer), read_temperature(), stop_reason,
           (unsigned long) tick_late_us, (unsigned long) tick_busy_us, battery_read_mv());
    return 0;
}

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    const esp_timer_create_args_t timer_args = {.callback = on_tick, .name = "tick"};
    ESP_ERROR_CHECK(esp_timer_create(&timer_args, &tick_timer));

    temperature_sensor_config_t temperature_config = TEMPERATURE_SENSOR_CONFIG_DEFAULT(20, 100);
    ESP_ERROR_CHECK(temperature_sensor_install(&temperature_config, &temperature_sensor));
    ESP_ERROR_CHECK(temperature_sensor_enable(temperature_sensor));

    const esp_timer_create_args_t guard_args = {.callback = on_guard, .name = "guard"};
    ESP_ERROR_CHECK(esp_timer_create(&guard_args, &guard_timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(guard_timer, 250000));

    radio_prepare();  // also shuts down a transmitter left on by a reset

    load_trim();
    load_settings();
    gps_start();
    battery_start();
    packet_interval_ms = TRACKER_INTERVAL_S * 1000;
    packets_remaining = PACKETS_FOREVER;
    xTaskCreate(horus_task_main, "horus", 8192, NULL, 10, &horus_task);

    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_config.prompt = "rf>";
    esp_console_dev_usb_serial_jtag_config_t dev_config =
        ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&dev_config, &repl_config, &repl));

    const esp_console_cmd_t commands[] = {
        {.command = "freq", .help = "freq <Hz>: retune with calibration", .func = cmd_freq},
        {.command = "on", .help = "on [attenuation, 0.25 dB steps] [seconds]", .func = cmd_on},
        {.command = "idle", .help = "lowest-power radio state", .func = cmd_idle},
        {.command = "off", .help = "carrier off", .func = cmd_off},
        {.command = "step", .help = "step <n>: shift by n * 61.035 Hz", .func = cmd_step},
        {.command = "tone", .help = "tone <Hz>: fine shift, not limited to steps", .func = cmd_tone},
        {.command = "fsk", .help = "fsk [baud] [spacing Hz]: 4FSK test", .func = cmd_fsk},
        {.command = "reg", .help = "reg [hex addr] [hex value]: PLL registers", .func = cmd_reg},
        {.command = "horus", .help = "horus [rounds] [interval s]: send all slots; 'off' stops", .func = cmd_horus},
        {.command = "frame", .help = "show the last packet as sent, in hex", .func = cmd_frame},
        {.command = "drift", .help = "drift [2 with live correction, 1 expected drift only, 0 off]", .func = cmd_drift},
        {.command = "trace", .help = "drift and correction in the last packet", .func = cmd_trace},
        {.command = "trim", .help = "trim [1 on, 0 off]: GPS frequency correction", .func = cmd_trim},
        {.command = "gps", .help = "show GPS state and signals", .func = cmd_gps},
        {.command = "slot", .help = "slot [n] [Hz] [callsign] [attenuation]: show or set", .func = cmd_slot},
        {.command = "pip", .help = "pip [ms, 0 off]: carrier each second between packets", .func = cmd_pip},
        {.command = "ref", .help = "ref <tone|packets> <channel>: power reference", .func = cmd_ref},
        {.command = "status", .help = "show radio state", .func = cmd_status},
    };
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&commands[i]));
    }
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}
