// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
#include "sx1262-pico.h"

#include "hardware/gpio.h"
#include "hardware/timer.h"

static void output(int pin, bool level) {
    if (pin < 0) return;
    gpio_init((uint)pin);
    gpio_put((uint)pin, level);
    gpio_set_dir((uint)pin, GPIO_OUT);
}

static void input(int pin) {
    if (pin < 0) return;
    gpio_init((uint)pin);
    gpio_set_dir((uint)pin, GPIO_IN);
}

void sx1262_pico_init(sx1262_pico_t *b, const sx1262_pico_config_t *cfg) {
    b->cfg = *cfg;
    spi_init(cfg->spi, cfg->baud);
    spi_set_format(cfg->spi, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function((uint)cfg->sck, GPIO_FUNC_SPI);
    gpio_set_function((uint)cfg->mosi, GPIO_FUNC_SPI);
    gpio_set_function((uint)cfg->miso, GPIO_FUNC_SPI);
    output(cfg->cs, true);            // deselected
    output(cfg->reset, true);         // running
    input(cfg->busy);
    input(cfg->dio1);
    output(cfg->rxen, false);         // antenna switch off
    output(cfg->txen, false);
}

#define B ((sx1262_pico_t *)ctx)

static void spi_transfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len) {
    gpio_put((uint)B->cfg.cs, false);
    if (rx) spi_write_read_blocking(B->cfg.spi, tx, rx, len);
    else spi_write_blocking(B->cfg.spi, tx, len);
    gpio_put((uint)B->cfg.cs, true);
}

static bool busy(void *ctx) { return gpio_get((uint)B->cfg.busy); }

static void reset(void *ctx, bool in_reset) { gpio_put((uint)B->cfg.reset, !in_reset); }

/* Spin, not sleep_us(): the driver's delays are short (10 us BUSY polls, a few
 * ms at start-up), and sleep_us() can doze until the next interrupt. */
static void delay(void *ctx, uint32_t us) { (void)ctx; busy_wait_us_32(us); }

static void rf_switch(void *ctx, sx1262_rf_mode_t mode) {
    // Break before make.
    if (B->cfg.rxen >= 0) gpio_put((uint)B->cfg.rxen, false);
    if (B->cfg.txen >= 0) gpio_put((uint)B->cfg.txen, false);
    if (mode == SX1262_RF_RX && B->cfg.rxen >= 0) gpio_put((uint)B->cfg.rxen, true);
    if (mode == SX1262_RF_TX && B->cfg.txen >= 0) gpio_put((uint)B->cfg.txen, true);
}

/* Without a DIO1 pin, report "maybe" so that poll() always asks the chip. */
static bool dio1(void *ctx) { return B->cfg.dio1 < 0 || gpio_get((uint)B->cfg.dio1); }

#undef B

const sx1262_hal_t sx1262_pico_hal = {
    .spi_transfer = spi_transfer,
    .busy = busy,
    .reset = reset,
    .delay_us = delay,
    .rf_switch = rf_switch,
    .dio1 = dio1,
};
