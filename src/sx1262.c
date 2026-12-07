// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
//
// SX1262 driver. Opcodes, registers and workarounds are from the Semtech
// DS_SX1261-2 datasheet (chapters 13 and 15). The start-up order follows the
// datasheet and RadioLib; the LoRa settings RNodes rely on (sync word, CRC,
// explicit header, IQ) follow the RNode firmware.
#include "sx1262.h"

#include <string.h>

/* ---- Commands (datasheet chapter 13) ------------------------------------- */
#define OP_SET_SLEEP                0x84
#define OP_SET_STANDBY              0x80
#define OP_SET_TX                   0x83
#define OP_SET_TX_CONTINUOUS_WAVE   0xD1
#define OP_SET_RX                   0x82
#define OP_SET_REGULATOR_MODE       0x96
#define OP_CALIBRATE                0x89
#define OP_CALIBRATE_IMAGE          0x98
#define OP_SET_PA_CONFIG            0x95
#define OP_SET_RX_TX_FALLBACK_MODE  0x93
#define OP_WRITE_REGISTER           0x0D
#define OP_READ_REGISTER            0x1D
#define OP_WRITE_BUFFER             0x0E
#define OP_READ_BUFFER              0x1E
#define OP_SET_DIO_IRQ_PARAMS       0x08
#define OP_GET_IRQ_STATUS           0x12
#define OP_CLEAR_IRQ_STATUS         0x02
#define OP_SET_DIO2_AS_RF_SWITCH    0x9D
#define OP_SET_DIO3_AS_TCXO_CTRL    0x97
#define OP_SET_RF_FREQUENCY         0x86
#define OP_SET_PACKET_TYPE          0x8A
#define OP_SET_TX_PARAMS            0x8E
#define OP_SET_MODULATION_PARAMS    0x8B
#define OP_SET_PACKET_PARAMS        0x8C
#define OP_SET_BUFFER_BASE_ADDRESS  0x8F
#define OP_GET_STATUS               0xC0
#define OP_GET_RSSI_INST            0x15
#define OP_GET_RX_BUFFER_STATUS     0x13
#define OP_GET_PACKET_STATUS        0x14
#define OP_GET_DEVICE_ERRORS        0x17
#define OP_CLEAR_DEVICE_ERRORS      0x07

/* ---- Registers ------------------------------------------------------------- */
#define REG_LORA_SYNC_WORD          0x0740   /* 2 bytes */
#define REG_RANDOM_NUMBER           0x0819   /* 4 bytes */
#define REG_TX_MODULATION           0x0889   /* 15.1: bit 2 */
#define REG_RX_GAIN                 0x08AC
#define REG_TX_CLAMP_CONFIG         0x08D8   /* 15.2 */
#define REG_OCP_CONFIGURATION       0x08E7
#define REG_IQ_POLARITY             0x0736   /* 15.4: bit 2 */

/* ---- Values -------------------------------------------------------------------- */
#define STANDBY_RC                  0x00
#define PACKET_TYPE_LORA            0x01
#define FALLBACK_STDBY_XOSC         0x30
#define CALIBRATE_ALL               0x7F
#define REGULATOR_LDO               0x00
#define REGULATOR_DC_DC             0x01
#define RX_GAIN_BOOSTED             0x96
#define OCP_140_MA                  0x38     /* 2.5 mA steps */
#define PA_RAMP_200_US              0x04
#define RX_CONTINUOUS               0xFFFFFFu

#define IRQ_TX_DONE                 0x0001
#define IRQ_RX_DONE                 0x0002
#define IRQ_PREAMBLE_DETECTED       0x0004
#define IRQ_HEADER_VALID            0x0010
#define IRQ_HEADER_ERR              0x0020
#define IRQ_CRC_ERR                 0x0040
#define IRQ_TIMEOUT                 0x0200
#define IRQ_ALL                     0x03FF
#define IRQ_ENABLED  (IRQ_TX_DONE | IRQ_RX_DONE | IRQ_PREAMBLE_DETECTED | IRQ_HEADER_VALID \
                      | IRQ_HEADER_ERR | IRQ_CRC_ERR | IRQ_TIMEOUT)
