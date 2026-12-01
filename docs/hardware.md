# Wiring the Raspberry Pi to the ImageWriter II

## Parts

* Raspberry Pi 1 (any model; Model B has Ethernet built in, add a USB WiFi
  dongle for WiFi).
* A MAX3232 RS-232 level shifter module that runs on 3.3 V (the small boards
  with four pins on one side and a DB-9 on the other, or a bare 16-pin module).
* A mini-DIN-8 male plug (or a cut Apple "System Peripheral-8" / Mac modem cable).
* A few jumper wires.

No microcontroller is needed: the printer talks plain asynchronous serial at
up to 9600 baud, which the Pi's own UART handles.

## Printer DIP switches

Switch bank 2 (under the cover on the right-hand side, see the manual p.27-28):

| Switch | Setting | Meaning |
|---|---|---|
| SW2-1, SW2-2 | both **closed** (factory) | 9600 baud |
| SW2-3 | **closed** | XON/XOFF handshake (recommended with the Pi, see below) |
| SW2-4 | open (factory) | option card disabled |
| SW2-5, SW2-6 | leave as is | hammer timing, factory set |

Also check that bank 1 does **not** add an automatic line feed after carriage
return. The filter sends its own line feeds; an extra one after every CR would
stretch the image.

## Why XON/XOFF

The printer also offers hardware handshake on its HSKo/DTR line, but the
Pi 1's UART handshake pin (CTS0) isn't on the 26-pin header of the A/B models.
XON/XOFF only needs the data lines, which we wire anyway. The filter only sends
data to the printer, so the XON/XOFF bytes (0x11/0x13) only travel from printer
to Pi, and binary graphics data is not affected.

If you'd rather use hardware handshake, use an FTDI USB-serial adapter whose CTS
input is wired to the printer's HSKo pin, set SW2-3 open, and use `flow=rtscts`
in the printer URI (see `install/setup-pi.sh`).

## Pins: identify them with a meter first

Mini-DIN pin numbers are easy to mirror (looking at the socket vs the plug's
solder side swaps 3↔5, 6↔8, 1↔2), and published cable diagrams disagree. So
check the printer's socket before soldering. With the printer **on and
selected**, measure DC voltage from each pin to pin 4 (ground, check that it
connects to the shield):

| Pin (printer socket, usual numbering) | Signal | What you should measure |
|---|---|---|
| 1 | HSKo / DTR, printer ready (output) | positive (+5 to +10 V) when selected, negative after pressing SELECT to deselect |
| 2 | HSKi (input) | about 0 V, unused |
| 3 | TxD−, data from printer | negative (about −5 V) while idle |
| 4 | Ground | 0 V |
| 5 | RxD−, data into printer | about 0 V (input) |
| 6 | TxD+, data from printer | positive while idle (opposite of pin 3) |
| 7 | GPi | unused |
| 8 | RxD+, data into printer | about 0 V (input) |

The output pin that idles negative is TxD−. The pin that follows SELECT is
HSKo. The two inputs sit near 0 V.

## Wiring

```
 Raspberry Pi header           MAX3232 module               ImageWriter II mini-DIN-8
 pin 1  3.3 V  ───────────────  VCC
 pin 6  GND    ───────────────  GND  ──────────────────────  pin 4 (GND)
                                                     └─────  pin 8 (RxD+, grounded)
 pin 8  GPIO14 (TXD) ─────────  T1IN   T1OUT ─────────────  pin 5 (RxD−, into printer)
 pin 10 GPIO15 (RXD) ─────────  R1OUT  R1IN  ─────────────  pin 3 (TxD−, from printer)
```

Notes:

* Grounding RxD+ (pin 8) turns the printer's RS-422 input into an RS-232/RS-423
  style single-ended input. This is how Macs drive RS-232 devices, and how the
  working FTDI cable on Darren Goossens' page is wired.
* A bare 3.3 V GPIO pin wired directly to the printer will **not** work, because
  the input needs a negative swing. Always go through the MAX3232.
* On MAX3232 boards with a DB-9 socket the module side is usually: DB-9 pin 2 =
  module output (T1OUT), pin 3 = module input (R1IN), pin 5 = ground. Check your
  board's silkscreen or trace it with a meter.
* Optional, for hardware handshake: MAX3232 R2IN ← printer pin 1 (HSKo), R2OUT →
  a GPIO. Not used by the default setup.

## Sanity test before installing CUPS

With the wiring done and the UART enabled (the setup script does this), print
a line of text:

```sh
stty -F /dev/serial0 9600 cs8 -parenb -cstopb ixon -crtscts raw
printf 'Hello from the Pi\r\n' > /dev/serial0
```

If you get garbage, the baud rate or the data pins are wrong. If you get
nothing, check the DIP switches, the SELECT light, and pins 3/5.
