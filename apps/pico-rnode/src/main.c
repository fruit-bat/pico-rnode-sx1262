// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
//
// RNode firmware for a Raspberry Pi Pico with an SX1262 (Waveshare
// Core1262-868M HF), for use with Reticulum as an RNodeInterface.
//
//   USB serial "RNode" -> KISS -> command decoder -> pico_rnode_device -> SX1262
//   USB serial "RNode" <- KISS <- report encoder  <- pico_rnode_device <- SX1262
//
// It identifies as firmware 1.74 on an AVR/ATmega2560 RNode, which every
// Reticulum version accepts. PICO_RNODE_RADIOS (1 or 2) sets how many
// Core1262 modules it drives: the first on SPI0, the second on SPI1 (see
// sx1262-pico.h). With PICO_RNODE_MULTI it speaks the multi-interface
// protocol (Reticulum's RNodeMultiInterface); two radios need it.
//
// A second USB serial port, "RNode log", carries debug text; the first
// carries KISS frames only. In a build with PICO_RNODE_TEST_COMMANDS, "cw MS"
// typed on the log port transmits an unmodulated carrier for MS milliseconds
// (at most 5000) at the radio's frequency and power, as interference for
// another RNode; other builds ignore what is typed there.
// Opening either at 1200 baud reboots into BOOTSEL,
// for reflashing.
//
// The RNode EEPROM (device information from rnodeconf --rom, and the radio
// settings for TNC mode) is kept in the last but one 4 KB sector of flash.

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "hardware/flash.h"
#include "pico/flash.h"
#include "pico/bootrom.h"
#include "pico/stdlib.h"
#include "tusb.h"

#include "pico-kiss-protocol.h"
#include "pico-rnode-cmd-decoder.h"
#include "pico-rnode-device.h"
#include "pico-rnode-kiss.h"
#include "pico-rnode-report-encoder.h"
#include "pico-rnode-sx1262.h"
#include "sx1262-pico.h"

#define PORT_RNODE 0
#define PORT_LOG 1

#define RADIO_RETRY_MS 5000u      /* retry a chip that would not start */
#define STATS_LOG_MS 60000u
#define LED_RX_MS 50u
#define CW_MAX_MS 5000u

#ifndef PICO_RNODE_RADIOS
#define PICO_RNODE_RADIOS 1
#endif
#ifndef PICO_RNODE_MULTI
#define PICO_RNODE_MULTI 0
#endif
#if PICO_RNODE_RADIOS < 1 || PICO_RNODE_RADIOS > 2
#error "PICO_RNODE_RADIOS must be 1 or 2"
#endif
#if PICO_RNODE_RADIOS > 1 && !PICO_RNODE_MULTI
#error "more than one radio needs PICO_RNODE_MULTI"
#endif
#define RADIOS PICO_RNODE_RADIOS

static const pico_rnode_device_info_t info = {
    .fw_major = 1,
    .fw_minor = 74,
    .platform = PICO_RNODE_PLATFORM_AVR,
    .mcu = PICO_RNODE_MCU_2560,
    .board = 0,
    .interface_count = RADIOS,
    .radio_type = { PICO_RNODE_RADIO_SX1262, PICO_RNODE_RADIO_SX1262 },
};

static sx1262_pico_t board[RADIOS];
static const sx1262_pico_config_t pins[2] = { SX1262_PICO_CORE1262_HF, SX1262_PICO_CORE1262_HF_SPI1 };
static sx1262_t chip[RADIOS];
static bool chip_ok[RADIOS];
static sx1262_status_t chip_status[RADIOS];   /* last init result, to log changes only */
static pico_rnode_sx1262_t radios;
static pico_rnode_radio_ops_t radio_ops;
static pico_rnode_device_t device;

static pico_kiss_proto_encoder_t kiss_out;
static pico_rnode_report_encoder_t reports;
static pico_rnode_host_ops_t report_ops;
static pico_rnode_cmd_decoder_t commands;
static pico_kiss_proto_decoder_t kiss_in;

static uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

/* ---- Debug log: a ring buffer, sent to the log port while it is open ------------ */

static char log_ring[8192];
static size_t log_head, log_used;

