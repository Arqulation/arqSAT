/* Copyright (c) 2026 Magnominus
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The intro, before a disc boots: ARQ and SAT in Chakra Petch (SIL Open Font License 1.1) fading in on
 * two brown semicircles that turn together as a cluster of voices slides into a wide C major chord,
 * then "Open BIOS" coming in from left to right in bands between two plucked notes, all dying away. The
 * semicircles are VDP1 polygons, added together where they overlap; the letters are VDP2 cells added
 * to them; the sound is the sound chip's slots playing one-cycle waves. Its pictures and waves come
 * from intro/make.py. */

#include "kernel.h"
#include "intro/data.h"

#define SLOT(n, r) REG16(0x25B00000 + (n) * 0x20 + (r))
#define SCSP_COMMON REG16(0x25B00400)
#define SCSP(r) REG16(0x25B00000 + (r))

enum { FRAMES = 480, FADE_IN = 6, SHOWN = 180, REVEAL = 195, FADE_OUT = 390, HIDDEN = 438 };
// The letters white, "Open BIOS" a warm grey, a band every BAND_FRAMES / 2, each brightening over BAND_FADE.
enum { SUB_COLOUR = 0xc8b8b8, BAND_FRAMES = 5, BAND_FADE = 8 };
// ARQ comes down and SAT up as they fade in, DRIFT pixels each, meeting as the chord arrives.
// Behind them, two flat semicircles (data.h's), one the other turned half way round: browns, a lighter
// one and a darker, added together where they overlap. They start both turned SHAPE_SWING degrees the
// same way, larger by GROW of 128 and MOVE out toward opposite corners, lit before the letters, and turn
// in together, their overlap a band that grows to as high as the letters as the chord arrives. It's
// brighter then by BLOOM of 128, settling over BLOOM_FRAMES.
enum { DRIFT = 36, GROW = 32, MOVE_X = 18, MOVE_Y = 22, BLOOM = 44, BLOOM_FRAMES = 24 };
enum { UPPER = 0x624636, LOWER = 0x50382c, BOTH = UPPER + LOWER };  // (0xRRGGBB)
// (the semicircles reach 73 above and below the middle of the letters)
enum { TOP = 66, MIDDLE = TOP + LOGO_H / 2, SUB_TOP = MIDDLE + 73 + 15 };
// Where things go: VDP2's cells and maps, VDP1's commands, bands and their colours, the waves.
enum { MAP0 = 0x40000, MAP1 = 0x42000, BACK = 0x7fffe, BANDS_AT = 0x10000, COLOURS_AT = 0x18000, WAVES_AT = 0x1000 };
// The reverb's delay lines in sound RAM at RING_AT (RBP), its ring 8K words long (RBL 0); every voice sent to it
// at -6 dB, its two sides coming back through slots 0 and 1 at WET.
enum { RING_AT = 0x40000, WET = 7 };
// The sound: pitches and levels as base-2 logarithms in 1/256ths (data.h), so glides go evenly in pitch
// and swells and fades evenly in decibels. The chord comes in with the logo at -40 dB and swells
// quickly, then slowly to full, arriving as the logo does.
enum { VOICES = 14, CHORD = 12, ENTER = FADE_IN, ARRIVE = SHOWN, RELEASE = 372 };
enum { QUIET = -1701, FALL = 21, PLUCK_FALL = 26, SILENT = -2560 };  // (-40 dB; 30 and 37 dB a second; -60 dB)

// A voice: its wave, its level (as above) and its pan (DIPAN: bit 4 the right side quieter, the rest 3 dB
// steps).
struct Voice {
	uint8_t wave, pan;
	int16_t to, level;  // (the chord's voices start from the cluster)
};

