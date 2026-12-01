# ImageWriter II network bridge: design proposal

Status: Option A (Pi 1 + CUPS) chosen and implemented; see the README for setup.

## Goal

Make an Apple ImageWriter II reachable over Ethernet or WiFi (and optionally USB),
printing colour in single-colour blocks ordered yellow, magenta ("red"), cyan
("blue"), black, so the black and dark inks never get dragged into the yellow
band of the ribbon.

## 1. Is a PIC (or bitbanging) needed? No.

* The ImageWriter II printer port is a plain asynchronous serial port:
  300, 1200, 2400 or 9600 baud (DIP SW2-1/SW2-2, factory 9600), 8N1, with either
  hardware handshake (SW2-3 open, factory) or XON/XOFF (SW2-3 closed).
  *Source: ImageWriter II Technical Reference Manual, p.27-28, Table 2-1.*
* 9600 baud is trivial for any hardware UART: ESP8266, ESP32 or the Raspberry Pi's
  own UART or a USB-serial adapter. Nothing has to be bitbanged.
* The PIC in AirWriter (a PIC12F1840 running TashTalk) handles **LocalTalk**
  (230.4 kbit/s SDLC with FM0 encoding), not the printer serial link. Its printer
  side is just an RS-422 transceiver plus an RS-232 transceiver for the handshake
  line. A PIC only matters if you want to reach a LocalTalk-card ImageWriter, which
  is not this case.

### Electrical interface

The port "conforms to EIA RS-422 and RS-423, and is electrically compatible with
RS-232 devices" (manual p.5). The well-known Mac/Apple II mini-DIN-8 pinout
(to be confirmed with a meter on the actual printer before wiring):

| Pin | Signal                 | Bridge side                              |
|-----|------------------------|------------------------------------------|
| 1   | HSKo / DTR (printer ready, output) | RS-232 receiver → CTS input      |
| 2   | HSKi                   | not connected                            |
| 3   | TxD− (printer output)  | RS-232 receiver → RX (status, XON/XOFF, ID query) |
| 4   | GND                    | GND                                      |
| 5   | RxD− (printer input)   | RS-232 driver ← TX                       |
| 6   | TxD+                   | not connected                            |
| 7   | GPi                    | not connected                            |
| 8   | RxD+                   | tied to GND                              |

This matches the working 3-wire cable from Darren Goossens' page (DIN 3, 5, and
4+8 bridged to ground) plus pin 1 for hardware handshake.

Two pitfalls reported by others, both explained by the above:

* A bare 3.3 V/5 V TTL UART will not work: the printer's differential receiver
  needs a proper negative swing on RxD−. Use an RS-232 level shifter (MAX3232,
  works from 3.3 V) or a 3.3 V RS-422 transceiver (e.g. MAX3490/THVD1451, as in
  AirWriter).
* Some USB-serial adapters (CH340 cables) fail with this printer, while FTDI and
  Keyspan adapters work. A MAX3232 on a real UART avoids the question entirely.

**Handshake.** Use hardware handshake (factory setting): pin 1 drops when the
printer's buffer is full. Through a MAX3232 it arrives at the MCU/Pi active-low,
which is exactly what a UART CTS input expects. XON/XOFF also works (it needs the
RX line, which we wire anyway) and is the fallback if CTS wiring is awkward.

## 2. Printer command set (what the bridge has to emit)

Verified from the shysaur/ImageWriter2 driver and its printer simulator
(`citohapi.c`, `imwii_sim.py`); colour codes come from the simulator only.