static void log_put(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        log_ring[(log_head + log_used) % sizeof(log_ring)] = s[i];
        if (log_used < sizeof(log_ring)) log_used++;
        else log_head = (log_head + 1) % sizeof(log_ring);   // oldest lost
    }
}

static void __attribute__((format(printf, 1, 2))) dlog(const char *fmt, ...) {
    char line[200];
    const uint32_t t = now_ms();
    int n = snprintf(line, sizeof(line), "%5lu.%03lu ", (unsigned long)(t / 1000), (unsigned long)(t % 1000));
    va_list ap;
    va_start(ap, fmt);
    n += vsnprintf(line + n, sizeof(line) - (size_t)n - 2, fmt, ap);
    va_end(ap);
    if (n > (int)sizeof(line) - 2) n = (int)sizeof(line) - 2;
    line[n++] = '\r';
    line[n++] = '\n';
    log_put(line, (size_t)n);
}

static void log_flush(void) {
    if (!tud_cdc_n_connected(PORT_LOG)) return;
    while (log_used) {
        const size_t room = tud_cdc_n_write_available(PORT_LOG);
        if (!room) break;
        size_t n = log_used;
        if (n > sizeof(log_ring) - log_head) n = sizeof(log_ring) - log_head;   // up to the wrap
        if (n > room) n = room;
        tud_cdc_n_write(PORT_LOG, log_ring + log_head, (uint32_t)n);
        log_head = (log_head + n) % sizeof(log_ring);
        log_used -= n;
    }
    tud_cdc_n_write_flush(PORT_LOG);
}

/* ---- RNode serial port ----------------------------------------------------------- */

static uint8_t out_buf[4096];
static size_t out_len, out_pos;
static uint32_t out_dropped;

static void out_byte(void *data, uint8_t byte) {
    (void)data;
    if (out_len < sizeof(out_buf)) out_buf[out_len++] = byte;
    else out_dropped++;
}

/* Send what the device reported, as fast as the host takes it. With no host
 * listening it is dropped, as a real RNode's serial output would be. */
static void out_flush(void) {
    if (!tud_cdc_n_connected(PORT_RNODE)) {
        out_len = out_pos = 0;
        return;
    }
    if (out_pos < out_len) {
        out_pos += tud_cdc_n_write(PORT_RNODE, out_buf + out_pos, (uint32_t)(out_len - out_pos));
        tud_cdc_n_write_flush(PORT_RNODE);
    }
    if (out_pos == out_len) out_len = out_pos = 0;
}

static bool reset_pending;   /* CMD_RESET seen: restart before reading more */

static void read_host(void) {
    uint8_t buf[64];
    while (!reset_pending && tud_cdc_n_available(PORT_RNODE)) {
        const uint32_t n = tud_cdc_n_read(PORT_RNODE, buf, sizeof(buf));
        // Bytes after a reset command are lost, as they would be on a real RNode.
        for (uint32_t i = 0; i < n && !reset_pending; i++) pico_kiss_proto_decoder_put(&kiss_in, buf[i]);
    }
}

/* Opening a port at 1200 baud reboots into BOOTSEL. */
void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *coding) {
    (void)itf;
    if (coding->bit_rate == 1200) rom_reset_usb_boot_extra(-1, 0, false);
}

void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts) {
    (void)rts;
    dlog("%s port %s", itf == PORT_RNODE ? "RNode" : "log", dtr ? "opened" : "closed");
}

/* ---- Radio, with logging ---------------------------------------------------------- */

static void log_chip(uint8_t i, const char *why) {
    uint8_t status = 0;
    uint16_t irq = 0, errors = 0;
    const sx1262_status_t s1 = sx1262_get_status(&chip[i], &status);
    const sx1262_status_t s2 = sx1262_get_irq(&chip[i], &irq);
    const sx1262_status_t s3 = sx1262_get_device_errors(&chip[i], &errors);
    dlog("%s: radio %u chip status 0x%02X (mode %u, cmd %u) irq 0x%04X device errors 0x%04X busy %d dio1 %d [%s/%s/%s]",
         why, i, status, (status >> 4) & 7, (status >> 1) & 7, irq, errors,
         gpio_get((uint)pins[i].busy), gpio_get((uint)pins[i].dio1),
         sx1262_status_to_string(s1), sx1262_status_to_string(s2), sx1262_status_to_string(s3));
}

