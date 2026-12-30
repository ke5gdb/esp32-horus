// Horus receiver for the ESP32-C5.
//   tune <MHz> <gain, -1 = automatic>
//   stream                    start sending I/Q (stream.h); "stop" ends it
//   shift <Hz>                move the centre of the stream (works while streaming)
//   gain <n>, filter <0..63>  likewise; tune resets the filter
//   raw <samples>             one capture, as 32-bit words
//   timing <samples> <count>  repeated captures: is the phase predictable?
// ESP-SDR's ESP32-S3 stream, for esp-sdr-bridge:
//   FREQ <MHz>, FOFS <kHz>, GAIN MANUAL <n>, GAIN HARDWARE
//   IQS <ms, 0 = until any input> <decimation> <bits> <rate code> [shift] [mode]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "capture.h"
#include "driver/usb_serial_jtag.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_private/periph_ctrl.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/usb_serial_jtag_ll.h"
#include "nvs_flash.h"
#include "stream.h"

#define SEGMENTS 4
typedef struct {
    uint32_t trigger, done, end;
    int32_t sum[SEGMENTS][2];
} timing_record;

static void send(const void *data, size_t size)
{
    const uint8_t *p = data;
    while (size > 0) {
        int n = usb_serial_jtag_write_bytes(p, size > 1024 ? 1024 : size, pdMS_TO_TICKS(1000));
        if (n <= 0) {
            return;
        }
        p += n;
        size -= n;
    }
}

// Sum after shifting down by a quarter of the sample rate (1 MHz).
static IRAM_ATTR void segment_sum(const uint32_t *p, unsigned samples, int32_t out[2])
{
#define I(w) ((int32_t) ((w) << 22) >> 22)
#define Q(w) (-((int32_t) ((w) << 12) >> 22))
    int32_t re = 0, im = 0;
    for (const uint32_t *end = p + samples; p < end; p += 4) {
        uint32_t a = p[0], b = p[1], c = p[2], d = p[3];
        re += I(a) + Q(b) - I(c) - Q(d);
        im += Q(a) - I(b) - Q(c) + I(d);
    }
    out[0] = re;
    out[1] = im;
}

