#include "stream.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "capture.h"
#include "esp_attr.h"
#include "esp_rom_crc.h"

// Stage 1: shift down by 1 MHz and add 20 samples (4 MS/s to 200 kS/s), or 16 (250 kS/s).
// Stage 2: 32-tap low pass, by 4 to 50 or 62.5 kS/s, flat to about a quarter of that.
#define CYCLES_PER_SAMPLE 60
#define BLOCKS_MAX 65
#define TAPS 32
#define DECIMATION 4
#define RING 32
#define EDGE 8         // blocks averaged on each side of a gap
#define MAX_BRIDGE 40  // longer gaps, such as retuning, stay at zero

static int16_t taps[TAPS];
static int32_t rotation[240][2];  // 1 MHz phase for each CPU cycle, Q14
static int32_t ring[RING][2];
static unsigned sum, block_count, samples;  // samples: one block spare, to start on a block boundary
static int32_t blocks[BLOCKS_MAX][2];
static bool blocks_ready;
static uint64_t blocks_at;  // number of the first block
static uint64_t output;     // next output sample
static uint32_t last_cycles;
static uint64_t cycles;
static stream_frame frame;
static iqs_frame iqs;
static bool iqs_mode;
static stream_totals totals;
static unsigned filled, received, peak;

// Fine shift, applied to the 200 kS/s blocks.
#define WAVE_BITS 10
static int16_t wave[1 << WAVE_BITS][2];
static uint32_t shift_step;
static int shift_hz;

static double bessel(double x)
{
    double sum = 1, term = 1;
    for (int k = 1; k < 25; k++) {
        term *= (x / 2 / k) * (x / 2 / k);
        sum += term;
    }
    return sum;
}

void stream_shift(int hz)
{
    shift_hz = hz;
    shift_step = (int64_t) hz * (1LL << 32) * (int) sum / CAPTURE_RATE_HZ;
}

static void start(unsigned sum_samples, unsigned count)
{
    sum = sum_samples;
    block_count = count;
    samples = (count + 1) * sum;
    stream_shift(shift_hz);
    memset(&totals, 0, sizeof(totals));
    double h[TAPS], total = 0;
    for (int i = 0; i < TAPS; i++) {
        double t = i - (TAPS - 1) / 2.0, u = 2 * t / TAPS;
        h[i] = sin(2 * M_PI * 0.125 * t) / (M_PI * t) * bessel(4.5 * sqrt(1 - u * u));
        total += h[i];
    }
    for (int i = 0; i < TAPS; i++) {
        taps[i] = lround(h[i] / total * 16384);
    }
    for (int i = 0; i < 240; i++) {
        rotation[i][0] = lround(16384 * cos(2 * M_PI * i / 240));
        rotation[i][1] = lround(-16384 * sin(2 * M_PI * i / 240));
    }
    for (int i = 0; i < 1 << WAVE_BITS; i++) {
        wave[i][0] = lround(16384 * cos(2 * M_PI * i / (1 << WAVE_BITS)));
        wave[i][1] = lround(-16384 * sin(2 * M_PI * i / (1 << WAVE_BITS)));
    }
    memset(ring, 0, sizeof(ring));
    blocks_ready = false;
    cycles = 0;
    output = 0;
    filled = received = peak = 0;
    capture_times now;
    capture_begin(samples, &now);
    capture_finish(samples, &now);
    last_cycles = now.trigger;
}

void stream_start(void)
{
    iqs_mode = false;
    memcpy(frame.magic, "HRX1", 4);
    frame.sequence = 0;
    start(20, 52);
}

void stream_start_iqs(unsigned bits, unsigned shift, unsigned decimation, unsigned gain)
{
    iqs_mode = true;
    memcpy(iqs.magic, "IQS1", 4);
    iqs.sequence = 0;
    iqs.samples = IQS_FRAME_BYTES * 8 / (2 * bits);
    iqs.bits = bits;
    iqs.flags = 0;
    iqs.decimation = decimation;
    iqs.gain = gain;
    iqs.shift = shift;
    start(16, BLOCKS_MAX);
}

stream_totals stream_total(void)
{
    return totals;
}

static int16_t saturate(int32_t v)
{
    return v > 32767 ? 32767 : v < -32768 ? -32768 : v;
}

static void count_frame(bool sent)
{
    totals.frames += sent;
    totals.dropped += !sent;
}

static int32_t scaled(int32_t v, int32_t limit)
{
    unsigned shift = 13 + iqs.shift;
    v = (v + (1 << (shift - 1))) >> shift;
    return v > limit ? limit : v < -limit - 1 ? -limit - 1 : v;
}

// 32 per receiver step, the same level as the S3.
static void emit_iqs(stream_send send)
{
    int32_t *value = ring[output % RING];
    if (filled == 0) {
        iqs.first = output;
    }
    for (int i = 0; i < 2; i++) {
        int32_t v = i ? -value[1] : value[0];
        if (iqs.bits == 16) {
            v = scaled(v, 32767);
            iqs.iq[4 * filled + 2 * i] = v;
            iqs.iq[4 * filled + 2 * i + 1] = v >> 8;
        } else {
            iqs.iq[2 * filled + i] = scaled(v, 127);
        }
    }
    value[0] = value[1] = 0;
    output++;
    if (++filled == iqs.samples) {
        uint32_t crc = esp_rom_crc32_le(0, (const uint8_t *) &iqs, sizeof(iqs) - 4);
        memcpy(iqs.iq + IQS_FRAME_BYTES, &crc, 4);
        bool sent = send(&iqs, sizeof(iqs));
        count_frame(sent);
        iqs.flags = sent ? 0 : 2;
        iqs.sequence++;
        filled = 0;
    }
}

