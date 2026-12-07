#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 fruit-bat
# Generates the wiring diagram: a Pico 2 wired to one Core1262-868M HF, or
# two for the two-radio build (PICO_RNODE_RADIOS=2). Each module has its own
# 3.3 V regulator, fed from the USB 5 V (VBUS).
#
#   python3 docs/gen_wiring.py docs/pico-rnode-wiring.svg
#
# The pin maps match SX1262_PICO_CORE1262_HF and SX1262_PICO_CORE1262_HF_SPI1
# in include/sx1262-pico.h.
import sys

out = sys.argv[1]
W = 1200
PX0, PX1 = 230, 450          # Pico box
MX0, MX1 = 800, 1020         # module boxes
ANT_X = 1110
DY = 38                      # row pitch
GAP = 30                     # between the two modules' boxes

# Regulator stage, on the 5 V row
CIN_X, LDO_X0, LDO_X1, COUT_X = 510, 560, 660, 720

TO_MOD, TO_PICO, POWER, SUPPLY = "to_mod", "to_pico", "power", "supply"
RED, ORANGE, BLACK, BLUE, PURPLE, GREEN = "#c62828", "#e65100", "#212121", "#1565c0", "#6a1b9a", "#2e7d32"
SPACE = None                 # an empty row, room for the regulator

# (pico label, pico pin, module label, module pins, net, direction, colour)
modules = [
    {
        "title": "Core1262-868M HF",
        "sub": "radio 0 · SX1262 · 1.8 V TCXO",
        "optional": False,
        "rows": [
            ("VBUS (5 V)", "40", "3V3", "16", "", SUPPLY, ORANGE),
            SPACE,
            ("GND", "38", "GND", "7, 9, 10, 15", "GND", POWER, BLACK),
            ("GP2  SPI0 SCK", "4", "CLK", "5", "SCK", TO_MOD, BLUE),
            ("GP3  SPI0 TX", "5", "MOSI", "4", "MOSI", TO_MOD, BLUE),
            ("GP4  SPI0 RX", "6", "MISO", "3", "MISO", TO_PICO, BLUE),
            ("GP5  SPI0 CSn", "7", "CS", "6", "NSS", TO_MOD, BLUE),
            ("GP6", "9", "RESET", "2", "RESET", TO_MOD, PURPLE),
            ("GP7", "10", "BUSY", "1", "BUSY", TO_PICO, PURPLE),
            ("GP20", "26", "DIO1", "14", "IRQ", TO_PICO, PURPLE),
            ("GP21", "27", "TXEN", "12", "TXEN", TO_MOD, GREEN),
            ("GP22", "29", "RXEN", "11", "RXEN", TO_MOD, GREEN),
        ],
    },
    {
        "title": "Core1262-868M HF",
        "sub": "radio 1 · two-radio build only",
        "optional": True,
        "rows": [
            ("VBUS (5 V)", "40", "3V3", "16", "", SUPPLY, ORANGE),
            SPACE,
            ("GND", "23", "GND", "7, 9, 10, 15", "GND", POWER, BLACK),
            ("GP10  SPI1 SCK", "14", "CLK", "5", "SCK", TO_MOD, BLUE),
            ("GP11  SPI1 TX", "15", "MOSI", "4", "MOSI", TO_MOD, BLUE),
            ("GP12  SPI1 RX", "16", "MISO", "3", "MISO", TO_PICO, BLUE),
            ("GP13  SPI1 CSn", "17", "CS", "6", "NSS", TO_MOD, BLUE),
            ("GP14", "19", "RESET", "2", "RESET", TO_MOD, PURPLE),
            ("GP15", "20", "BUSY", "1", "BUSY", TO_PICO, PURPLE),
            ("GP16", "21", "DIO1", "14", "IRQ", TO_PICO, PURPLE),
            ("GP17", "22", "TXEN", "12", "TXEN", TO_MOD, GREEN),
            ("GP18", "24", "RXEN", "11", "RXEN", TO_MOD, GREEN),
        ],
    },
]

# Vertical layout: each module's box holds its rows plus the DIO2 row.
y = 150
for m in modules:
    m["y0"] = y
    m["top"] = y - 80
    last = y + DY * len(m["rows"])           # the DIO2 row
    m["bot"] = last + 40
    y = m["bot"] + GAP + 80