/* Start chip i. A failure is logged when it first happens, not at every retry,
 * so a module that is not fitted does not fill the log. */
static void init_chip(uint8_t i, bool log_always) {
    const sx1262_chip_config_t cfg = SX1262_CORE1262_HF_CHIP;
    const sx1262_status_t st = sx1262_init(&chip[i], &sx1262_pico_hal, &board[i], &cfg);
    chip_ok[i] = st == SX1262_OK;
    if (chip_ok[i]) dlog("radio %u: SX1262 ready", i);
    else if (log_always || st != chip_status[i]) {
        dlog("radio %u: SX1262 init failed: %s (opcode 0x%02X status 0x%02X, device errors 0x%04X)%s", i,
             sx1262_status_to_string(st), chip[i].failed_opcode, chip[i].failed_status, chip[i].device_errors,
             st == SX1262_ERR_NOT_FOUND ? "; not fitted?" : "");
    }
    chip_status[i] = st;
}

static void init_chips(void) {
    for (uint8_t i = 0; i < RADIOS; i++) init_chip(i, true);
}

static bool log_start(void *ctx, uint8_t ifc, const pico_rnode_radio_config_t *c) {
    const bool ok = pico_rnode_sx1262_radio_ops.start(ctx, ifc, c);
    dlog("radio %u start %lu Hz bw %lu sf %u cr %u %d dBm pre %u ldro %d: %s", ifc,
         (unsigned long)c->frequency_hz, (unsigned long)c->bandwidth_hz, c->spreading_factor,
         c->coding_rate, c->txpower_dbm, c->preamble_symbols, c->low_data_rate, ok ? "ok" : "FAILED");
    if (!ok) {
        dlog("  last error %s, opcode 0x%02X status 0x%02X", sx1262_status_to_string(radios.last_error),
             chip[ifc].failed_opcode, chip[ifc].failed_status);
        if (chip_ok[ifc]) log_chip(ifc, "  after failed start");
        else dlog("  radio %u has no working chip", ifc);
    }
    return ok;
}

static void log_stop(void *ctx, uint8_t ifc) {
    dlog("radio %u stop", ifc);
    pico_rnode_sx1262_radio_ops.stop(ctx, ifc);
}

static bool tx_checked[RADIOS];

static bool log_transmit(void *ctx, uint8_t ifc, const uint8_t *data, size_t len) {
    const bool ok = pico_rnode_sx1262_radio_ops.transmit(ctx, ifc, data, len);
    dlog("radio %u tx %u bytes (header 0x%02X): %s, limit %lu ms", ifc, (unsigned)len, data[0],
         ok ? "started" : "FAILED", (unsigned long)radios.radios[ifc].tx_limit_ms);
    if (!ok) log_chip(ifc, "  after failed transmit");
    tx_checked[ifc] = false;
    return ok;
}

/* ---- EEPROM in flash ------------------------------------------------------------- */

/* The last but one sector of flash holds one page: a magic number, the EEPROM
 * image and a checksum. Erased flash, or a page that does not check out (power
 * lost while writing), reads as an erased EEPROM: all 0xFF.
 *
 * Not the last sector: RP2350 UF2 files carry a block for 0x10FFFF00 (the
 * RP2350-E10 workaround), which on a 4 MB flash lands on its last page, so
 * copying a UF2 to the board would erase the EEPROM. */
#define EEPROM_FLASH_OFFSET (PICO_FLASH_SIZE_BYTES - 2 * FLASH_SECTOR_SIZE)
#define EEPROM_MAGIC 0x45454E52u               /* "RNEE" */

typedef struct {
    uint32_t magic;
    uint8_t image[PICO_RNODE_EEPROM_SIZE];
    uint32_t checksum;
} eeprom_page_t;
_Static_assert(sizeof(eeprom_page_t) <= FLASH_PAGE_SIZE, "EEPROM page too big");

static uint32_t eeprom_checksum(const uint8_t *image) {
    uint32_t h = 2166136261u;                  /* FNV-1a */
    for (size_t i = 0; i < PICO_RNODE_EEPROM_SIZE; i++) h = (h ^ image[i]) * 16777619u;
    return h;
}