// C major from C1 to C5 (C2 and C4 doubled a little apart), coming out of a cluster at 140-260 Hz.
static const struct Voice voices[CHORD] = {
	{ 0, 0x00, NOTE_C1, -362 },
	{ 1, 0x11, NOTE_C2, -439 },
	{ 1, 0x01, NOTE_C2_UP, -439 },
	{ 1, 0x00, NOTE_G2, -548 },
	{ 1, 0x00, NOTE_C3, -589 },
	{ 1, 0x00, NOTE_E3, -634 },
	{ 2, 0x01, NOTE_G3, -686 },
	{ 2, 0x11, NOTE_C4, -768 },
	{ 2, 0x01, NOTE_C4_UP, -768 },
	{ 2, 0x11, NOTE_E4, -874 },
	{ 2, 0x01, NOTE_G4, -874 },
	{ 2, 0x00, NOTE_C5, -1024 },
};
static const int16_t cluster[CHORD] = CLUSTER;

// The plucks as "Open BIOS" starts and ends: G4 and C5, each bending up a semitone into its note.
static const struct Pluck {
	int16_t from, to, at, level;
	uint8_t pan;
} plucks[2] = {
	{ NOTE_F4S, NOTE_G4, REVEAL, -618, 0x11 },
	{ NOTE_B4, NOTE_C5, REVEAL + 48, -618, 0x01 },
};

static bool blank(void)
{
	return VDP2_REG(0x04) & 0x0008;
}

static void vblank(void)
{
	while (blank()) {
	}
	while (!blank()) {
	}
}

// A colour (0xRRGGBB) times level / 128, as RGB 5-5-5 (VDP1's with bit 15 set).
static uint16_t dim(uint32_t c, uint32_t level)
{
	uint32_t r = (c >> 16 & 0xff) * level >> 10, g = (c >> 8 & 0xff) * level >> 10, b = (c & 0xff) * level >> 10;
	return (uint16_t) ((r > 31 ? 31 : r) | (g > 31 ? 31 : g) << 5 | (b > 31 ? 31 : b) << 10);
}

// t of n (0 to n) eased in and out (quadratic), 0 to 128.
static uint32_t ease(int t, int n)
{
	uint32_t x = (uint32_t) t * 128 / (uint32_t) n;
	return x < 64 ? x * x / 64 : 128 - (128 - x) * (128 - x) / 64;
}

// t of n eased out (quadratic), 0 to 128.
static uint32_t easeOut(int t, int n)
{
	uint32_t x = (uint32_t) t * 128 / (uint32_t) n;
	return 128 - (128 - x) * (128 - x) / 128;
}

static uint32_t textLevel(int f)
{
	if (f < FADE_IN || f >= HIDDEN) {
		return 0;
	}
	if (f < SHOWN) {
		return ease(f - FADE_IN, SHOWN - FADE_IN);
	}
	if (f < FADE_OUT) {
		return 128;
	}
	return ease(HIDDEN - f, HIDDEN - FADE_OUT);
}

// ---- VDP1: the semicircles and "Open BIOS"

static volatile uint16_t* command;

static void put(uint16_t ctrl, uint16_t pmod, uint16_t colr, uint16_t srca, uint16_t size, const int* xy, int n)
{
	volatile uint16_t* c = command;
	c[0] = ctrl;
	c[1] = 0;
	c[2] = pmod;
	c[3] = colr;
	c[4] = srca;
	c[5] = size;
	for (int i = 0; i < 8; i++) {
		c[6 + i] = (uint16_t) (i < n * 2 ? xy[i] : 0);
	}
	command += 16;
}

// n / d by the SH-2's divider (the quotient fitting 32 bits).
static int32_t divide(int64_t n, int32_t d)
{
	DVSR = (uint32_t) d;
	DVDNTH = (uint32_t) ((uint64_t) n >> 32);
	DVDNTL = (uint32_t) n;
	return (int32_t) DVDNTL;
}

// How far along direction (ux, uy)'s left a point is.
static int64_t across(int32_t ux, int32_t uy, const int32_t* p)
{
	return (int64_t) ux * p[1] - (int64_t) uy * p[0];
}

