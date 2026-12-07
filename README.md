# pico-rnode-sx1262

Semtech SX1262 LoRa radio support for
[pico-rnode-protocol](../pico-rnode-protocol), so a Raspberry Pi Pico with an
SX1262 module can act as an [RNode](https://unsigned.io/rnode/) for
Reticulum.

It comes as three thin layers, each usable on its own:

```
 pico_rnode_device            (pico-rnode-protocol)
        │  pico_rnode_radio_ops_t
 pico_rnode_sx1262            RNode adapter: settings, events, TX timeout
        │  sx1262_*()
 sx1262                       chip driver: plain C, no SDK
        │  sx1262_hal_t
 sx1262_pico                  Pico SPI/GPIO (hardware_spi, hardware_gpio)
```

| Layer | Files | Depends on |
|---|---|---|
| Chip driver | `include/sx1262.h`, `src/sx1262.c` | C library only |
| Pico HAL | `include/sx1262-pico.h`, `src/sx1262-pico.c` | Pico SDK |
| RNode adapter | `include/pico-rnode-sx1262.h`, `src/pico-rnode-sx1262.c` | `sx1262`, `pico_rnode_protocol` |

You can use the driver without the RNode adapter, as `apps/sx1262-ping` does.
To move to another microcontroller, write a new `sx1262_hal_t`: six
functions, two of them optional.

## Scripts

The scripts have defaults for the current setup: two Pico 2 + Core1262-868M
HF boards on USB, the Pico SDK in `../pico/pico-sdk`, and the sibling
repositories next to this one.

| Command | Does |
|---|---|
| `./build.sh` | Builds the host tests into `build/tests`, `pico-rnode.uf2` into `build/pico-rnode`, the test build of it (with the `cw` command) into `build/pico-rnode-test`, the two-radio multi-interface build into `build/pico-rnode-multi`, and `sx1262-ping.uf2` and `sx1262-listen.uf2` (at −9 dBm) and `sx1262-noise.uf2` into `build/sx1262-ping`. `./build.sh tests` or `./build.sh firmware` builds one part. |
| `./test.sh` | Runs the host tests. |
| `./test.sh hw [RUNS]` | Runs the host tests, flashes `pico-rnode` onto both boards, then runs Reticulum's end-to-end test over the air RUNS times, at 0 dBm. |
| `./test.sh hw-only [RUNS]` | The hardware part on its own. |
| `./test.sh multi [RUNS]` | Flashes the two-radio, multi-interface build onto both boards, then runs Reticulum's end-to-end test through `RNodeMultiInterface` RUNS times, over radio 0, at 0 dBm. Then it puts the normal build back. `RNODE_E2E_RADIOS=2` also configures radio 1: with no second module fitted, it fails to start and the test still passes over radio 0. |
| `./test.sh rnodeconf` | Flashes board A, then runs Reticulum's `rnodeconf` on it: provision the EEPROM with a throwaway key, TNC mode, restart, normal mode, wipe. Board A must start unprovisioned, and it ends unprovisioned again. |
| `./test.sh channel` | Flashes both boards, then tests channel activity sampling on board A: noise floor, channel load from board B's packets, and interference from a 3 s carrier sent by board B (twice), with interference avoidance off and on. It flashes the test build (which has the `cw` command), and puts the normal build back at the end. Board A's EEPROM is wiped at the end. With `FLASH=0`, both boards must already run the test build. |

If the desktop does not mount a board's BOOTSEL drive, `test.sh` mounts it
with `udisksctl`.

Each script lists its settings at the top. These include `BOARD_A` and
`BOARD_B` (the boards' USB serial numbers), `FLASH=0` to keep the firmware
already on the boards, `RETICULUM_PYTHON`, `RNODE_E2E_TXPOWER`,
`PICO_SDK_PATH` and `PING_TXPOWER_DBM`.

## The driver

- It never blocks for long. `sx1262_transmit()` starts a packet and returns.
  `sx1262_poll()` reports finished transmissions, received packets and
  CRC/header errors.
- `sx1262_channel_busy()` reports when a LoRa preamble or header is on the
  air, for CSMA and channel activity sampling. A preamble with no header
  after preamble + header time is treated as noise. `sx1262_rssi()` gives
  the RSSI now, for the noise floor and interference.
- `sx1262_transmit_cw()` sends an unmodulated carrier, for testing.
- Start-up follows the datasheet:
  - reset, then check the chip is there;
  - TCXO on DIO3 (optional), DC-DC or LDO regulator, full calibration, then a
    device error check;
  - optional DIO2 antenna switch, otherwise an external switch through the HAL.
- It applies the datasheet's chapter 15 workarounds:
  - 15.1: TX modulation quality;
  - 15.2: TX clamp;
  - 15.4: IQ polarity.
- Image calibration is repeated only when the band changes.
- Failed commands are detected. The chip reports the status of the previous
  command on every SPI transfer, so a failure anywhere in a sequence is caught.

## The RNode adapter

It applies settings the way the RNode firmware does, so other RNodes can hear
it:

- private sync word (LoRa 0x12), CRC on, explicit header, normal IQ;
- the preamble length and low data rate flag that `pico_rnode_device` works out;
- bandwidth rounded up to the next LoRa bandwidth;
- TX power clamped to −9…22 dBm.

A transmission that has not finished after twice its airtime plus 1 s is
abandoned. The radio goes back to receiving, and the host gets
`ERROR_TXFAILED`.

```c
static sx1262_pico_t board;
static sx1262_t chip;
static pico_rnode_sx1262_t radios;
static pico_rnode_device_t device;

static const sx1262_pico_config_t pins = SX1262_PICO_CORE1262_HF;
sx1262_pico_init(&board, &pins);
sx1262_init(&chip, &sx1262_pico_hal, &board, &SX1262_CORE1262_HF_CHIP);

sx1262_t *chips[] = { &chip };
pico_rnode_sx1262_init(&radios, chips, 1);
pico_rnode_device_init(&device, &info, &pico_rnode_sx1262_radio_ops, &radios, host_ops, host_ctx);
pico_rnode_sx1262_attach(&radios, &device);

for (;;) {
    uint32_t now = to_ms_since_boot(get_absolute_time());
    pico_rnode_sx1262_service(&radios, now);
    pico_rnode_device_poll(&device, now);
    // ... feed serial bytes to the command decoder ...
}
```

## Boards

`SX1262_PICO_CORE1262_HF` and `SX1262_CORE1262_HF_CHIP` describe a Waveshare
Core1262-868M HF wired as in `pico-radiolib-core1262-hf`:

![Wiring: Raspberry Pi Pico 2 to one or two Waveshare Core1262-868M HF modules](docs/pico-rnode-wiring.svg)

The dashed module is the second radio, for the two-radio build only (see
"Two radios: multi-interface" below). `docs/gen_wiring.py` generates the
diagram from the same pin maps as `sx1262-pico.h`.

Power: each module has its own 3.3 V low-dropout regulator (LDO), fed from
VBUS (pin 40, the USB 5 V).
- Any LDO rated 300 mA or more will do. One example is an AP2112K-3.3
  (600 mA), with 1 µF ceramic capacitors at its input and output and its
  EN pin tied to IN.
- A module transmitting at 22 dBm draws about 120 mA. The Pico's 3V3(OUT)
  is meant for loads under 300 mA, so it cannot power two modules at full
  power. Two modules and the Pico still fit within USB 2.0's 500 mA.
- With one module at low power, as in the tests here at 0 dBm, the module
  can take its 3.3 V from 3V3(OUT) (pin 36) instead. That is how the
  current boards are wired.

| Signal | Pico GPIO |
|---|---|
| SPI0 SCK / MOSI / MISO / CS | 2 / 3 / 4 / 5 |
| RESET / BUSY / DIO1 | 6 / 7 / 20 |
| TXEN / RXEN (RTC6603SP antenna switch) | 21 / 22 |

The module has a 1.8 V TCXO on DIO3. DIO2 does not drive its antenna switch.

`SX1262_PICO_CORE1262_HF_SPI1` is the pin map for a second module, for a
two-radio Pico RNode. All its pins are on the same side of the Pico:

| Signal | Pico GPIO | Pico pin |
|---|---|---|
| SPI1 SCK / MOSI / MISO / CS | 10 / 11 / 12 / 13 | 14 / 15 / 16 / 17 |
| RESET / BUSY / DIO1 | 14 / 15 / 16 | 19 / 20 / 21 |
| TXEN / RXEN | 17 / 18 | 22 / 24 |

Its power comes from its own 3.3 V regulator on VBUS, as in the diagram,
and its ground goes to Pico pin 23 (or any Pico GND).

For another board, fill in an `sx1262_pico_config_t` and an
`sx1262_chip_config_t` of your own.

## Pico RNode firmware

`apps/pico-rnode` is a complete RNode for Reticulum: a Pico 2 with a
Core1262-868M HF.

```
cd apps/pico-rnode
cmake -S . -B build -DPICO_BOARD=pico2
cmake --build build          # then copy build/pico-rnode.uf2 to the Pico
```

It appears as two USB serial ports:

| Port | Interface | Use |
|---|---|---|
| "RNode" | `…-if00` | Reticulum. KISS frames only. |
| "RNode log" | `…-if02` | Debug text: radio starts, every frame sent and received, errors reported to the host, EEPROM loads and saves, interference starting and stopping (and when it holds transmissions), stats and the channel's noise floor and load every minute, and the chip state when a radio start or transmission fails or overruns. |

Notes:
- The serial number is the board's unique ID, so the `/dev/serial/by-id`
  names stay the same from boot to boot.
- Opening either port at 1200 baud reboots the board into BOOTSEL, for
  reflashing.
- The LED is lit while transmitting and flashes for each packet received.
- Anything typed on the log port is ignored, unless the firmware was built
  with test commands (see below).

### Two radios: multi-interface

| CMake option | Default | Does |
|---|---|---|
| `PICO_RNODE_RADIOS` | 1 | Number of Core1262 modules: 1, or 2, with the second on SPI1 (`SX1262_PICO_CORE1262_HF_SPI1`). |
| `PICO_RNODE_MULTI` | OFF (ON for 2 radios) | The multi-interface protocol, for Reticulum's `RNodeMultiInterface`. A one-radio board can use it too. |

```
cmake -S . -B build-multi -DPICO_BOARD=pico2 -DPICO_RNODE_RADIOS=2
```

A Reticulum interface for it, with one `[[[...]]]` section per radio
(`vport` is the radio's index):

```
  [[Pico Multi RNode]]
    type = RNodeMultiInterface
    port = /dev/serial/by-id/usb-fruit-bat_Pico_RNode_<serial>-if00
    [[[Radio 0]]]
      interface_enabled = true
      vport = 0
      frequency = 868100000
      bandwidth = 125000
      txpower = 0
      spreadingfactor = 8
      codingrate = 5
    [[[Radio 1]]]
      interface_enabled = true
      vport = 1
      frequency = 869525000
      ...
```

How it behaves:
- Each radio has its own queue, CSMA, airtime limits and channel sampling.
- The log lines name the radio they are about.
- A module that is not fitted, or does not answer, is logged once at
  start-up and retried every 5 s. Turning that radio on fails with
  `ERROR_INITRADIO`, and the other radio keeps working.
- Reticulum does not log that error, because of
  [UPSTREAM-ISSUES.md 8](../pico-rnode-protocol/UPSTREAM-ISSUES.md). It
  still sees that the radio did not come on, and gives up on that radio
  only.
- The `cw` test command uses radio 0.
- TNC mode (settings stored by `rnodeconf -T`) applies to radio 0.

For dual-band hardware (sub-GHz plus 2.4 GHz), what Reticulum supports and
what this firmware would need, see [docs/dual-band.md](docs/dual-band.md).

### Test build

Built with `-DPICO_RNODE_TEST_COMMANDS=ON` (`build.sh` makes this build in
`build/pico-rnode-test`), the firmware takes one command on the log port:

| Command | Does |
|---|---|
| `cw MS` | Transmits an unmodulated carrier for MS milliseconds (at most 5000) at the radio's frequency and power, then goes back to receiving. The radio must be on and not transmitting. It is the interference source for `./test.sh channel`. |

It is off by default so that nothing typed on the log port can make a normal
board transmit outside the RNode protocol: the carrier bypasses CSMA and
the airtime limits. Mind the duty cycle limit when using it: 868.0–868.6 MHz
allows 36 s an hour, and each `./test.sh channel` run uses 6 s.

```
cd apps/pico-rnode
cmake -S . -B build-test -DPICO_BOARD=pico2 -DPICO_RNODE_TEST_COMMANDS=ON
cmake --build build-test
```

It identifies as firmware 1.74 on an AVR/ATmega2560 RNode with one radio (or two: see "Two radios" below),
which every Reticulum version accepts. A Reticulum interface for it:

```
  [[Pico RNode]]
    type = RNodeInterface
    port = /dev/serial/by-id/usb-fruit-bat_Pico_RNode_<serial>-if00
    frequency = 868100000
    bandwidth = 125000
    txpower = 0
    spreadingfactor = 8
    codingrate = 5
```

The RNode EEPROM is kept in flash, so `rnodeconf` can provision the board
(`--rom`), show its information (`-i`), switch between TNC mode (`-T`, radio
settings stored on the board, which starts its radio with them at power-up)
and normal mode (`-N`), and wipe it (`--eeprom-wipe`). Notes:
- It uses one page in the last but one 4 KB sector of flash. The last sector
  is avoided: RP2350 UF2 files include a block for 0x10FFFF00 (the
  RP2350-E10 workaround), which on a 4 MB flash falls on the last page, so
  copying a UF2 would erase the EEPROM. Reflashing keeps it.
- Writing flash pauses everything for about 50 ms. It happens 500 ms after
  the last EEPROM change, and only if the image changed.
- CMD_RESET restarts the chip and the device but not USB, so the serial
  port stays open, as it does on an AVR RNode. rnodeconf relies on this.
- The radio also works without provisioning, unlike the official firmware.

Firmware updates through rnodeconf are not supported; reflash with a UF2
instead.

## Using it in a Pico SDK project

```cmake
add_subdirectory(path/to/pico-kiss-protocol pico-kiss-protocol)
add_subdirectory(path/to/pico-rnode-protocol pico-rnode-protocol)
add_subdirectory(path/to/pico-rnode-sx1262 pico-rnode-sx1262)
target_link_libraries(my_app pico_stdlib sx1262_pico pico_rnode_sx1262 pico_rnode_kiss)
```

## Bring-up app

`apps/sx1262-ping` builds three firmwares. The first two use the same radio
settings as the RadioLib sketches: 868.2 MHz, 125 kHz, SF8, CR 4/5, sync
word 0x12, 7 dBm, 18-symbol preamble.

- `sx1262-ping` sends "pico-rnode-sx1262 ping N" every 30 s (plus up to 2 s
  of jitter) and prints everything it hears.
- `sx1262-listen` only listens.
- `sx1262-noise` measures the noise the radio sees, and never transmits.
  It reads the instantaneous RSSI (GetRssiInst) under different settings
  and prints the spread and the average power of the readings for each:
  - the Pico RNode setting (868.1 MHz, 125 kHz, boosted LNA gain);
  - the sampling rate;
  - LNA gain;
  - the antenna switch position: set to TX, it cuts the antenna off, which
    leaves the receiver's own noise;
  - bandwidths from 62.5 to 500 kHz;
  - frequencies across 863–870 MHz;
  - the Pico's regulator mode (GPIO 23) and system clock.

  It runs once when the serial port is opened. Then any key runs it again,
  and `w` prints the Pico RNode setting once a second for two minutes.

Either one can work with RadioLib's `pico-sx1262-hx-tx` / `-rx`.

```
cd apps/sx1262-ping
cmake -S . -B build -DPICO_BOARD=pico2 [-DPING_TXPOWER_DBM=-9] [-DPING_INTERVAL_MS=30000] [-DPING_TRACE=ON]
cmake --build build
```

- `PING_TXPOWER_DBM` sets the TX power; the default is 7 dBm, as in the
  RadioLib sketch.
- `PING_INTERVAL_MS` sets the time between pings; the default is 30 s.
  868.0–868.6 MHz allows a 1% duty cycle. A ping takes about 130 ms on air,
  so 30 s is about 0.4%. Whatever the setting, the next ping waits at least
  100 times the last one's airtime, so the app stays within 1%.
- `PING_TRACE` prints every SPI transaction, for bring-up.

The app waits up to 10 s for the serial port to be opened. If `init`
fails, it retries every 5 s and prints why: the failing opcode and status
byte, or the chip's error bits.

Output goes to USB serial.

## Tests

The host tests run the driver against a simulated SX1262 (`tests/sx1262_sim.c`).

- The simulator decodes the SPI command stream, keeps registers, the buffer
  and IRQ flags, and logs every command.
- The driver tests check the exact command bytes, which were worked out from
  the datasheet rather than from the driver.
- The adapter tests run two complete RNode stacks (device, adapter, driver and
  simulated chip) over a simulated channel. They cover split 508-byte packets,
  CSMA holding off for a busy channel, a transmission that never finishes,
  and a radio that fails to start.

```
cmake -S tests -B build/tests
cmake --build build/tests && ctest --test-dir build/tests --output-on-failure
```

The tests expect `pico-rnode-protocol` next to this repository. To use a
checkout elsewhere, pass `-DRNODE_ROOT=...`.

## Status

- Host tests pass, including under AddressSanitizer and UBSan.
- Tested on hardware on 2026-12-04 with two Pico 2 + Core1262-868M HF boards:
  - `sx1262-ping` exchanged packets both ways at −9 dBm, at about −56 dBm
    RSSI and 12.5 dB SNR.
  - `pico-rnode` passed Reticulum's end-to-end test five times out of five,
    at 0 dBm (Reticulum's minimum). The test is announce, path, link and
    echo, run as
    `pico-rnode-protocol/tests/e2e/run_e2e.py --ports <a>-if00 <b>-if00`.
    The path took 1–2 s, the link 4.6–9 s, and the link RTT was 3.5–7 s.
    The long RTT came from the test itself. The responder announced every
    3 s, and the initiator asked for the path every 0.5 s, and each request
    was answered with another announce. Every announce is about 0.5 s of
    airtime, and the RNode queue is first in, first out, so the link proof
    waited behind several of them. The busy channel also pushed the CSMA
    contention window into band 2, adding 0.36–0.7 s before every packet,
    as the ESP32 firmware does. Since 2026-12-05 the test announces once
    and asks for the path every 5 s. With fake RNodes the link RTT fell
    from 1.8–3.3 s to 1.0–1.3 s, which is the airtime of the request and
    proof plus two CSMA waits. Rerun on the boards with `./test.sh hw-only 5`,
    it passed five times out of five: path 1.1–1.7 s, link 2.2–3.3 s,
    link RTT 1.1–1.7 s.
- Tested against the RadioLib sketches (`pico-radiolib-core1262-hf`) on
  2026-12-05, with the sketches' power changed to −9 dBm. They were built
  against RadioLib as of April 2026: newer RadioLib replaced the
  `begin()` arguments the sketches use with a config struct.
  - RadioLib TX to `sx1262-listen`: every 255-byte packet arrived intact.
  - `sx1262-ping` to RadioLib RX: every ping arrived. RadioLib measured
    about −150 Hz of frequency error.
  - RadioLib TX to `pico-rnode`: the host got 254 bytes, because the first
    byte was taken as the RNode header, as an RNode would. In promiscuous
    mode the host got the raw 255 bytes.
  - `pico-rnode` to RadioLib RX: each frame had a one-byte header (random
    sequence number in the high nibble) before the payload. A 300-byte
    packet went out as two frames with the same header (split flag set),
    the second starting at byte 254.

- Channel activity sampling tested on 2026-12-05 (`./test.sh channel`), at
  0 dBm with the boards about a metre apart:
  - Noise floor −104 dBm, with no interference. That is real noise at the
    antenna, about 12 dB above the receiver's own noise; see "Noise floor"
    below.
  - Five 200-byte packets from board B: all received, channel load 38.6 %
    (2.8 s of 7.5 s).
  - Board B's carrier was reported as interference at −50 dBm. With
    interference avoidance off, board A transmitted through it. With it on
    (`CMD_DIS_IA`), board A held its packet, and board B received it 0.4 s
    after the carrier stopped.
  - With sampling every 3 ms, `./test.sh hw-only 3` still passed three times
    out of three.

- Noise floor, measured with `sx1262-noise` on 2026-12-06 (868.1 MHz,
  125 kHz):
  - Board A −105.5 dBm and board B −104.4 dBm, steady to ±0.2 dB over two
    minutes.
  - With the antenna switch set to TX, so the antenna is cut off, both read
    −117.5 dBm. That matches the theory for this receiver: −174 dBm/Hz,
    plus 51 dB for 125 kHz, plus a noise figure of about 6 dB. So the chip,
    the driver and the RSSI conversion are right, and the extra ~12 dB
    comes in through the antenna.
  - The extra noise is broadband: flat within ±1 dB across 863–870 MHz,
    and up 2.5–3 dB for each doubling of the bandwidth (−107, −104, −102
    and −99 dBm at 62.5, 125, 250 and 500 kHz).
  - LNA gain (power saving or boosted) and the sampling rate made no
    difference.
  - Part of the noise comes from the Pico itself and reaches the antenna:
    - switching the Pico 2's regulator to PWM mode (GPIO 23 high) made it
      6 dB worse on both boards;
    - the CPU at 48 MHz instead of 150 MHz made it about 2 dB better in one
      run.

    With the antenna cut off, neither change made any difference. So the
    noise is radiated from the board, not carried into the radio through
    the 3.3 V supply. Leave GPIO 23 low, as it is after reset.
  - Holding the other board in BOOTSEL made no difference.
  - Something else nearby transmits on 868.1 MHz: several 7 s signals at
    about −76 dBm, heard by both boards while neither was transmitting.
  - Not yet tried, because each needs the boards moved or rewired:
    - the antenna on a short cable away from the Pico and its wiring;
    - a ferrite on the USB cable;
    - a laptop running on battery.

    Each would show how much of the 12 dB comes from the board and how
    much from the PC and the room. Every dB off the floor is a dB more
    range.

- Multi-interface, tested on 2026-12-06 with one module per board (a
  second module per board is needed for two radios over the air):
  - Two-radio build, `./test.sh multi 3`: 3 of 3 passed through
    `RNodeMultiInterface`. Path 1.0–1.3 s, link 2.1–2.9 s, link RTT
    1.2–1.7 s, the same as single-interface.
  - The one-radio build with the multi-interface protocol also passed.
  - With radio 1 configured but not fitted:
    - the board logged "chip not found … not fitted?" once;
    - it answered radio 1's start with `ERROR_INITRADIO` and reported the
      radio off;
    - Reticulum gave up on radio 1 only;
    - radio 0 carried the test, which passed.

    This also found [UPSTREAM-ISSUES.md 8](../pico-rnode-protocol/UPSTREAM-ISSUES.md):
    `RNodeMultiInterface` reads every error report as data for interface 5.
  - The single-interface build still passed `./test.sh hw-only` after the
    change.
  - A receiving radio reports "interference" for about 6 ms at the start of
    each packet. The signal is there before the chip detects the LoRa
    preamble, and an RSSI over the floor with no LoRa carrier counts as
    interference, as in the firmware. It is harmless: the channel is busy
    then anyway.

Problems that only showed up on hardware:

- The SPI byte returned while the opcode is sent is undefined, and reads as
  0xAA. The status starts at the second byte.
- Straight after reset the status reports a failed command until the chip
  has accepted one. RadioLib also retries standby after reset.
- `sleep_us()` in the Pico HAL could doze for hundreds of milliseconds, so
  the main loop stalled. A transmission started in a stall hit its timeout
  at once (`ERROR_TXFAILED`), which Reticulum treats as fatal. The HAL now
  spins, and the adapter starts the TX timeout at its next service call.

The simulator models the first two, and the third has a host test.

## License

MIT, see [LICENSE](LICENSE).