#define IRQ_ON_DIO1  (IRQ_TX_DONE | IRQ_RX_DONE | IRQ_HEADER_ERR | IRQ_CRC_ERR | IRQ_TIMEOUT)

/* Status byte: command status in bits 3:1. */
#define STATUS_CMD(s)               (((s) >> 1) & 0x07)
#define CMD_TIMEOUT                 3
#define CMD_PROCESSING_ERROR        4
#define CMD_EXEC_FAILURE            5

#define BUSY_TIMEOUT_US             100000u
#define BUSY_POLL_US                10u
#define STANDBY_TRIES               100      /* x 10 ms after reset */
#define LORA_HEADER_SYMBOLS         20       /* as the RNode firmware counts it */

#define TRY(x) do { sx1262_status_t st_ = (x); if (st_ != SX1262_OK) return st_; } while (0)

/* ---- SPI framing ------------------------------------------------------------------ */

static sx1262_status_t wait_ready(sx1262_t *r) {
    for (uint32_t waited = 0; r->hal->busy(r->hal_ctx); waited += BUSY_POLL_US) {
        if (waited >= BUSY_TIMEOUT_US) return SX1262_ERR_BUSY_TIMEOUT;
        r->hal->delay_us(r->hal_ctx, BUSY_POLL_US);
    }
    return SX1262_OK;
}

static bool status_failed(uint8_t status) {
    switch (STATUS_CMD(status)) {
        case CMD_TIMEOUT:
        case CMD_PROCESSING_ERROR:
        case CMD_EXEC_FAILURE:
            return true;
        default:
            return false;
    }
}

/**
 * One SPI transaction, once BUSY is low. While the opcode goes out the chip
 * returns an undefined (RFU) byte; from the second byte on it returns its
 * status, which tells how the previous command went. A failure is latched in
 * command_failed for check_status() to report.
 */
static sx1262_status_t transfer(sx1262_t *r, const uint8_t *tx, uint8_t *rx, size_t len) {
    TRY(wait_ready(r));
    r->hal->spi_transfer(r->hal_ctx, tx, rx, len);
    if (len >= 2 && status_failed(rx[1]) && !r->command_failed) {
        r->command_failed = true;
        r->failed_opcode = r->last_opcode;
        r->failed_status = rx[1];
    }
    r->last_opcode = tx[0];
    return SX1262_OK;
}

/** Write command: opcode, then `n` parameter bytes. */
static sx1262_status_t command(sx1262_t *r, uint8_t op, const uint8_t *data, size_t n) {
    uint8_t tx[1 + 8], rx[1 + 8];
    tx[0] = op;
    if (n) memcpy(tx + 1, data, n);
    return transfer(r, tx, rx, 1 + n);
}

#define COMMAND(r, op, ...) do { \
        static const uint8_t args_[] = { __VA_ARGS__ }; \
        TRY(command((r), (op), args_, sizeof(args_))); \
    } while (0)

/** Read command: opcode, NOP (the chip answers with its status), then `n`
 *  bytes of reply. */
static sx1262_status_t query(sx1262_t *r, uint8_t op, uint8_t *status, uint8_t *out, size_t n) {
    uint8_t tx[2 + 4] = { op };
    uint8_t rx[2 + 4] = { 0 };
    TRY(transfer(r, tx, rx, 2 + n));
    if (status) *status = rx[1];
    if (n) memcpy(out, rx + 2, n);
    return SX1262_OK;
}

static sx1262_status_t write_register(sx1262_t *r, uint16_t addr, const uint8_t *data, size_t n) {
    uint8_t tx[3 + 4] = { OP_WRITE_REGISTER, (uint8_t)(addr >> 8), (uint8_t)addr };
    uint8_t rx[3 + 4];
    memcpy(tx + 3, data, n);
    return transfer(r, tx, rx, 3 + n);
}

static sx1262_status_t read_register(sx1262_t *r, uint16_t addr, uint8_t *out, size_t n) {
    uint8_t tx[4 + 4] = { OP_READ_REGISTER, (uint8_t)(addr >> 8), (uint8_t)addr, 0 };
    uint8_t rx[4 + 4] = { 0 };
    TRY(transfer(r, tx, rx, 4 + n));
    memcpy(out, rx + 4, n);
    return SX1262_OK;
}

