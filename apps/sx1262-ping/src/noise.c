// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
//
// sx1262-noise: measures the channel's noise as the SX1262 sees it, to explain
// the noise floor the Pico RNode reports. It only receives; it never
// transmits.
//
// For each setting it takes instantaneous RSSI readings (GetRssiInst, 0.5 dB
// steps) and prints their spread and their power average:
//   - the RNode setting: 868.1 MHz, 125 kHz, boosted LNA gain, RF switch on RX
//   - sampling rate (SPI traffic near the read)
//   - power-saving LNA gain
//   - RF switch off, and set to TX: the antenna cut off
//   - bandwidths 62.5 - 500 kHz
//   - frequencies across 863 - 870 MHz
//   - the Pico's own noise: its SMPS in power-save (PFM) or PWM mode (GPIO 23),
//     and the system clock at 150 or 48 MHz
// The LNA gain register is read back after each step.
//
// Output goes to USB serial. Press a key to run it again, or "w" to watch the
// RNode setting: one line a second for two minutes.

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "hardware/clocks.h"
#include "hardware/spi.h"
#include "pico/stdlib.h"
#include "sx1262-pico.h"
#include "sx1262.h"

#define SMPS_MODE_PIN 23          /* Pico / Pico 2: high = PWM, low = power save */
#define REG_RX_GAIN 0x08AC
#define GAIN_POWER_SAVING 0x94
#define GAIN_BOOSTED 0x96

static sx1262_lora_config_t lora = {
    .frequency_hz = 868100000,
    .bandwidth_hz = 125000,
    .spreading_factor = 8,
    .coding_rate = 5,
    .txpower_dbm = -9,
    .preamble_symbols = 18,
    .sync_word = SX1262_SYNC_WORD_PRIVATE,
    .crc = true,
};

static const sx1262_pico_config_t pins = SX1262_PICO_CORE1262_HF;
static sx1262_pico_t board;
static sx1262_t radio;

static void wait_ready(void) {
    for (int i = 0; i < 10000 && gpio_get((uint)pins.busy); i++) sleep_us(1);
}

static void raw(const uint8_t *tx, uint8_t *rx, size_t len) {
    wait_ready();
    sx1262_pico_hal.spi_transfer(&board, tx, rx, len);
}

static uint8_t read_gain(void) {
    const uint8_t tx[5] = { 0x1D, REG_RX_GAIN >> 8, REG_RX_GAIN & 0xFF, 0, 0 };
    uint8_t rx[5];
    raw(tx, rx, 5);
    return rx[4];
}

static void write_gain(uint8_t v) {
    const uint8_t tx[4] = { 0x0D, REG_RX_GAIN >> 8, REG_RX_GAIN & 0xFF, v };
    raw(tx, NULL, 4);
}

/* GetRssiInst, in half dB (negative). */
static int rssi_half_db(void) {
    const uint8_t tx[3] = { 0x15, 0, 0 };
    uint8_t rx[3];
    raw(tx, rx, 3);
    return -(int)rx[2];
}

static void antenna(bool rxen, bool txen) {
    gpio_put((uint)pins.rxen, rxen);
    gpio_put((uint)pins.txen, txen);
}

/* n readings, interval_us apart: min / median / max, mean of the dB values,
 * and the mean power in dBm. */
static void measure(const char *label, int n, uint32_t interval_us) {
    static int16_t v[2000];
    if (n > 2000) n = 2000;
    sleep_ms(50);                    // settle
    double sum = 0, power = 0;
    for (int i = 0; i < n; i++) {
        sleep_us(interval_us);
        v[i] = (int16_t)rssi_half_db();
        sum += v[i] / 2.0;
        power += pow(10.0, v[i] / 20.0);
    }
    // insertion sort: small n
    for (int i = 1; i < n; i++) {
        const int16_t x = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > x) { v[j + 1] = v[j]; j--; }
        v[j + 1] = x;
    }
    printf("%-34s n=%4d  min %6.1f  p10 %6.1f  median %6.1f  p90 %6.1f  max %6.1f  mean %6.1f  power %6.1f dBm  gain 0x%02X\n",
           label, n, v[0] / 2.0, v[n / 10] / 2.0, v[n / 2] / 2.0, v[n * 9 / 10] / 2.0, v[n - 1] / 2.0, sum / n,
           10.0 * log10(power / n), read_gain());
}

static bool setup(void) {
    if (sx1262_configure(&radio, &lora) != SX1262_OK) return false;
    if (sx1262_receive(&radio) != SX1262_OK) return false;
    return true;
}