static const uint8_t *eeprom_stored(void) {
    const eeprom_page_t *p = (const eeprom_page_t *)(XIP_BASE + EEPROM_FLASH_OFFSET);
    if (p->magic != EEPROM_MAGIC || p->checksum != eeprom_checksum(p->image)) return NULL;
    return p->image;
}

static uint8_t eeprom_buf[FLASH_PAGE_SIZE] __attribute__((aligned(4)));

static void eeprom_program(void *param) {
    (void)param;
    flash_range_erase(EEPROM_FLASH_OFFSET, FLASH_SECTOR_SIZE);
    flash_range_program(EEPROM_FLASH_OFFSET, eeprom_buf, FLASH_PAGE_SIZE);
}

static void eeprom_save(void *ctx, const uint8_t *image, size_t len) {
    (void)ctx;
    const uint8_t *now = eeprom_stored();
    if (now && len == PICO_RNODE_EEPROM_SIZE && memcmp(now, image, len) == 0) {
        dlog("eeprom unchanged");
        return;
    }
    eeprom_page_t page;
    memset(&page, 0xFF, sizeof(page));
    page.magic = EEPROM_MAGIC;
    memcpy(page.image, image, len < sizeof(page.image) ? len : sizeof(page.image));
    page.checksum = eeprom_checksum(page.image);
    memset(eeprom_buf, 0xFF, sizeof(eeprom_buf));
    memcpy(eeprom_buf, &page, sizeof(page));
    const uint32_t t0 = time_us_32();
    const int rc = flash_safe_execute(eeprom_program, NULL, 100);
    const bool ok = rc == PICO_OK && eeprom_stored() && memcmp(eeprom_stored(), page.image, sizeof(page.image)) == 0;
    dlog("eeprom saved to flash in %lu us: %s (rc %d)", (unsigned long)(time_us_32() - t0),
         ok ? "ok" : "FAILED", rc);
}

/* At start-up, and when a chip that failed to start comes up later: in TNC
 * mode this starts the radio with the saved settings. */
static void eeprom_load(void) {
    const uint8_t *image = eeprom_stored();
    if (!image) {
        dlog("eeprom: none stored (blank)");
        return;
    }
    pico_rnode_device_load_eeprom(&device, image, PICO_RNODE_EEPROM_SIZE);
    dlog("eeprom loaded: %s, %s mode", image[PICO_RNODE_ROM_ADDR_INFO_LOCK] == PICO_RNODE_ROM_INFO_LOCK_BYTE ?
         "provisioned" : "not provisioned", pico_rnode_device_tnc_mode(&device) ? "TNC" : "host");
}

/* CMD_RESET from the host (rnodeconf sends it after writing the EEPROM, and
 * the firmware sends it to itself after a wipe). The device has stored its
 * EEPROM by now. The main loop restarts the radio and device, but not USB: on
 * an AVR RNode the USB serial chip stays up through a reset, and rnodeconf
 * goes on using the same port afterwards. */
static void request_reset(void *ctx) {
    (void)ctx;
    dlog("reset requested by host");
    reset_pending = true;
}

/* Reports to the host, with errors logged. */
static void log_error(void *ctx, uint8_t code) {
    dlog("error 0x%02X reported to host", code);
    pico_rnode_report_encoder_ops.error(ctx, code);
}

static void log_rx_end(void *ctx, uint8_t ifc, uint32_t len) {
    dlog("radio %u rx packet %lu bytes, rssi %d dBm snr %d/4 dB", ifc, (unsigned long)len,
         device.radios[ifc].last_rssi, device.radios[ifc].last_snr);
    pico_rnode_report_encoder_ops.rx_end(ctx, ifc, len);
}

/* Look at the chip once if a transmission runs well past its airtime, before
 * the adapter gives up on it. */
static void watch_tx(uint32_t now) {
    for (uint8_t i = 0; i < RADIOS; i++) {
        const pico_rnode_sx1262_radio_t *r = &radios.radios[i];
        if (!r->transmitting || tx_checked[i]) continue;
        const uint32_t expected = (r->tx_limit_ms - PICO_RNODE_SX1262_TX_MARGIN_MS) / 2;
        if (now - r->tx_started_ms > expected + 500) {
            tx_checked[i] = true;
            log_chip(i, "tx overdue");
        }
    }
}