static sx1262_status_t write_register_byte(sx1262_t *r, uint16_t addr, uint8_t value) {
    return write_register(r, addr, &value, 1);
}

/** Read-modify-write: set `set` bits, clear `clear` bits. */
static sx1262_status_t update_register(sx1262_t *r, uint16_t addr, uint8_t set, uint8_t clear) {
    uint8_t v;
    TRY(read_register(r, addr, &v, 1));
    return write_register_byte(r, addr, (uint8_t)((v | set) & ~clear));
}

static sx1262_status_t write_buffer(sx1262_t *r, uint8_t offset, const uint8_t *data, size_t n) {
    uint8_t tx[2 + SX1262_MAX_PAYLOAD] = { OP_WRITE_BUFFER, offset };
    uint8_t rx[2 + SX1262_MAX_PAYLOAD];
    memcpy(tx + 2, data, n);
    return transfer(r, tx, rx, 2 + n);
}

static sx1262_status_t read_buffer(sx1262_t *r, uint8_t offset, uint8_t *out, size_t n) {
    uint8_t tx[3 + SX1262_MAX_PAYLOAD] = { OP_READ_BUFFER, offset, 0 };
    uint8_t rx[3 + SX1262_MAX_PAYLOAD];
    TRY(transfer(r, tx, rx, 3 + n));
    memcpy(out, rx + 3, n);
    return SX1262_OK;
}

static sx1262_status_t clear_irq(sx1262_t *r, uint16_t mask) {
    const uint8_t args[] = { (uint8_t)(mask >> 8), (uint8_t)mask };
    return command(r, OP_CLEAR_IRQ_STATUS, args, sizeof(args));
}

static sx1262_status_t get_irq(sx1262_t *r, uint16_t *irq) {
    uint8_t b[2];
    TRY(query(r, OP_GET_IRQ_STATUS, NULL, b, 2));
    *irq = (uint16_t)((b[0] << 8) | b[1]);
    return SX1262_OK;
}

/** Did any command since the last check fail? */
static sx1262_status_t check_status(sx1262_t *r) {
    uint8_t status;
    TRY(query(r, OP_GET_STATUS, &status, NULL, 0));
    const bool failed = r->command_failed || status_failed(status);
    if (status_failed(status) && !r->command_failed) {
        r->failed_opcode = r->last_opcode;
        r->failed_status = status;
    }
    r->command_failed = false;
    return failed ? SX1262_ERR_COMMAND : SX1262_OK;
}

static void rf_switch(sx1262_t *r, sx1262_rf_mode_t mode) {
    if (r->hal->rf_switch) r->hal->rf_switch(r->hal_ctx, mode);
}

/* ---- Set-up ------------------------------------------------------------------------- */

