// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
//
// SX1262 driver tests against the simulated chip. Expected command bytes
// were worked out from the DS_SX1261-2 datasheet, not from the driver.

#include <stdio.h>
#include <string.h>

#include "sx1262.h"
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

static sx1262_sim_t sim;
static sx1262_t radio;

static void expect_log(const char *expected, int line) {
    if (strcmp(sim.log, expected) != 0) {
        failures++;
        printf("[ FAIL ] %s (line %d)\n--- expected\n%s--- actual\n%s---\n", current_test, line, expected, sim.log);
    }
    sx1262_sim_clear_log(&sim);
}
#define EXPECT_LOG(s) expect_log((s), __LINE__)

static const sx1262_chip_config_t core1262 = {
    .tcxo = SX1262_TCXO_1V8, .tcxo_delay_us = 5000, .dio2_rf_switch = false, .use_ldo = false,
};

/* 868.1 MHz, 125 kHz, SF8, CR 4/5, 17 dBm, 18 symbols: an RNode's usual settings. */
static const sx1262_lora_config_t lora = {
    .frequency_hz = 868100000, .bandwidth_hz = 125000, .spreading_factor = 8, .coding_rate = 5,
    .txpower_dbm = 17, .preamble_symbols = 18, .low_data_rate = false,
    .sync_word = SX1262_SYNC_WORD_PRIVATE, .crc = true, .invert_iq = false,
};

static void setup(void) {
    sx1262_sim_init(&sim);
    memset(&radio, 0, sizeof(radio));
}

static void ready(void) {
    setup();
    CHECK(sx1262_init(&radio, &sx1262_sim_hal, &sim, &core1262) == SX1262_OK);
    CHECK(sx1262_configure(&radio, &lora) == SX1262_OK);
    CHECK(sx1262_receive(&radio) == SX1262_OK);
    sx1262_sim_clear_log(&sim);
}

TEST(init_sequence) {
    setup();
    CHECK(sx1262_init(&radio, &sx1262_sim_hal, &sim, &core1262) == SX1262_OK);
    EXPECT_LOG(
        "Reset\n"
        "SetStandby 00\n"
        "ClearDeviceErrors 00 00\n"
        "SetDIO3AsTCXOCtrl 02 00 01 40\n"          // 1.8 V, 5 ms = 320 x 15.625 us
        "SetPacketType 01\n"                       // LoRa
        "SetRxTxFallbackMode 30\n"                 // STDBY_XOSC
        "SetBufferBaseAddress 00 00\n"
        "ClearIrqStatus 03 FF\n"
        "SetDioIrqParams 02 77 02 63 00 00 00 00\n"
        "Calibrate 7F\n"
        "SetRegulatorMode 01\n"                    // DC-DC
        "WriteRegister 08D8: DE\n"                 // 15.2: 0xC8 | 0x1E
        "WriteRegister 08AC: 96\n");               // boosted RX gain
    CHECK(sim.device_errors == 0);
    CHECK(sim.rf == SX1262_RF_OFF);
}

TEST(init_without_tcxo_with_dio2_switch_and_ldo) {
    const sx1262_chip_config_t chip = { .tcxo = SX1262_TCXO_NONE, .dio2_rf_switch = true, .use_ldo = true };
    setup();
    sim.crystal = true;
    CHECK(sx1262_init(&radio, &sx1262_sim_hal, &sim, &chip) == SX1262_OK);
    EXPECT_LOG(
        "Reset\n"
        "SetStandby 00\n"
        "SetPacketType 01\n"
        "SetRxTxFallbackMode 30\n"
        "SetBufferBaseAddress 00 00\n"
        "ClearIrqStatus 03 FF\n"
        "SetDioIrqParams 02 77 02 63 00 00 00 00\n"
        "Calibrate 7F\n"
        "SetRegulatorMode 00\n"                   // LDO
        "SetDIO2AsRfSwitchCtrl 01\n"
        "WriteRegister 08D8: DE\n"
        "WriteRegister 08AC: 96\n");

    // A TCXO board configured as a crystal one: the oscillator error stays.
    setup();
    CHECK(sx1262_init(&radio, &sx1262_sim_hal, &sim, &chip) == SX1262_ERR_DEVICE);
    CHECK(radio.device_errors == 0x0020);
}

