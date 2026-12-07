// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
//
// SX1262 bring-up test for a Pico with a Waveshare Core1262-868M HF.
//
// Uses the same settings as the RadioLib sketches in pico-radiolib-core1262-hf
// (868.2 MHz, 125 kHz, SF8, CR 4/5, sync word 0x12, 7 dBm, 18 symbol
// preamble, CRC on), so it talks to them both ways:
//
//   sx1262-ping    sends a packet every PING_INTERVAL_MS and prints what it hears
//   sx1262-listen  only prints what it hears
//
// 868.0-868.6 MHz allows a 1% duty cycle. A ping takes about 130 ms on air, so
// the default 30 s interval is about 0.4%, and the next ping is never sooner
// than 100 times the last one's airtime, whatever PING_INTERVAL_MS says.
//
// Output goes to USB serial.

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "sx1262-pico.h"
#include "sx1262.h"

#ifndef PING_INTERVAL_MS
#define PING_INTERVAL_MS 30000u      // 0: listen only
#endif
#define DUTY_CYCLE_LIMIT 100u        // airtime x 100: 1%
#ifndef PING_TXPOWER_DBM
#define PING_TXPOWER_DBM 7           // -9 .. 22
#endif

static const sx1262_lora_config_t lora = {
    .frequency_hz = 868200000,
    .bandwidth_hz = 125000,
    .spreading_factor = 8,
    .coding_rate = 5,
    .txpower_dbm = PING_TXPOWER_DBM,
    .preamble_symbols = 18,
    .low_data_rate = false,          // only for symbols over 16 ms
    .sync_word = SX1262_SYNC_WORD_PRIVATE,
    .crc = true,
    .invert_iq = false,
};

static sx1262_pico_t board;
static sx1262_t radio;

#ifdef PING_TRACE
/* Print every SPI transaction (for bring-up). */
static void trace_transfer(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len) {
    sx1262_pico_hal.spi_transfer(ctx, tx, rx, len);
    printf("  spi");
    for (size_t i = 0; i < len && i < 12; i++) printf(" %02X", tx[i]);
    printf(len > 12 ? " ... ->" : " ->");
    for (size_t i = 0; i < len && i < 12; i++) printf(" %02X", rx ? rx[i] : 0);
    printf("\n");
}
static void trace_reset(void *ctx, bool in_reset) {
    printf("  reset %d\n", in_reset);
    sx1262_pico_hal.reset(ctx, in_reset);
}
static sx1262_hal_t hal;
#define HAL (&hal)
#else
#define HAL (&sx1262_pico_hal)
#endif

static void print_packet(const sx1262_event_t *ev) {
    printf("[SX1262] Received %u bytes, RSSI %d dBm, SNR %d.%02d dB\n", (unsigned)ev->len, ev->rssi_dbm,
           ev->snr_quarter_db / 4, (ev->snr_quarter_db < 0 ? -ev->snr_quarter_db : ev->snr_quarter_db) % 4 * 25);
    printf("[SX1262] HEX: ");
    for (size_t i = 0; i < ev->len; i++) printf("%02X ", ev->data[i]);
    printf("\n[SX1262] ASCII: ");
    for (size_t i = 0; i < ev->len; i++) putchar(ev->data[i] >= 32 && ev->data[i] <= 126 ? ev->data[i] : '.');
    printf("\n");
}

static bool check(const char *what, sx1262_status_t st) {
    if (st != SX1262_OK) {
        printf("[SX1262] %s failed: %s", what, sx1262_status_to_string(st));
        if (st == SX1262_ERR_DEVICE) printf(" (device errors 0x%04X)", radio.device_errors);
        if (st == SX1262_ERR_COMMAND) {
            printf(" (opcode 0x%02X, status 0x%02X)", radio.failed_opcode, radio.failed_status);
        }
        printf("\n");
    }
    return st == SX1262_OK;
}

int main(void) {
    stdio_init_all();
    // Wait (up to 10 s) for the serial port to be opened, so nothing is lost.
    for (int i = 0; i < 100 && !stdio_usb_connected(); i++) sleep_ms(100);
    sleep_ms(200);

#ifdef PING_TRACE
    hal = sx1262_pico_hal;
    hal.spi_transfer = trace_transfer;
    hal.reset = trace_reset;
#endif
    static const sx1262_pico_config_t pins = SX1262_PICO_CORE1262_HF;
    sx1262_pico_init(&board, &pins);
    const sx1262_chip_config_t chip = SX1262_CORE1262_HF_CHIP;
    for (;;) {
        printf("[SX1262] Initialising ...\n");
        if (check("init", sx1262_init(&radio, HAL, &board, &chip))
            && check("configure", sx1262_configure(&radio, &lora))
            && check("receive", sx1262_receive(&radio))) {
            break;
        }
        sleep_ms(5000);              // try again, so the error can be seen
    }
    printf("[SX1262] Listening on %.1f MHz, TX power %d dBm\n", lora.frequency_hz / 1e6, lora.txpower_dbm);

    uint32_t count = 0;
    uint32_t next_ping = to_ms_since_boot(get_absolute_time()) + 1000;
    uint32_t tx_started = 0;
    bool transmitting = false;

    for (;;) {
        const uint32_t now = to_ms_since_boot(get_absolute_time());
        sx1262_event_t ev;
        if (!check("poll", sx1262_poll(&radio, &ev))) {
            sleep_ms(1000);
            continue;
        }
        switch (ev.type) {
            case SX1262_EVENT_RX:
                print_packet(&ev);
                break;
            case SX1262_EVENT_RX_ERROR:
                printf("[SX1262] CRC or header error\n");
                break;
            case SX1262_EVENT_TX_DONE:
                printf("[SX1262] Sent in %lu ms\n", (unsigned long)(now - tx_started));
                transmitting = false;
                {   // keep within the duty cycle limit
                    const uint32_t earliest = tx_started + DUTY_CYCLE_LIMIT * (now - tx_started);
                    if ((int32_t)(earliest - next_ping) > 0) next_ping = earliest;
                }
                check("receive", sx1262_receive(&radio));
                break;
            case SX1262_EVENT_NONE:
                break;
        }

        if (PING_INTERVAL_MS && !transmitting && (int32_t)(now - next_ping) >= 0) {
            if (sx1262_channel_busy(&radio, now)) continue;     // let it finish
            char msg[64];
            const int n = snprintf(msg, sizeof(msg), "pico-rnode-sx1262 ping %lu", (unsigned long)++count);
            printf("[SX1262] Sending \"%s\" ...\n", msg);
            if (check("transmit", sx1262_transmit(&radio, (const uint8_t *)msg, (size_t)n))) {
                transmitting = true;
                tx_started = now;
            } else {
                check("receive", sx1262_receive(&radio));
            }
            // Up to 2 s of jitter, so two pinging boards drift apart.
            next_ping = now + PING_INTERVAL_MS + 8u * sx1262_random(&radio);
        }
        if (transmitting && now - tx_started > 5000) {
            printf("[SX1262] Transmission did not finish\n");
            transmitting = false;
            check("standby", sx1262_standby(&radio));
            check("receive", sx1262_receive(&radio));
        }
    }
}