sx1262_status_t sx1262_init(sx1262_t *r, const sx1262_hal_t *hal, void *hal_ctx,
                            const sx1262_chip_config_t *chip) {
    memset(r, 0, sizeof(*r));
    if (!hal || !hal->spi_transfer || !hal->busy || !hal->reset || !hal->delay_us || !chip) {
        return SX1262_ERR_PARAM;
    }
    r->hal = hal;
    r->hal_ctx = hal_ctx;
    r->chip = *chip;
    rf_switch(r, SX1262_RF_OFF);

    // Reset: hold NRESET low for 1 ms; BUSY is high until the chip is ready.
    hal->reset(hal_ctx, true);
    hal->delay_us(hal_ctx, 1000);
    hal->reset(hal_ctx, false);
    hal->delay_us(hal_ctx, 100);
    TRY(wait_ready(r));

    // Is it there? The LoRa sync word register resets to a known value.
    uint8_t sync[2];
    TRY(read_register(r, REG_LORA_SYNC_WORD, sync, 2));
    uint16_t sw = (uint16_t)((sync[0] << 8) | sync[1]);
    if (sw != SX1262_SYNC_WORD_PRIVATE && sw != SX1262_SYNC_WORD_PUBLIC) return SX1262_ERR_NOT_FOUND;

    r->command_failed = false;      // that read's status is stale; see below
    // Straight after reset the chip reports a failed command (status 0xAA)
    // until it has accepted one; RadioLib notes it "often refuses first few
    // commands after reset". Retry standby until the status is clean.
    sx1262_status_t st = SX1262_ERR_COMMAND;
    for (int tries = 0; tries < STANDBY_TRIES && st == SX1262_ERR_COMMAND; tries++) {
        if (tries) hal->delay_us(hal_ctx, 10000);
        COMMAND(r, OP_SET_STANDBY, STANDBY_RC);
        st = check_status(r);
    }
    TRY(st);
    if (chip->tcxo != SX1262_TCXO_NONE) {
        // The chip started on its RC oscillator and flagged the missing
        // crystal; clear that, then power the TCXO from DIO3.
        COMMAND(r, OP_CLEAR_DEVICE_ERRORS, 0x00, 0x00);
        uint32_t delay_us = chip->tcxo_delay_us ? chip->tcxo_delay_us : 5000;
        uint32_t steps = delay_us * 64u / 1000u;          // 15.625 us steps
        const uint8_t tcxo[] = { (uint8_t)chip->tcxo, (uint8_t)(steps >> 16),
                                 (uint8_t)(steps >> 8), (uint8_t)steps };
        TRY(command(r, OP_SET_DIO3_AS_TCXO_CTRL, tcxo, sizeof(tcxo)));
    }
    COMMAND(r, OP_SET_PACKET_TYPE, PACKET_TYPE_LORA);
    COMMAND(r, OP_SET_RX_TX_FALLBACK_MODE, FALLBACK_STDBY_XOSC);
    COMMAND(r, OP_SET_BUFFER_BASE_ADDRESS, 0x00, 0x00);
    TRY(clear_irq(r, IRQ_ALL));
    COMMAND(r, OP_SET_DIO_IRQ_PARAMS,
            IRQ_ENABLED >> 8, IRQ_ENABLED & 0xFF,
            IRQ_ON_DIO1 >> 8, IRQ_ON_DIO1 & 0xFF,
            0x00, 0x00, 0x00, 0x00);

    // Calibrate everything, now on the right oscillator.
    COMMAND(r, OP_CALIBRATE, CALIBRATE_ALL);
    hal->delay_us(hal_ctx, 5000);
    TRY(wait_ready(r));
    uint8_t err[2];
    TRY(query(r, OP_GET_DEVICE_ERRORS, NULL, err, 2));
    r->device_errors = (uint16_t)((err[0] << 8) | err[1]);
    if (r->device_errors) return SX1262_ERR_DEVICE;

    if (chip->use_ldo) COMMAND(r, OP_SET_REGULATOR_MODE, REGULATOR_LDO);
    else COMMAND(r, OP_SET_REGULATOR_MODE, REGULATOR_DC_DC);
    if (chip->dio2_rf_switch) COMMAND(r, OP_SET_DIO2_AS_RF_SWITCH, 0x01);

    // Datasheet 15.2: better tolerance of antenna mismatch.
    TRY(update_register(r, REG_TX_CLAMP_CONFIG, 0x1E, 0x00));
    TRY(write_register_byte(r, REG_RX_GAIN, RX_GAIN_BOOSTED));
    TRY(check_status(r));
    r->initialised = true;
    return SX1262_OK;
}

static const struct { uint32_t hz; uint8_t code; } bandwidths[] = {
    { 7800, 0x00 }, { 10400, 0x08 }, { 15600, 0x01 }, { 20800, 0x09 }, { 31250, 0x02 },
    { 41700, 0x0A }, { 62500, 0x03 }, { 125000, 0x04 }, { 250000, 0x05 }, { 500000, 0x06 },
};
#define BANDWIDTHS (sizeof(bandwidths) / sizeof(bandwidths[0]))

uint32_t sx1262_bandwidth(uint32_t hz) {
    for (size_t i = 0; i < BANDWIDTHS; i++) {
        if (hz <= bandwidths[i].hz) return bandwidths[i].hz;
    }
    return 500000;
}

