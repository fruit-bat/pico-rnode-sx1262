// SPDX-License-Identifier: MIT
// Copyright (c) 2026 fruit-bat
//
// USB descriptors: two CDC serial ports, "RNode" (KISS frames for Reticulum)
// and "RNode log" (debug text). The serial number is the board's unique ID,
// so /dev/serial/by-id names stay the same from boot to boot.

#include <string.h>

#include "pico/unique_id.h"
#include "tusb.h"

#define USB_VID 0x2E8A      /* Raspberry Pi */
#define USB_PID 0x000A      /* Pico SDK composite CDC */

enum { ITF_RNODE, ITF_RNODE_DATA, ITF_LOG, ITF_LOG_DATA, ITF_COUNT };
enum { STR_LANG, STR_MANUFACTURER, STR_PRODUCT, STR_SERIAL, STR_RNODE, STR_LOG };

#define EP_RNODE_NOTIF 0x81
#define EP_RNODE_OUT   0x02
#define EP_RNODE_IN    0x82
#define EP_LOG_NOTIF   0x83
#define EP_LOG_OUT     0x04
#define EP_LOG_IN      0x84

static const tusb_desc_device_t device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    // Interface association: several functions in one device.
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = USB_VID,
    .idProduct = USB_PID,
    .bcdDevice = 0x0100,
    .iManufacturer = STR_MANUFACTURER,
    .iProduct = STR_PRODUCT,
    .iSerialNumber = STR_SERIAL,
    .bNumConfigurations = 1,
};

const uint8_t *tud_descriptor_device_cb(void) {
    return (const uint8_t *)&device;
}

#define CONFIG_LEN (TUD_CONFIG_DESC_LEN + 2 * TUD_CDC_DESC_LEN)

static const uint8_t configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, CONFIG_LEN, 0x00, 250),
    TUD_CDC_DESCRIPTOR(ITF_RNODE, STR_RNODE, EP_RNODE_NOTIF, 8, EP_RNODE_OUT, EP_RNODE_IN, 64),
    TUD_CDC_DESCRIPTOR(ITF_LOG, STR_LOG, EP_LOG_NOTIF, 8, EP_LOG_OUT, EP_LOG_IN, 64),
};

const uint8_t *tud_descriptor_configuration_cb(uint8_t index) {
    (void)index;
    return configuration;
}

static const char *const strings[] = {
    [STR_MANUFACTURER] = "fruit-bat",
    [STR_PRODUCT] = "Pico RNode",
    [STR_RNODE] = "RNode",
    [STR_LOG] = "RNode log",
};

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void)langid;
    static uint16_t desc[1 + 32];
    char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
    const char *s;
    if (index == STR_LANG) {
        desc[1] = 0x0409;           // English
        desc[0] = (uint16_t)((TUSB_DESC_STRING << 8) | 4);
        return desc;
    }
    if (index == STR_SERIAL) {
        pico_get_unique_board_id_string(serial, sizeof(serial));
        s = serial;
    } else if (index < sizeof(strings) / sizeof(strings[0]) && strings[index]) {
        s = strings[index];
    } else {
        return NULL;
    }
    size_t n = strlen(s);
    if (n > 32) n = 32;
    for (size_t i = 0; i < n; i++) desc[1 + i] = (uint8_t)s[i];
    desc[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * n + 2));
    return desc;
}