PICO_TOP, PICO_BOT = modules[0]["top"], modules[-1]["bot"]
H = PICO_BOT + 270

s = []
a = s.append
a(f'<svg xmlns="http://www.w3.org/2000/svg" width="{W}" height="{H}" viewBox="0 0 {W} {H}" '
  'font-family="DejaVu Sans, Helvetica, Arial, sans-serif" font-size="14">')
a('<title>Pico RNode wiring: Raspberry Pi Pico 2 to one or two Waveshare Core1262-868M HF modules, '
  'each with its own 3.3 V regulator</title>')
a(f'<rect width="{W}" height="{H}" fill="#ffffff"/>')
a(f'<text x="{W/2}" y="38" text-anchor="middle" font-size="20" font-weight="bold">'
  'Pico RNode: Raspberry Pi Pico 2 + Waveshare Core1262-868M HF</text>')


def box(x0, x1, top, bot, title, sub, optional=False):
    dash = ' stroke-dasharray="10 6"' if optional else ''
    fill = "#fafafa" if optional else "#f5f5f5"
    a(f'<rect x="{x0}" y="{top}" width="{x1-x0}" height="{bot-top}" rx="8" '
      f'fill="{fill}" stroke="#212121" stroke-width="2"{dash}/>')
    a(f'<text x="{(x0+x1)/2}" y="{top+26}" text-anchor="middle" font-weight="bold" font-size="16">{title}</text>')
    a(f'<text x="{(x0+x1)/2}" y="{top+46}" text-anchor="middle" font-size="12" fill="#555">{sub}</text>')


def arrow(x, y, right, colour):
    d = 7 if right else -7
    a(f'<polygon points="{x-d},{y-6} {x+d},{y} {x-d},{y+6}" fill="{colour}"/>')


def dot(x, y, colour):
    a(f'<circle cx="{x}" cy="{y}" r="3.5" fill="{colour}"/>')


def capacitor(x, y_top, y_gnd, colour, dash, label):
    """A capacitor from the supply line at y_top down to the GND line."""
    p1, p2 = y_top + 26, y_top + 34          # the plates
    a(f'<line x1="{x}" y1="{y_top}" x2="{x}" y2="{p1}" stroke="{colour}" stroke-width="2"{dash}/>')
    a(f'<line x1="{x-11}" y1="{p1}" x2="{x+11}" y2="{p1}" stroke="{BLACK}" stroke-width="3"/>')
    a(f'<line x1="{x-11}" y1="{p2}" x2="{x+11}" y2="{p2}" stroke="{BLACK}" stroke-width="3"/>')
    a(f'<line x1="{x}" y1="{p2}" x2="{x}" y2="{y_gnd}" stroke="{BLACK}" stroke-width="2"{dash}/>')
    dot(x, y_top, colour)
    dot(x, y_gnd, BLACK)
    a(f'<text x="{x+15}" y="{p2-1}" font-size="11" fill="#555">{label}</text>')


def regulator(y, y_gnd, dash):
    """5 V in from the Pico, 3.3 V out to the module, with its capacitors."""
    a(f'<line x1="{PX1}" y1="{y}" x2="{LDO_X0}" y2="{y}" stroke="{ORANGE}" stroke-width="3"{dash}/>')
    a(f'<line x1="{LDO_X1}" y1="{y}" x2="{MX0}" y2="{y}" stroke="{RED}" stroke-width="3"{dash}/>')
    capacitor(CIN_X, y, y_gnd, ORANGE, dash, "1 µF")
    capacitor(COUT_X, y, y_gnd, RED, dash, "1 µF")
    top, bot = y - 22, y + 30
    a(f'<rect x="{LDO_X0}" y="{top}" width="{LDO_X1-LDO_X0}" height="{bot-top}" rx="4" '
      'fill="#fff8e1" stroke="#212121" stroke-width="2"/>')
    cx = (LDO_X0 + LDO_X1) / 2
    a(f'<text x="{cx}" y="{y-5}" text-anchor="middle" font-size="12" font-weight="bold">LDO 3.3 V</text>')
    a(f'<text x="{cx}" y="{y+10}" text-anchor="middle" font-size="10" fill="#555">≥ 300 mA</text>')
    a(f'<text x="{LDO_X0+4}" y="{y+24}" font-size="9" fill="#555">IN</text>')
    a(f'<text x="{LDO_X1-4}" y="{y+24}" text-anchor="end" font-size="9" fill="#555">OUT</text>')
    a(f'<text x="{cx}" y="{bot-3}" text-anchor="middle" font-size="9" fill="#555">GND</text>')
    a(f'<line x1="{cx}" y1="{bot}" x2="{cx}" y2="{y_gnd}" stroke="{BLACK}" stroke-width="2"{dash}/>')
    dot(cx, y_gnd, BLACK)
    a(f'<text x="{(CIN_X + LDO_X0) / 2}" y="{y-7}" text-anchor="middle" font-size="12" fill="{ORANGE}">5 V</text>')
    a(f'<text x="{(COUT_X + MX0) / 2 - 8}" y="{y-7}" text-anchor="middle" font-size="12" fill="{RED}">3.3 V</text>')


