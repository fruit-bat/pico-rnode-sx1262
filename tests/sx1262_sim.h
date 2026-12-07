// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
#pragma once
/**
 * A simulated SX1262 behind sx1262_hal_t, for host tests.
 *
 * It decodes the SPI command stream as the datasheet defines it, keeps
 * registers, the data buffer and IRQ flags, and logs every command that
 * changes something (queries are not logged). Tests deliver packets with
 * sx1262_sim_rx() and finish transmissions with sx1262_sim_tx_done().
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sx1262.h"

enum {
    SIM_MODE_STBY_RC = 2,
    SIM_MODE_STBY_XOSC = 3,
    SIM_MODE_RX = 5,
    SIM_MODE_TX = 6,
};

typedef struct {
    uint8_t regs[0x1000];
    uint8_t buffer[256];
    uint16_t irq;
    uint16_t irq_mask;
    uint16_t dio1_mask;
    uint8_t mode;
    uint8_t cmd_status;
    uint16_t device_errors;
    uint8_t packet_params[6];
    uint8_t modulation[4];
    uint8_t rx_len, rx_start;
    uint8_t rssi_pkt, snr_pkt, rssi_inst;
    sx1262_rf_mode_t rf;
    bool in_reset;

    /* Faults to simulate. */
    bool absent;                 /* MISO reads 0 */
    bool crystal;                /* a crystal, not a TCXO: no XOSC error at start */
    bool busy_stuck;
    uint16_t calibration_errors; /* device errors after Calibrate */
    uint8_t reject_opcode;       /* this command fails (execution failure) */

    /* Captured transmissions. */
    uint8_t tx_frame[256];
    size_t tx_len;
    int tx_count;

    int transfers;               /* SPI transactions so far */

    char log[16384];
    size_t log_len;
} sx1262_sim_t;

extern const sx1262_hal_t sx1262_sim_hal;

void sx1262_sim_init(sx1262_sim_t *sim);
void sx1262_sim_clear_log(sx1262_sim_t *sim);

/** A packet arrives (rssi/snr as the chip reports them: -2 * dBm, 4 * dB). */
void sx1262_sim_rx(sx1262_sim_t *sim, const uint8_t *data, size_t len, uint8_t rssi_raw, int8_t snr_raw);
/** A packet with a bad CRC arrives. */
void sx1262_sim_rx_crc_error(sx1262_sim_t *sim);
/** A preamble is detected (and, if `header`, a valid header). */
void sx1262_sim_preamble(sx1262_sim_t *sim, bool header);
/** The transmission in progress finishes. */
void sx1262_sim_tx_done(sx1262_sim_t *sim);