/** Image calibration band for a frequency (datasheet 9.2.1). */
static void image_band(uint32_t hz, uint8_t band[2]) {
    static const struct { uint32_t lo, hi; uint8_t f1, f2; } table[] = {
        { 430000000, 440000000, 0x6B, 0x6F },
        { 470000000, 510000000, 0x75, 0x81 },
        { 779000000, 787000000, 0xC1, 0xC5 },
        { 863000000, 870000000, 0xD7, 0xDB },
        { 902000000, 928000000, 0xE1, 0xE9 },
    };
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if (hz >= table[i].lo && hz <= table[i].hi) {
            band[0] = table[i].f1;
            band[1] = table[i].f2;
            return;
        }
    }
    // Elsewhere: a band of +-4 MHz around it, in 4 MHz steps.
    band[0] = (uint8_t)((hz - 4000000u) / 4000000u);
    band[1] = (uint8_t)((hz + 4000000u + 3999999u) / 4000000u);
}

static sx1262_status_t set_packet_params(sx1262_t *r, uint8_t payload_len) {
    const sx1262_lora_config_t *c = &r->lora;
    const uint8_t args[] = {
        (uint8_t)(c->preamble_symbols >> 8), (uint8_t)c->preamble_symbols,
        0x00,                                   // explicit header
        payload_len,
        c->crc ? 0x01 : 0x00,
        c->invert_iq ? 0x01 : 0x00,
    };
    TRY(command(r, OP_SET_PACKET_PARAMS, args, sizeof(args)));
    // Datasheet 15.4: the IQ polarity register must be fixed up afterwards.
    return c->invert_iq ? update_register(r, REG_IQ_POLARITY, 0x00, 0x04)
                        : update_register(r, REG_IQ_POLARITY, 0x04, 0x00);
}

sx1262_status_t sx1262_configure(sx1262_t *r, const sx1262_lora_config_t *c) {
    if (!r->initialised) return SX1262_ERR_STATE;
    if (c->frequency_hz < 150000000u || c->frequency_hz > 960000000u
        || c->spreading_factor < 5 || c->spreading_factor > 12
        || c->coding_rate < 5 || c->coding_rate > 8
        || c->txpower_dbm < -9 || c->txpower_dbm > 22
        || c->preamble_symbols == 0
        || sx1262_bandwidth(c->bandwidth_hz) != c->bandwidth_hz) {
        return SX1262_ERR_PARAM;
    }
    r->configured = false;
    r->command_failed = false;
    r->lora = *c;
    for (size_t i = 0; i < BANDWIDTHS; i++) {
        if (bandwidths[i].hz == c->bandwidth_hz) r->bandwidth_code = bandwidths[i].code;
    }

    COMMAND(r, OP_SET_STANDBY, STANDBY_RC);
    rf_switch(r, SX1262_RF_OFF);

    uint8_t band[2];
    image_band(c->frequency_hz, band);
    if (band[0] != r->image_cal[0] || band[1] != r->image_cal[1]) {
        TRY(command(r, OP_CALIBRATE_IMAGE, band, 2));
        TRY(wait_ready(r));
        r->image_cal[0] = band[0];
        r->image_cal[1] = band[1];
    }

    const uint32_t freq = (uint32_t)(((uint64_t)c->frequency_hz << 25) / 32000000u);
    const uint8_t f[] = { (uint8_t)(freq >> 24), (uint8_t)(freq >> 16), (uint8_t)(freq >> 8), (uint8_t)freq };
    TRY(command(r, OP_SET_RF_FREQUENCY, f, sizeof(f)));

    // High power PA, full +22 dBm range (datasheet 13.1.14), 140 mA limit.
    COMMAND(r, OP_SET_PA_CONFIG, 0x04, 0x07, 0x00, 0x01);
    TRY(write_register_byte(r, REG_OCP_CONFIGURATION, OCP_140_MA));
    const uint8_t txp[] = { (uint8_t)c->txpower_dbm, PA_RAMP_200_US };
    TRY(command(r, OP_SET_TX_PARAMS, txp, sizeof(txp)));

    const uint8_t mod[] = { c->spreading_factor, r->bandwidth_code,
                            (uint8_t)(c->coding_rate - 4), c->low_data_rate ? 0x01 : 0x00 };
    TRY(command(r, OP_SET_MODULATION_PARAMS, mod, sizeof(mod)));
    TRY(set_packet_params(r, SX1262_MAX_PAYLOAD));
    const uint8_t sw[] = { (uint8_t)(c->sync_word >> 8), (uint8_t)c->sync_word };
    TRY(write_register(r, REG_LORA_SYNC_WORD, sw, 2));
    TRY(check_status(r));

    const uint64_t symbol_us = ((uint64_t)1000000u << c->spreading_factor) / c->bandwidth_hz;
    r->preamble_header_ms = (uint32_t)(((c->preamble_symbols + LORA_HEADER_SYMBOLS) * symbol_us + 999u) / 1000u);
    r->configured = true;
    return SX1262_OK;
}