| Function | Bytes |
|---|---|
| Reset | `ESC c` |
| Horizontal dot pitch | `ESC n` 72, `ESC N` 80, `ESC E` 96, `ESC e` 107, `ESC q` 120, `ESC Q` 136, `ESC p` 144, `ESC P` 160 dpi |
| Line-feed distance | `ESC T nn` (nn in 1/144 in, two ASCII digits). `ESC T16` = one 8-pin band at 72 dpi |
| Form length | `ESC H nnnn` (1/144 in) |
| Graphics | `ESC G nnnn` + nnnn bytes. One byte = one 8-dot column, **bit 0 = top pin** |
| Graphics run (RLE) | `ESC V nnnn c` repeats byte c nnnn times |
| Skip to column | `ESC F nnnn` |
| Uni/bidirectional | `ESC >` left-to-right only, `ESC <` bidirectional |
| Colour | `ESC K n`: 0 black, 1 yellow, 2 magenta, 3 cyan, 4 orange, 5 green, 6 purple |
| ID query | `ESC ?` (printer replies on its TxD; AirWriter uses this to detect the colour ribbon) |
| Reverse/forward line feed | `ESC r` / `ESC f` (**to be confirmed** on the printer; the manual's p.73 "Line Feed Direction" section was not readable online) |

We separate colours ourselves into Y, M, C and K planes and never use the mixed
colours 4-6, which internally print two inks anyway.

Vertical resolution is 72 dpi per pass (144 dpi with an interleaved second pass
offset by 1/144 in). Horizontal goes up to 160 dpi.

## 3. Colour block printing

For each block of N bands (one band = 8 pin rows = 16/144 in):

```
for colour in (yellow=1, magenta=2, cyan=3, black=0):
    if this colour's plane is empty in the whole block: skip it
    ESC K colour
    for each band in block:
        if band empty for this colour: just line feed
        else: graphics (trimmed left/right, RLE-compressed), CR, LF
    if not last colour: reverse-feed N bands back to the block start
advance to the next block
```

Details that matter for good registration:

* **Unidirectional printing** (`ESC >`) for colour jobs, configurable.
* **Backlash take-up**: after reversing N bands, reverse one or two extra bands
  and then feed forward the same amount, so the gears always approach the start
  line from the same direction.
* **Block height N** is a config value (default about 1 inch, i.e. 9 bands).
  Larger blocks mean fewer ribbon shifts but more paper travel backwards. Fanfold
  paper on the tractor reverses more reliably than single sheets. A calibration
  page with registration marks lets you pick N and the backlash value for your
  printer.
* **Skip empty space**: whole blank bands become line feeds, leading blank columns
  become `ESC F`, trailing blanks are dropped, which cuts print time a lot.
* The ribbon colour order is light to dark: yellow, magenta, cyan, black, as you
  asked. (AirWriter uses the same order, but per strip, i.e. N = 1.)

Data volume: at 9600 baud about 950 bytes/s. A full-bleed colour page at
160×72 dpi is roughly 4 × 99 bands × 1280 bytes ≈ 500 KB before compression.
Real pages compress to a fraction of that, and the printer's mechanics are slower
than the link anyway.

## 4. Architecture options

### Option A (recommended): Raspberry Pi 1 as a CUPS print server

```
Mac / PC / iPhone ──IPP/AirPrint──▶ Pi 1 (CUPS) ──UART + MAX3232──▶ ImageWriter II
                                      │
                         PDF → raster (Ghostscript/cups-filters)
                         rastertoiw2 (our filter): CMYK → dither → Y/M/C/K planes
                         → block ordering → ImageWriter escape codes
```

* Ethernet is built into the Pi 1 B; WiFi via any Linux-supported USB dongle.
* CUPS with Avahi advertises the printer as AirPrint/IPP Everywhere, so macOS,
  iOS, Windows and Linux print **without a client driver**. That is the main
  reason to prefer this: the colour-block logic lives in one place, and no
  computer needs an ImageWriter driver (modern macOS and Windows have none).
* Our code: a CUPS raster filter in C (Python is too slow on a Pi 1 for dithering
  full pages), a PPD, and an install script. Options exposed in the print dialog:
  quality (72/144 dpi vertical), horizontal dpi, colour/mono, block height,
  dither method (Floyd-Steinberg / Atkinson), bidirectional on/off.
* Connection to the printer: GPIO14/15 UART through a MAX3232 module (about
  2 EUR), printer switched to XON/XOFF (the Pi 1 A/B header has no CTS pin).
  Alternatively an FTDI USB-serial cable with the same mini-DIN wiring.
* Cost of the Pi 1: rendering a PDF page with Ghostscript at these low
  resolutions takes seconds to tens of seconds on its ARMv6, which is fine next to
  a printer that needs minutes per colour page. Use 32-bit Raspberry Pi OS Lite
  (check that the current image still supports the Pi 1).
* Bonus: the same filter works on any Linux/macOS CUPS machine, so it can also be
  installed directly on a computer with a USB-serial cable.

### Option B: ESP32 network-to-serial bridge

```
Computer (with ImageWriter driver) ──raw 9100/LPD──▶ ESP32 ──MAX3232──▶ printer
```

* Cheap, small, boots instantly, can live inside a little box on the printer.
* But an ESP32 cannot render PDFs or AirPrint jobs. The computer has to send
  ImageWriter codes, which means a driver on every client. To keep the colour-block
  rule, the ESP32 would have to parse the incoming stream, buffer bands in PSRAM
  and reorder them, which only works if the driver sends colour per band.
* AirWriter gets around this by doing all rendering in an iPhone app; that's a
  lot of client-side software to write.

### Option C: Pi + ESP32 later, for USB

"Optionally USB" is easiest as a later add-on, since the Pi 1 cannot act as a USB
device. Two ways:

* Connect the computer to the Pi over the network and skip USB entirely (any
  computer that can reach the network can print).
* If a USB plug is really wanted: an ESP32-S3 (native USB) or a Pi Zero in gadget
  mode can appear as a USB printer and forward the job over WiFi to the Pi's CUPS
  queue. Same driverless path, no ImageWriter codes on the computer.

### Recommendation

Option A: Pi 1 + CUPS + our own colour-block raster filter, with a MAX3232 module
and a mini-DIN-8 cable. It gives Ethernet and WiFi, driverless printing from every
OS including iPhone, and the colour logic in one testable program. USB can be added
later as in Option C.

## 5. Implementation plan (after confirmation)

1. `filter/`: `rastertoiw2` in C: CUPS raster in, ImageWriter II out. Separations,
   black generation, dithering, colour-block ordering, RLE, blank skipping.
2. `sim/`: an output simulator (render our byte stream to PNG, coloured per ink
   and numbered by pass order) so the ordering can be tested without the printer.
3. `ppd/`: PPD with the options above.
4. `hardware/`: wiring diagram for the MAX3232 and the mini-DIN-8 cable, plus a
   pin 1/3/5 checklist to verify with a meter.
5. `install/`: setup script for Raspberry Pi OS Lite: CUPS, Avahi, serial port
   config (disable the login console on the UART), queue creation.
6. `tools/calibrate`: registration test page to tune block height and backlash.

## 6. Open points to check on the real printer

* `ESC r` / `ESC f` reverse feed, and how far it reverses reliably.
* Pin 1 polarity and that hardware handshake works through the MAX3232.
* `ESC ?` reply format and whether it shows the colour ribbon.
* MacPalette II: if the result needs better colour, its approach (dithering,
  colour order) can be studied by decompiling the 68k code. Not needed for a first
  version.

## References

* AirWriter: https://hackaday.io/project/207077-airwriter
* shysaur/ImageWriter2 (CUPS driver, printer simulator): https://github.com/shysaur/ImageWriter2
* Pi print server thread: https://tinkerdifferent.com/threads/imagewriter-ii-pi-print-server-for-modern-retro-printing.4332/
* Linux + FTDI cable: https://darrengoossens.wordpress.com/2023/04/08/apple-imagewriter-ii-on-linux-and-probably-macos/
* MacPalette II: https://www.macintoshrepository.org/42706-macpalette-ii
* ImageWriter II Technical Reference Manual (mirrors.apple2.org.za)
