# make.py: writes data.h, the intro's pictures (ARQSAT as VDP2 cells, "Open BIOS" as VDP1 bands, 16
# greys each), its semicircles, its waves (one cycle each, for the sound chip) and its pitch table.
# Needs Pillow and the arqulators submodule's Chakra Petch Bold.
import math, os
from PIL import Image, ImageDraw, ImageFont

here = os.path.dirname(os.path.abspath(__file__))
text, gap, cap, least = 'ARQSAT', 6, 7, 4
nudge = (-1, -1, -1, -1, 0)  # each pair's pixels more or less than that, by eye

# Spaced by eye: the white between each letter and the one before, row by row over the letters' height
# (rows as wide as cap or wider counted as cap, so an open side like A's doesn't count for all of its
# width), comes to the same on average for every pair: what R-Q and Q-S have gap pixels apart at their
# closest. No two letters come closer than least pixels.
def glyph(font, ch):
    m = Image.new('L', (200, 200), 0)
    ImageDraw.Draw(m).text((50, 50), ch, font=font, fill=255)
    box = m.getbbox()
    return m.crop((box[0], 0, box[2], 200))

def edges(g):
    rows = {y: [x for x in range(g.width) if g.getpixel((x, y)) >= 17] for y in range(g.height)}
    return {y: xs[0] for y, xs in rows.items() if xs}, {y: xs[-1] for y, xs in rows.items() if xs}

def white(prev, nxt, pos, band):
    (px, pright), nleft = prev, nxt
    total = 0
    for y in band:
        if y in pright and y in nleft:
            total += min(cap, pos + nleft[y] - (px + pright[y]) - 1)
        else:
            total += cap
    return total / len(band)

def closest(prev, nleft, pos):
    px, pright = prev
    return min(pos + nleft[y] - (px + max(pright.get(z, -10 ** 6) for z in (y - 1, y, y + 1))) - 1 for y in nleft)

def layout(font):
    glyphs = [glyph(font, ch) for ch in text]
    sides = [edges(g) for g in glyphs]
    band = sorted(set(y for left, _ in sides for y in left))
    def atGap(i):
        prev = (0, sides[i - 1][1])
        pos = 0
        while closest(prev, sides[i][0], pos) < gap:
            pos += 1
        return white(prev, sides[i][0], pos, band)
    target = (atGap(2) + atGap(3)) / 2
    placed, prev = [], None
    for i, g in enumerate(glyphs):
        pos = 0
        if prev:
            pos = prev[0] - 200
            while white(prev, sides[i][0], pos, band) < target or closest(prev, sides[i][0], pos) < least:
                pos += 1
            pos += nudge[i - 1]
        placed.append((g, pos))
        prev = (pos, sides[i][1])
    return placed, max(pos + g.width for g, pos in placed)

size = 70
while True:
    font = ImageFont.truetype(os.path.join(here, '../../arqulators/app/fonts/ChakraPetch-Bold.ttf'), size)
    placed, width = layout(font)
    if width <= 252:
        break
    size -= 1
canvas = Image.new('L', (width, 200), 0)
for g, pos in placed:
    canvas.paste(Image.composite(g, canvas.crop((pos, 0, pos + g.width, 200)), g), (pos, 0))
