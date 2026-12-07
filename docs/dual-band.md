# Dual-band radios: sub-GHz and 2.4 GHz

Some LoRa hardware covers two bands, for example 868 MHz and 2.4 GHz. This
note covers three things: whether Reticulum can use such hardware, what the
Pico RNode would need to support it, and which hardware we recommend.

Sources checked: Reticulum 1.6.2 (commit `88bbf939`), and RNode_Firmware
commit `56775c51`. See [UPSTREAM-ISSUES.md](../../pico-rnode-protocol/UPSTREAM-ISSUES.md)
for the versions examined.

## Two kinds of "dual band"

| | One chip, two bands | Two chips |
|---|---|---|
| Example | Semtech LR1121 | SX1262 (sub-GHz) and SX1280 (2.4 GHz), on one board or as two modules |
| Bands at once | One. It is a single transceiver, tuned to one band at a time | Both. Each chip is a separate radio |
| How Reticulum sees it | One interface, on the band you configure | Two interfaces, through `RNodeMultiInterface` |

## What Reticulum supports today

**One radio, any band: `RNodeInterface`**

`RNodeInterface` accepts any frequency from 137 MHz to 3 GHz (`FREQ_MIN` and
`FREQ_MAX` in `RNodeInterface.py`). A one-chip dual-band module works as an
ordinary RNode on whichever band you configure.

**Several radios: `RNodeMultiInterface`**

When Reticulum connects, the device reports the type of each radio
(`CMD_INTERFACES`). Reticulum then checks each radio's frequency against its
type's band (in `RNodeMultiInterface.py`):

| Reported type | Codes | Frequencies allowed |
|---|---|---|
| SX127x / SX1276 / SX1278 | 0x00 / 0x01 / 0x02 | 137 MHz – 1 GHz |
| SX126x / SX1262 | 0x10 / 0x11 | 137 MHz – 1 GHz |
| SX128x / SX1280 | 0x20 / 0x21 | 2.2 – 2.6 GHz |

Any other type is rejected ("Invalid interface type configured").

What follows from this:
- A device with an SX1262 and an SX1280 works with Reticulum as it is. It
  appears as two interfaces, one per band, and Reticulum routes between
  them like any other pair of interfaces.
- There is no type for the LR11xx family, and each radio slot is tied to
  one band. A one-chip dual-band radio cannot appear as both a sub-GHz and a
  2.4 GHz interface without a change to Reticulum.
- Two upstream issues apply to any multi-interface device:
  - [issue 2](../../pico-rnode-protocol/UPSTREAM-ISSUES.md#2-rnodemultiinterface-start-up-race):
    the start-up race for the second radio;
  - [issue 8](../../pico-rnode-protocol/UPSTREAM-ISSUES.md#8-rnodemultiinterface-reads-every-error-report-as-interface-5-data):
    error reports are ignored.

**Firmware**

The official RNode firmware has an SX128x driver (`sx128x.cpp`), but no
LR11xx support in the commit examined. The CE fork has not been checked.

## Option A: one chip (LR1121)

**Changes needed in the Pico RNode:**
- A new driver. The LR11xx command set differs from the SX126x's: 16-bit
  opcodes, different setup, and RF switching across several antenna paths
  (sub-GHz low and high power, and 2.4 GHz).
- An adapter, like `pico-rnode-sx1262.c`.

**Limits:**
- One band at a time.
- Showing it to Reticulum as two interfaces would mean hopping between
  bands. The radio would then be deaf on the band it is not on, and both
  listen-before-talk and reception would suffer. Not recommended.
- For Reticulum, it would be a single `RNodeInterface` on one band.

## Option B: two chips (SX1262 + SX1280)

This builds on the multi-interface firmware already done
(`PICO_RNODE_RADIOS=2`, see the README).

**Changes needed:**

1. **SX1280 driver.** It uses the same SPI framing and BUSY handshake as the
   SX1262, but different commands and parameters:
   - LoRa bandwidths of 203.125, 406.25, 812.5 and 1625 kHz;
   - its own modulation and packet parameters;
   - its own RSSI scaling.

   It would follow `sx1262.c`, with a simulated chip and byte-exact tests
   worked out from the datasheet.
2. **SX1280 adapter.** It implements the device's radio ops for the SX1280,
   as `pico-rnode-sx1262.c` does for the SX1262. It snaps a requested
   bandwidth to the nearest one the chip supports.
3. **A dispatcher.** The device library takes one radio ops table for all
   interfaces (`pico_rnode_device_init`). With mixed chips, a small layer
   would pass each interface's calls to that chip's adapter. It would be
   about 50 lines, and could live in pico-rnode-protocol as a helper.
4. **Identity.** `radio_type = { PICO_RNODE_RADIO_SX1262, PICO_RNODE_RADIO_SX1280 }`.
   The field and the codes already exist.
5. **Band checks per radio.** A 2.4 GHz setting sent to the SX1262, or the
   reverse, should fail cleanly with `ERROR_INITRADIO`.
6. **Tests:**
   - fake-rnode gains a radio type per interface;
   - an end-to-end run with one sub-GHz and one 2.4 GHz radio;
   - on hardware, `./test.sh multi`, with the second radio carrying
     traffic.

**Unchanged:**
- the KISS/RNode protocol library;
- queues, carrier sensing, airtime limits and channel sampling;
- multi-interface framing and the EEPROM;
- the Pico wiring for a second module: SPI1 on GPIO 10–18, with its own
  3.3 V regulator, as in [the wiring diagram](pico-rnode-wiring.svg).

**Reticulum configuration.** Give the 2.4 GHz radio a bandwidth the chip
supports. Otherwise the value is snapped, and Reticulum stops that radio
with "Radio state mismatch".

```
  [[Pico Dual-Band RNode]]
    type = RNodeMultiInterface
    port = /dev/serial/by-id/usb-fruit-bat_Pico_RNode_<serial>-if00
    [[[868 MHz]]]
      interface_enabled = true
      vport = 0
      frequency = 868100000
      bandwidth = 125000
      txpower = 0
      spreadingfactor = 8
      codingrate = 5
    [[[2.4 GHz]]]
      interface_enabled = true
      vport = 1
      frequency = 2427000000
      bandwidth = 812500
      txpower = 0
      spreadingfactor = 7
      codingrate = 5
```

## Things to keep in mind

- **Regulations.** 2.4 GHz has its own rules on power and on how the band
  is shared. They are not 868 MHz's 1% duty cycle. Check them for your
  module, especially modules with a power amplifier.
- **Antennas.** Each band needs its own antenna.
- **Range.** For the same power, range at 2.4 GHz is much shorter than at
  868 MHz.
- **Power.** SX1280 modules with a power amplifier draw more current when
  transmitting. Give each module its own regulator, as in the wiring
  diagram.
- **Data rate.** The 2.4 GHz link can carry much more than the 868 MHz one.
  The USB serial link and the RNode queue should keep up, but measure it.

## Recommendation

Use **two chips**: an SX1262 module and an SX1280 module on each Pico, or a
board that carries both.

- It gives both bands at once: range at 868 MHz and speed at 2.4 GHz,
  through one USB connection.
- Reticulum supports it today, through `RNodeMultiInterface`.
- It fits what is already built. The multi-interface firmware, the second
  SPI bus and the power arrangement are done. The main new work is the
  SX1280 driver, in the same pattern as the SX1262 one.

A one-chip LR1121 module only gives one band at a time, and needs a harder
driver. Use it only if a single band, chosen in the configuration, is
enough.

To test option B over the air, each of the two boards needs an SX1280 module
fitted alongside its SX1262.