box(PX0, PX1, PICO_TOP, PICO_BOT, "Raspberry Pi Pico 2", "RP2350")
mid = (PX1 + MX0) / 2

for m in modules:
    box(MX0, MX1, m["top"], m["bot"], m["title"], m["sub"], m["optional"])
    dash = ' stroke-dasharray="8 5"' if m["optional"] else ''
    gnd_y = next(m["y0"] + DY * i for i, r in enumerate(m["rows"]) if r and r[2] == "GND")
    for i, row in enumerate(m["rows"]):
        if row is SPACE:
            continue
        pl, pp, ml, mp, net, direction, col = row
        y = m["y0"] + DY * i
        if direction == SUPPLY:
            regulator(y, gnd_y, dash)
        else:
            width = 3 if direction == POWER else 2
            a(f'<line x1="{PX1}" y1="{y}" x2="{MX0}" y2="{y}" stroke="{col}" stroke-width="{width}"{dash}/>')
            # GND: label it clear of the regulator's ground lead
            nx = (CIN_X + (LDO_X0 + LDO_X1) / 2) / 2 if net == "GND" else mid
            a(f'<text x="{nx}" y="{y-7}" text-anchor="middle" font-size="12" fill="{col}">{net}</text>')
        dot(PX1, y, col)
        dot(MX0, y, RED if direction == SUPPLY else col)
        # names inside the boxes, pin numbers outside, above the wire
        a(f'<text x="{PX1-10}" y="{y+5}" text-anchor="end">{pl}</text>')
        a(f'<text x="{PX1+8}" y="{y-6}" font-size="11" fill="#555">{pp}</text>')
        a(f'<text x="{MX0+10}" y="{y+5}">{ml}</text>')
        a(f'<text x="{MX0-8}" y="{y-6}" text-anchor="end" font-size="11" fill="#555">{mp}</text>')
        if direction == TO_MOD:
            arrow(mid + 60, y, True, col)
        elif direction == TO_PICO:
            arrow(mid - 60, y, False, col)

    # DIO2: not connected
    y = m["y0"] + DY * len(m["rows"])
    a(f'<line x1="{MX0}" y1="{y}" x2="{MX0-30}" y2="{y}" stroke="#9e9e9e" stroke-width="2"/>')
    a(f'<path d="M{MX0-36},{y-6} l12,12 M{MX0-36},{y+6} l12,-12" stroke="#9e9e9e" stroke-width="2"/>')
    a(f'<text x="{MX0+10}" y="{y+5}" fill="#757575">DIO2</text>')
    a(f'<text x="{MX0-8}" y="{y-8}" text-anchor="end" font-size="11" fill="#555">13</text>')
    a(f'<text x="{MX0-44}" y="{y+5}" text-anchor="end" font-size="12" fill="#757575">not connected</text>')

    # Antenna on pin 8
    ay = m["y0"] + DY * 6
    a(f'<text x="{MX1-10}" y="{ay+5}" text-anchor="end">ANT</text>')
    a(f'<text x="{MX1+8}" y="{ay-6}" font-size="11" fill="#555">8</text>')
    a(f'<path d="M{MX1},{ay} H{ANT_X} V{ay-70}" fill="none" stroke="#212121" stroke-width="2"/>')
    dot(MX1, ay, BLACK)
    a(f'<path d="M{ANT_X},{ay-70} l-22,-30 h44 z" fill="none" stroke="#212121" stroke-width="2"/>')
    a(f'<text x="{ANT_X}" y="{ay+28}" text-anchor="middle" font-size="12">868 MHz</text>')
    a(f'<text x="{ANT_X}" y="{ay+44}" text-anchor="middle" font-size="12">antenna, 50 Ω</text>')

    # Module notes inside the box
    ny = m["y0"] + DY * 8
    for k, line in enumerate(("DIO3 drives the TCXO", "inside the module.", "",
                              "TXEN/RXEN select the", "RF switch: DIO2 does not.")):
        a(f'<text x="{MX1-12}" y="{ny + 18*k}" text-anchor="end" font-size="11" fill="#555">{line}</text>')

