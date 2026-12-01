# imagewriter-ii-printing

Print on an Apple ImageWriter II from modern computers and phones, over
Ethernet or WiFi, using a Raspberry Pi (a Pi 1 is plenty) as a CUPS print
server. No PIC or other microcontroller is needed.

Colour pages are printed **in colour blocks**: a block of several bands is
printed in yellow, the paper is rolled back, the same block is printed in
magenta, then cyan, then black. Inks always go light to dark, which keeps
the lighter bands of the colour ribbon much cleaner than printing every ink
on every line.

```
Mac / PC / iPhone ──IPP / AirPrint──▶ Raspberry Pi (CUPS + rastertoiw2) ──serial──▶ ImageWriter II
```

## What's here

| Path | What |
|---|---|
| `filter/iw2.c`, `iw2.h` | the encoder: colour separation, dithering, colour-block ordering, ImageWriter II commands |
| `filter/rastertoiw2.c` | CUPS raster filter using the encoder |
| `filter/ppmtoiw2.c` | the same from a PPM/PGM image, for testing or printing images directly |
| `ppd/imagewriter2.ppd` | printer description with the options below |
| `sim/iw2sim.py` | simulator: reads printer data, checks it and renders a PNG preview |
| `tests/` | tests for geometry, ink order and paper movement (`make test`) |
| `tools/calibration.ps` | registration test page |
| `install/setup-pi.sh` | one-shot setup for Raspberry Pi OS Lite |
| `docs/design.md` | design notes and the reasoning behind them |
| `docs/hardware.md` | wiring, DIP switches, pin checks |

## Setup

1. Wire the Pi to the printer through a MAX3232 module and set the DIP
   switches as described in [docs/hardware.md](docs/hardware.md).
2. Install Raspberry Pi OS Lite (32-bit) on the Pi, connect it to the network,
   then:
   ```sh
   git clone https://github.com/dewi-ny-je/imagewriter-ii-printing
   cd imagewriter-ii-printing
   sudo install/setup-pi.sh            # or: sudo install/setup-pi.sh /dev/ttyUSB0
   sudo reboot
   ```
3. The printer then shows up on the network as "Apple ImageWriter II". Add it
   on a Mac, PC or iPhone like any network printer. Admin page:
   `http://<pi-name>.local:631/`.
4. Print `tools/calibration.ps` with the colour ribbon and tune the block
   height and backlash options until the coloured line segments line up.

## Print options

| Option | Choices | Default |
|---|---|---|
| Ribbon | Colour, Black | Colour |
| Quality | Draft 80×72, Normal 160×72, Best 160×144 dpi | Normal |
| Colour block height | 1 band (1/9 in) … 2 in | 1 in |
| Backlash take-up | 0 … 16/144 in | 4/144 in |
| Dithering | Floyd-Steinberg, Atkinson, Ordered | Floyd-Steinberg |
| Lighten (dot gain) | none … a lot | none |
| Black ink for greys | black only, half, colour only | black only |
| Bidirectional | off, on | off |
| End of page | exact feed, form feed | exact feed |

From the command line: `lp -o IW2BlockBands=6 -o Resolution=160x144dpi file.pdf`.

## Develop and test without a printer

```sh
sudo apt install build-essential libcups2-dev python3 python3-pil
make && make test
./build/ppmtoiw2 -r 160x72 image.ppm > out.iw2
python3 sim/iw2sim.py out.iw2 --png preview.png --log
```

## Still to verify on real hardware

* Reverse feed with `ESC r` and how accurately the paper returns. This sets the
  best block height and backlash value.
* The mini-DIN pin assignment on your printer (see the meter check in
  docs/hardware.md).