/* ---- LED: on while transmitting, a flash for each packet received ---------------- */

static void led_update(uint32_t now) {
#ifdef PICO_DEFAULT_LED_PIN
    static uint32_t last_rx_count, rx_flash_until;
    if (device.stat_rx != last_rx_count) {
        last_rx_count = device.stat_rx;
        rx_flash_until = now + LED_RX_MS;
    }
    bool transmitting = false;
    for (uint8_t i = 0; i < RADIOS; i++) transmitting |= radios.radios[i].transmitting;
    gpio_put(PICO_DEFAULT_LED_PIN, transmitting || (int32_t)(rx_flash_until - now) > 0);
#else
    (void)now;
#endif
}

static void log_stats(uint32_t now) {
    static uint32_t last;
    if (now - last < STATS_LOG_MS) return;
    last = now;
    unsigned queued = 0;
    for (uint8_t i = 0; i < RADIOS; i++) queued += pico_rnode_device_queued(&device, i);
    dlog("stats: rx %lu tx %lu, dropped %lu, queued %u, rx errors %lu, chip errors %lu, tx timeouts %lu, out dropped %lu",
         (unsigned long)device.stat_rx, (unsigned long)device.stat_tx, (unsigned long)device.tx_dropped,
         queued, (unsigned long)radios.rx_errors,
         (unsigned long)radios.chip_errors, (unsigned long)radios.tx_timeouts, (unsigned long)out_dropped);
    for (uint8_t i = 0; i < RADIOS; i++) {
        if (!device.radios[i].on) continue;
        pico_rnode_channel_stats_t ch;
        pico_rnode_device_channel_stats(&device, i, &ch);
        dlog("radio %u channel: noise floor %d dBm, rssi %d dBm, load %u.%02u%% (hour %u.%02u%%), airtime %u.%02u%%", i,
             ch.noise_floor_dbm, ch.current_rssi_dbm, ch.channel_load_short / 100, ch.channel_load_short % 100,
             ch.channel_load_long / 100, ch.channel_load_long % 100, ch.airtime_short / 100, ch.airtime_short % 100);
    }
}

/* Interference starting and stopping, and whether it holds transmissions. */
static void log_interference(void) {
    static bool was_interference[RADIOS], was_held[RADIOS];
    for (uint8_t i = 0; i < RADIOS; i++) {
        pico_rnode_channel_stats_t ch;
        pico_rnode_device_channel_stats(&device, i, &ch);
        const bool interference = device.radios[i].on && ch.interference;
        const bool held = pico_rnode_device_interference_hold(&device, i);
        if (interference != was_interference[i]) {
            was_interference[i] = interference;
            if (interference) dlog("radio %u interference at %d dBm (noise floor %d dBm)%s", i, ch.interference_dbm,
                                   ch.noise_floor_dbm, device.avoid_interference ? "" : ", avoidance off");
            else dlog("radio %u interference gone", i);
        }
        if (held != was_held[i]) {
            was_held[i] = held;
            dlog("radio %u transmissions %s", i, held ? "held: interference" : "free");
        }
    }
}

/* ---- Log port: test commands ------------------------------------------------------ */

#if PICO_RNODE_TEST_COMMANDS
static uint32_t cw_until;
static bool cw_on;

static void command(const char *line, uint32_t now) {
    if (strncmp(line, "cw ", 3) == 0) {
        unsigned ms = 0;
        for (const char *p = line + 3; *p >= '0' && *p <= '9' && ms < 100000u; p++) ms = ms * 10u + (unsigned)(*p - '0');
        if (!device.radios[0].on || radios.radios[0].transmitting || cw_on) {
            dlog("cw: radio not on, or busy");
            return;
        }
        if (ms > CW_MAX_MS) ms = CW_MAX_MS;
        const sx1262_status_t st = sx1262_transmit_cw(&chip[0]);
        dlog("cw %u ms at %lu Hz, %d dBm: %s", ms, (unsigned long)device.radios[0].cfg.frequency_hz,
             device.radios[0].cfg.txpower_dbm, sx1262_status_to_string(st));
        if (st == SX1262_OK) {
            cw_on = true;
            cw_until = now + ms;
        }
    } else if (line[0]) {
        dlog("commands: cw MS");
    }
}

