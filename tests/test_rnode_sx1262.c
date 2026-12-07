// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
//
// pico_rnode_sx1262 tests: whole RNode stacks (device + adapter + driver +
// simulated chip), two of them sharing a simulated channel.

#include <stdio.h>
#include <string.h>

#include "pico-rnode-sx1262.h"
#include "sx1262_sim.h"

static int failures;
static const char *current_test = "";

#define TEST(name) static void name(void)
#define RUN(name) do { int before_ = failures; current_test = #name; name(); \
    printf("[ %s ] %s\n", failures == before_ ? "PASS" : "FAIL", #name); } while (0)

static void check(bool ok, const char *what, int line) {
    if (!ok) {
        failures++;
        printf("[ FAIL ] %s (line %d): %s\n", current_test, line, what);
    }
}
#define CHECK(x) check((x), #x, __LINE__)

/* ---- One RNode ------------------------------------------------------------------ */

typedef struct {
    sx1262_sim_t sim;
    sx1262_t chip;
    pico_rnode_sx1262_t radios;
    pico_rnode_device_t device;

    /* What the host saw. */
    uint8_t rx[PICO_RNODE_MTU];
    uint32_t rx_len;
    int rx_packets;
    int16_t rssi;
    int8_t snr;
    uint8_t error;
    bool radio_state;
    uint32_t bandwidth;
    int8_t txpower;
    uint8_t sf, cr;

    /* The channel: when the current transmission ends (0 = none). */
    uint32_t tx_ends_ms;
    int tx_seen;
    bool tx_never_ends;
} node_t;

#define N ((node_t *)ctx)
static void h_rx_start(void *ctx, uint8_t i) { (void)i; N->rx_len = 0; }
static void h_rx_data(void *ctx, uint8_t i, uint8_t b, uint32_t idx) {
    (void)i;
    if (idx < sizeof(N->rx)) N->rx[idx] = b;
}
static void h_rx_end(void *ctx, uint8_t i, uint32_t len) { (void)i; N->rx_len = len; N->rx_packets++; }
static void h_rssi(void *ctx, uint8_t i, int16_t v) { (void)i; N->rssi = v; }
static void h_snr(void *ctx, uint8_t i, int8_t v) { (void)i; N->snr = v; }
static void h_error(void *ctx, uint8_t e) { N->error = e; }
static void h_state(void *ctx, uint8_t i, bool on) { (void)i; N->radio_state = on; }
static void h_bw(void *ctx, uint8_t i, uint32_t v) { (void)i; N->bandwidth = v; }
static void h_txp(void *ctx, uint8_t i, int8_t v) { (void)i; N->txpower = v; }
static void h_sf(void *ctx, uint8_t i, uint8_t v) { (void)i; N->sf = v; }
static void h_cr(void *ctx, uint8_t i, uint8_t v) { (void)i; N->cr = v; }
#undef N

static const pico_rnode_host_ops_t host_ops = {
    .rx_start = h_rx_start, .rx_data = h_rx_data, .rx_end = h_rx_end,
    .stat_rssi = h_rssi, .stat_snr = h_snr, .error = h_error, .radio_state = h_state,
    .bandwidth = h_bw, .txpower = h_txp, .spreading_factor = h_sf, .coding_rate = h_cr,
};

static const pico_rnode_device_info_t info = {
    .fw_major = 1, .fw_minor = 74, .platform = PICO_RNODE_PLATFORM_AVR, .mcu = PICO_RNODE_MCU_2560,
    .interface_count = 1, .radio_type = { PICO_RNODE_RADIO_SX1262 },
};

static const sx1262_chip_config_t chip_config = { .tcxo = SX1262_TCXO_1V8, .tcxo_delay_us = 5000 };
static const pico_rnode_device_ops_t *const ops = &pico_rnode_device_ops;

static node_t a, b;
static uint32_t now;

static void node_init(node_t *n) {
    memset(n, 0, sizeof(*n));
    sx1262_sim_init(&n->sim);
    CHECK(sx1262_init(&n->chip, &sx1262_sim_hal, &n->sim, &chip_config) == SX1262_OK);
    sx1262_t *chips[] = { &n->chip };
    pico_rnode_sx1262_init(&n->radios, chips, 1);
    pico_rnode_device_init(&n->device, &info, &pico_rnode_sx1262_radio_ops, &n->radios, &host_ops, n);
    pico_rnode_sx1262_attach(&n->radios, &n->device);
}

static void node_on(node_t *n) {
    ops->set_frequency(&n->device, 0, 868100000);
    ops->set_bandwidth(&n->device, 0, 125000);
    ops->set_txpower(&n->device, 0, 7);
    ops->set_spreading_factor(&n->device, 0, 8);
    ops->set_coding_rate(&n->device, 0, 5);
    ops->set_radio_state(&n->device, 0, true);
}

static void setup(void) {
    now = 1000;
    node_init(&a);
    node_init(&b);
}

static void send(node_t *n, const uint8_t *data, size_t len) {
    ops->tx_start(&n->device, 0);
    for (size_t i = 0; i < len; i++) ops->tx_data(&n->device, 0, data[i], (uint32_t)i);
    ops->tx_end(&n->device, 0, (uint32_t)len);
}

/* The air: a frame takes its LoRa airtime, then reaches the other chip. */
static void air(node_t *from, node_t *to) {
    if (from->sim.tx_count > from->tx_seen) {
        from->tx_seen = from->sim.tx_count;
        if (!from->tx_never_ends) {
            pico_rnode_radio_config_t cfg = from->radios.radios[0].cfg;
            from->tx_ends_ms = now + pico_rnode_lora_airtime_us(&cfg, from->sim.tx_len) / 1000u + 1;
            sx1262_sim_preamble(&to->sim, true);    // the receiver hears it start
        }
    }
    if (from->tx_ends_ms && now >= from->tx_ends_ms) {
        from->tx_ends_ms = 0;
        sx1262_sim_rx(&to->sim, from->sim.tx_frame, from->sim.tx_len, 2 * 60, 4 * 9);   // -60 dBm, 9 dB
        sx1262_sim_tx_done(&from->sim);
    }
}

static void run_until(uint32_t t) {
    while (now < t) {
        now++;
        pico_rnode_sx1262_service(&a.radios, now);
        pico_rnode_device_poll(&a.device, now);
        pico_rnode_sx1262_service(&b.radios, now);
        pico_rnode_device_poll(&b.device, now);
        air(&a, &b);
        air(&b, &a);
    }
}

/* ---- Tests -------------------------------------------------------------------------- */

TEST(settings_reach_the_chip) {
    setup();
    node_on(&a);
    CHECK(a.radio_state);
    CHECK(a.radios.radios[0].on);
    CHECK(a.sim.mode == SIM_MODE_RX);
    CHECK(a.sim.rf == SX1262_RF_RX);
    static const uint8_t modulation[] = { 8, 0x04, 0x01, 0x00 };          // SF8, 125 kHz, 4/5
    CHECK(memcmp(a.sim.modulation, modulation, 4) == 0);
    CHECK(a.sim.packet_params[0] == 0 && a.sim.packet_params[1] == 18);  // the device's preamble
    CHECK(a.sim.packet_params[4] == 1 && a.sim.packet_params[5] == 0);   // CRC, normal IQ
    CHECK(a.sim.regs[0x0740] == 0x14 && a.sim.regs[0x0741] == 0x24);     // private sync word
    CHECK(a.sim.regs[0x0736] & 0x04);

    ops->set_radio_state(&a.device, 0, false);
    CHECK(!a.radio_state);
    CHECK(a.sim.mode == SIM_MODE_STBY_RC);
    CHECK(a.sim.rf == SX1262_RF_OFF);
}

TEST(settings_are_snapped_to_the_chip) {
    setup();
    ops->set_bandwidth(&a.device, 0, 100000);
    CHECK(a.bandwidth == 125000);
    ops->set_bandwidth(&a.device, 0, 40000);
    CHECK(a.bandwidth == 41700);
    ops->set_txpower(&a.device, 0, 30);
    CHECK(a.txpower == 22);
    ops->set_txpower(&a.device, 0, -20);
    CHECK(a.txpower == -9);
}

TEST(packets_cross_between_two_rnodes) {
    setup();
    node_on(&a);
    node_on(&b);

    static const uint8_t small[] = { 'h', 'e', 'l', 'l', 'o' };
    send(&a, small, sizeof(small));
    run_until(now + 2000);
    CHECK(a.sim.tx_count == 1 && a.sim.tx_len == 6);
    CHECK(b.rx_packets == 1);
    CHECK(b.rx_len == 5 && memcmp(b.rx, small, 5) == 0);
    CHECK(b.rssi == -60);
    CHECK(b.snr == 36);
    CHECK(a.sim.mode == SIM_MODE_RX);                    // listening again
    CHECK(a.error == 0);

    // A full MTU packet goes as two frames and is put back together.
    static uint8_t big[PICO_RNODE_MTU];
    for (size_t i = 0; i < sizeof(big); i++) big[i] = (uint8_t)(i * 7);
    send(&b, big, sizeof(big));
    run_until(now + 5000);
    CHECK(b.sim.tx_count == 2);
    CHECK(a.rx_packets == 1);
    CHECK(a.rx_len == PICO_RNODE_MTU && memcmp(a.rx, big, sizeof(big)) == 0);
    CHECK(a.radios.rx_errors == 0 && b.radios.rx_errors == 0);
    CHECK(a.radios.chip_errors == 0 && b.radios.chip_errors == 0);
}

TEST(a_busy_channel_holds_transmission_back) {
    setup();
    node_on(&a);
    node_on(&b);
    run_until(now + 100);
    sx1262_sim_preamble(&a.sim, true);                   // someone else is sending
    static const uint8_t pkt[] = { 1, 2, 3 };
    send(&a, pkt, sizeof(pkt));
    run_until(now + 3000);
    CHECK(a.sim.tx_count == 0);
    static const uint8_t other[] = { 9 };
    sx1262_sim_rx(&a.sim, other, 1, 120, 0);             // ...and has finished
    run_until(now + 2000);
    CHECK(a.sim.tx_count == 1);
    CHECK(b.rx_packets == 1 && b.rx_len == 3);
}

TEST(transmission_that_never_finishes) {
    setup();
    node_on(&a);
    a.tx_never_ends = true;
    static const uint8_t pkt[] = { 1, 2, 3 };
    send(&a, pkt, sizeof(pkt));
    run_until(now + 500);
    CHECK(a.sim.tx_count == 1);
    CHECK(a.sim.mode == SIM_MODE_TX);
    CHECK(a.error == 0);
    run_until(now + PICO_RNODE_SX1262_TX_MARGIN_MS + 500);
    CHECK(a.error == PICO_RNODE_ERROR_TXFAILED);
    CHECK(a.sim.mode == SIM_MODE_RX);                    // listening again
    CHECK(a.sim.rf == SX1262_RF_RX);

    // The radio still works afterwards.
    a.error = 0;
    a.tx_never_ends = false;
    node_on(&b);
    send(&a, pkt, sizeof(pkt));
    run_until(now + 2000);
    CHECK(a.error == 0);
    CHECK(b.rx_packets == 1);
}

TEST(sending_after_a_long_quiet_spell) {
    setup();
    node_on(&a);
    node_on(&b);
    run_until(now + 100000);
    static const uint8_t pkt[] = { 1, 2, 3 };
    send(&a, pkt, sizeof(pkt));
    run_until(now + 2000);
    CHECK(a.error == 0);
    CHECK(a.radios.tx_timeouts == 0);
    CHECK(b.rx_packets == 1);
}

TEST(transmission_started_while_the_adapter_was_not_serviced) {
    // On the Pico the main loop was once held up for seconds; the device
    // then started a transmission before the adapter had seen the new time,
    // and the TX timeout fired at once.
    setup();
    node_on(&a);
    node_on(&b);
    run_until(now + 100);
    static const uint8_t pkt[] = { 1, 2, 3 };
    send(&a, pkt, sizeof(pkt));
    now += 3000;                                         // the adapter misses 3 s...
    for (int i = 0; i < 1000 && a.sim.tx_count == 0; i++) {
        pico_rnode_device_poll(&a.device, ++now);        // ...while the device sends
    }
    CHECK(a.sim.tx_count == 1);
    run_until(now + 2000);
    CHECK(a.error == 0);
    CHECK(a.radios.tx_timeouts == 0);
    CHECK(b.rx_packets == 1);
}

TEST(radio_that_fails_to_start) {
    setup();
    a.sim.reject_opcode = 0x8B;                          // SetModulationParams
    node_on(&a);
    CHECK(!a.radios.radios[0].on);
    CHECK(a.radios.chip_errors > 0);
    CHECK(!a.radio_state);
    CHECK(a.error == PICO_RNODE_ERROR_INITRADIO);
}

TEST(crc_errors_are_counted) {
    setup();
    node_on(&a);
    sx1262_sim_rx_crc_error(&a.sim);
    run_until(now + 10);
    CHECK(a.radios.rx_errors == 1);
    CHECK(a.rx_packets == 0);
}

TEST(random_comes_from_the_chip) {
    setup();
    sx1262_t *chips[] = { &a.chip };
    pico_rnode_sx1262_init(&a.radios, chips, 1);
    CHECK(pico_rnode_sx1262_radio_ops.random(&a.radios) == (0x12 ^ 0x34 ^ 0x56 ^ 0x79));
}

int main(void) {
    RUN(settings_reach_the_chip);
    RUN(settings_are_snapped_to_the_chip);
    RUN(packets_cross_between_two_rnodes);
    RUN(a_busy_channel_holds_transmission_back);
    RUN(transmission_that_never_finishes);
    RUN(sending_after_a_long_quiet_spell);
    RUN(transmission_started_while_the_adapter_was_not_serviced);
    RUN(radio_that_fails_to_start);
    RUN(crc_errors_are_counted);
    RUN(random_comes_from_the_chip);
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("All pico_rnode_sx1262 tests passed.\n");
    return 0;
}
