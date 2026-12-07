// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
#pragma once
/**
 * Semtech SX1262 LoRa driver.
 *
 * A thin layer over the chip's command interface (DS_SX1261-2 datasheet). It
 * knows nothing about the microcontroller: all hardware access goes through a
 * small table of functions (sx1262_hal_t), so the same driver runs on a Pico,
 * any other MCU, or against a simulated chip in host tests.
 *
 * Nothing blocks for long: transmit() starts a transmission and returns;
 * poll() reports when it is done, and when a packet has been received.
 *
 *   sx1262_t radio;
 *   sx1262_init(&radio, &my_hal, &my_hal_ctx, &chip_config);
 *   sx1262_configure(&radio, &lora_config);
 *   sx1262_receive(&radio);
 *   for (;;) {
 *       sx1262_event_t ev;
 *       if (sx1262_poll(&radio, &ev) == SX1262_OK && ev.type == SX1262_EVENT_RX) ...
 *   }
 *
 * Not thread or interrupt safe: call everything from one context.
 */
#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SX1262_MAX_PAYLOAD 255

/* ---- Hardware access ------------------------------------------------------ */

typedef enum {
    SX1262_RF_OFF = 0,
    SX1262_RF_RX,
    SX1262_RF_TX,
} sx1262_rf_mode_t;

/** What the driver needs from the board. */
typedef struct {
    /** Full-duplex SPI transfer of `len` bytes, with chip select held low for
     *  the whole transfer. `rx` may be NULL. SPI mode 0, MSB first. */
    void (*spi_transfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len);
    /** Level of the BUSY pin. */
    bool (*busy)(void *ctx);
    /** Drive NRESET: true holds the chip in reset (pin low). */
    void (*reset)(void *ctx, bool in_reset);
    void (*delay_us)(void *ctx, uint32_t us);
    /** Optional. Set an external antenna switch (e.g. RXEN/TXEN pins). Leave
     *  NULL if there is none, or if DIO2 drives it (see dio2_rf_switch). */
    void (*rf_switch)(void *ctx, sx1262_rf_mode_t mode);
    /** Optional. Level of the DIO1 pin. If given, poll() skips the SPI read
     *  while DIO1 is low. */
    bool (*dio1)(void *ctx);
} sx1262_hal_t;

/* ---- Configuration --------------------------------------------------------- */

/** TCXO supply voltage on DIO3 (SetDIO3AsTCXOCtrl). */
typedef enum {
    SX1262_TCXO_1V6 = 0x00,
    SX1262_TCXO_1V7 = 0x01,
    SX1262_TCXO_1V8 = 0x02,
    SX1262_TCXO_2V2 = 0x03,
    SX1262_TCXO_2V4 = 0x04,
    SX1262_TCXO_2V7 = 0x05,
    SX1262_TCXO_3V0 = 0x06,
    SX1262_TCXO_3V3 = 0x07,
    SX1262_TCXO_NONE = 0xFF,     /**< Crystal, no TCXO. */
} sx1262_tcxo_t;

/** Fixed facts about the board. */
typedef struct {
    sx1262_tcxo_t tcxo;
    uint32_t tcxo_delay_us;      /**< TCXO start-up time; 5000 if 0. */
    bool dio2_rf_switch;         /**< DIO2 drives the antenna switch. */
    bool use_ldo;                /**< LDO regulator instead of DC-DC. */
} sx1262_chip_config_t;

/** Sync word of private LoRa networks (LoRa "0x12"), as RNodes use. */
#define SX1262_SYNC_WORD_PRIVATE 0x1424
/** Sync word of public LoRa networks (LoRaWAN, LoRa "0x34"). */
#define SX1262_SYNC_WORD_PUBLIC  0x3444

typedef struct {
    uint32_t frequency_hz;       /**< 150 - 960 MHz */
    uint32_t bandwidth_hz;       /**< One of the LoRa bandwidths, see sx1262_bandwidth(). */
    uint8_t spreading_factor;    /**< 5 - 12 */
    uint8_t coding_rate;         /**< 4/x denominator, 5 - 8 */
    int8_t txpower_dbm;          /**< -9 - 22 */
    uint16_t preamble_symbols;
    bool low_data_rate;          /**< Low data rate optimisation. */
    uint16_t sync_word;          /**< SX1262_SYNC_WORD_PRIVATE / _PUBLIC */
    bool crc;
    bool invert_iq;
} sx1262_lora_config_t;

/* ---- Results and events -------------------------------------------------------- */