/* ---- Operation ------------------------------------------------------------------------- */

sx1262_status_t sx1262_receive(sx1262_t *r) {
    if (!r->configured) return SX1262_ERR_STATE;
    TRY(set_packet_params(r, SX1262_MAX_PAYLOAD));
    TRY(clear_irq(r, IRQ_ALL));
    r->preamble_seen = false;
    rf_switch(r, SX1262_RF_RX);
    COMMAND(r, OP_SET_RX, RX_CONTINUOUS >> 16, (RX_CONTINUOUS >> 8) & 0xFF, RX_CONTINUOUS & 0xFF);
    return check_status(r);
}

sx1262_status_t sx1262_transmit(sx1262_t *r, const uint8_t *data, size_t len) {
    if (!r->configured) return SX1262_ERR_STATE;
    if (len == 0 || len > SX1262_MAX_PAYLOAD) return SX1262_ERR_PARAM;
    COMMAND(r, OP_SET_STANDBY, STANDBY_RC);
    rf_switch(r, SX1262_RF_OFF);
    TRY(set_packet_params(r, (uint8_t)len));
    TRY(write_buffer(r, 0x00, data, len));
    // Datasheet 15.1: modulation quality; bit 2 clear only for 500 kHz.
    if (r->lora.bandwidth_hz == 500000) TRY(update_register(r, REG_TX_MODULATION, 0x00, 0x04));
    else TRY(update_register(r, REG_TX_MODULATION, 0x04, 0x00));
    TRY(clear_irq(r, IRQ_ALL));
    rf_switch(r, SX1262_RF_TX);
    COMMAND(r, OP_SET_TX, 0x00, 0x00, 0x00);     // no timeout
    return check_status(r);
}

sx1262_status_t sx1262_transmit_cw(sx1262_t *r) {
    if (!r->configured) return SX1262_ERR_STATE;
    COMMAND(r, OP_SET_STANDBY, STANDBY_RC);
    rf_switch(r, SX1262_RF_OFF);
    TRY(clear_irq(r, IRQ_ALL));
    rf_switch(r, SX1262_RF_TX);
    TRY(command(r, OP_SET_TX_CONTINUOUS_WAVE, NULL, 0));
    return check_status(r);
}

sx1262_status_t sx1262_standby(sx1262_t *r) {
    if (!r->initialised) return SX1262_ERR_STATE;
    COMMAND(r, OP_SET_STANDBY, STANDBY_RC);
    rf_switch(r, SX1262_RF_OFF);
    return SX1262_OK;
}