static void test_commands_poll(uint32_t now) {
    if (cw_on && (int32_t)(now - cw_until) >= 0) {
        cw_on = false;
        dlog("cw off: %s", sx1262_status_to_string(sx1262_receive(&chip[0])));
    }
}
#else
static void command(const char *line, uint32_t now) {
    (void)now;
    if (line[0]) dlog("no commands: built without PICO_RNODE_TEST_COMMANDS");
}

static void test_commands_poll(uint32_t now) { (void)now; }
#endif

static void read_log_port(uint32_t now) {
    static char line[32];
    static size_t len;
    while (tud_cdc_n_available(PORT_LOG)) {
        char c;
        if (tud_cdc_n_read(PORT_LOG, &c, 1) != 1) break;
        if (c == '\r' || c == '\n') {
            line[len] = 0;
            command(line, now);
            len = 0;
        } else if (len < sizeof(line) - 1) {
            line[len++] = c;
        }
    }
    test_commands_poll(now);
}

/* The radio adapter, device and decoders, from scratch: at start-up and after
 * CMD_RESET. */
static void start_device(void) {
    sx1262_t *chips[RADIOS];
    for (uint8_t i = 0; i < RADIOS; i++) chips[i] = &chip[i];
    pico_rnode_sx1262_init(&radios, chips, RADIOS);
    radio_ops = pico_rnode_sx1262_radio_ops;
    radio_ops.start = log_start;
    radio_ops.stop = log_stop;
    radio_ops.transmit = log_transmit;
    radio_ops.reset = request_reset;
    radio_ops.eeprom_save = eeprom_save;

    report_ops = pico_rnode_report_encoder_ops;
    report_ops.error = log_error;
    report_ops.rx_end = log_rx_end;

    pico_kiss_proto_encoder_init(&kiss_out, NULL, out_byte);
    pico_rnode_kiss_report_encoder_init(&reports, &kiss_out, PICO_RNODE_MULTI);
    pico_rnode_device_init(&device, &info, &radio_ops, &radios, &report_ops, &reports);
    pico_rnode_sx1262_attach(&radios, &device);
    pico_rnode_cmd_decoder_init(&commands, &pico_rnode_device_ops, &device, info.interface_count, NULL);
    pico_rnode_kiss_cmd_decoder_init(&kiss_in, &commands);
    eeprom_load();
}

int main(void) {
    tusb_init();
#ifdef PICO_DEFAULT_LED_PIN
    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
#endif
    dlog("Pico RNode starting: %u radio%s, %s-interface protocol", RADIOS, RADIOS > 1 ? "s" : "",
         PICO_RNODE_MULTI ? "multi" : "single");

    for (uint8_t i = 0; i < RADIOS; i++) sx1262_pico_init(&board[i], &pins[i]);
    init_chips();
    start_device();

    uint32_t last_retry = now_ms();
    uint32_t last_tx_done = 0;
    for (;;) {
        const uint32_t now = now_ms();
        tud_task();

        // A chip that failed to start is tried again; until then the host
        // gets ERROR_INITRADIO when it turns the radio on.
        if (now - last_retry >= RADIO_RETRY_MS) {
            last_retry = now;
            for (uint8_t i = 0; i < RADIOS; i++) {
                if (chip_ok[i]) continue;
                init_chip(i, false);
                if (chip_ok[i] && pico_rnode_device_tnc_mode(&device) && !device.radios[i].on) eeprom_load();
            }
        }
        read_host();
        read_log_port(now);
        if (reset_pending) {
            reset_pending = false;
            for (uint8_t i = 0; i < RADIOS; i++) {
                if (device.radios[i].on) pico_rnode_sx1262_radio_ops.stop(&radios, i);
            }
            init_chips();
            start_device();
            last_tx_done = 0;
            dlog("restarted");
        }
        pico_rnode_sx1262_service(&radios, now);
        pico_rnode_device_poll(&device, now);
        if (device.stat_tx != last_tx_done) {
            last_tx_done = device.stat_tx;
            dlog("tx done");
        }
        watch_tx(now);
        out_flush();
        log_flush();
        log_interference();
        led_update(now);
        log_stats(now);
    }
}