typedef enum {
    SX1262_OK = 0,
    SX1262_ERR_BUSY_TIMEOUT,     /**< BUSY stayed high: chip stuck or not there. */
    SX1262_ERR_NOT_FOUND,        /**< No SX126x answered. */
    SX1262_ERR_COMMAND,          /**< The chip rejected a command. */
    SX1262_ERR_DEVICE,           /**< Calibration / oscillator / PLL error, see device_errors. */
    SX1262_ERR_PARAM,            /**< A setting is out of range. */
    SX1262_ERR_STATE,            /**< Not possible now (e.g. not initialised). */
} sx1262_status_t;

typedef enum {
    SX1262_EVENT_NONE = 0,
    SX1262_EVENT_RX,             /**< A good packet; see data/len/rssi/snr. */
    SX1262_EVENT_RX_ERROR,       /**< A packet with a bad CRC or header was dropped. */
    SX1262_EVENT_TX_DONE,        /**< Transmission finished; the chip is in standby. */
} sx1262_event_type_t;

typedef struct {
    sx1262_event_type_t type;
    const uint8_t *data;         /**< RX: valid until the next poll(). */
    size_t len;
    int16_t rssi_dbm;            /**< RX: packet RSSI */
    int8_t snr_quarter_db;       /**< RX: packet SNR, in 0.25 dB */
} sx1262_event_t;

/* ---- Driver ------------------------------------------------------------------------ */

/** Driver state. Treat the contents as private. */
typedef struct {
    const sx1262_hal_t *hal;
    void *hal_ctx;
    sx1262_chip_config_t chip;
    sx1262_lora_config_t lora;
    bool initialised;
    bool configured;
    uint8_t image_cal[2];        /**< Band last calibrated for, to skip repeats. */
    uint16_t device_errors;      /**< From the last ERR_DEVICE. */
    bool command_failed;         /**< A command failed since the last status check. */
    uint8_t last_opcode;
    uint8_t failed_opcode;       /**< After ERR_COMMAND: the command that failed... */
    uint8_t failed_status;       /**< ...and the status byte that said so. */
    uint8_t bandwidth_code;
    uint32_t preamble_header_ms; /**< Longest a preamble may go without a header. */
    bool preamble_seen;
    uint32_t preamble_seen_ms;
    uint8_t rx_buf[SX1262_MAX_PAYLOAD];
} sx1262_t;

/** Reset the chip, check it is there, set up oscillator, regulator and
 *  calibration. Leaves it in standby. */
sx1262_status_t sx1262_init(sx1262_t *radio, const sx1262_hal_t *hal, void *hal_ctx,
                            const sx1262_chip_config_t *chip);

/** Apply LoRa settings (in standby). Call receive() afterwards to listen. */
sx1262_status_t sx1262_configure(sx1262_t *radio, const sx1262_lora_config_t *config);

/** Listen continuously. */
sx1262_status_t sx1262_receive(sx1262_t *radio);

/** Start sending one packet; poll() reports SX1262_EVENT_TX_DONE when it is
 *  done. Receiving stops; call receive() again afterwards. */
sx1262_status_t sx1262_transmit(sx1262_t *radio, const uint8_t *data, size_t len);

/** Transmit an unmodulated carrier at the configured frequency and power,
 *  until standby() or receive(). For testing (interference). */
sx1262_status_t sx1262_transmit_cw(sx1262_t *radio);

/** Stop receiving or transmitting. */
sx1262_status_t sx1262_standby(sx1262_t *radio);

/** Check for a finished transmission or a received packet. */
sx1262_status_t sx1262_poll(sx1262_t *radio, sx1262_event_t *event);

/**
 * Is a LoRa transmission on the channel (preamble or header detected)? For
 * CSMA. A preamble with no header after preamble + header time is taken to be
 * a false detection and forgotten. `now_ms` is a millisecond clock.
 */
bool sx1262_channel_busy(sx1262_t *radio, uint32_t now_ms);

/** RSSI of the channel now, in dBm (while receiving). */
int16_t sx1262_rssi(sx1262_t *radio);

/** A random byte from the receiver's noise (best while receiving). */
uint8_t sx1262_random(sx1262_t *radio);

/**
 * The bandwidth the chip uses for `hz`: the smallest LoRa bandwidth at
 * least as wide, as the RNode firmware chooses (500 kHz if wider).
 */
uint32_t sx1262_bandwidth(uint32_t hz);

const char *sx1262_status_to_string(sx1262_status_t status);

/* ---- Diagnostics ------------------------------------------------------------------- */

/** The chip's status byte (GetStatus): mode in bits 6:4, command status in 3:1. */
sx1262_status_t sx1262_get_status(sx1262_t *radio, uint8_t *status);

/** The IRQ flags now set (GetIrqStatus). */
sx1262_status_t sx1262_get_irq(sx1262_t *radio, uint16_t *irq);

/** The device error flags now set (GetDeviceErrors). */
sx1262_status_t sx1262_get_device_errors(sx1262_t *radio, uint16_t *errors);

#ifdef __cplusplus
}
#endif
