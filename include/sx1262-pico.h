// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
#pragma once
/**
 * sx1262_hal_t for the Raspberry Pi Pico (RP2040 / RP2350), using the Pico
 * SDK's hardware_spi and hardware_gpio.
 *
 *   static sx1262_pico_t board;
 *   static const sx1262_pico_config_t pins = SX1262_PICO_CORE1262_HF;
 *   sx1262_pico_init(&board, &pins);
 *   sx1262_init(&chip, &sx1262_pico_hal, &board, &SX1262_CORE1262_HF_CHIP);
 */
#ifdef __cplusplus
extern "C" {
#endif

#include "hardware/spi.h"
#include "sx1262.h"

#define SX1262_PICO_NO_PIN (-1)

typedef struct {
    spi_inst_t *spi;
    uint32_t baud;          /**< SPI clock; the SX1262 allows up to 16 MHz. */
    int sck, mosi, miso, cs;
    int reset, busy;
    int dio1;               /**< or SX1262_PICO_NO_PIN */
    int rxen, txen;         /**< Antenna switch, or SX1262_PICO_NO_PIN */
} sx1262_pico_config_t;

typedef struct {
    sx1262_pico_config_t cfg;
} sx1262_pico_t;

/** Set up the SPI port and pins. */
void sx1262_pico_init(sx1262_pico_t *board, const sx1262_pico_config_t *cfg);

/** The HAL; pass the sx1262_pico_t as its ctx. */
extern const sx1262_hal_t sx1262_pico_hal;

/**
 * Waveshare Core1262-868M HF wired as in pico-radiolib-core1262-hf: SPI0 on
 * GPIO 2-5, RESET 6, BUSY 7, DIO1 20, TXEN 21, RXEN 22. The module has a
 * 1.8 V TCXO on DIO3, and an RTC6603SP antenna switch driven by RXEN/TXEN
 * (not by DIO2).
 */
#define SX1262_PICO_CORE1262_HF { \
    .spi = spi0, .baud = 8000000, \
    .sck = 2, .mosi = 3, .miso = 4, .cs = 5, \
    .reset = 6, .busy = 7, .dio1 = 20, \
    .rxen = 22, .txen = 21, \
}

/**
 * A second Core1262-868M HF, for a two-radio Pico RNode: SPI1 on GPIO 10-13,
 * RESET 14, BUSY 15, DIO1 16, TXEN 17, RXEN 18 (physical pins 14-17 and
 * 19-22, then 24: one side of the board, next to the first module's pins).
 */
#define SX1262_PICO_CORE1262_HF_SPI1 { \
    .spi = spi1, .baud = 8000000, \
    .sck = 10, .mosi = 11, .miso = 12, .cs = 13, \
    .reset = 14, .busy = 15, .dio1 = 16, \
    .rxen = 18, .txen = 17, \
}

/** Chip settings for the Core1262-868M HF. */
#define SX1262_CORE1262_HF_CHIP ((sx1262_chip_config_t){ \
    .tcxo = SX1262_TCXO_1V8, .tcxo_delay_us = 5000, \
    .dio2_rf_switch = false, .use_ldo = false, \
})

#ifdef __cplusplus
}
#endif