static void timing(unsigned samples, unsigned count)
{
    timing_record *r = heap_caps_malloc(count * sizeof(*r), MALLOC_CAP_INTERNAL);
    if (r == NULL || samples % (4 * SEGMENTS) || samples > CAPTURE_MAX) {
        printf("ERR memory or size, free %u\n", (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        free(r);
        return;
    }
    unsigned failed = 0;
    for (unsigned i = 0; i < count; i++) {
        capture_times t;
        failed += !capture_run(samples, &t);
        for (int s = 0; s < SEGMENTS; s++) {
            segment_sum(CAPTURE_BUFFER + s * samples / SEGMENTS, samples / SEGMENTS, r[i].sum[s]);
        }
        r[i].trigger = t.trigger;
        r[i].done = t.done;
        r[i].end = esp_cpu_get_cycle_count();
    }
    char head[64];
    send(head, snprintf(head, sizeof(head), "OK timing %u %u\n", (unsigned) (count * sizeof(*r)), failed));
    send(r, count * sizeof(*r));
    free(r);
}

static bool streaming;
static int64_t last_sent;

static bool send_frame(const void *data, unsigned size)
{
    // All or nothing: a slow PC loses whole frames, which it sees in the sequence.
    bool sent = usb_serial_jtag_write_bytes(data, size, 0) == size;
    if (sent) {
        last_sent = esp_timer_get_time();
    }
    return sent;
}

static struct {
    unsigned mhz;
    int khz, gain;
    bool running;
    int64_t started, limit_us;
} iqs = {.mhz = 2442, .gain = 60};

static void iqs_start(const char *arguments)
{
    unsigned ms, decimation, bits, rate, shift, mode = 0;
    char reply[96], extra;
    int n = sscanf(arguments, "%u %u %u %u %u %u %c", &ms, &decimation, &bits, &rate, &shift, &mode, &extra);
    if (n == 4) {
        shift = bits < 15 ? 15 - bits : 0;
    }
    // Always 62.5 kS/s from 4 MS/s. Rate code 6 (16 MS/s) is accepted because hosts
    // written for the S3 ask for it; the result is the same.
    bool rate_ok = (rate == 5 && decimation == 64) || (rate == 6 && decimation == 256);
    if (n < 4 || n > 6 || !rate_ok || (bits != 8 && bits != 16) || shift > 15 || (mode != 0 && mode != 2)) {
        send("ERR args\n", 9);
        return;
    }
    // In mode 2 the wanted centre is a quarter of the sample rate above FREQ + FOFS.
    // Here the receiver is always tuned 1 MHz below the centre.
    int khz = iqs.mhz * 1000 + iqs.khz + (mode == 2 ? (rate == 6 ? 4000 : 1000) : 0) - 1000;
    capture_tune(khz / 1000, khz % 1000, iqs.gain);
    stream_shift(0);
    send(reply, snprintf(reply, sizeof(reply), "IQS %u %u %u %u %u %u\n", rate == 6 ? 16000000 : 4000000,
                         decimation, bits, shift, mode, iqs.mhz));
    stream_start_iqs(bits, shift, decimation, iqs.gain < 0 ? 0 : iqs.gain);
    iqs.limit_us = ms * 1000LL;
    iqs.started = last_sent = esp_timer_get_time();
    iqs.running = streaming = true;
}

// Same twelve fields as the S3; those without a meaning here are 0. The next to last
// is the number of 4 MS/s samples missed between captures.
static void iqs_stop(bool by_host)
{
    iqs.running = streaming = false;
    stream_totals t = stream_total();
    uint64_t us = esp_timer_get_time() - iqs.started;
    char reply[160];
    send(reply, snprintf(reply, sizeof(reply), "IQSEND 0 0 %lu %llu %llu 0 0 %lu %lu 0 %llu %u\n",
                         (unsigned long) t.captures, t.received, us, (unsigned long) t.frames,
                         (unsigned long) t.dropped, us * 4 - t.received, by_host));
}

static void handle(char *line)
{
    unsigned a, b;
    int gain;
    char reply[96];
    if (sscanf(line, "tune %u %d", &a, &gain) == 2) {
        capture_tune(a, 0, gain);
        send(reply, snprintf(reply, sizeof(reply), "OK tune %u gain %d free %u\n", a, gain,
                             (unsigned) heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)));
    } else if (sscanf(line, "raw %u", &a) == 1 && a > 0 && a <= CAPTURE_MAX) {
        capture_times t;
        bool ok = capture_run(a, &t);
        send(reply, snprintf(reply, sizeof(reply), "%s raw %u %u\n", ok ? "OK" : "ERR", a * 4, (unsigned) (t.done - t.trigger)));
        if (ok) {
            send(CAPTURE_BUFFER, a * 4);
        }
    } else if (sscanf(line, "timing %u %u", &a, &b) == 2) {
        timing(a, b);
    } else if (sscanf(line, "shift %d", &gain) == 1) {
        stream_shift(gain);
        send("OK shift\n", 9);
    } else if (sscanf(line, "gain %d", &gain) == 1) {
        capture_gain(gain);
        send("OK gain\n", 8);
    } else if (sscanf(line, "filter %u", &a) == 1) {
        capture_filter(a);
        send("OK filter\n", 10);
    } else if (sscanf(line, "FREQ %u", &a) == 1 && a >= 100 && a <= 6000) {
        iqs.mhz = a;
        send("OK\n", 3);
    } else if (sscanf(line, "FOFS %d", &gain) == 1 && abs(gain) <= 1000) {
        iqs.khz = gain;
        send("OK\n", 3);
    } else if (sscanf(line, "GAIN MANUAL %u", &a) == 1 && a <= 82) {
        iqs.gain = a;
        send("OK\n", 3);
    } else if (strcmp(line, "GAIN HARDWARE") == 0) {
        iqs.gain = -1;
        send("OK\n", 3);
    } else if (strncmp(line, "IQS ", 4) == 0) {
        iqs_start(line + 4);
    } else if (strcmp(line, "stream") == 0) {
        send("OK stream\n", 10);
        stream_start();
        streaming = true;
    } else if (strcmp(line, "stop") == 0) {
        streaming = false;
        send("\nOK stop\n", 9);
    } else {
        send("ERR command\n", 12);
    }
}

// After power-up, the boot messages written before the PC had set up the port stay stuck in
// the USB block, and no reply gets out. Clear it and connect again. After a reset through
// USB the connection works, and cutting it would close the port the PC has open.
static void usb_reconnect(void)
{
    if (esp_reset_reason() == ESP_RST_USB) {
        return;
    }
    usb_serial_jtag_ll_phy_enable_pad(false);
    vTaskDelay(pdMS_TO_TICKS(200));  // long enough for the PC to notice
    PERIPH_RCC_ATOMIC() {
        usb_serial_jtag_ll_reset_register();
    }
    usb_serial_jtag_ll_phy_enable_pad(true);
}

void app_main(void)
{
    usb_reconnect();
    esp_log_level_set("*", ESP_LOG_NONE);  // the port also carries data
    ESP_ERROR_CHECK(nvs_flash_init());
    usb_serial_jtag_driver_config_t usb = {.tx_buffer_size = 16384, .rx_buffer_size = 512};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb));
    capture_init();
    esp_log_level_set("*", ESP_LOG_NONE);  // the radio library turns some back on
    capture_tune(2304, 0, 72);
    char line[96];
    size_t used = 0;
    while (true) {
        char c;
        if (usb_serial_jtag_read_bytes(&c, 1, streaming ? 0 : portMAX_DELAY) != 1) {
            stream_step(send_frame);
            if (iqs.running) {
                int64_t now = esp_timer_get_time();
                if (iqs.limit_us ? now - iqs.started >= iqs.limit_us : now - last_sent > 2000000) {
                    iqs_stop(iqs.limit_us == 0);
                }
            }
            continue;
        }
        if (iqs.running) {  // any input ends it, and still counts as a command
            iqs_stop(true);
        }
        if (c == '\n' && used > 0) {
            line[used] = 0;
            handle(line);
            used = 0;
        } else if (c != '\r' && c != '\n' && used < sizeof(line) - 1) {
            line[used++] = c;
        }
    }
}