# Pico: USB to the host, and the LED
uy = modules[0]["y0"] + DY * 3
a(f'<rect x="{PX0-14}" y="{uy-18}" width="20" height="36" rx="3" fill="#bdbdbd" stroke="#212121"/>')
a(f'<text x="{PX0+14}" y="{uy+5}" font-size="12">USB</text>')
hx0, hx1 = 30, 170
a(f'<line x1="{hx1}" y1="{uy}" x2="{PX0-14}" y2="{uy}" stroke="#212121" stroke-width="3"/>')
a(f'<rect x="{hx0}" y="{uy-60}" width="{hx1-hx0}" height="120" rx="8" fill="#e3f2fd" stroke="#1565c0" stroke-width="2"/>')
for k, (line, bold) in enumerate((("Host", True), ("Reticulum", False), ("", False),
                                  ("if00: RNode (KISS)", False), ("if02: RNode log", False))):
    w = ' font-weight="bold"' if bold else ''
    fs = 14 if k < 2 else 11
    a(f'<text x="{(hx0+hx1)/2}" y="{uy-36 + 20*k}" text-anchor="middle" font-size="{fs}"{w}>{line}</text>')
a(f'<text x="{(hx0+hx1)/2}" y="{uy+80}" text-anchor="middle" font-size="11" fill="#555">USB powers everything:</text>')
a(f'<text x="{(hx0+hx1)/2}" y="{uy+96}" text-anchor="middle" font-size="11" fill="#555">VBUS = USB 5 V</text>')
ly = modules[0]["y0"] + DY * 9
for k, line in enumerate(("LED on GP25:", "lit while transmitting,", "flashes on receive")):
    a(f'<text x="{PX0+12}" y="{ly + 16*k}" font-size="11" fill="#555">{line}</text>')

# Legend and notes
gy = PICO_BOT + 40
a(f'<text x="40" y="{gy}" font-weight="bold">Notes</text>')
notes = [
    "Small grey numbers are physical pin numbers. Pico GND is also on pins 3, 8, 13, 18, 28 and 33.",
    "Module pins, viewed from the top with the antenna pad bottom left: 1–8 down the left side, 9–16 up the right.",
    "Each module has its own 3.3 V low-dropout regulator (LDO), fed from VBUS (pin 40, the USB 5 V), rated 300 mA or more:",
    "    for example an AP2112K-3.3 (600 mA), with 1 µF ceramic capacitors at its input and output, and its EN pin tied to IN.",
    "    A module transmitting at 22 dBm draws about 120 mA. With USB 2.0's 500 mA, two modules and the Pico fit.",
    "With one module at low power, its 3V3 can come from the Pico's 3V3(OUT) (pin 36) instead, without a regulator.",
    "Connect all four GND pins of each module. Radio 1 (dashed) is only for the two-radio build.",
    "Arrows show signal direction. SPI runs at 8 MHz. GPIO maps: SX1262_PICO_CORE1262_HF(_SPI1) in include/sx1262-pico.h.",
    "Never transmit without the antenna attached.",
]
for k, n in enumerate(notes):
    a(f'<text x="40" y="{gy + 22 + 20*k}" font-size="12">{n}</text>')

a('</svg>')
open(out, "w").write("\n".join(s) + "\n")