sx1262_status_t sx1262_poll(sx1262_t *r, sx1262_event_t *ev) {
    memset(ev, 0, sizeof(*ev));
    if (!r->initialised) return SX1262_ERR_STATE;
    if (r->hal->dio1 && !r->hal->dio1(r->hal_ctx)) return SX1262_OK;

    uint16_t irq;
    TRY(get_irq(r, &irq));
    if (irq & IRQ_TX_DONE) {
        TRY(clear_irq(r, IRQ_ALL));
        rf_switch(r, SX1262_RF_OFF);
        ev->type = SX1262_EVENT_TX_DONE;
    } else if (irq & IRQ_RX_DONE) {
        const uint16_t rx_flags = IRQ_RX_DONE | IRQ_PREAMBLE_DETECTED | IRQ_HEADER_VALID
                                | IRQ_HEADER_ERR | IRQ_CRC_ERR;
        r->preamble_seen = false;
        if (irq & (IRQ_CRC_ERR | IRQ_HEADER_ERR)) {
            TRY(clear_irq(r, rx_flags));
            ev->type = SX1262_EVENT_RX_ERROR;
            return SX1262_OK;
        }
        uint8_t buf_status[2], pkt_status[3];
        TRY(query(r, OP_GET_RX_BUFFER_STATUS, NULL, buf_status, 2));
        TRY(query(r, OP_GET_PACKET_STATUS, NULL, pkt_status, 3));
        const uint8_t len = buf_status[0];
        if (len) TRY(read_buffer(r, buf_status[1], r->rx_buf, len));
        TRY(clear_irq(r, rx_flags));
        ev->type = len ? SX1262_EVENT_RX : SX1262_EVENT_RX_ERROR;
        ev->data = r->rx_buf;
        ev->len = len;
        ev->rssi_dbm = (int16_t)(-(int16_t)pkt_status[0] / 2);
        ev->snr_quarter_db = (int8_t)pkt_status[1];
    } else if (irq & IRQ_HEADER_ERR) {
        r->preamble_seen = false;
        TRY(clear_irq(r, IRQ_HEADER_ERR | IRQ_PREAMBLE_DETECTED | IRQ_HEADER_VALID));
        ev->type = SX1262_EVENT_RX_ERROR;
    } else if (irq & IRQ_TIMEOUT) {
        TRY(clear_irq(r, IRQ_TIMEOUT));
    }
    return SX1262_OK;
}

bool sx1262_channel_busy(sx1262_t *r, uint32_t now_ms) {
    uint16_t irq;
    if (!r->configured || get_irq(r, &irq) != SX1262_OK) return false;
    if (irq & IRQ_HEADER_VALID) return true;
    if (!(irq & IRQ_PREAMBLE_DETECTED)) {
        r->preamble_seen = false;
        return false;
    }
    if (!r->preamble_seen) {
        r->preamble_seen = true;
        r->preamble_seen_ms = now_ms;
        return true;
    }
    if (now_ms - r->preamble_seen_ms > r->preamble_header_ms) {
        // No header followed: noise that looked like a preamble.
        r->preamble_seen = false;
        (void)clear_irq(r, IRQ_PREAMBLE_DETECTED);
        return false;
    }
    return true;
}

int16_t sx1262_rssi(sx1262_t *r) {
    uint8_t raw = 0;
    if (!r->initialised || query(r, OP_GET_RSSI_INST, NULL, &raw, 1) != SX1262_OK) return 0;
    return (int16_t)(-(int16_t)raw / 2);
}

uint8_t sx1262_random(sx1262_t *r) {
    uint8_t b[4] = { 0 };
    if (r->initialised) (void)read_register(r, REG_RANDOM_NUMBER, b, 4);
    return (uint8_t)(b[0] ^ b[1] ^ b[2] ^ b[3]);
}

const char *sx1262_status_to_string(sx1262_status_t status) {
    switch (status) {
        case SX1262_OK: return "ok";
        case SX1262_ERR_BUSY_TIMEOUT: return "busy timeout";
        case SX1262_ERR_NOT_FOUND: return "chip not found";
        case SX1262_ERR_COMMAND: return "command failed";
        case SX1262_ERR_DEVICE: return "device error";
        case SX1262_ERR_PARAM: return "bad parameter";
        case SX1262_ERR_STATE: return "wrong state";
    }
    return "?";
}

sx1262_status_t sx1262_get_status(sx1262_t *r, uint8_t *status) {
    if (!r->hal) return SX1262_ERR_STATE;
    return query(r, OP_GET_STATUS, status, NULL, 0);
}

sx1262_status_t sx1262_get_irq(sx1262_t *r, uint16_t *irq) {
    if (!r->hal) return SX1262_ERR_STATE;
    return get_irq(r, irq);
}

sx1262_status_t sx1262_get_device_errors(sx1262_t *r, uint16_t *errors) {
    if (!r->hal) return SX1262_ERR_STATE;
    uint8_t b[2];
    TRY(query(r, OP_GET_DEVICE_ERRORS, NULL, b, 2));
    *errors = (uint16_t)((b[0] << 8) | b[1]);
    return SX1262_OK;
}
