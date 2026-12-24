// u-blox 7 GPS on UART1, using binary UBX messages at the default 9600 baud.
#include "gps.h"

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "pps.h"

#define PIN_TX GPIO_NUM_8  // to the GPS RXD
#define PIN_RX GPIO_NUM_9  // from the GPS TXD
#define PIN_PPS GPIO_NUM_10
#define PORT UART_NUM_1

#define UBX(class, id) ((class) << 8 | (id))
#define NAV_PVT UBX(0x01, 0x07)
#define NAV_SVINFO UBX(0x01, 0x30)
#define CFG_MSG UBX(0x06, 0x01)
#define CFG_NAV5 UBX(0x06, 0x24)
#define CFG_TP5 UBX(0x06, 0x31)
#define MON_VER UBX(0x0A, 0x04)

// High altitude mode: works to 50 km and 100 m/s. The default model stops at 12 km.
#define DYNAMIC_MODEL_AIRBORNE_1G 6
#define PVT_LENGTH 84
#define NAV5_LENGTH 36
#define MAX_PAYLOAD 512
#define MAX_CHANNELS 40
#define PVT_TIMEOUT_US 3000000
#define CHECK_INTERVAL_US 10000000
#define AIRBORNE_TIMEOUT_US 25000000  // two checks without an answer

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static gps_state state;
static int64_t pvt_time_us = -PVT_TIMEOUT_US;
static int64_t nav5_time_us = -AIRBORNE_TIMEOUT_US;

static char version[31];
static struct { uint8_t satellite, cno; bool used; } channels[MAX_CHANNELS];
static int channel_count;

static uint8_t message[6 + MAX_PAYLOAD + 2];
static int position;

static void send(uint16_t type, const uint8_t *payload, uint8_t length)
{
    uint8_t out[8 + NAV5_LENGTH] = {0xB5, 0x62, type >> 8, type, length};
    if (length > 0) {
        memcpy(out + 6, payload, length);
    }
    uint8_t a = 0, b = 0;
    for (int i = 2; i < 6 + length; i++) {
        a += out[i];
        b += a;
    }
    out[6 + length] = a;
    out[7 + length] = b;
    uart_write_bytes(PORT, out, 8 + length);
}

static void configure(void)
{
    // First, because the flight depends on it. The module reports it back in gps_task().
    const uint8_t nav5[NAV5_LENGTH] = {0x01, 0x00, DYNAMIC_MODEL_AIRBORNE_1G};  // only the model
    send(CFG_NAV5, nav5, sizeof(nav5));
    // Time pulse: 1 kHz, 100 us long, only while locked to GPS. Takes effect without a
    // GPS restart. pps.c also works with the default of one pulse per second.
    const uint8_t tp5[32] = {
        [4] = 50,                      // antenna cable delay, ns (the default)
        [8] = 1,                       // unlocked: 1 Hz with zero length, so no pulses
        [12] = 1000 & 0xFF, 1000 >> 8, // locked: Hz
        [20] = 100,                    // locked: us
        [28] = 0x7F,                   // active, locked to GPS, frequency, length, rising edge
    };
    send(CFG_TP5, tp5, sizeof(tp5));
    for (uint8_t id = 0; id <= 5; id++) {
        send(CFG_MSG, (const uint8_t[]) {0xF0, id, 0}, 3);  // NMEA off
    }
    send(CFG_MSG, (const uint8_t[]) {NAV_PVT >> 8, NAV_PVT & 0xFF, 1}, 3);
}

static int32_t get_i32(const uint8_t *p)
{
    return (int32_t) (p[0] | p[1] << 8 | p[2] << 16 | (uint32_t) p[3] << 24);
}