TEST(init_failures) {
    setup();
    sim.absent = true;
    CHECK(sx1262_init(&radio, &sx1262_sim_hal, &sim, &core1262) == SX1262_ERR_NOT_FOUND);
    setup();
    sim.busy_stuck = true;
    CHECK(sx1262_init(&radio, &sx1262_sim_hal, &sim, &core1262) == SX1262_ERR_BUSY_TIMEOUT);
    setup();
    sim.calibration_errors = 0x0004;                  // PLL calibration failed
    CHECK(sx1262_init(&radio, &sx1262_sim_hal, &sim, &core1262) == SX1262_ERR_DEVICE);
    CHECK(radio.device_errors == 0x0004);
    setup();
    sim.reject_opcode = 0x96;                         // SetRegulatorMode fails
    CHECK(sx1262_init(&radio, &sx1262_sim_hal, &sim, &core1262) == SX1262_ERR_COMMAND);
    setup();
    sim.reject_opcode = 0x8A;                         // early in the sequence
    CHECK(sx1262_init(&radio, &sx1262_sim_hal, &sim, &core1262) == SX1262_ERR_COMMAND);
    setup();
    CHECK(sx1262_configure(&radio, &lora) == SX1262_ERR_STATE);   // not initialised
    CHECK(sx1262_init(&radio, NULL, &sim, &core1262) == SX1262_ERR_PARAM);
    CHECK(strcmp(sx1262_status_to_string(SX1262_ERR_BUSY_TIMEOUT), "busy timeout") == 0);
}

TEST(configure_sequence) {
    setup();
    CHECK(sx1262_init(&radio, &sx1262_sim_hal, &sim, &core1262) == SX1262_OK);
    sx1262_sim_clear_log(&sim);
    CHECK(sx1262_configure(&radio, &lora) == SX1262_OK);
    EXPECT_LOG(
        "SetStandby 00\n"
        "CalibrateImage D7 DB\n"                   // 863-870 MHz band
        "SetRfFrequency 36 41 99 99\n"             // 868.1 MHz x 2^25 / 32 MHz
        "SetPaConfig 04 07 00 01\n"
        "WriteRegister 08E7: 38\n"                 // 140 mA
        "SetTxParams 11 04\n"                      // 17 dBm, 200 us ramp
        "SetModulationParams 08 04 01 00\n"        // SF8, 125 kHz, 4/5, no LDRO
        "SetPacketParams 00 12 00 FF 01 00\n"      // 18 symbols, explicit, max, CRC, IQ normal
        "WriteRegister 0736: 0D\n"                 // 15.4: bit 2 set again
        "WriteRegister 0740: 14 24\n");            // private sync word
    CHECK(radio.preamble_header_ms == 78);         // (18 + 20) x 2.048 ms

    // Same band: no new image calibration. LDRO and inverted IQ.
    sx1262_lora_config_t c = lora;
    c.frequency_hz = 869525000;
    c.spreading_factor = 12;
    c.low_data_rate = true;
    c.invert_iq = true;
    c.txpower_dbm = -9;
    CHECK(sx1262_configure(&radio, &c) == SX1262_OK);
    EXPECT_LOG(
        "SetStandby 00\n"
        "SetRfFrequency 36 58 66 66\n"
        "SetPaConfig 04 07 00 01\n"
        "WriteRegister 08E7: 38\n"
        "SetTxParams F7 04\n"
        "SetModulationParams 0C 04 01 01\n"
        "SetPacketParams 00 12 00 FF 01 01\n"
        "WriteRegister 0736: 09\n"                 // inverted: bit 2 clear
        "WriteRegister 0740: 14 24\n");

    c = lora;
    c.frequency_hz = 433000000;
    CHECK(sx1262_configure(&radio, &c) == SX1262_OK);
    CHECK(strstr(sim.log, "CalibrateImage 6B 6F\n") && strstr(sim.log, "SetRfFrequency 1B 10 00 00\n"));
    sx1262_sim_clear_log(&sim);
    c.frequency_hz = 600000000;                    // no table entry: +-4 MHz
    CHECK(sx1262_configure(&radio, &c) == SX1262_OK);
    CHECK(strstr(sim.log, "CalibrateImage 95 97\n") != NULL);
    sx1262_sim_clear_log(&sim);
    c.frequency_hz = 601000000;                    // 597..605 MHz, outward to 4 MHz steps
    CHECK(sx1262_configure(&radio, &c) == SX1262_OK);
    CHECK(strstr(sim.log, "CalibrateImage 95 98\n") != NULL);
}