// A flat convex polygon (n corners, in 1/16ths of a pixel) as quadrilaterals in slabs along direction (ux,
// uy) (the semicircles' flat sides), each between the polygon's two sides and as wide as the next corner on
// either: VDP1 draws its lines along the slabs, each pixel about once.
static void polygon(uint16_t colour, const int32_t* xy, int n, int32_t ux, int32_t uy)
{
	if (n < 3) {
		return;
	}
	int top = 0, bottom = 0;
	for (int i = 1; i < n; i++) {
		top = across(ux, uy, &xy[i * 2]) < across(ux, uy, &xy[top * 2]) ? i : top;
		bottom = across(ux, uy, &xy[i * 2]) > across(ux, uy, &xy[bottom * 2]) ? i : bottom;
	}
	int l = top, r = top;
	int32_t lp[2] = { xy[top * 2], xy[top * 2 + 1] }, rp[2] = { lp[0], lp[1] };
	int64_t at = across(ux, uy, lp);
	while (l != bottom || r != bottom) {
		const int nl = l == bottom ? l : (l + 1) % n, nr = r == bottom ? r : (r + n - 1) % n;
		const int64_t al = l == bottom ? INT64_MAX : across(ux, uy, &xy[nl * 2]);
		const int64_t ar = r == bottom ? INT64_MAX : across(ux, uy, &xy[nr * 2]);
		const int64_t to = al < ar ? al : ar;
		int32_t tl[2], tr[2];
		for (int side = 0; side < 2; side++) {
			const int32_t *p0 = &xy[(side ? r : l) * 2], *p1 = &xy[(side ? nr : nl) * 2];
			const int64_t a0 = across(ux, uy, p0), a1 = across(ux, uy, p1);
			int32_t* t = side ? tr : tl;
			for (int c = 0; c < 2; c++) {
				t[c] = a1 == a0 ? p1[c] : p0[c] + divide((int64_t) (p1[c] - p0[c]) * (to - a0), (int32_t) (a1 - a0));
			}
		}
		if (to > at) {
			const int q[8] = { (lp[0] + 8) >> 4, (lp[1] + 8) >> 4, (rp[0] + 8) >> 4, (rp[1] + 8) >> 4,
			                   (tr[0] + 8) >> 4, (tr[1] + 8) >> 4, (tl[0] + 8) >> 4, (tl[1] + 8) >> 4 };
			put(0x0004, 0x00c0, 0x8000 | colour, 0, 0, q, 4);
		}
		l = al == to ? nl : l;
		r = ar == to ? nr : r;
		memcpy(lp, tl, sizeof lp);
		memcpy(rp, tr, sizeof rp);
		at = to;
	}
}

// A semicircle (placed()'s corners) in slabs along its flat side: its corners i and ARC_STEPS - i are as
// far from that side.
static void semicircleSlabs(uint16_t colour, const int32_t* xy)
{
	for (int i = 0; i < ARC_STEPS / 2; i++) {
		const int j = ARC_STEPS - i, q[8] = { (xy[i * 2] + 8) >> 4, (xy[i * 2 + 1] + 8) >> 4, (xy[j * 2] + 8) >> 4,
			(xy[j * 2 + 1] + 8) >> 4, (xy[j * 2 - 2] + 8) >> 4, (xy[j * 2 - 1] + 8) >> 4, (xy[i * 2 + 2] + 8) >> 4,
			(xy[i * 2 + 3] + 8) >> 4 };
		put(0x0004, 0x00c0, 0x8000 | colour, 0, 0, q, 4);
	}
}

