#!/usr/bin/env python3
"""Measure graphite theme contrast after the shell's RGB565 quantisation."""
import re
import sys
from pathlib import Path


def rgb565(hexv):
    h = hexv.lstrip('#')
    r, g, b = (int(h[i:i + 2], 16) for i in (0, 2, 4))
    return ((r & 0xf8), (g & 0xfc), (b & 0xf8))


def lum(c):
    vals = []
    for x in c:
        x = x / 255.0
        vals.append(x / 12.92 if x <= .04045 else ((x + .055) / 1.055) ** 2.4)
    return .2126 * vals[0] + .7152 * vals[1] + .0722 * vals[2]


def ratio(a, b):
    x, y = sorted((lum(a), lum(b)))
    return (y + .05) / (x + .05)


def parse(path):
    text = Path(path).read_text(encoding='utf-8')
    # Theme rows contain 16 colour literals after the family field.
    rows = re.findall(r'\{"([^"]+)",\s*"[^"]+",\s*"[^"]+",\s*FAM_[A-Z]+,\s*((?:"#[0-9a-fA-F]{6}"\s*,?\s*){16})\}', text)
    themes = {}
    for name, body in rows:
        colors = re.findall(r'#[0-9a-fA-F]{6}', body)
        themes[name] = dict(zip(('bg', 'bar', 'surf', 'surf2', 'line', 'line2', 'art',
                                 'fg', 'dim', 'accent', 'accent2', 'track', 'sel',
                                 'num', 'note', 'onacc'), colors))
    # Accent triads are reported independently: each family uses one of these.
    accents = {}
    for m in re.finditer(r'\{"([^"]+)",\s*"[^"]+",\s*\{([^}]*)\},\s*\{([^}]*)\},\s*\{([^}]*)\}\}', text):
        accents[m.group(1)] = [re.findall(r'#[0-9a-fA-F]{6}', m.group(i)) for i in range(2, 5)]
    return themes, accents


def main():
    themes, accents = parse(sys.argv[1] if len(sys.argv) > 1 else 'os/src/theme.cpp')
    # Text pairs only: fills/decor (note, track) and backgrounds (sel) are not text.
    pairs = [('fg', x) for x in ('bg', 'bar', 'surf', 'surf2', 'art')]
    pairs += [('dim', x) for x in ('bg', 'bar', 'surf', 'surf2', 'art')]
    pairs += [('onacc', 'accent'), ('accent', 'bg'), ('accent', 'surf'),
              ('accent', 'sel'), ('fg', 'sel'), ('num', 'bg'), ('num', 'surf')]
    fills = [('track', 'bg'), ('track', 'surf'), ('note', 'bg'), ('note', 'surf')]
    print('theme | pair | ratio | status')
    print('--- | --- | ---: | ---')
    failures = []
    for name, colors in themes.items():
        for fg, bg in pairs:
            r = ratio(rgb565(colors[fg]), rgb565(colors[bg]))
            status = 'OK' if r >= 4.5 else ('LARGE ONLY' if r >= 3 else 'FAIL')
            print(f'{name} | {fg}/{bg} | {r:.2f} | {status}')
            if r < 4.5:
                failures.append((name, f'{fg}/{bg}', r, r >= 3))
        # Accent choices are part of the theme contract, not just the default token.
        family = 1 if name.startswith('paper') else (2 if name.startswith('book') else 0)
        for aid, triads in accents.items():
            tri = triads[family]
            r = ratio(rgb565(tri[2]), rgb565(tri[0]))
            print(f'{name}+{aid} | onacc/accent | {r:.2f} | {"OK" if r >= 4.5 else ("LARGE ONLY" if r >= 3 else "FAIL")}')
            if r < 4.5:
                failures.append((name, f'[{aid}] onacc/accent', r, r >= 3))
    print('\nFills and decoration (no 4.5 text requirement, listed for reference):')
    for name, colors in themes.items():
        for fg, bg in fills:
            r = ratio(rgb565(colors[fg]), rgb565(colors[bg]))
            print(f'  {name} {fg}/{bg}: {r:.2f}')
    print('\nBelow 4.5:1 (3:1 is the large-text threshold):')
    for name, pair, r, large in failures:
        print(f'  {name} {pair}: {r:.2f}' + (' (large only)' if large else ''))
    if not failures:
        print('  none')


if __name__ == '__main__':
    main()
