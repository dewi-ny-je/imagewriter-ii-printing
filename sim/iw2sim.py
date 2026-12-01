#!/usr/bin/env python3
"""ImageWriter II stream simulator.

Parses the bytes our filter sends to the printer, tracks the paper position
(including reverse feeds) and records every dot with its ink and the order in
which it was printed. Used by the tests, and to preview output as PNG:

    python3 sim/iw2sim.py out.iw2 --png preview.png [--log]

Only the commands the filter uses are interpreted; anything else raises, so
the tests catch stray bytes.
"""
import argparse
import sys
from dataclasses import dataclass, field

ESC = 0x1B
PITCH = {ord('n'): 72, ord('N'): 80, ord('E'): 96, ord('e'): 107,
         ord('q'): 120, ord('Q'): 136, ord('p'): 144, ord('P'): 160}
INKS = {0: 'black', 1: 'yellow', 2: 'magenta', 3: 'cyan'}


@dataclass
class Pass:
    seq: int
    ink: str
    y: int            # paper position of the top pin, 1/144 in
    x0: int           # first dot column
    cols: list        # graphics bytes (bit 0 = top pin)


@dataclass
class Page:
    hdpi: int = 72
    passes: list = field(default_factory=list)
    reverse_feeds: int = 0
    end_y: int = 0
    formfeed: bool = False

    def dots(self, ink=None):
        """Set of (x, y) dots, y in 1/144 in, optionally for one ink."""
        out = set()
        for p in self.passes:
            if ink and p.ink != ink:
                continue
            for i, b in enumerate(p.cols):
                for pin in range(8):
                    if b >> pin & 1:
                        out.add((p.x0 + i, p.y + 2 * pin))
        return out


class ParseError(Exception):
    pass


def simulate(data: bytes):
    pages = []
    pg = Page()
    i = 0
    y = 0
    x = 0
    lf = 24          # printer default 6 lpi = 24/144
    forward = True
    ink = 'black'
    hdpi = 72
    seq = 0
    pending_cols = None  # graphics of the current line, flushed on CR
    in_rev = False

    def num(n):
        nonlocal i
        s = data[i:i + n]
        if len(s) != n or not s.isdigit():
            raise ParseError(f'bad number at {i}: {s!r}')
        i += n
        return int(s)

    def flush_line():
        nonlocal pending_cols, seq
        if pending_cols:
            x0, cols = pending_cols
            pg.passes.append(Pass(seq, ink, y, x0, cols))
            seq += 1
        pending_cols = None

    def add_cols(bs):
        nonlocal pending_cols, x
        if pending_cols is None:
            pending_cols = (x, [])
        x0, cols = pending_cols
        # pad if the head moved with ESC F inside a line
        while x0 + len(cols) < x:
            cols.append(0)
        cols.extend(bs)
        x += len(bs)

    while i < len(data):
        c = data[i]
        i += 1
        if c == 0:
            continue
        if c == 0x0D:
            flush_line()
            x = 0
        elif c == 0x0A:
            flush_line()
            y += lf if forward else -lf
            if y < 0:
                raise ParseError('paper reversed above top of form')
        elif c == 0x0C:
            flush_line()
            pg.end_y = y
            pg.formfeed = True
            pg.hdpi = hdpi
            pages.append(pg)
            pg = Page()
            y = 0
        elif c == ESC:
            cmd = data[i]
            i += 1
            if cmd in PITCH:
                hdpi = PITCH[cmd]
                pg.hdpi = hdpi
            elif cmd == ord('c'):
                lf, forward, ink, x = 24, True, 'black', 0
            elif cmd in (ord('<'), ord('>')):
                pass
            elif cmd == ord('f'):
                forward = True
            elif cmd == ord('r'):
                forward = False
                pg.reverse_feeds += 1
            elif cmd == ord('T'):
                lf = num(2)
            elif cmd == ord('H'):
                num(4)
            elif cmd == ord('K'):
                k = num(1)
                if k not in INKS:
                    raise ParseError(f'unexpected ink {k}')
                flush_line()
                ink = INKS[k]
            elif cmd == ord('F'):
                x = num(4)
            elif cmd == ord('G'):
                n = num(4)
                add_cols(list(data[i:i + n]))
                i += n
            elif cmd == ord('V'):
                n = num(4)
                add_cols([data[i]] * n)
                i += 1
            else:
                raise ParseError(f'unknown command ESC {chr(cmd)!r} at {i - 2}')
        else:
            raise ParseError(f'unexpected byte {c:#x} at {i - 1}')
    flush_line()
    if pg.passes or y:
        pg.end_y = y
        pg.hdpi = hdpi
        pages.append(pg)
    return pages


def render_png(page: Page, path, scale=3):
    from PIL import Image, ImageDraw
    rgb = {'yellow': (255, 220, 0), 'magenta': (220, 0, 120),
           'cyan': (0, 150, 220), 'black': (0, 0, 0)}
    maxx = max((p.x0 + len(p.cols) for p in page.passes), default=1)
    w = int(maxx * 144 / page.hdpi * scale / 2) + 4
    h = int(max(page.end_y, 1) * scale / 2) + 4
    # multiply-blend the inks onto white paper
    img = Image.new('RGB', (w, h), (255, 255, 255))
    for ink, col in rgb.items():
        layer = Image.new('RGB', (w, h), (255, 255, 255))
        d = ImageDraw.Draw(layer)
        r = scale * 0.6
        for (x, y) in page.dots(ink):
            cx = x * 144 / page.hdpi * scale / 2
            cy = y * scale / 2
            d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=col)
        from PIL import ImageChops
        img = ImageChops.multiply(img, layer)
    img.save(path)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('stream')
    ap.add_argument('--png', help='write a preview of page 1')
    ap.add_argument('--log', action='store_true', help='print every pass in order')
    a = ap.parse_args()
    pages = simulate(open(a.stream, 'rb').read())
    for n, pg in enumerate(pages, 1):
        print(f'page {n}: {len(pg.passes)} passes, {pg.reverse_feeds} reverse feeds, '
              f'ends at {pg.end_y / 144:.2f} in')
        if a.log:
            for p in pg.passes:
                print(f'  #{p.seq:4d} {p.ink:8s} y={p.y:5d}/144 x={p.x0}..{p.x0 + len(p.cols)}')
    if a.png and pages:
        render_png(pages[0], a.png)
        print('preview written to', a.png)


if __name__ == '__main__':
    sys.exit(main())
