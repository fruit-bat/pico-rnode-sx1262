// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
#include "sx1262_sim.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void logf_(sx1262_sim_t *s, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(s->log + s->log_len, sizeof(s->log) - s->log_len, fmt, ap);
    va_end(ap);
    if (n > 0) s->log_len += (size_t)n;
    if (s->log_len < sizeof(s->log) - 1) s->log[s->log_len++] = '\n';
    s->log[s->log_len] = 0;
}

void sx1262_sim_clear_log(sx1262_sim_t *s) {
    s->log_len = 0;
    s->log[0] = 0;
}

void sx1262_sim_init(sx1262_sim_t *s) {
    memset(s, 0, sizeof(*s));
    s->regs[0x0740] = 0x14;        // LoRa sync word after reset
    s->regs[0x0741] = 0x24;
    s->regs[0x0736] = 0x0D;        // IQ polarity
    s->regs[0x0889] = 0x00;
    s->regs[0x08D8] = 0xC8;        // TX clamp
    s->regs[0x08AC] = 0x94;        // RX gain (power saving)
    s->regs[0x08E7] = 0x18;        // OCP
    s->regs[0x0819] = 0x12; s->regs[0x081A] = 0x34; s->regs[0x081B] = 0x56; s->regs[0x081C] = 0x79;
    s->mode = SIM_MODE_STBY_RC;
    s->device_errors = 0x0020;     // XOSC_START_ERR: started without its TCXO
}

static void hex(char *out, const uint8_t *b, size_t n) {
    out[0] = 0;
    for (size_t i = 0; i < n; i++) sprintf(out + (i ? 3 * i - 1 : 0), "%s%02X", i ? " " : "", b[i]);
}

static const char *name(uint8_t op) {
    switch (op) {
        case 0x80: return "SetStandby";
        case 0x82: return "SetRx";
        case 0x83: return "SetTx";
        case 0xD1: return "SetTxContinuousWave";
        case 0x96: return "SetRegulatorMode";
        case 0x89: return "Calibrate";
        case 0x98: return "CalibrateImage";
        case 0x95: return "SetPaConfig";
        case 0x93: return "SetRxTxFallbackMode";
        case 0x08: return "SetDioIrqParams";
        case 0x02: return "ClearIrqStatus";
        case 0x9D: return "SetDIO2AsRfSwitchCtrl";
        case 0x97: return "SetDIO3AsTCXOCtrl";
        case 0x86: return "SetRfFrequency";
        case 0x8A: return "SetPacketType";
        case 0x8E: return "SetTxParams";
        case 0x8B: return "SetModulationParams";
        case 0x8C: return "SetPacketParams";
        case 0x8F: return "SetBufferBaseAddress";
        case 0x07: return "ClearDeviceErrors";
    }
    return NULL;
}

static uint8_t status_byte(const sx1262_sim_t *s) {
    return (uint8_t)((s->mode << 4) | (s->cmd_status << 1));
}

#define S ((sx1262_sim_t *)ctx)

static void spi_transfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len) {
    sx1262_sim_t *s = S;
    s->transfers++;
    uint8_t out[300];
    memset(out, s->absent ? 0x00 : status_byte(s), len);
    // The byte returned during the opcode is RFU; a real SX1262 gives 0xAA
    // there (seen on a Core1262-868M HF), which looks like a failed command.
    if (!s->absent) out[0] = 0xAA;
    if (s->absent || s->in_reset || len == 0) {
        if (rx) memcpy(rx, out, len);
        return;
    }
    const uint8_t op = tx[0];
    char h[3 * 300];
    s->cmd_status = 0;
    if (op == s->reject_opcode && op) {
        s->cmd_status = 5;
        logf_(s, "REJECTED %02X", op);
    } else switch (op) {
        case 0x0D: {   // WriteRegister
            uint16_t a = (uint16_t)(tx[1] << 8 | tx[2]);
            for (size_t i = 3; i < len; i++) s->regs[(a + i - 3) & 0xFFF] = tx[i];
            hex(h, tx + 3, len - 3);
            logf_(s, "WriteRegister %04X: %s", a, h);
            break;
        }
        case 0x1D: {   // ReadRegister
            uint16_t a = (uint16_t)(tx[1] << 8 | tx[2]);
            for (size_t i = 4; i < len; i++) out[i] = s->regs[(a + i - 4) & 0xFFF];
            break;
        }
        case 0x0E:     // WriteBuffer
            for (size_t i = 2; i < len; i++) s->buffer[(uint8_t)(tx[1] + i - 2)] = tx[i];
            logf_(s, "WriteBuffer %02X: %zu bytes", tx[1], len - 2);
            break;
        case 0x1E:     // ReadBuffer
            for (size_t i = 3; i < len; i++) out[i] = s->buffer[(uint8_t)(tx[1] + i - 3)];
            break;
        case 0x12:     // GetIrqStatus
            out[2] = (uint8_t)(s->irq >> 8);
            out[3] = (uint8_t)s->irq;
            break;
        case 0x13: out[2] = s->rx_len; out[3] = s->rx_start; break;
        case 0x14: out[2] = s->rssi_pkt; out[3] = (uint8_t)s->snr_pkt; out[4] = s->rssi_pkt; break;
        case 0x15: out[2] = s->rssi_inst; break;
        case 0x17: out[2] = (uint8_t)(s->device_errors >> 8); out[3] = (uint8_t)s->device_errors; break;
        case 0xC0: break;
        default: {
            const char *n = name(op);
            hex(h, tx + 1, len - 1);
            if (!n) {
                s->cmd_status = 4;
                logf_(s, "UNKNOWN %02X %s", op, h);
                break;
            }
            logf_(s, "%s %s", n, h);
            switch (op) {
                case 0x80: s->mode = tx[1] ? SIM_MODE_STBY_XOSC : SIM_MODE_STBY_RC; break;
                case 0x82: s->mode = SIM_MODE_RX; break;
                case 0xD1: s->mode = SIM_MODE_TX; break;
                case 0x83:
                    s->mode = SIM_MODE_TX;
                    s->tx_len = s->packet_params[3];
                    memcpy(s->tx_frame, s->buffer, s->tx_len);
                    s->tx_count++;
                    break;
                case 0x02: s->irq &= (uint16_t)~(tx[1] << 8 | tx[2]); break;
                case 0x08:
                    s->irq_mask = (uint16_t)(tx[1] << 8 | tx[2]);
                    s->dio1_mask = (uint16_t)(tx[3] << 8 | tx[4]);
                    break;
                case 0x07: s->device_errors = 0; break;
                case 0x89: s->device_errors |= s->calibration_errors; break;
                case 0x8C:
                    memcpy(s->packet_params, tx + 1, 6);
                    s->regs[0x0736] &= (uint8_t)~0x04;   // what datasheet 15.4 works around
                    break;
                case 0x8B: memcpy(s->modulation, tx + 1, 4); break;
            }
        }
    }
    if (rx) memcpy(rx, out, len);
}