// A semicircle k of 128 of the way out: turned about the middle of the letters, grown and moved (sign:
// toward which corner; B is A turned half way round).
static void placed(int sign, int k, int32_t* xy)
{
	const int cosine = shapeTurn[k][0], sine = -shapeTurn[k][1], grow = 128 + GROW * k / 128;
	for (int i = 0; i <= ARC_STEPS; i++) {
		const int x = semicircle[i][0] * -sign, y = semicircle[i][1] * -sign;
		const int tx = ((x * cosine - y * sine) >> 14) * grow >> 7, ty = ((x * sine + y * cosine) >> 14) * grow >> 7;
		xy[i * 2] = 160 * 16 + tx + sign * MOVE_X * 16 * k / 128;
		xy[i * 2 + 1] = MIDDLE * 16 + ty + sign * MOVE_Y * 16 * k / 128;
	}
}

// Which side of the edge from a to b p is on (the same sign as inside for a polygon going the way the
// semicircles do).
static int64_t side(const int32_t* a, const int32_t* b, const int32_t* p)
{
	return (int64_t) (b[0] - a[0]) * (p[1] - a[1]) - (int64_t) (b[1] - a[1]) * (p[0] - a[0]);
}

// The part of polygon a (n corners) inside convex polygon b (m), into out: its number of corners.
static int overlap(const int32_t* a, int n, const int32_t* b, int m, int32_t* out)
{
	int32_t buffer[2][(ARC_STEPS + 1) * 4 * 2];
	const int32_t* in = a;
	const int64_t way = side(&b[0], &b[2], &b[4]) > 0 ? 1 : -1;
	for (int e = 0; e < m && n; e++) {
		int32_t* to = e == m - 1 ? out : buffer[e & 1];
		const int32_t *p0 = &b[e * 2], *p1 = &b[(e + 1) % m * 2];
		int count = 0;
		for (int i = 0; i < n; i++) {
			const int32_t *s = &in[i * 2], *t = &in[(i + 1) % n * 2];
			const int64_t ds = side(p0, p1, s) * way, dt = side(p0, p1, t) * way;
			if (ds >= 0) {
				to[count * 2] = s[0];
				to[count * 2 + 1] = s[1];
				count++;
			}
			if ((ds >= 0) != (dt >= 0)) {
				to[count * 2] = s[0] + divide((t[0] - s[0]) * ds, (int32_t) (ds - dt));
				to[count * 2 + 1] = s[1] + divide((t[1] - s[1]) * ds, (int32_t) (ds - dt));
				count++;
			}
		}
		in = to;
		n = count;
	}
	if (in != out) {
		memcpy(out, in, (size_t) n * 2 * sizeof(int32_t));
	}
	return n;
}

// Frame f's VDP1 picture: the semicircles, their overlap, the bands of "Open BIOS" so far.
static void drawShapes(int f)
{
	static const int clip[8] = { 0, 0, 0, 0, 319, 223 }, origin[2] = { 0, 0 };
	command = (volatile uint16_t*) VDP1_VRAM;
	put(0x0009, 0, 0, 0, 0, clip, 3);
	put(0x000a, 0, 0, 0, 0, origin, 1);
	const uint32_t level = textLevel(f);
	if (f >= FADE_IN && f < HIDDEN) {
		uint32_t blue = level, bloom = 0;
		int out = 0;
		const int half = (SHOWN - FADE_IN) / 2, since = f - SHOWN;
		if (f < SHOWN) {
			out = 128 - (int) level;
			blue = f - FADE_IN < half ? ease(f - FADE_IN, half) : 128;
		}
		if (since >= 0 && since < BLOOM_FRAMES) {
			bloom = BLOOM * (uint32_t) ((BLOOM_FRAMES - since) * (BLOOM_FRAMES - since)) / (BLOOM_FRAMES * BLOOM_FRAMES);
		}
		static int32_t a[(ARC_STEPS + 1) * 2], b[(ARC_STEPS + 1) * 2], both[(ARC_STEPS + 1) * 4 * 2];
		placed(-1, out, a);
		placed(1, out, b);
		const int32_t ux = a[ARC_STEPS * 2] - a[0], uy = a[ARC_STEPS * 2 + 1] - a[1];
		semicircleSlabs(dim(UPPER, blue), a);
		semicircleSlabs(dim(LOWER, blue), b);
		polygon(dim(BOTH, blue + bloom), both, overlap(a, ARC_STEPS + 1, b, ARC_STEPS + 1, both), ux, uy);
	}
	for (int band = 0; band < SUB_BANDS; band++) {
		const int t = f - REVEAL - band * BAND_FRAMES / 2;
		if (t <= 0) {
			break;
		}
		const uint32_t shown = (t >= BAND_FADE ? 128 : ease(t, BAND_FADE)) * level >> 7;
		volatile uint16_t* colours = (volatile uint16_t*) (VDP1_VRAM + COLOURS_AT + band * 32);
		for (int i = 1; i < 16; i++) {
			colours[i] = 0x8000 | dim(SUB_COLOUR, shown * (uint32_t) i / 15);
		}
		const int xy[2] = { (320 - SUB_W) / 2 + band * 8, SUB_TOP };
		put(0x0000, 0x0088, (uint16_t) ((COLOURS_AT + band * 32) >> 3), (uint16_t) ((BANDS_AT + band * SUB_H * 4) >> 3),
		    (uint16_t) (1 << 8 | SUB_H), xy, 1);
	}
	*command = 0x8000;
}