TEST(configure_rejects_bad_settings) {
    setup();
    CHECK(sx1262_init(&radio, &sx1262_sim_hal, &sim, &core1262) == SX1262_OK);
    sx1262_lora_config_t c;
    c = lora; c.frequency_hz = 100000000; CHECK(sx1262_configure(&radio, &c) == SX1262_ERR_PARAM);
    c = lora; c.bandwidth_hz = 100000;    CHECK(sx1262_configure(&radio, &c) == SX1262_ERR_PARAM);
    c = lora; c.spreading_factor = 4;     CHECK(sx1262_configure(&radio, &c) == SX1262_ERR_PARAM);
    c = lora; c.coding_rate = 9;          CHECK(sx1262_configure(&radio, &c) == SX1262_ERR_PARAM);
    c = lora; c.txpower_dbm = 23;         CHECK(sx1262_configure(&radio, &c) == SX1262_ERR_PARAM);
    c = lora; c.preamble_symbols = 0;     CHECK(sx1262_configure(&radio, &c) == SX1262_ERR_PARAM);
    CHECK(sx1262_receive(&radio) == SX1262_ERR_STATE);   // never configured
    sim.reject_opcode = 0x8B;
    CHECK(sx1262_configure(&radio, &lora) == SX1262_ERR_COMMAND);
    CHECK(sx1262_receive(&radio) == SX1262_ERR_STATE);   // configure failed
    sim.reject_opcode = 0;
    CHECK(sx1262_configure(&radio, &lora) == SX1262_OK);  // the failure is not sticky
    sim.reject_opcode = 0x83;
    CHECK(sx1262_transmit(&radio, (const uint8_t *)"x", 1) == SX1262_ERR_COMMAND);
}

TEST(bandwidths_round_up_as_rnode_does) {
    CHECK(sx1262_bandwidth(0) == 7800);
    CHECK(sx1262_bandwidth(7800) == 7800);
    CHECK(sx1262_bandwidth(7801) == 10400);
    CHECK(sx1262_bandwidth(41700) == 41700);
    CHECK(sx1262_bandwidth(100000) == 125000);
    CHECK(sx1262_bandwidth(125000) == 125000);
    CHECK(sx1262_bandwidth(250001) == 500000);
    CHECK(sx1262_bandwidth(2000000) == 500000);
}

TEST(receive_continuously) {
    setup();
    CHECK(sx1262_init(&radio, &sx1262_sim_hal, &sim, &core1262) == SX1262_OK);
    CHECK(sx1262_configure(&radio, &lora) == SX1262_OK);
    sx1262_sim_clear_log(&sim);
    CHECK(sx1262_receive(&radio) == SX1262_OK);
    EXPECT_LOG(
        "SetPacketParams 00 12 00 FF 01 00\n"
        "WriteRegister 0736: 0D\n"
        "ClearIrqStatus 03 FF\n"
        "RF rx\n"
        "SetRx FF FF FF\n");
    CHECK(sim.mode == SIM_MODE_RX);
}

TEST(received_packet) {
    ready();
    sx1262_event_t ev;
    CHECK(sx1262_poll(&radio, &ev) == SX1262_OK && ev.type == SX1262_EVENT_NONE);
    static const uint8_t pkt[] = { 0x51, 1, 2, 3 };
    sx1262_sim_rx(&sim, pkt, sizeof(pkt), 181, -38);     // -90.5 dBm, -9.5 dB
    CHECK(sx1262_poll(&radio, &ev) == SX1262_OK);
    CHECK(ev.type == SX1262_EVENT_RX);
    CHECK(ev.len == 4 && memcmp(ev.data, pkt, 4) == 0);
    CHECK(ev.rssi_dbm == -90);
    CHECK(ev.snr_quarter_db == -38);
    CHECK(sim.irq == 0);
    CHECK(sim.mode == SIM_MODE_RX);                        // still listening
    EXPECT_LOG("ClearIrqStatus 00 76\n");
    CHECK(sx1262_poll(&radio, &ev) == SX1262_OK && ev.type == SX1262_EVENT_NONE);

    sx1262_sim_rx_crc_error(&sim);
    CHECK(sx1262_poll(&radio, &ev) == SX1262_OK && ev.type == SX1262_EVENT_RX_ERROR);
    CHECK(sim.irq == 0);
}

