#!/usr/bin/env python3
"""Tests for the ImageWriter II encoder: geometry, ink order, colour blocks.

Run with `make test` (needs build/ppmtoiw2).
"""
import os
import random
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'sim'))
import iw2sim  # noqa: E402

PPMTOIW2 = os.path.join(ROOT, 'build', 'ppmtoiw2')
RANK = {'yellow': 0, 'magenta': 1, 'cyan': 2, 'black': 3}

WHITE = (255, 255, 255)
YELLOW = (255, 255, 0)
MAGENTA = (255, 0, 255)
CYAN = (0, 255, 255)
RED = (255, 0, 0)      # magenta + yellow
GREEN = (0, 255, 0)    # cyan + yellow
BLUE = (0, 0, 255)     # cyan + magenta
BLACK = (0, 0, 0)      # black only (full black generation)
INKS_OF = {
    WHITE: set(), YELLOW: {'yellow'}, MAGENTA: {'magenta'}, CYAN: {'cyan'},
    RED: {'magenta', 'yellow'}, GREEN: {'cyan', 'yellow'}, BLUE: {'cyan', 'magenta'},
    BLACK: {'black'},
}


def make_ppm(pixels):
    h, w = len(pixels), len(pixels[0])
    body = bytes(v for row in pixels for px in row for v in px)
    return b'P6\n%d %d\n255\n' % (w, h) + body


def run(pixels, *args):
    with tempfile.NamedTemporaryFile(suffix='.ppm', delete=False) as f:
        f.write(make_ppm(pixels))
        name = f.name
    try:
        out = subprocess.run([PPMTOIW2, *args, name], check=True,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout
    finally:
        os.unlink(name)
    pages = iw2sim.simulate(out)
    return out, pages


def random_image(w, h, seed, palette=(WHITE, YELLOW, MAGENTA, CYAN, RED, GREEN, BLUE, BLACK)):
    rnd = random.Random(seed)
    img = [[WHITE] * w for _ in range(h)]
    # rectangles of solid colour, so that runs and blank areas both occur
    for _ in range(25):
        x0, y0 = rnd.randrange(w), rnd.randrange(h)
        x1, y1 = min(w, x0 + rnd.randrange(1, 60)), min(h, y0 + rnd.randrange(1, 40))
        col = rnd.choice(palette)
        for y in range(y0, y1):
            for x in range(x0, x1):
                img[y][x] = col
    # some single pixels to exercise every pin
    for _ in range(200):
        img[rnd.randrange(h)][rnd.randrange(w)] = rnd.choice(palette)
    return img


def expected_dots(img, vdpi, ink):
    ystep = 144 // vdpi
    return {(x, y * ystep) for y, row in enumerate(img) for x, px in enumerate(row)
            if ink in INKS_OF[px]}


class Geometry(unittest.TestCase):
    def check(self, res, bands):
        vdpi = int(res.split('x')[1])
        img = random_image(173, 150, seed=vdpi * 100 + bands)
        _, pages = run(img, '-r', res, '-b', str(bands))
        self.assertEqual(len(pages), 1)
        pg = pages[0]
        for ink in RANK:
            self.assertEqual(pg.dots(ink), expected_dots(img, vdpi, ink),
                             f'{ink} dots differ at {res}, {bands} bands')

    def test_72dpi_vertical(self):
        self.check('160x72', 9)

    def test_144dpi_vertical(self):
        self.check('160x144', 9)

    def test_one_band_blocks(self):
        self.check('80x144', 1)

    def test_odd_block_size(self):
        self.check('120x72', 5)


class InkOrder(unittest.TestCase):
    def test_blocks_go_light_to_dark(self):
        img = random_image(200, 300, seed=7)
        bands = 6
        _, (pg,) = run(img, '-r', '160x144', '-b', str(bands))
        block_h = bands * 16
        last_block, last_rank = -1, -1
        for p in pg.passes:
            block = p.y // block_h
            self.assertGreaterEqual(block, last_block, 'went back to an earlier block')
            if block != last_block:
                last_block, last_rank = block, -1
            self.assertGreaterEqual(RANK[p.ink], last_rank,
                                    f'{p.ink} printed after a darker ink in block {block}')
            last_rank = RANK[p.ink]

    def test_ink_selected_once_per_block(self):
        # every ink present in every band: 4 selections and 3 reverse feeds per block
        w, h = 64, 72 * 3  # three 1-inch blocks at 72 dpi
        img = [[(RED if x % 2 else BLUE) if y % 3 else BLACK for x in range(w)] for y in range(h)]
        out, (pg,) = run(img, '-r', '72x72', '-b', '9')
        self.assertEqual(out.count(b'\x1bK'), 4 * 3)
        self.assertEqual(pg.reverse_feeds, 3 * 3)
        inks = [p.ink for p in pg.passes]
        per_block = len(inks) // 3
        self.assertEqual(inks[:per_block],
                         ['yellow'] * 9 + ['magenta'] * 9 + ['cyan'] * 9 + ['black'] * 9)

    def test_empty_ink_is_skipped(self):
        img = [[YELLOW if x < 10 else BLACK for x in range(40)] for _ in range(72)]
        out, (pg,) = run(img, '-r', '72x72', '-b', '9')
        self.assertEqual({p.ink for p in pg.passes}, {'yellow', 'black'})
        self.assertEqual(out.count(b'\x1bK'), 2)
        self.assertEqual(pg.reverse_feeds, 1)

    def test_mono_sends_no_ink_commands(self):
        img = random_image(100, 100, seed=3)
        out, (pg,) = run(img, '-m', '-r', '160x72')
        self.assertNotIn(b'\x1bK', out)
        self.assertEqual(pg.reverse_feeds, 0)
        self.assertTrue(pg.passes)


class Paper(unittest.TestCase):
    def test_page_ends_at_page_length(self):
        img = random_image(50, 100, seed=1)
        _, (pg,) = run(img, '-r', '72x72', '-l', '11')
        self.assertEqual(pg.end_y, 11 * 144)

    def test_blank_page_feeds_whole_page(self):
        img = [[WHITE] * 30 for _ in range(30)]
        out, (pg,) = run(img, '-r', '72x72', '-l', '2')
        self.assertEqual(pg.passes, [])
        self.assertEqual(pg.end_y, 2 * 144)

    def test_backlash_approaches_from_above(self):
        img = [[WHITE] * 20] * 16 + [[RED] * 20 for _ in range(16)]
        out, _ = run(img, '-r', '72x72', '-k', '6')
        # band at y=32/144: reverse 16 + 6, then forward 6
        self.assertIn(b'\x1br\x1bT22\n\x1bf\x1bT06\n', out)

    def test_backlash_never_goes_above_top_of_form(self):
        img = [[RED] * 20 for _ in range(8)]
        out, (pg,) = run(img, '-r', '72x72', '-k', '6')
        self.assertEqual(pg.reverse_feeds, 0)  # first band at y=0: nothing to reverse

    def test_formfeed_option(self):
        img = [[BLACK] * 20 for _ in range(16)]
        out, (pg,) = run(img, '-r', '72x72', '-F', '-l', '11')
        self.assertTrue(pg.formfeed)
        self.assertIn(b'\x1bH1584', out)


if __name__ == '__main__':
    unittest.main(verbosity=2)