// ---- VDP2: the letters, added to the semicircles

static void vdp2Start(void)
{
	volatile uint32_t* cells = (volatile uint32_t*) VDP2_VRAM;
	for (int c = 0; c < LOGO_CELLS; c++) {
		for (int y = 0; y < 8; y++) {
			cells[c * 8 + y] = logoCells[c][y];
		}
	}
	for (int layer = 0; layer < 2; layer++) {
		volatile uint16_t* map = (volatile uint16_t*) (VDP2_VRAM + (layer ? MAP1 : MAP0));
		for (int i = 0; i < 64 * 64; i++) {
			map[i] = 0;
		}
		for (int y = 0; y < LOGO_ROWS; y++) {
			for (int x = 0; x < LOGO_COLS; x++) {
				map[y * 64 + x] = logoMaps[layer][y][x];
			}
		}
	}
	REG16(VDP2_VRAM + BACK) = 0;
	// Bank A the cells (NBG0's at T1, NBG1's at T2), bank B the maps (T0, T1).
	VDP2_REG(0x10) = 0xe45e;
	VDP2_REG(0x12) = 0xeeee;
	VDP2_REG(0x18) = 0x01ee;
	VDP2_REG(0x1a) = 0xeeee;
	VDP2_REG(0x30) = 0x8000;
	VDP2_REG(0x32) = 0x8000;
	VDP2_REG(0x40) = MAP0 / 0x2000 * 0x0101;
	VDP2_REG(0x42) = MAP0 / 0x2000 * 0x0101;
	VDP2_REG(0x44) = MAP1 / 0x2000 * 0x0101;
	VDP2_REG(0x46) = MAP1 / 0x2000 * 0x0101;
	VDP2_REG(0x70) = (uint16_t) -((320 - LOGO_INK) / 2) & 0x7ff;
	VDP2_REG(0x80) = (uint16_t) -((320 - LOGO_INK) / 2) & 0x7ff;
	VDP2_REG(0x78) = 1;
	VDP2_REG(0x7c) = 1;
	VDP2_REG(0x88) = 1;
	VDP2_REG(0x8c) = 1;
	VDP2_REG(0xac) = BACK >> 17;
	VDP2_REG(0xae) = (BACK >> 1) & 0xffff;
	// Sprites RGB at priority 6, the letters at 7 and added to what's under them.
	VDP2_REG(0xe0) = 0x0020;
	VDP2_REG(0xec) = 0x0103;
	for (int r = 0xf0; r < 0xf8; r += 2) {
		VDP2_REG(r) = 0x0606;
	}
	VDP2_REG(0xf8) = 0x0707;
	VDP2_REG(0x20) = 0x0003;
}