static void emit(stream_send send)
{
    if (iqs_mode) {
        emit_iqs(send);
        return;
    }
    int32_t *value = ring[output % RING];
    if (filled == 0) {
        frame.first = output;
    }
    frame.iq[filled][0] = saturate((value[0] + 4096) >> 13);
    frame.iq[filled][1] = saturate((value[1] + 4096) >> 13);
    value[0] = value[1] = 0;
    output++;
    if (++filled == STREAM_FRAME_SAMPLES) {
        frame.listening = received * 1000 / (STREAM_FRAME_SAMPLES * DECIMATION);
        frame.peak = peak;
        frame.crc = esp_rom_crc32_le(0, (const uint8_t *) &frame, sizeof(frame) - 4);
        count_frame(send(&frame, sizeof(frame)));
        frame.sequence++;
        filled = received = peak = 0;
    }
}

static IRAM_ATTR void filter_block(uint64_t at, int32_t re, int32_t im, stream_send send)
{
    // Output k uses blocks 4k .. 4k + 31.
    uint64_t k = at / DECIMATION;
    while ((int64_t) (k - output) >= RING / 2) {
        emit(send);
    }
    for (unsigned tap = at % DECIMATION; tap < TAPS && (int64_t) (k - output) >= 0; tap += DECIMATION, k--) {
        ring[k % RING][0] += re * taps[tap];
        ring[k % RING][1] += im * taps[tap];
    }
}

// Runs while the next capture is being recorded.
static IRAM_ATTR void filter_blocks(stream_send send)
{
    static uint64_t end;       // block after the previous capture
    static int32_t before[2];  // average of its last EDGE blocks
    int32_t after[2] = {0, 0}, last[2] = {0, 0};
    for (unsigned i = 0; i < block_count; i++) {
        const int16_t *w = wave[((uint32_t) (blocks_at + i) * shift_step) >> (32 - WAVE_BITS)];
        int32_t re = (blocks[i][0] * w[0] - blocks[i][1] * w[1] + 8192) >> 14;
        int32_t im = (blocks[i][0] * w[1] + blocks[i][1] * w[0] + 8192) >> 14;
        blocks[i][0] = re;
        blocks[i][1] = im;
        if (i < EDGE) {
            after[0] += re;
            after[1] += im;
        }
        if (i >= block_count - EDGE) {
            last[0] += re;
            last[1] += im;
        }
    }
    // Bridge the gap with a straight line. Left at zero, it would put copies of the
    // signal 3 kHz to each side.
    int64_t gap = blocks_at - end;
    if (gap > 0 && gap <= MAX_BRIDGE) {
        int32_t length = gap;
        for (int32_t i = 0; i < length; i++) {
            int32_t b = 2 * i + 1 + EDGE, a = 2 * (length + EDGE) - b, d = 2 * (length + EDGE) * EDGE;
            filter_block(end + i, (before[0] * a + after[0] * b) / d, (before[1] * a + after[1] * b) / d, send);
        }
    }
    for (unsigned i = 0; i < block_count; i++) {
        filter_block(blocks_at + i, blocks[i][0], blocks[i][1], send);
    }
    end = blocks_at + block_count;
    before[0] = last[0];
    before[1] = last[1];
    received += block_count;
    totals.captures++;
    totals.received += block_count * sum;
}

// The capture memory is only readable between captures, so this part must be quick.
static IRAM_ATTR void sum_blocks(uint64_t start)
{
#define I(w) ((int32_t) ((w) << 22) >> 22)
#define Q(w) (-((int32_t) ((w) << 12) >> 22))
    unsigned block_cycles = CYCLES_PER_SAMPLE * sum;
    uint64_t block = (start + block_cycles - 1) / block_cycles;
    uint32_t skip = (block * block_cycles - start + CYCLES_PER_SAMPLE / 2) / CYCLES_PER_SAMPLE;
    const uint32_t *p = CAPTURE_BUFFER + skip;
    const int32_t *r = rotation[(start + skip * CYCLES_PER_SAMPLE) % 240];
    int32_t c = r[0], s = r[1];
    for (unsigned i = 0; i < block_count; i++) {
        int32_t re = 0, im = 0;
        int32_t a = abs(I(p[0])), b = abs(Q(p[0]));
        peak = a > peak ? a : peak;
        peak = b > peak ? b : peak;
        for (const uint32_t *end = p + sum; p < end; p += 4) {
            uint32_t w0 = p[0], w1 = p[1], w2 = p[2], w3 = p[3];
            re += I(w0) + Q(w1) - I(w2) - Q(w3);
            im += Q(w0) - I(w1) - Q(w2) + I(w3);
        }
        // Rounded: always rounding down would add a carrier in the middle of the stream.
        blocks[i][0] = (re * c - im * s + 8192) >> 14;
        blocks[i][1] = (re * s + im * c + 8192) >> 14;
    }
    blocks_at = block;
    blocks_ready = true;
}

IRAM_ATTR void stream_step(stream_send send)
{
    capture_times times;
    capture_begin(samples, &times);
    cycles += times.trigger - last_cycles;
    last_cycles = times.trigger;
    uint64_t began = cycles;
    if (blocks_ready) {
        filter_blocks(send);
        blocks_ready = false;
    }
    if (capture_finish(samples, &times)) {
        sum_blocks(began);
    }
}