logo = canvas.crop(canvas.getbbox())
# (ARQ and SAT meet between Q and S)
(q, qpos), (_, spos) = placed[2], placed[3]
split = (qpos + q.width + spos) // 2 - canvas.getbbox()[0]
w, h = logo.size
cols, rows = (w + 7) // 8, (h + 7) // 8
grey = [[(logo.getpixel((x, y)) * 15 + 127) // 255 if x < w and y < h else 0 for x in range(cols * 8)] for y in range(rows * 8)]

# The letters as VDP2 cells (8 by 8, 4 bits a pixel, the left one in the high nibble): ARQ on one
# layer and SAT on the other, each its own map of cell numbers (0, the blank cell, where it has none).
cells, index, maps = [[0] * 8], {(0,) * 8: 0}, []
for half in range(2):
    m = []
    for cy in range(rows):
        line = []
        for cx in range(cols):
            words = []
            for y in range(8):
                v = 0
                for x in range(8):
                    px = cx * 8 + x
                    keep = px < split if half == 0 else px >= split
                    v = v << 4 | (grey[cy * 8 + y][px] if keep else 0)
                words.append(v)
            key = tuple(words)
            if key not in index:
                index[key] = len(cells)
                cells.append(words)
            line.append(index[key])
        m.append(line)
    maps.append(m)

# "Open BIOS", drawn on the pixel grid (as armGBA's splash has it), below the logo.
SUBTITLE = """
..#######..............................................########.....###....#######......#######..
.#########.............................................#########....###...#########....#########.
###########............................................##########...###..###########..###########
###.....###............................................###....###...###..###.....###..###.....###
###.....###..###.####......######....###.####..........###....###...###..###.....###..###.....###
###.....###..#########....########...#########.........###....###...###..###.....###..###........
###.....###..##########..##########..##########........#########....###..###.....###..#########..
###.....###..###....###..###....###..###....###........##########...###..###.....###...#########.
###.....###..###....###..##########..###....###........###########..###..###.....###....#########
###.....###..###....###..##########..###....###........###.....###..###..###.....###..........###
###.....###..###....###..##########..###....###........###.....###..###..###.....###..###.....###
###.....###..###....###..###.........###....###........###.....###..###..###.....###..###.....###
###########..##########..##########..###....###........###########..###..###########..###########
.#########...#########....#########..###....###........##########...###...#########....#########.
..#######....###.####......########..###....###........#########....###....#######......#######..
.............###.................................................................................
.............###.................................................................................
.............###.................................................................................
.............###.................................................................................
.............###.................................................................................
"""
# At 1.5 times: 3 times, every pixel a 3x3 block, then halved by averaging each 2x2.
grid = SUBTITLE.strip('\n').split('\n')
big = Image.new('L', (len(grid[0]) * 3, len(grid) * 3), 0)
for y, row in enumerate(grid):
    for x, c in enumerate(row):
        if c == '#':
            big.paste(255, (x * 3, y * 3, x * 3 + 3, y * 3 + 3))
small = big.reduce(2)
sub_w, sub_h = small.size
bands = (sub_w + 7) // 8
# VDP1 textures 8 pixels across (one word a row), one a band, so each band has its own colours.
subBands = [[sum(((small.getpixel((b * 8 + x, y)) * 15 + 127) // 255 if b * 8 + x < sub_w else 0) << (28 - x * 4)
                 for x in range(8)) for y in range(sub_h)] for b in range(bands)]

# One cycle of each wave, 256 samples: 172.27 Hz at 44.1 kHz with the pitch registers at 0.
N = 256
def wave(harmonics):
    s = [sum(a * math.sin(2 * math.pi * k * i / N) for k, a in harmonics) for i in range(N)]
    peak = max(abs(v) for v in s)
    return [round(v / peak * 30000) for v in s]
waves = [wave([(1, 1)]), wave([(1, 1), (2, 0.35), (3, 0.15), (4, 0.05)]),
         wave([(1, 1), (2, 0.5), (3, 0.33), (4, 0.25), (5, 0.2), (6, 0.12)]),
         wave([(k, 1 / k) for k in range(1, 13)])]

lines = ['// Generated by intro/make.py. Don\'t edit.', '',
         '#define LOGO_INK %d' % w, '#define LOGO_H %d' % h, '#define LOGO_SPLIT %d' % split,
         '#define LOGO_COLS %d' % cols, '#define LOGO_ROWS %d' % rows, '#define LOGO_CELLS %d' % len(cells),
         '#define SUB_W %d' % sub_w, '#define SUB_H %d' % sub_h, '#define SUB_BANDS %d' % bands, '',
         'static const uint32_t logoCells[LOGO_CELLS][8] = {']
for c in cells:
    lines.append('\t{ ' + ', '.join('0x%08x' % v for v in c) + ' },')
lines += ['};', '', 'static const uint16_t logoMaps[2][LOGO_ROWS][LOGO_COLS] = {']
for m in maps:
    lines.append('\t{')
    for line in m:
        lines.append('\t\t{ ' + ', '.join('%d' % v for v in line) + ' },')
    lines.append('\t},')
lines += ['};', '', 'static const uint32_t subBands[SUB_BANDS][SUB_H] = {']
for b in subBands:
    lines.append('\t{ ' + ', '.join('0x%08x' % v for v in b) + ' },')
lines += ['};', '', 'static const int16_t introWaves[%d][%d] = {' % (len(waves), N)]
for wv in waves:
    lines.append('\t{')
    for i in range(0, N, 16):
        lines.append('\t\t' + ', '.join('%d' % v for v in wv[i:i + 16]) + ',')
    lines.append('\t},')
lines.append('};')

# Pitches go as base-2 logarithms in 1/256ths of an octave from the waves' 172.27 Hz: the octave the
# whole part, and FNS (1024 times the step up within it, less 1) from the fraction by this table.
lines += ['', 'static const uint16_t fnsTable[256] = {']
fns = [round(1024 * (2 ** (i / 256) - 1)) for i in range(256)]
for i in range(0, 256, 16):
    lines.append('\t' + ', '.join('%d' % v for v in fns[i:i + 16]) + ',')
lines.append('};')
def note(hz): return round(256 * math.log2(hz / (44100 / N)))
notes = {'C1': 32.703, 'C2': 65.406, 'C2_UP': 65.80, 'G2': 97.999, 'C3': 130.81, 'E3': 164.81, 'G3': 196.0,
         'C4': 261.63, 'C4_UP': 262.94, 'E4': 329.63, 'G4': 392.0, 'C5': 523.25, 'F4S': 369.99, 'B4': 493.88}
lines.append('')
lines += ['#define NOTE_%s %d' % (k, note(v)) for k, v in notes.items()]
# The cluster the chord comes out of: 12 pitches spread over 140-260 Hz, in an order that isn't the chord's.
cluster = [140 * (260 / 140) ** (((i * 7) % 12) / 11) for i in range(12)]
lines.append('#define CLUSTER { %s }' % ', '.join(str(note(hz)) for hz in cluster))

# The two semicircles behind the letters, as they end up: one the other turned half way round the
# middle of the letters. A's flat side, rising 1 in 7, runs `half` below the middle and B's as far
# above, so they overlap in a band as high as the letters, with round ends `along` from the middle
# each way; A's dome reaches `top` above the middle. ARC_STEPS straight sides make each round. In
# 1/16ths of a pixel from the middle.
ARC_STEPS = 32
half, top, along = h / 2, 73, 60
radius = top + half
tilt = -math.atan2(1, 7)
centre = (along - radius, half)  # (before the tilt: A's flat side ends `along` right of the middle)
def turned(x, y, a): return (x * math.cos(a) - y * math.sin(a), x * math.sin(a) + y * math.cos(a))
arc = [turned(centre[0] + radius * math.cos(math.pi + math.pi * i / ARC_STEPS),
              centre[1] + radius * math.sin(math.pi + math.pi * i / ARC_STEPS), tilt) for i in range(ARC_STEPS + 1)]
lines += ['', '#define ARC_STEPS %d' % ARC_STEPS,
          'static const int16_t semicircle[ARC_STEPS + 1][2] = {']
for i in range(0, ARC_STEPS + 1, 6):
    lines.append('\t' + ', '.join('{ %d, %d }' % (round(x * 16), round(y * 16)) for x, y in arc[i:i + 6]) + ',')
lines.append('};')
# A turn of SHAPE_SWING degrees in 128 steps: each step's cosine and sine, x 16384.
swing = 22
lines += ['', '#define SHAPE_SWING %d' % swing, 'static const int16_t shapeTurn[129][2] = {']
for i in range(0, 129, 6):
    lines.append('\t' + ', '.join('{ %d, %d }' % (round(16384 * math.cos(math.radians(swing * j / 128))),
                 round(16384 * math.sin(math.radians(swing * j / 128)))) for j in range(i, min(i + 6, 129))) + ',')
lines.append('};')
# The reverb: a program for the sound chip's DSP, run once a sample. The voices are mixed into its
# input (MIXS 0); four comb filters, each a delay line in sound RAM fed back through a one-pole low
# pass, are summed two ways (two of them taken away on each side, a different two, so the sides
# differ) and each side goes through two allpass delays, out to EFREG 0 and 1. Memory is read
# and written only on odd steps, a read reaching MEMS two steps on. TEMP turns by one a sample, so a
# comb's low pass, written to 2i, is read back from 2i + 1.
COMBS = (1301, 1427, 1559, 1687)
ALLPASS = ((557, 337), (491, 293))  # (left, right)
feedback, damp = 0.9, 0.25
coefs = {'zero': 0, 'one': 4095, 'in': 1024, 'damp': round(damp * 4096), 'keep': round((1 - damp) * 4096),
         'feedback': round(feedback * 4096), 'sum': 1024, 'minus': -1024, 'allpass': 2048}
coefIndex = {k: i for i, k in enumerate(coefs)}
addrs, lines_at = [], 0
def line(d):
    global lines_at
    addrs.extend((lines_at, lines_at + d))  # (written, read d samples later)
    lines_at += d + 1
    return len(addrs) - 2
combLines = [line(d) for d in COMBS]
apLines = [[line(d) for d in side] for side in ALLPASS]
assert lines_at <= 0x2000
MIXS0, X, L, R, L1, R1 = 0x20, 16, 18, 20, 22, 24
def op(ira=0, coef=None, temp=None, x='temp', b=None, neg=0, twt=None, ewt=None, mrt=None, mwt=None, iwt=None):
    w = ira << 38 | (temp or 0) << 56
    if coef is not None:
        w |= 1 << 45 | coefIndex[coef] << 9
    if x == 'in':
        w |= 1 << 47
    if b is None:
        w |= 1 << 17
    elif b == 'sft':
        w |= 1 << 16
    w |= neg << 18
    if twt is not None:
        w |= 1 << 55 | twt << 48
    if ewt is not None:
        w |= 1 << 28 | ewt << 24
    if mrt is not None:
        w |= 1 << 29 | mrt << 2
    if mwt is not None:
        w |= 1 << 30 | mwt << 2
    if iwt is not None:
        w |= 1 << 37 | iwt << 32
    return w
hold = op(coef='zero', b='sft')
steps = [op(MIXS0, 'in', x='in'), op(twt=X), hold, hold, hold]
for i in range(4):
    steps += [op(i, 'keep', x='in'), op(coef='damp', temp=2 * i + 1, b='sft'),
              op(coef='zero', temp=X, b='temp', twt=2 * i), op(coef='feedback', temp=2 * i, b='sft')]
left, right = ('sum', 'minus', 'minus', 'sum'), ('sum', 'minus', 'sum', 'minus')
steps += [op(0, 'sum', x='in')] + [op(i, left[i], x='in', b='sft') for i in range(1, 4)]
steps += [op(0, 'sum', x='in', twt=L)] + [op(i, right[i], x='in', b='sft') for i in range(1, 4)]
steps += [op(twt=R)]
for k, (src, dst) in enumerate(((L, L1), (R, R1), (L1, None), (R1, None))):
    mems = 4 + (k % 2) * 2 + k // 2
    steps += [op(mems, 'allpass', temp=src, x='in', b='temp', **({'twt': L1} if k == 1 else {'twt': R1} if k == 2 else {'ewt': 0} if k == 3 else {})),
              op(mems, 'one', temp=src, x='in', b='temp', neg=1)]
steps.append(op(ewt=1))
# Memory: combs read at 1, 3, 5, 7 into MEMS 0-3 and write as each finishes; allpasses read at 11, 15,
# 19, 23 into MEMS 4-7 (left first, right second, then the second of each).
reads = [(2 * i + 1, combLines[i] + 1, i) for i in range(4)] + \
        [(at, apLines[k % 2][k // 2] + 1, 4 + (k % 2) * 2 + k // 2) for at, k in zip((11, 15, 19, 23), range(4))]
for at, addr, m in reads:
    steps[at] |= 1 << 29 | addr << 2
    steps[at + 2] |= 1 << 37 | m << 32
for i in range(4):
    steps[9 + 4 * i] |= 1 << 30 | combLines[i] << 2
for k, at in enumerate((31, 33, 35, 37)):
    steps[at] |= 1 << 30 | apLines[k % 2][k // 2] << 2
memSteps = [at for at, word in enumerate(steps) if word >> 29 & 3]
assert all(at % 2 and word >> 29 & 3 != 3 for at, word in ((at, steps[at]) for at in memSteps)), memSteps
lines += ['', '#define DSP_STEPS %d' % len(steps), '#define DSP_COEFS %d' % len(coefs), '#define DSP_ADDRS %d' % len(addrs),
          'static const uint16_t dspSteps[DSP_STEPS][4] = {']
for word in steps:
    lines.append('\t{ ' + ', '.join('0x%04x' % (word >> sh & 0xffff) for sh in (48, 32, 16, 0)) + ' },')
lines += ['};', 'static const int16_t dspCoefs[DSP_COEFS] = { %s };' % ', '.join(str(v) for v in coefs.values()),
          'static const uint16_t dspAddrs[DSP_ADDRS] = { %s };' % ', '.join(str(v) for v in addrs)]
open(os.path.join(here, 'data.h'), 'w').write('\n'.join(lines) + '\n')
print('logo %dx%d, size %d, %d cells; subtitle %dx%d, %d bands' % (w, h, size, len(cells), sub_w, sub_h, bands))