static void drawLetters(int f)
{
	const uint32_t level = textLevel(f);
	const int drift = f < SHOWN ? DRIFT * (128 - (int) level) / 128 : 0;
	VDP2_REG(0x74) = (uint16_t) -(TOP - drift) & 0x7ff;
	VDP2_REG(0x84) = (uint16_t) -(TOP + drift) & 0x7ff;
	for (int i = 1; i < 16; i++) {
		REG16(VDP2_CRAM + i * 2) = dim(0xffffff, level * (uint32_t) i / 15);
	}
}

static void fill(uint32_t at, uint32_t bytes, uint32_t with)
{
	for (uint32_t i = 0; i < bytes; i += 4) {
		REG32(at + i) = with;
	}
}

static void clear(uint32_t at, uint32_t bytes)
{
	fill(at, bytes, 0);
}

// ---- The sound chip: one slot a voice, the SH-2 setting their pitches and levels every frame

static void voice(int v, int pitch, int level)
{
	const int tl = level <= SILENT ? 255 : (-level * 4110 + 32768) >> 16;
	SLOT(v, 0x0c) = (uint16_t) (tl > 255 ? 255 : tl);
	SLOT(v, 0x10) = (uint16_t) ((pitch >> 8 & 0xf) << 11 | fnsTable[pitch & 255]);
}

static void soundStart(void)
{
	SCSP_COMMON = 0;
	volatile int16_t* ram = (volatile int16_t*) (SOUND_RAM + WAVES_AT);
	for (unsigned w = 0; w < 4; w++) {
		for (unsigned i = 0; i < 256; i++) {
			ram[w * 256 + i] = introWaves[w][i];
		}
	}
	for (int v = 0; v < 32; v++) {
		for (int r = 0; r < 0x20; r += 2) {
			SLOT(v, r) = 0;
		}
	}
	for (int v = 0; v < VOICES; v++) {
		SLOT(v, 0x00) = 0x0020;
		SLOT(v, 0x02) = (uint16_t) (WAVES_AT + (v < CHORD ? voices[v].wave : 3) * 512);
		SLOT(v, 0x06) = 256;
		SLOT(v, 0x08) = 0x001f;
		SLOT(v, 0x0a) = 0x3c1f;
		SLOT(v, 0x0c) = 255;
		SLOT(v, 0x14) = 0x0006;
		SLOT(v, 0x16) = (uint16_t) (0xe000 | (v < CHORD ? voices[v].pan : plucks[v - CHORD].pan) << 8);
	}
	// (0x6000 is the DSP's floating-point zero)
	SCSP(0x402) = RING_AT >> 13;
	fill(SOUND_RAM + RING_AT, 0x4000, 0x60006000);
	for (int i = 0; i < DSP_COEFS; i++) {
		SCSP(0x700 + i * 2) = (uint16_t) (dspCoefs[i] << 3);
	}
	for (int i = 0; i < DSP_ADDRS; i++) {
		SCSP(0x780 + i * 2) = dspAddrs[i];
	}
	for (int i = 0; i < DSP_STEPS; i++) {
		for (int k = 0; k < 4; k++) {
			SCSP(0x800 + i * 8 + k * 2) = dspSteps[i][k];
		}
	}
	SLOT(0, 0x16) |= WET << 5 | 0x1f;
	SLOT(1, 0x16) |= WET << 5 | 0x0f;
	SCSP_COMMON = 0x000f;
}

static void keyOn(uint32_t on)
{
	for (int v = 0; v < VOICES; v++) {
		if (on >> v & 1) {
			SLOT(v, 0x00) |= 0x0800;
		}
	}
	SLOT(0, 0x00) |= 0x1000;
}

// ---- The machine as it was for the game

