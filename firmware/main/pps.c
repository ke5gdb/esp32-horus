#include "pps.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "driver/mcpwm_cap.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#define CAPTURE_HZ 160000000
#define HISTORY 32
#define WINDOW_S 16       // about one packet interval, so heating averages out
#define MIN_PULSES 8
#define MAX_GAP_S 20      // the 32-bit counter wraps after 26 s
#define MAX_ERROR_PPM 100
#define MAX_RESIDUAL_NS 1500
#define FRESH_US 5000000
#define FAST_HZ 1000      // pulse rate set by gps.c, if the module accepts it
#define BIN_US 125000
#define MIN_BIN_PULSES 100

typedef struct {
    uint32_t second;  // whole seconds since the first pulse
    int64_t error;    // capture ticks gained since the first pulse
} sample;

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static sample history[HISTORY];
static uint32_t stored;  // samples since the last restart
static uint32_t pulses, rejected, rejected_in_row;
static uint32_t last_ticks;
static int64_t last_time_us;
static uint32_t resolution;

static uint32_t fast_pulses, fast_ticks;  // 1 kHz pulses since the last stored second
static int64_t fast_error;                // capture ticks gained, running total
static int64_t fast_time_us;
static bool recording;
static int64_t record_start_us;
static int64_t bin_error[DRIFT_BINS];
static uint32_t bin_pulses[DRIFT_BINS];
static int64_t take_error, take_us;
static int take_pulses;
#define MIN_TAKE_PULSES 5

static void store(sample s)
{
    history[stored++ % HISTORY] = s;
}

// Handles a 1 kHz pulse. Returns true if on_capture has nothing more to do: it sees
// only every 1000th pulse, as if the GPS gave one per second.
static bool fast_pulse(uint32_t ticks, int64_t now)
{
    int32_t period = resolution / FAST_HZ;
    int32_t gap = ticks - fast_ticks;
    int64_t gap_us = now - fast_time_us;
    fast_ticks = ticks;
    fast_time_us = now;
    if (gap_us > 100000) {  // one pulse per second, or the first after a pause
        fast_pulses = 0;
        recording = false;
        return false;
    }
    int32_t periods = (gap + period / 2) / period;
    int32_t error = gap - periods * period;
    if (periods == 0 || abs(error) > period / 1000) {  // a glitch; start again
        recording = false;
        fast_pulses = 0;
        stored = 0;
        rejected++;
        return true;
    }
    fast_error += error;
    int64_t since = now - record_start_us;
    if (recording && since >= 0 && since < (int64_t) DRIFT_BINS * BIN_US) {
        bin_error[since / BIN_US] += fast_error;
        bin_pulses[since / BIN_US]++;
        take_error += fast_error;
        take_us += since;
        take_pulses++;
    }
    fast_pulses += periods;
    if (stored > 0 && fast_pulses < FAST_HZ) {
        return true;
    }
    fast_pulses = 0;
    return false;
}

static bool on_capture(mcpwm_cap_channel_handle_t channel, const mcpwm_capture_event_data_t *event, void *arg)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL_ISR(&lock);
    pulses++;
    if (fast_pulse(event->cap_value, now)) {
        portEXIT_CRITICAL_ISR(&lock);
        return false;
    }
    int64_t gap_us = now - last_time_us;
    uint32_t seconds = (gap_us + 500000) / 1000000;
    if (stored == 0 || seconds > MAX_GAP_S) {
        stored = 0;
        store((sample) {0});
    } else {
        // Whole seconds come from the slow timer; the capture gives the fine part.
        int32_t error = (int32_t) (event->cap_value - last_ticks - seconds * resolution);
        int32_t limit = resolution / 1000000 * MAX_ERROR_PPM * (int32_t) seconds;
        if (seconds == 0 || abs(error) > limit) {
            rejected++;
            if (++rejected_in_row >= 5) {
                stored = 0;  // the reference pulse itself may have been the bad one
                rejected_in_row = 0;
            }
            portEXIT_CRITICAL_ISR(&lock);
            return false;
        }
        sample s = history[(stored - 1) % HISTORY];
        s.second += seconds;
        s.error += error;
        store(s);
    }
    rejected_in_row = 0;
    last_ticks = event->cap_value;
    last_time_us = now;
    portEXIT_CRITICAL_ISR(&lock);
    return false;
}

void pps_record_start(void)
{
    portENTER_CRITICAL(&lock);
    memset(bin_error, 0, sizeof(bin_error));
    memset(bin_pulses, 0, sizeof(bin_pulses));
    fast_error = take_error = take_us = take_pulses = 0;
    record_start_us = esp_timer_get_time();
    recording = true;
    portEXIT_CRITICAL(&lock);
}