static void run(void) {
    char label[48];
    printf("\n== sx1262-noise: GetRssiInst readings while receiving\n");
    lora.frequency_hz = 868100000;
    lora.bandwidth_hz = 125000;
    setup();
    printf("-- the Pico RNode setting (868.1 MHz, 125 kHz), gain as the driver leaves it\n");
    measure("868.1/125 as configured", 1000, 3000);

    printf("-- sampling rate\n");
    measure("every 0.1 ms", 2000, 100);
    measure("every 3 ms", 1000, 3000);
    measure("every 20 ms", 150, 20000);

    printf("-- LNA gain\n");
    write_gain(GAIN_POWER_SAVING);
    measure("power saving (0x94)", 1000, 1000);
    write_gain(GAIN_BOOSTED);
    measure("boosted (0x96)", 1000, 1000);

    printf("-- antenna switch\n");
    antenna(false, false);
    measure("switch off (RXEN 0, TXEN 0)", 1000, 1000);
    antenna(false, true);
    measure("switch to TX (RXEN 0, TXEN 1)", 1000, 1000);
    antenna(true, false);
    measure("switch to RX (RXEN 1, TXEN 0)", 1000, 1000);
    antenna(false, false);
    write_gain(GAIN_POWER_SAVING);
    measure("switch off, power-saving gain", 1000, 1000);
    write_gain(GAIN_BOOSTED);
    antenna(true, false);

    printf("-- bandwidth (868.1 MHz)\n");
    static const uint32_t bws[] = { 62500, 125000, 250000, 500000 };
    for (size_t i = 0; i < sizeof(bws) / sizeof(bws[0]); i++) {
        lora.bandwidth_hz = bws[i];
        if (!setup()) { printf("configure failed\n"); continue; }
        snprintf(label, sizeof(label), "%lu Hz", (unsigned long)bws[i]);
        measure(label, 1000, 1000);
        antenna(false, false);
        snprintf(label, sizeof(label), "%lu Hz, switch off", (unsigned long)bws[i]);
        measure(label, 500, 1000);
        antenna(true, false);
    }
    lora.bandwidth_hz = 125000;

    printf("-- frequency (125 kHz)\n");
    for (uint32_t f = 863100000; f <= 869900000; f += 400000) {
        lora.frequency_hz = f;
        if (!setup()) { printf("configure failed\n"); continue; }
        snprintf(label, sizeof(label), "%.1f MHz", f / 1e6);
        measure(label, 300, 1000);
    }
    lora.frequency_hz = 868100000;
    setup();

    printf("-- the Pico's own noise (868.1 MHz, 125 kHz)\n");
    measure("SMPS power save (default)", 1000, 1000);
    gpio_put(SMPS_MODE_PIN, true);
    measure("SMPS PWM", 1000, 1000);
    gpio_put(SMPS_MODE_PIN, false);
    measure("SMPS power save", 1000, 1000);
    set_sys_clock_khz(48000, true);
    spi_set_baudrate(pins.spi, pins.baud);
    measure("clk_sys 48 MHz", 1000, 1000);
    gpio_put(SMPS_MODE_PIN, true);
    measure("clk_sys 48 MHz, SMPS PWM", 1000, 1000);
    gpio_put(SMPS_MODE_PIN, false);
    set_sys_clock_khz(150000, true);
    spi_set_baudrate(pins.spi, pins.baud);
    antenna(false, true);
    measure("antenna cut off (switch to TX)", 1000, 1000);
    gpio_put(SMPS_MODE_PIN, true);
    measure("antenna cut off, SMPS PWM", 1000, 1000);
    gpio_put(SMPS_MODE_PIN, false);
    antenna(true, false);
    measure("868.1/125 again", 1000, 3000);
    printf("== done (press a key to run again, w to watch)\n");
}

/* The RNode setting, one line a second for two minutes. */
static void watch(void) {
    lora.frequency_hz = 868100000;
    lora.bandwidth_hz = 125000;
    setup();
    printf("\n== watching 868.1 MHz, 125 kHz\n");
    for (int t = 0; t < 120; t++) {
        char label[16];
        snprintf(label, sizeof(label), "t=%3d s", t);
        measure(label, 300, 3000);
    }
    printf("== done (press a key to run again, w to watch)\n");
}

int main(void) {
    stdio_init_all();
    for (int i = 0; i < 100 && !stdio_usb_connected(); i++) sleep_ms(100);
    sleep_ms(200);
    gpio_init(SMPS_MODE_PIN);
    gpio_set_dir(SMPS_MODE_PIN, GPIO_OUT);
    gpio_put(SMPS_MODE_PIN, false);
    sx1262_pico_init(&board, &pins);
    const sx1262_chip_config_t chip = SX1262_CORE1262_HF_CHIP;
    while (sx1262_init(&radio, &sx1262_pico_hal, &board, &chip) != SX1262_OK) {
        printf("init failed\n");
        sleep_ms(2000);
    }
    run();
    for (;;) {
        const int c = getchar_timeout_us(1000000);
        if (c == 'w') watch();
        else if (c != PICO_ERROR_TIMEOUT) run();
    }
}