static void introEnd(void)
{
	for (int v = 0; v < 32; v++) {
		for (int r = 0; r < 0x20; r += 2) {
			SLOT(v, r) = 0;
		}
	}
	SLOT(0, 0x00) = 0x1000;
	SCSP_COMMON = 0;
	// (the DSP's program, coefficients and addresses, then its work registers and outputs)
	for (int r = 0x700; r < 0xc00; r += 2) {
		SCSP(r) = 0;
	}
	for (int r = 0xc00; r < 0xe80; r += 2) {
		SCSP(r) = 0;
	}
	for (int r = 0xec0; r < 0xee0; r += 2) {
		SCSP(r) = 0;
	}
	SCSP(0x402) = 0;
	clear(SOUND_RAM + RING_AT, 0x4000);
	clear(SOUND_RAM + WAVES_AT, sizeof introWaves);
	VDP2_REG(0x20) = 0;
	REG16(VDP1_VRAM) = 0x8000;
	for (int f = 0; f < 3; f++) {
		vblank();
		VDP1_REG(0x04) = 1;
	}
	VDP1_REG(0x04) = 0;
	for (int r = 0; r < 0x0c; r += 2) {
		VDP1_REG(r) = 0;
	}
	for (int r = 0x02; r < 0x100; r += 2) {
		if (r != 0x04 && r != 0x06 && r != 0x08 && r != 0x0a) {
			VDP2_REG(r) = 0;
		}
	}
	for (int i = 0; i < 16; i++) {
		REG16(VDP2_CRAM + i * 2) = 0;
	}
	clear(VDP2_VRAM, LOGO_CELLS * 32);
	clear(VDP2_VRAM + MAP0, MAP1 + 0x2000 - MAP0);
	clear(VDP1_VRAM + BANDS_AT, SUB_BANDS * SUB_H * 4);
	clear(VDP1_VRAM + COLOURS_AT, SUB_BANDS * 32);
}

void intro(void)
{
	int level[VOICES];
	VDP2_REG(0x20) = 0;
	volatile uint32_t* bands = (volatile uint32_t*) (VDP1_VRAM + BANDS_AT);
	for (int b = 0; b < SUB_BANDS; b++) {
		for (int y = 0; y < SUB_H; y++) {
			bands[b * SUB_H + y] = subBands[b][y];
		}
	}
	VDP1_REG(0x00) = 0;
	VDP1_REG(0x02) = 0;
	VDP1_REG(0x06) = 0;
	VDP1_REG(0x08) = 0;
	VDP1_REG(0x0a) = 40 << 9 | 223;
	vdp2Start();
	soundStart();
	for (int f = 0; f < FRAMES; f++) {
		vblank();
		drawLetters(f);
		// (what VDP1 draws now shows from the next frame)
		drawShapes(f + 1);
		VDP1_REG(0x04) = 1;
		uint32_t on = 0;
		// The chord: each voice's glide starts at its own time and all of them arrive together.
		for (int v = 0; v < CHORD && f >= ENTER; v++) {
			const struct Voice* n = &voices[v];
			const int glideAt = 20 + v * 7 % 24;
			int pitch = cluster[v];
			if (f == ENTER) {
				on |= 1u << v;
			}
			if (f >= ARRIVE) {
				pitch = n->to;
			} else if (f > glideAt) {
				pitch += (n->to - pitch) * (int) ease(f - glideAt, ARRIVE - glideAt) / 128;
			}
			if (f < ARRIVE) {
				level[v] = QUIET - QUIET * (int) easeOut(f - ENTER, ARRIVE - ENTER) / 128;
			} else if (f < RELEASE) {
				level[v] = 0;
			} else {
				level[v] -= FALL;
			}
			voice(v, pitch, level[v] + n->level);
		}
		for (int k = 0; k < 2; k++) {
			const struct Pluck* n = &plucks[k];
			const int v = CHORD + k, a = f - n->at;
			if (a < 0) {
				continue;
			}
			if (!a) {
				on |= 1u << v;
			}
			level[v] = a ? level[v] - PLUCK_FALL : 0;
			voice(v, n->from + (n->to - n->from) * (int) ease(a < 8 ? a : 8, 8) / 128, level[v] + n->level);
		}
		if (on) {
			keyOn(on);
		}
	}
	introEnd();
}