static void handle(uint16_t type, const uint8_t *p, int length)
{
    if (type == NAV_PVT && length >= PVT_LENGTH) {
        portENTER_CRITICAL(&lock);
        state.time_valid = (p[11] & 0x02) != 0;
        state.time_of_day_seconds = p[8] * 3600 + p[9] * 60 + p[10];
        state.fix_type = p[20];
        state.fix_3d = p[20] == 3 && (p[21] & 0x01) != 0;
        state.satellites = p[23];
        state.longitude_e7 = get_i32(p + 24);
        state.latitude_e7 = get_i32(p + 28);
        state.altitude_mm = get_i32(p + 36);
        state.accuracy_mm = get_i32(p + 40);
        state.down_mm_s = get_i32(p + 56);
        state.ground_speed_mm_s = get_i32(p + 60);
        pvt_time_us = esp_timer_get_time();
        portEXIT_CRITICAL(&lock);
    } else if (type == CFG_NAV5 && length >= NAV5_LENGTH) {
        bool airborne = p[2] == DYNAMIC_MODEL_AIRBORNE_1G;
        portENTER_CRITICAL(&lock);
        state.airborne = airborne;
        nav5_time_us = esp_timer_get_time();
        portEXIT_CRITICAL(&lock);
        if (!airborne) {
            configure();
        }
    } else if (type == NAV_SVINFO && length >= 8) {
        int count = 0;
        for (int i = 8; i + 12 <= length && count < MAX_CHANNELS; i += 12) {
            if (p[i + 4] > 0) {
                channels[count].satellite = p[i + 1];
                channels[count].used = p[i + 2] & 0x01;
                channels[count++].cno = p[i + 4];
            }
        }
        channel_count = count;
    } else if (type == MON_VER && length >= 30) {
        memcpy(version, p, 30);
    }
}

static void feed(uint8_t byte)
{
    if ((position == 0 && byte != 0xB5) || (position == 1 && byte != 0x62)) {
        position = 0;
        return;
    }
    message[position++] = byte;
    if (position < 6) {
        return;
    }
    int length = message[4] | message[5] << 8;
    if (length > MAX_PAYLOAD) {
        position = 0;
        return;
    }
    if (position < 8 + length) {
        return;
    }
    position = 0;
    uint8_t a = 0, b = 0;
    for (int i = 2; i < 6 + length; i++) {
        a += message[i];
        b += a;
    }
    if (a == message[6 + length] && b == message[7 + length]) {
        handle(UBX(message[2], message[3]), message + 6, length);
    }
}

static void gps_task(void *arg)
{
    int64_t next_check = 0;
    uint8_t data[64];
    while (true) {
        int length = uart_read_bytes(PORT, data, sizeof(data), pdMS_TO_TICKS(50));
        for (int i = 0; i < length; i++) {
            feed(data[i]);
        }
        int64_t now = esp_timer_get_time();
        if (now >= next_check) {
            // Settings are lost if the GPS restarts, so keep checking them.
            next_check = now + CHECK_INTERVAL_US;
            if (now - pvt_time_us > PVT_TIMEOUT_US) {
                state.airborne = false;
                configure();
            }
            send(CFG_NAV5, NULL, 0);
            send(NAV_SVINFO, NULL, 0);
            if (version[0] == 0) {
                send(MON_VER, NULL, 0);
            }
        }
    }
}

void gps_start(void)
{
    const uart_config_t config = {
        .baud_rate = 9600,
        .data_bits = UART_DATA_8_BITS,
        .stop_bits = UART_STOP_BITS_1,
    };
    ESP_ERROR_CHECK(uart_driver_install(PORT, 2048, 1024, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(PORT, &config));
    ESP_ERROR_CHECK(uart_set_pin(PORT, PIN_TX, PIN_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));

    pps_start(PIN_PPS);
    xTaskCreate(gps_task, "gps", 4096, NULL, 5, NULL);
}

gps_state gps_get(void)
{
    portENTER_CRITICAL(&lock);
    gps_state copy = state;
    int64_t age = esp_timer_get_time() - pvt_time_us;
    int64_t nav5_age = esp_timer_get_time() - nav5_time_us;
    portEXIT_CRITICAL(&lock);
    copy.connected = age < PVT_TIMEOUT_US;
    copy.airborne = copy.airborne && nav5_age < AIRBORNE_TIMEOUT_US;
    if (!copy.connected) {
        copy.fix_3d = copy.time_valid = false;
        copy.fix_type = copy.satellites = 0;
    }
    return copy;
}

void gps_print(void)
{
    pps_state pps = pps_get();
    printf("module '%s'\n", version);
    printf("PPS pulses %lu, rejected %lu, last %.1f s ago, clock %.0f MHz, crystal %+.3f ppm%s, "
           "scatter %.0f ns over %d pulses", (unsigned long) pps.pulses, (unsigned long) pps.rejected,
           pps.seconds_since_pulse, pps.resolution_hz / 1e6, pps.error_ppm, pps.valid ? "" : " (not valid)",
           pps.residual_ns, pps.fit_pulses);
    printf("\nsignals, satellite:dB-Hz (* = used):");
    for (int i = 0; i < channel_count; i++) {
        printf(" %u:%u%s", channels[i].satellite, channels[i].cno, channels[i].used ? "*" : "");
    }
    printf("\n");
}