bool pps_record_stop(float gained_ns[DRIFT_BINS])
{
    portENTER_CRITICAL(&lock);
    bool complete = recording;
    recording = false;
    portEXIT_CRITICAL(&lock);
    for (int i = 0; i < DRIFT_BINS; i++) {
        if (!complete || bin_pulses[i] < MIN_BIN_PULSES) {
            return false;
        }
        gained_ns[i] = (double) bin_error[i] / bin_pulses[i] / resolution * 1e9;
    }
    return true;
}

bool pps_record_rate(float *ppb)
{
    if (!recording) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        if (bin_pulses[i] < MIN_BIN_PULSES) {
            return false;
        }
    }
    double early = (double) (bin_error[0] + bin_error[1]) / (bin_pulses[0] + bin_pulses[1]);
    double late = (double) (bin_error[2] + bin_error[3]) / (bin_pulses[2] + bin_pulses[3]);
    *ppb = (late - early) / resolution * 1e9 / (2 * BIN_US / 1e6);
    return true;
}

bool pps_record_take(float *gained_ns, float *seconds)
{
    portENTER_CRITICAL(&lock);
    int count = recording ? take_pulses : 0;
    int64_t error = take_error, us = take_us;
    take_error = take_us = take_pulses = 0;
    portEXIT_CRITICAL(&lock);
    if (count < MIN_TAKE_PULSES) {
        return false;
    }
    *gained_ns = (float) error * (1e9f / resolution) / count;
    *seconds = (float) us / count / 1e6f;
    return true;
}

void pps_start(int gpio)
{
    mcpwm_cap_timer_handle_t timer;
    const mcpwm_capture_timer_config_t timer_config = {
        .group_id = 0,
        .clk_src = MCPWM_CAPTURE_CLK_SRC_PLL160M,  // locked to the 48 MHz crystal
        .resolution_hz = CAPTURE_HZ,
    };
    ESP_ERROR_CHECK(mcpwm_new_capture_timer(&timer_config, &timer));
    ESP_ERROR_CHECK(mcpwm_capture_timer_get_resolution(timer, &resolution));

    mcpwm_cap_channel_handle_t channel;
    const mcpwm_capture_channel_config_t channel_config = {
        .gpio_num = gpio,
        .prescale = 1,
        .flags.pos_edge = true,
    };
    ESP_ERROR_CHECK(mcpwm_new_capture_channel(timer, &channel_config, &channel));
    const mcpwm_capture_event_callbacks_t callbacks = {.on_cap = on_capture};
    ESP_ERROR_CHECK(mcpwm_capture_channel_register_event_callbacks(channel, &callbacks, NULL));
    ESP_ERROR_CHECK(mcpwm_capture_channel_enable(channel));
    ESP_ERROR_CHECK(mcpwm_capture_timer_enable(timer));
    ESP_ERROR_CHECK(mcpwm_capture_timer_start(timer));
}

pps_state pps_get(void)
{
    sample copy[HISTORY];
    portENTER_CRITICAL(&lock);
    for (int i = 0; i < HISTORY; i++) {
        copy[i] = history[i];
    }
    uint32_t count = stored;
    int64_t age = esp_timer_get_time() - last_time_us;
    pps_state result = {.pulses = pulses, .rejected = rejected, .resolution_hz = resolution};
    portEXIT_CRITICAL(&lock);
    result.seconds_since_pulse = result.pulses > 0 ? age / 1e6f : -1;
    if (count == 0) {
        return result;
    }

    // Straight-line fit of ticks gained against seconds; the slope is the error.
    sample last = copy[(count - 1) % HISTORY];
    int n = 0;
    double x[HISTORY], y[HISTORY], mean_x = 0, mean_y = 0;
    for (uint32_t i = 0; i < count && i < HISTORY; i++) {
        sample s = copy[(count - 1 - i) % HISTORY];
        if (last.second - s.second > WINDOW_S) {
            break;
        }
        x[n] = -(double) (last.second - s.second);
        y[n] = s.error - last.error;
        mean_x += x[n];
        mean_y += y[n++];
    }
    mean_x /= n;
    mean_y /= n;
    result.fit_pulses = n;
    if (n < MIN_PULSES) {
        return result;
    }
    double xx = 0, xy = 0, squares = 0;
    for (int i = 0; i < n; i++) {
        xx += (x[i] - mean_x) * (x[i] - mean_x);
        xy += (x[i] - mean_x) * (y[i] - mean_y);
    }
    double slope = xy / xx;
    for (int i = 0; i < n; i++) {
        double r = y[i] - mean_y - slope * (x[i] - mean_x);
        squares += r * r;
    }
    result.error_ppm = slope / resolution * 1e6;
    result.residual_ns = sqrt(squares / n) / resolution * 1e9;
    result.valid = age < FRESH_US && result.residual_ns < MAX_RESIDUAL_NS;
    return result;
}
