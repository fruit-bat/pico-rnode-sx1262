// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
#include "pico-rnode-sx1262.h"

#include <string.h>

void pico_rnode_sx1262_init(pico_rnode_sx1262_t *a, sx1262_t *const *chips, uint8_t count) {
    memset(a, 0, sizeof(*a));
    if (count > PICO_RNODE_MAX_INTERFACES) count = PICO_RNODE_MAX_INTERFACES;
    a->count = count;
    for (uint8_t i = 0; i < count; i++) a->radios[i].chip = chips[i];
}

void pico_rnode_sx1262_attach(pico_rnode_sx1262_t *a, pico_rnode_device_t *device) {
    a->device = device;
}

#define A ((pico_rnode_sx1262_t *)ctx)

static pico_rnode_sx1262_radio_t *radio_of(void *ctx, uint8_t ifc) {
    return ifc < A->count ? &A->radios[ifc] : NULL;
}

static bool ok(pico_rnode_sx1262_t *a, sx1262_status_t st) {
    if (st != SX1262_OK) {
        a->chip_errors++;
        a->last_error = st;
    }
    return st == SX1262_OK;
}

/* What the SX1262 can do, as the RNode firmware applies it. */
static void adjust(void *ctx, uint8_t ifc, pico_rnode_radio_config_t *c) {
    (void)ctx; (void)ifc;
    if (c->bandwidth_hz) c->bandwidth_hz = sx1262_bandwidth(c->bandwidth_hz);
    if (c->txpower_dbm > 22) c->txpower_dbm = 22;
    if (c->txpower_dbm < -9) c->txpower_dbm = -9;
    if (c->spreading_factor && c->spreading_factor < 5) c->spreading_factor = 5;
    if (c->spreading_factor > 12) c->spreading_factor = 12;
    if (c->coding_rate && c->coding_rate < 5) c->coding_rate = 5;
    if (c->coding_rate > 8) c->coding_rate = 8;
}

static bool start(void *ctx, uint8_t ifc, const pico_rnode_radio_config_t *c) {
    pico_rnode_sx1262_radio_t *r = radio_of(ctx, ifc);
    if (!r) return false;
    const sx1262_lora_config_t lora = {
        .frequency_hz = c->frequency_hz,
        .bandwidth_hz = c->bandwidth_hz,
        .spreading_factor = c->spreading_factor,
        .coding_rate = c->coding_rate,
        .txpower_dbm = c->txpower_dbm,
        .preamble_symbols = c->preamble_symbols,
        .low_data_rate = c->low_data_rate,
        .sync_word = SX1262_SYNC_WORD_PRIVATE,
        .crc = true,
        .invert_iq = false,
    };
    r->on = false;
    r->transmitting = false;     // a transmission in progress is abandoned
    r->cfg = *c;
    if (!ok(A, sx1262_configure(r->chip, &lora)) || !ok(A, sx1262_receive(r->chip))) return false;
    r->on = true;
    return true;
}

static void stop(void *ctx, uint8_t ifc) {
    pico_rnode_sx1262_radio_t *r = radio_of(ctx, ifc);
    if (!r) return;
    r->on = false;
    r->transmitting = false;
    (void)ok(A, sx1262_standby(r->chip));
}

static bool transmit(void *ctx, uint8_t ifc, const uint8_t *data, size_t len) {
    pico_rnode_sx1262_radio_t *r = radio_of(ctx, ifc);
    if (!r || !r->on || r->transmitting) return false;
    if (!ok(A, sx1262_transmit(r->chip, data, len))) {
        (void)sx1262_receive(r->chip);
        return false;
    }
    r->transmitting = true;
    // now_ms is from the last service() call, which may be a while ago if
    // the main loop was held up; the timeout starts at the next one instead.
    r->tx_clock_started = false;
    r->tx_started_ms = A->now_ms;
    r->tx_limit_ms = 2u * (pico_rnode_lora_airtime_us(&r->cfg, len) / 1000u) + PICO_RNODE_SX1262_TX_MARGIN_MS;
    return true;
}

static bool channel_busy(void *ctx, uint8_t ifc) {
    pico_rnode_sx1262_radio_t *r = radio_of(ctx, ifc);
    return r && r->on && !r->transmitting && sx1262_channel_busy(r->chip, A->now_ms);
}

static int16_t current_rssi(void *ctx, uint8_t ifc) {
    pico_rnode_sx1262_radio_t *r = radio_of(ctx, ifc);
    if (!r || !r->on || r->transmitting) return -PICO_RNODE_RSSI_OFFSET;
    return sx1262_rssi(r->chip);
}

static uint8_t random_byte(void *ctx) {
    return A->count ? sx1262_random(A->radios[0].chip) : 0;
}

#undef A

const pico_rnode_radio_ops_t pico_rnode_sx1262_radio_ops = {
    .adjust = adjust,
    .start = start,
    .stop = stop,
    .transmit = transmit,
    .channel_busy = channel_busy,
    .current_rssi = current_rssi,
    .random = random_byte,
    .reset = NULL,          // rebooting is the application's business
};

void pico_rnode_sx1262_service(pico_rnode_sx1262_t *a, uint32_t now_ms) {
    a->now_ms = now_ms;
    for (uint8_t i = 0; i < a->count; i++) {
        pico_rnode_sx1262_radio_t *r = &a->radios[i];
        if (!r->on) continue;

        sx1262_event_t ev;
        if (!ok(a, sx1262_poll(r->chip, &ev))) continue;
        switch (ev.type) {
            case SX1262_EVENT_RX:
                if (a->device) {
                    pico_rnode_device_received(a->device, i, ev.data, ev.len, ev.rssi_dbm, ev.snr_quarter_db);
                }
                break;
            case SX1262_EVENT_RX_ERROR:
                a->rx_errors++;
                break;
            case SX1262_EVENT_TX_DONE:
                if (r->transmitting) {
                    r->transmitting = false;
                    (void)ok(a, sx1262_receive(r->chip));
                    if (a->device) pico_rnode_device_tx_done(a->device, i);
                }
                break;
            case SX1262_EVENT_NONE:
                break;
        }

        if (r->transmitting && !r->tx_clock_started) {
            r->tx_clock_started = true;
            r->tx_started_ms = now_ms;
        }
        if (r->transmitting && now_ms - r->tx_started_ms > r->tx_limit_ms) {
            // The chip never said it finished. Get it listening again and
            // tell the device, which reports it to the host.
            r->transmitting = false;
            a->tx_timeouts++;
            (void)ok(a, sx1262_standby(r->chip));
            (void)ok(a, sx1262_receive(r->chip));
            if (a->device) pico_rnode_device_tx_failed(a->device, i);
        }
    }
}
