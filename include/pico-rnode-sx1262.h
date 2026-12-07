// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
#pragma once
/**
 * SX1262 radios for pico_rnode_device.
 *
 * Implements pico_rnode_radio_ops_t on top of the sx1262 driver, one chip per
 * RNode interface, and feeds what the radios do back to the device:
 *
 *   pico_rnode_device --(pico_rnode_sx1262_radio_ops)--> pico_rnode_sx1262 --> sx1262
 *   pico_rnode_device <--(received / tx_done / tx_failed)-- pico_rnode_sx1262_service()
 *
 * The chips must have been through sx1262_init() first.
 *
 *   static sx1262_t chip;                       // sx1262_init(&chip, ...)
 *   static pico_rnode_sx1262_t radios;
 *   static pico_rnode_device_t device;
 *   sx1262_t *chips[] = { &chip };
 *   pico_rnode_sx1262_init(&radios, chips, 1);
 *   pico_rnode_device_init(&device, &info, &pico_rnode_sx1262_radio_ops, &radios, host, host_ctx);
 *   pico_rnode_sx1262_attach(&radios, &device);
 *
 *   // main loop:
 *   pico_rnode_sx1262_service(&radios, now_ms);
 *   pico_rnode_device_poll(&device, now_ms);
 *
 * Radio settings are applied as the RNode firmware does: private sync word
 * (0x1424), CRC on, explicit header, normal IQ; bandwidth rounded up to the
 * next LoRa bandwidth; TX power -9..22 dBm.
 */
#ifdef __cplusplus
extern "C" {
#endif

#include "pico-rnode-device.h"
#include "sx1262.h"

/** A transmission not finished after twice its airtime plus this is failed. */
#ifndef PICO_RNODE_SX1262_TX_MARGIN_MS
#define PICO_RNODE_SX1262_TX_MARGIN_MS 1000u
#endif

typedef struct {
    sx1262_t *chip;
    bool on;
    bool transmitting;
    bool tx_clock_started;   /**< tx_started_ms set from a service() call */
    uint32_t tx_started_ms;
    uint32_t tx_limit_ms;
    pico_rnode_radio_config_t cfg;
} pico_rnode_sx1262_radio_t;

/** Adapter state. Treat the contents as private. */
typedef struct {
    pico_rnode_sx1262_radio_t radios[PICO_RNODE_MAX_INTERFACES];
    uint8_t count;
    pico_rnode_device_t *device;
    uint32_t now_ms;
    uint32_t rx_errors;        /**< Packets dropped for bad CRC or header. */
    uint32_t chip_errors;      /**< Driver calls that failed... */
    sx1262_status_t last_error;/**< ...and how the last one failed. */
    uint32_t tx_timeouts;      /**< Transmissions the chip never finished. */
} pico_rnode_sx1262_t;

/** `chips[i]` is the radio for RNode interface i. */
void pico_rnode_sx1262_init(pico_rnode_sx1262_t *radios, sx1262_t *const *chips, uint8_t count);

/** Where to report received packets and finished transmissions. */
void pico_rnode_sx1262_attach(pico_rnode_sx1262_t *radios, pico_rnode_device_t *device);

/** Radio ops for pico_rnode_device_init; pass the pico_rnode_sx1262_t as ctx. */
extern const pico_rnode_radio_ops_t pico_rnode_sx1262_radio_ops;

/** Call often from the main loop, before pico_rnode_device_poll(). */
void pico_rnode_sx1262_service(pico_rnode_sx1262_t *radios, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
