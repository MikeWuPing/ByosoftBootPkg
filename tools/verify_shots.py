"""Verify QEMU screendumps of the BYOSOFT boot animation against the wordmark
defined in byosoft_boot.html.

  python tools/verify_shots.py [shots_dir]

Per 1920x1080 non-black frame it counts how many contour segments are lit; the
maximum over all frames must be every segment. In the last frame every pixel
block must be lit, the wordmark must span the expected extent and the progress
bar must be full. Also writes contact_sheet.png into the shots directory.
"""
import csv
import os
import re
import sys

import numpy as np
from PIL import Image, ImageDraw

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SHOTS = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'run_logs', 'bootanim')

# ---- wordmark geometry, taken from the HTML source -------------------------
html = open(os.path.join(ROOT, 'byosoft_boot.html'), encoding='utf-8').read()
block = html.split('const GLYPHS = {')[1].split('};')[0]
glyphs = {k: re.findall(r'["\']([01]{8})["\']', v) for k, v in re.findall(r'(\w):\s*\[([^\]]*)\]', block)}
word = re.search(r"const WORD = '(\w+)'", html).group(1)

CELL = 24
COLS = len(word) * 8 + (len(word) - 1) * 2
ROWS = 11
OX = (1920 - COLS * CELL) // 2
OY = (1080 - ROWS * CELL) // 2

grid = [[0] * COLS for _ in range(ROWS)]
for li, ch in enumerate(word):
    for r in range(ROWS):
        for c in range(8):
            if glyphs[ch][r][c] == '1':
                grid[r][li * 10 + c] = 1


def at(c, r):
    return grid[r][c] if 0 <= c < COLS and 0 <= r < ROWS else 0


blocks = []   # centre pixel of every filled cell
edges = []    # midpoint pixel of every contour segment
for r in range(ROWS):
    for c in range(COLS):
        if not at(c, r):
            continue
        x = OX + c * CELL
        y = OY + r * CELL
        blocks.append((x + 12, y + 12))
        if not at(c, r - 1):
            edges.append((x + 12, y))
        if not at(c, r + 1):
            edges.append((x + 12, y + CELL))
        if not at(c - 1, r):
            edges.append((x, y + 12))
        if not at(c + 1, r):
            edges.append((x + CELL, y + 12))

print('word %s  expected blocks %d  contour segments %d  origin (%d,%d)' % (word, len(blocks), len(edges), OX, OY))

# ---- frames ----------------------------------------------------------------
frames = []
with open(os.path.join(SHOTS, 'shots.csv'), newline='') as f:
    for row in csv.DictReader(f):
        path = os.path.join(SHOTS, row['file'])
        if not os.path.exists(path):
            continue
        im = np.array(Image.open(path).convert('RGB'))
        if im.shape[1] == 1920 and im.max() > 0:
            frames.append((int(row['index']), int(row['host_ms']), im))
if not frames:
    sys.exit('no 1920x1080 non-black frames in %s' % SHOTS)
print('frames: %d  first shot %d @ %d ms  last shot %d @ %d ms' % (
    len(frames), frames[0][0], frames[0][1], frames[-1][0], frames[-1][1]))

best = (0, None, None)
for idx, ms, im in frames:
    g = im[:, :, 1]
    lit = sum(1 for (x, y) in edges if g[y, x] > 100)
    if lit > best[0]:
        best = (lit, idx, ms)
print('contour segments lit: max %d of %d (shot %d @ %d ms)' % (best[0], len(edges), best[1], best[2]))

last = frames[-1][2]
g = last[:, :, 1]
lit_blocks = sum(1 for (x, y) in blocks if g[y, x] > 150)
#  Extent of the wordmark itself: only the rows it occupies, so the console
#  text BdsDxe prints above it does not count.
band = g[OY - 4:OY + ROWS * CELL + 4, :]
cols = np.where(band.max(axis=0) > 150)[0]
rows = np.where(band.max(axis=1) > 150)[0]
print('last frame: blocks lit %d of %d' % (lit_blocks, len(blocks)))
print('last frame: wordmark extent x %d..%d  y %d..%d' % (cols.min(), cols.max(), rows.min(), rows.max()))
bar = [int(g[1004:1008, x].max()) for x in (480, 700, 960, 1200, 1439)]
print('last frame: progress bar brightness at x=480,700,960,1200,1439: %s' % bar)

#  Blocks are inset 1 px in their 24 px cell, so the lit area stops 2 px short
#  of the cell boundary on each side.
ok = (best[0] == len(edges)) and (lit_blocks == len(blocks)) and (cols.min() <= OX + 2) and (cols.max() >= OX + COLS * CELL - 3) and min(bar) > 100
print('RESULT: %s' % ('PASS' if ok else 'FAIL'))

# ---- contact sheet ----------------------------------------------------------
sel = frames[::max(1, len(frames) // 15)][:15]
cw, ch, nc = 480, 270, 5
nr = (len(sel) + nc - 1) // nc
sheet = Image.new('RGB', (nc * cw, nr * (ch + 22)), (16, 20, 24))
dr = ImageDraw.Draw(sheet)
for i, (idx, ms, im) in enumerate(sel):
    t = Image.fromarray(im).resize((cw, ch), Image.LANCZOS)
    x = (i % nc) * cw
    y = (i // nc) * (ch + 22)
    sheet.paste(t, (x, y))
    dr.text((x + 4, y + ch + 4), 'shot %d  %d ms' % (idx, ms), fill=(210, 220, 230))
sheet.save(os.path.join(SHOTS, 'contact_sheet.png'))
print('contact sheet: %s' % os.path.join(SHOTS, 'contact_sheet.png'))
sys.exit(0 if ok else 1)