static bool busy(void *ctx) { return S->busy_stuck || S->in_reset; }

static void reset(void *ctx, bool in_reset) {
    if (in_reset && !S->in_reset) logf_(S, "Reset");
    if (!in_reset && S->in_reset) {
        // Registers back to their reset values; the log and faults stay.
        sx1262_sim_t keep = *S;
        sx1262_sim_init(S);
        memcpy(S->log, keep.log, sizeof(S->log));
        S->log_len = keep.log_len;
        S->absent = keep.absent;
        S->busy_stuck = keep.busy_stuck;
        S->calibration_errors = keep.calibration_errors;
        S->reject_opcode = keep.reject_opcode;
        S->crystal = keep.crystal;
        S->cmd_status = 5;           // a real chip reports a failure until its first command
        if (S->crystal) S->device_errors = 0;
    }
    S->in_reset = in_reset;
}

static void delay_us(void *ctx, uint32_t us) { (void)ctx; (void)us; }

static void rf_switch(void *ctx, sx1262_rf_mode_t mode) {
    if (mode != S->rf) logf_(S, "RF %s", mode == SX1262_RF_RX ? "rx" : mode == SX1262_RF_TX ? "tx" : "off");
    S->rf = mode;
}

static bool dio1(void *ctx) { return (S->irq & S->dio1_mask) != 0; }

#undef S

const sx1262_hal_t sx1262_sim_hal = {
    .spi_transfer = spi_transfer,
    .busy = busy,
    .reset = reset,
    .delay_us = delay_us,
    .rf_switch = rf_switch,
    .dio1 = dio1,
};

static void raise_irq(sx1262_sim_t *s, uint16_t bits) {
    s->irq |= bits & s->irq_mask;
}

void sx1262_sim_rx(sx1262_sim_t *s, const uint8_t *data, size_t len, uint8_t rssi_raw, int8_t snr_raw) {
    if (s->mode != SIM_MODE_RX) return;
    s->rx_start = 0x80;            // not 0, so the driver must use the pointer
    for (size_t i = 0; i < len; i++) s->buffer[(uint8_t)(s->rx_start + i)] = data[i];
    s->rx_len = (uint8_t)len;
    s->rssi_pkt = rssi_raw;
    s->snr_pkt = (uint8_t)snr_raw;
    raise_irq(s, 0x0004 | 0x0010 | 0x0002);
}

void sx1262_sim_rx_crc_error(sx1262_sim_t *s) {
    if (s->mode != SIM_MODE_RX) return;
    raise_irq(s, 0x0004 | 0x0010 | 0x0002 | 0x0040);
}

void sx1262_sim_preamble(sx1262_sim_t *s, bool header) {
    if (s->mode != SIM_MODE_RX) return;
    raise_irq(s, header ? 0x0014 : 0x0004);
}

void sx1262_sim_tx_done(sx1262_sim_t *s) {
    if (s->mode != SIM_MODE_TX) return;
    s->mode = SIM_MODE_STBY_XOSC;  // the fallback mode
    raise_irq(s, 0x0001);
}