TEST(transmit_packet) {
    ready();
    static uint8_t frame[255];
    for (int i = 0; i < 255; i++) frame[i] = (uint8_t)i;
    CHECK(sx1262_transmit(&radio, frame, 255) == SX1262_OK);
    EXPECT_LOG(
        "SetStandby 00\n"
        "RF off\n"
        "SetPacketParams 00 12 00 FF 01 00\n"      // payload length 255
        "WriteRegister 0736: 0D\n"
        "WriteBuffer 00: 255 bytes\n"
        "WriteRegister 0889: 04\n"                 // 15.1: bit 2 set below 500 kHz
        "ClearIrqStatus 03 FF\n"
        "RF tx\n"
        "SetTx 00 00 00\n");
    CHECK(sim.tx_count == 1 && sim.tx_len == 255 && memcmp(sim.tx_frame, frame, 255) == 0);

    sx1262_event_t ev;
    CHECK(sx1262_poll(&radio, &ev) == SX1262_OK && ev.type == SX1262_EVENT_NONE);
    sx1262_sim_tx_done(&sim);
    CHECK(sx1262_poll(&radio, &ev) == SX1262_OK && ev.type == SX1262_EVENT_TX_DONE);
    CHECK(sim.rf == SX1262_RF_OFF);
    CHECK(sx1262_transmit(&radio, frame, 3) == SX1262_OK);
    CHECK(sim.tx_len == 3);
    CHECK(sx1262_transmit(&radio, frame, 0) == SX1262_ERR_PARAM);
    CHECK(sx1262_transmit(&radio, frame, 256) == SX1262_ERR_PARAM);
}

TEST(continuous_wave) {
    ready();
    CHECK(sx1262_transmit_cw(&radio) == SX1262_OK);
    EXPECT_LOG(
        "SetStandby 00\n"
        "RF off\n"
        "ClearIrqStatus 03 FF\n"
        "RF tx\n"
        "SetTxContinuousWave \n");   // no arguments
    CHECK(sim.mode == SIM_MODE_TX && sim.tx_count == 0);
    CHECK(sx1262_receive(&radio) == SX1262_OK);
    CHECK(sim.mode == SIM_MODE_RX);
}

TEST(transmit_at_500_khz) {
    setup();
    CHECK(sx1262_init(&radio, &sx1262_sim_hal, &sim, &core1262) == SX1262_OK);
    sx1262_lora_config_t c = lora;
    c.bandwidth_hz = 500000;
    sim.regs[0x0889] = 0x0F;
    CHECK(sx1262_configure(&radio, &c) == SX1262_OK);
    CHECK(sx1262_transmit(&radio, (const uint8_t *)"x", 1) == SX1262_OK);
    CHECK(sim.regs[0x0889] == 0x0B);               // 15.1: bit 2 clear at 500 kHz
    CHECK(sim.modulation[1] == 0x06);
}

TEST(channel_activity) {
    ready();
    CHECK(!sx1262_channel_busy(&radio, 1000));
    sx1262_sim_preamble(&sim, false);
    CHECK(sx1262_channel_busy(&radio, 1000));
    CHECK(sx1262_channel_busy(&radio, 1078));      // within preamble + header time
    CHECK(!sx1262_channel_busy(&radio, 1079));     // no header: a false detection
    CHECK(sim.irq == 0);                           // ...and forgotten
    CHECK(!sx1262_channel_busy(&radio, 1080));

    sx1262_sim_preamble(&sim, true);               // a real packet: busy until it ends
    CHECK(sx1262_channel_busy(&radio, 2000));
    CHECK(sx1262_channel_busy(&radio, 9000));
    static const uint8_t pkt[] = { 1 };
    sx1262_sim_rx(&sim, pkt, 1, 100, 20);
    sx1262_event_t ev;
    CHECK(sx1262_poll(&radio, &ev) == SX1262_OK && ev.type == SX1262_EVENT_RX);
    CHECK(!sx1262_channel_busy(&radio, 9001));
}

TEST(rssi_and_random) {
    ready();
    sim.rssi_inst = 220;
    CHECK(sx1262_rssi(&radio) == -110);
    CHECK(sx1262_random(&radio) == (0x12 ^ 0x34 ^ 0x56 ^ 0x79));
}

TEST(dio1_low_skips_spi) {
    ready();
    sx1262_sim_preamble(&sim, true);               // not routed to DIO1
    sx1262_event_t ev;
    const int transfers = sim.transfers;
    CHECK(sx1262_poll(&radio, &ev) == SX1262_OK && ev.type == SX1262_EVENT_NONE);
    CHECK(sim.transfers == transfers);             // the chip was not asked
    CHECK(sim.irq == 0x0014);                      // left for channel_busy
}

int main(void) {
    RUN(init_sequence);
    RUN(init_without_tcxo_with_dio2_switch_and_ldo);
    RUN(init_failures);
    RUN(configure_sequence);
    RUN(configure_rejects_bad_settings);
    RUN(bandwidths_round_up_as_rnode_does);
    RUN(receive_continuously);
    RUN(received_packet);
    RUN(transmit_packet);
    RUN(continuous_wave);
    RUN(transmit_at_500_khz);
    RUN(channel_activity);
    RUN(rssi_and_random);
    RUN(dio1_low_skips_spi);
    if (failures) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("All SX1262 driver tests passed.\n");
    return 0;
}
