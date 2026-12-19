/* SPDX-License-Identifier: MIT */
/*
 * An MPEG-4 Part 2 (ISO/IEC 14496-2) Simple Profile encoder for the ARM926: rectangular VOPs,
 * H.263 quantisation, intra DC VLCs with the standard's DC prediction and no AC prediction,
 * I-VOPs and P-VOPs with one integer-pel vector per macroblock found by a small diamond search,
 * no resync markers. The VLC tables are the standard's (Annex B, tables B-6 to B-17).
 */
#include <errno.h>
#include <string.h>
#include "internal.h"

/* --- The standard's tables ----------------------------------------------------------------- */

/* TCOEF, B-17 (inter) and B-16 (intra): codes without the sign bit, in order of last, run and
   level; *_max holds LMAX per last and run (the levels 1..LMAX have codes). */
static const uint16_t inter_code[102] = {0x2, 0xf, 0x15, 0x17, 0x1f, 0x25, 0x24, 0x21, 0x20, 0x7,
        0x6, 0x20, 0x6, 0x14, 0x1e, 0xf, 0x21, 0x50, 0xe, 0x1d, 0xe, 0x51, 0xd, 0x23, 0xd, 0xc,
        0x22, 0x52, 0xb, 0xc, 0x53, 0x13, 0xb, 0x54, 0x12, 0xa, 0x11, 0x9, 0x10, 0x8, 0x16, 0x55,
        0x15, 0x14, 0x1c, 0x1b, 0x21, 0x20, 0x1f, 0x1e, 0x1d, 0x1c, 0x1b, 0x1a, 0x22, 0x23, 0x56,
        0x57, 0x7, 0x19, 0x5, 0xf, 0x4, 0xe, 0xd, 0xc, 0x13, 0x12, 0x11, 0x10, 0x1a, 0x19, 0x18,
        0x17, 0x16, 0x15, 0x14, 0x13, 0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x7, 0x6,
        0x5, 0x4, 0x24, 0x25, 0x26, 0x27, 0x58, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f};
static const uint8_t inter_len[102] = {2, 4, 6, 7, 8, 9, 9, 10, 10, 11, 11, 11, 3, 6, 8, 10, 11,
        12, 4, 8, 10, 12, 5, 9, 10, 5, 9, 12, 5, 10, 12, 6, 10, 12, 6, 10, 6, 10, 6, 10, 7, 12, 7,
        7, 8, 8, 9, 9, 9, 9, 9, 9, 9, 9, 11, 11, 12, 12, 4, 9, 11, 6, 11, 6, 6, 6, 7, 7, 7, 7, 8,
        8, 8, 8, 8, 8, 8, 8, 9, 9, 9, 9, 9, 9, 9, 9, 10, 10, 10, 10, 11, 11, 11, 11, 12, 12, 12,
        12, 12, 12, 12, 12};
static const uint8_t inter_max0[27] = {
        12, 6, 4, 3, 3, 3, 3, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
static const uint8_t inter_max1[41] = {3, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
        1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
static const uint16_t intra_code[102] = {0x2, 0x6, 0xf, 0xd, 0xc, 0x15, 0x13, 0x12, 0x17, 0x1f,
        0x1e, 0x1d, 0x25, 0x24, 0x23, 0x21, 0x21, 0x20, 0xf, 0xe, 0x7, 0x6, 0x20, 0x21, 0x50,
        0x51, 0x52, 0xe, 0x14, 0x16, 0x1c, 0x20, 0x1f, 0xd, 0x22, 0x53, 0x55, 0xb, 0x15, 0x1e,
        0xc, 0x56, 0x11, 0x1b, 0x1d, 0xb, 0x10, 0x22, 0xa, 0xd, 0x1c, 0x8, 0x12, 0x1b, 0x54, 0x14,
        0x1a, 0x57, 0x19, 0x9, 0x18, 0x23, 0x17, 0x19, 0x18, 0x7, 0x58, 0x7, 0xc, 0x16, 0x17, 0x6,
        0x5, 0x4, 0x59, 0xf, 0x16, 0x5, 0xe, 0x4, 0x11, 0x24, 0x10, 0x25, 0x13, 0x5a, 0x15, 0x5b,
        0x14, 0x13, 0x1a, 0x15, 0x14, 0x13, 0x12, 0x11, 0x26, 0x27, 0x5c, 0x5d, 0x5e, 0x5f};
static const uint8_t intra_len[102] = {2, 3, 4, 5, 5, 6, 6, 6, 7, 8, 8, 8, 9, 9, 9, 9, 10, 10, 10,
        10, 11, 11, 11, 11, 12, 12, 12, 4, 6, 7, 8, 9, 9, 10, 11, 12, 12, 5, 7, 9, 10, 12, 6, 8,
        9, 10, 6, 9, 10, 6, 9, 10, 7, 9, 12, 7, 9, 12, 8, 10, 8, 11, 8, 9, 9, 10, 12, 4, 6, 8, 9,
        10, 11, 11, 12, 6, 9, 10, 6, 10, 7, 11, 7, 11, 7, 12, 8, 12, 8, 8, 8, 9, 9, 9, 9, 9, 11,
        11, 12, 12, 12, 12};
static const uint8_t intra_max0[15] = {27, 10, 5, 4, 3, 3, 3, 3, 2, 2, 1, 1, 1, 1, 1};
static const uint8_t intra_max1[21] = {
        8, 3, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
/* dct_dc_size, B-13 and B-14: {code, length} by size. */
static const uint8_t dc_lum[13][2] = {{3, 3}, {3, 2}, {2, 2}, {2, 3}, {1, 3}, {1, 4}, {1, 5},
        {1, 6}, {1, 7}, {1, 8}, {1, 9}, {1, 10}, {1, 11}};
static const uint8_t dc_chrom[13][2] = {{3, 2}, {2, 2}, {1, 2}, {1, 3}, {1, 4}, {1, 5}, {1, 6},
        {1, 7}, {1, 8}, {1, 9}, {1, 10}, {1, 11}, {1, 12}};
/* cbpy, B-8, by the intra value (an inter macroblock's is inverted). */
static const uint8_t cbpy_vlc[16][2] = {{3, 4}, {5, 5}, {4, 5}, {9, 4}, {3, 5}, {7, 4}, {2, 6},
        {11, 4}, {2, 5}, {3, 6}, {5, 4}, {10, 4}, {4, 4}, {8, 4}, {6, 4}, {3, 2}};
/* motion vector data, B-12, by |MVD| in half pels (f_code 1, so no residual bits). */
static const uint8_t mv_vlc[33][2] = {{1, 1}, {1, 2}, {1, 3}, {1, 4}, {3, 6}, {5, 7}, {4, 7},
        {3, 7}, {11, 9}, {10, 9}, {9, 9}, {17, 10}, {16, 10}, {15, 10}, {14, 10}, {13, 10},
        {12, 10}, {11, 10}, {10, 10}, {9, 10}, {8, 10}, {7, 10}, {6, 10}, {5, 10}, {4, 10},
        {7, 11}, {6, 11}, {5, 11}, {4, 11}, {3, 11}, {2, 11}, {3, 12}, {2, 12}};
/* mcbpc, B-6 (I-VOP, type 3) and B-7 (P-VOP, types 0 and 3), by cbpc: {code, length}. */
static const uint8_t mcbpc_i[4][2] = {{1, 1}, {1, 3}, {2, 3}, {3, 3}};
static const uint8_t mcbpc_p_inter[4][2] = {{1, 1}, {3, 4}, {2, 4}, {5, 6}};
static const uint8_t mcbpc_p_intra[4][2] = {{3, 5}, {4, 8}, {3, 8}, {3, 7}};

static const uint8_t zigzag[64] = {0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19,
        26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29,
        22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

struct rl {
	const uint16_t *code;
	const uint8_t *len, *max[2];
	uint8_t runs[2];
	uint8_t start[2][41];
};

/* --- State ---------------------------------------------------------------------------------- */

#define MV_RANGE 15 /* whole pels either way, inside f_code 1's -16 .. 15.5 */
#define NOT_INTRA 1024

struct bw {
	uint8_t *p, *end;
	uint32_t acc;
	unsigned bits;
	bool full;
};

struct plane3 {
	uint8_t *y, *cb, *cr;
};

struct state {
	unsigned w, h, mbw, mbh;
	struct rl intra, inter;
	struct plane3 ref, cur;
	uint8_t *ys, *cbs, *crs, *pair_work; /* one macroblock row of the source */
	int16_t *dc_y, *dc_c[2];             /* reconstructed DC per block, NOT_INTRA otherwise */
	int8_t (*mv)[2];                     /* per macroblock, half pels */
	bool have_ref;
	uint32_t last_second;
	unsigned qp, dc_scale[2];
	uint32_t descale[64]; /* AAN output to the DCT's scale, << 16 */
	uint32_t recip[64], bias;
	int16_t block[6][64];
	int32_t work[64];
	struct siecamera_m4v_stats stats;
};

static void rl_init(struct rl *t, const uint16_t *code, const uint8_t *len, const uint8_t *max0,
        unsigned n0, const uint8_t *max1, unsigned n1) {
	t->code = code;
	t->len = len;
	t->max[0] = max0;
	t->max[1] = max1;
	t->runs[0] = (uint8_t)n0;
	t->runs[1] = (uint8_t)n1;
	unsigned at = 0;
	for (unsigned last = 0; last < 2; last++)
		for (unsigned r = 0; r < t->runs[last]; r++) {
			t->start[last][r] = (uint8_t)at;
			at += t->max[last][r];
		}
}

static size_t align8(size_t n) {
	return (n + 7) & ~(size_t)7;
}

size_t siecamera_m4v_work(unsigned width, unsigned height, unsigned frame_width) {
	unsigned mbw = width / 16, mbh = height / 16;
	size_t frame = (size_t)width * height * 3 / 2;
	return 8 + align8(sizeof(struct state)) + 2 * align8(frame) + align8(24u * width) +
	       align8(SIECAMERA_IMAGE_WORK(frame_width)) + align8(2u * 4 * mbw * mbh) +
	       2 * align8(2u * mbw * mbh) + align8(2u * mbw * mbh);
}

static struct state *get(void *work) {
	return (struct state *)(((uintptr_t)work + 7) & ~(uintptr_t)7);
}

int siecamera_m4v_init(void *work, unsigned width, unsigned height, unsigned frame_width) {
	if (!width || !height || width % 16 || height % 16 || width > 2048 || height > 2048)
		return -EINVAL;
	struct state *s = get(work);
	memset(s, 0, sizeof(*s));
	s->w = width;
	s->h = height;
	s->mbw = width / 16;
	s->mbh = height / 16;
	rl_init(&s->inter, inter_code, inter_len, inter_max0, sizeof(inter_max0), inter_max1,
	        sizeof(inter_max1));
	rl_init(&s->intra, intra_code, intra_len, intra_max0, sizeof(intra_max0), intra_max1,
	        sizeof(intra_max1));
	uint8_t *p = (uint8_t *)s + align8(sizeof(*s));
	size_t luma = (size_t)width * height, frame = align8(luma * 3 / 2);
	struct plane3 *f[2] = {&s->ref, &s->cur};
	for (unsigned i = 0; i < 2; i++, p += frame) {
		f[i]->y = p;
		f[i]->cb = p + luma;
		f[i]->cr = p + luma + luma / 4;
	}
	s->ys = p;
	s->cbs = p + 16 * width;
	s->crs = s->cbs + 4 * width;
	p += align8(24u * width);
	s->pair_work = p;
	p += align8(SIECAMERA_IMAGE_WORK(frame_width));
	s->dc_y = (int16_t *)p;
	p += align8(2u * 4 * s->mbw * s->mbh);
	for (unsigned c = 0; c < 2; c++, p += align8(2u * s->mbw * s->mbh))
		s->dc_c[c] = (int16_t *)p;
	s->mv = (int8_t(*)[2])p;
	for (unsigned i = 0; i < 64; i++) {
		uint64_t d = (uint64_t)siecamera_aan[i >> 3] * siecamera_aan[i & 7];
		s->descale[i] = (uint32_t)(((1ull << 39) + d / 2) / d);
	}
	return 0;
}

/* --- Bits ----------------------------------------------------------------------------------- */

static void put(struct bw *b, unsigned n, uint32_t v) {
	b->acc = (b->acc << n) | (v & ((1u << n) - 1));
	b->bits += n;
	while (b->bits >= 8) {
		b->bits -= 8;
		if (b->p < b->end)
			*b->p++ = (uint8_t)(b->acc >> b->bits);
		else
			b->full = true;
	}
	b->acc &= (1u << b->bits) - 1;
}

/* next_start_code(): a zero bit, then ones to the byte boundary. */
static void stuffing(struct bw *b) {
	put(b, 1, 0);
	if (b->bits)
		put(b, 8 - b->bits, 0xff);
}

static void start_code(struct bw *b, uint32_t code) {
	put(b, 16, 0);
	put(b, 16, 0x100 | code);
}

size_t siecamera_m4v_config(void *work, uint8_t *out) {
	struct state *s = get(work);
	struct bw b = {out, out + SIECAMERA_M4V_CONFIG_MAX, 0, 0, false};
	start_code(&b, 0xb0); /* visual_object_sequence */
	put(&b, 8, 0x03);     /* Simple Profile @ Level 3 */
	start_code(&b, 0xb5); /* visual_object */
	put(&b, 1, 0);        /* is_visual_object_identifier */
	put(&b, 4, 1);        /* video */
	put(&b, 1, 0);        /* video_signal_type */
	stuffing(&b);
	start_code(&b, 0x00); /* video_object 0 */
	start_code(&b, 0x20); /* video_object_layer 0 */
	put(&b, 1, 0);        /* random_accessible_vol */
	put(&b, 8, 1);        /* Simple Object Type */
	put(&b, 1, 0);        /* is_object_layer_identifier */
	put(&b, 4, 1);        /* square pixels */
	put(&b, 1, 1);        /* vol_control_parameters: */
	put(&b, 2, 1);        /*   4:2:0 */
	put(&b, 1, 1);        /*   low_delay */
	put(&b, 1, 0);        /*   no vbv_parameters */
	put(&b, 2, 0);        /* rectangular */
	put(&b, 1, 1);
	put(&b, 16, SIECAMERA_M4V_TIME_RESOLUTION);
	put(&b, 1, 1);
	put(&b, 1, 0); /* fixed_vop_rate */
	put(&b, 1, 1);
	put(&b, 13, s->w);
	put(&b, 1, 1);
	put(&b, 13, s->h);
	put(&b, 1, 1);
	put(&b, 1, 0); /* interlaced */
	put(&b, 1, 1); /* obmc_disable */
	put(&b, 1, 0); /* sprite_enable */
	put(&b, 1, 0); /* not_8_bit */
	put(&b, 1, 0); /* quant_type: H.263 */
	put(&b, 1, 1); /* complexity_estimation_disable */
	put(&b, 1, 1); /* resync_marker_disable */
	put(&b, 1, 0); /* data_partitioned */
	put(&b, 1, 0); /* scalability */
	stuffing(&b);
	return (size_t)(b.p - out);
}

/* vop_time_increment's width for the resolution: 10 bits for 1000. */
static unsigned time_bits(void) {
	unsigned n = 1;
	while ((1u << n) < SIECAMERA_M4V_TIME_RESOLUTION)
		n++;
	return n;
}

/* --- Transform ------------------------------------------------------------------------------ */

/* The quantiser for qp: recip[i] * |AAN output| >> Q_SHIFT is |F| / (2 qp), F the coefficient
   on the standard's scale; bias takes the inter quantiser's qp / 2 off on the same scale. The
   AAN output is under 2^17 and times descale under 2^27 (all-extreme blocks), so with 2^6 more
   the product stays in 32 bits. */
#define Q_SHIFT 22

static void quantiser(struct state *s, unsigned qp) {
	for (unsigned i = 0; i < 64; i++)
		s->recip[i] = (s->descale[i] * 64 + qp) / (2 * qp);
	s->bias = ((qp >> 1) << Q_SHIFT) / (2 * qp);
}

/* 8x8 pixels (or residuals) to quantised levels in block. Returns whether any coefficient after
   an intra block's DC is non-zero. intra: DC by the DC scaler, AC as H.263's intra. */
static bool forward(struct state *s, const int16_t *pix, int16_t *block, bool intra, unsigned c) {
	int32_t *d = s->work;
	for (int i = 0; i < 64; i++)
		d[i] = pix[i] * 4;
	siecamera_fdct(d);
	bool any = false;
	int first = 0;
	if (intra) {
		int32_t f = (int32_t)(((uint32_t)d[0] * s->descale[0] + 32768) >> 16);
		unsigned sc = s->dc_scale[c ? 1 : 0];
		int level = (f + (int)sc / 2) / (int)sc;
		int top = 2047 / (int)sc;
		block[0] = (int16_t)(level > top ? top : level);
		first = 1;
	}
	uint32_t bias = intra ? 0 : s->bias;
	for (int i = first; i < 64; i++) {
		int32_t v = d[i];
		uint32_t m = (uint32_t)(v < 0 ? -v : v) * s->recip[i];
		uint32_t level = m > bias ? (m - bias) >> Q_SHIFT : 0;
		if (level > 2047)
			level = 2047;
		block[i] = (int16_t)(v < 0 ? -(int32_t)level : (int32_t)level);
		any |= level != 0;
	}
	return any;
}

/* jpeg-6b's accurate integer IDCT shape (Loeffler, Ligtenberg, Moschytz), 13-bit constants. */
#define C_BITS  13
#define P1_BITS 2
#define F0298   2446
#define F0390   3196
#define F0541   4433
#define F0765   6270
#define F0899   7373
#define F1175   9633
#define F1501   12299
#define F1847   15137
#define F1961   16069
#define F2053   16819
#define F2562   20995
#define F3072   25172

static void idct_1d(const int32_t *in, int st, int32_t *o, int ost, int shift) {
	int32_t z2 = in[2 * st], z3 = in[6 * st];
	int32_t z1 = (z2 + z3) * F0541;
	int32_t t2 = z1 - z3 * F1847, t3 = z1 + z2 * F0765;
	int32_t t0 = (in[0] + in[4 * st]) * (1 << C_BITS), t1 = (in[0] - in[4 * st]) * (1 << C_BITS);
	int32_t t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
	int32_t a0 = in[7 * st], a1 = in[5 * st], a2 = in[3 * st], a3 = in[st];
	z1 = a0 + a3;
	z2 = a1 + a2;
	z3 = a0 + a2;
	int32_t z4 = a1 + a3, z5 = (z3 + z4) * F1175;
	a0 *= F0298;
	a1 *= F2053;
	a2 *= F3072;
	a3 *= F1501;
	z1 *= -F0899;
	z2 *= -F2562;
	z3 = z3 * -F1961 + z5;
	z4 = z4 * -F0390 + z5;
	a0 += z1 + z3;
	a1 += z2 + z4;
	a2 += z2 + z3;
	a3 += z1 + z4;
	int32_t r = 1 << (shift - 1);
	o[0] = (t10 + a3 + r) >> shift;
	o[7 * ost] = (t10 - a3 + r) >> shift;
	o[ost] = (t11 + a2 + r) >> shift;
	o[6 * ost] = (t11 - a2 + r) >> shift;
	o[2 * ost] = (t12 + a1 + r) >> shift;
	o[5 * ost] = (t12 - a1 + r) >> shift;
	o[3 * ost] = (t13 + a0 + r) >> shift;
	o[4 * ost] = (t13 - a0 + r) >> shift;
}

static uint8_t clamp8(int v) {
	return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v;
}

/* Dequantises block as the decoder does and adds its inverse DCT to pred (NULL: none) into out. */
static void inverse(struct state *s, const int16_t *block, bool intra, unsigned c,
        const uint8_t *pred, unsigned pstride, uint8_t *out, unsigned ostride) {
	int32_t *f = s->work, tmp[64];
	unsigned qp = s->qp;
	int odd = qp & 1 ? 0 : 1;
	bool ac = false;
	for (int i = 0; i < 64; i++) {
		int l = block[i];
		int32_t v;
		if (intra && i == 0)
			v = l * (int)s->dc_scale[c ? 1 : 0];
		else if (!l)
			v = 0;
		else
			v = l > 0 ? (int)((2 * l + 1) * qp) - odd : -(int)((2 * -l + 1) * qp) + odd;
		f[i] = v < -2048 ? -2048 : v > 2047 ? 2047 : v;
		ac |= i && v;
	}
	if (!ac) {
		int dc = (f[0] + 4) >> 3;
		for (int y = 0; y < 8; y++)
			for (int x = 0; x < 8; x++)
				out[y * ostride + x] = clamp8((pred ? pred[y * pstride + x] : 0) + dc);
		return;
	}
	for (int x = 0; x < 8; x++) {
		const int32_t *col = f + x;
		if (col[8] | col[16] | col[24] | col[32] | col[40] | col[48] | col[56]) {
			idct_1d(col, 8, tmp + x, 8, C_BITS - P1_BITS);
		} else {
			for (int y = 0; y < 8; y++)
				tmp[8 * y + x] = col[0] * (1 << P1_BITS);
		}
	}
	for (int y = 0; y < 8; y++) {
		int32_t row[8], *t = tmp + 8 * y;
		if (t[1] | t[2] | t[3] | t[4] | t[5] | t[6] | t[7]) {
			idct_1d(t, 1, row, 1, C_BITS + P1_BITS + 3);
		} else {
			int32_t dc = (t[0] + (1 << (P1_BITS + 2))) >> (P1_BITS + 3);
			for (int x = 0; x < 8; x++)
				row[x] = dc;
		}
		for (int x = 0; x < 8; x++)
			out[y * ostride + x] = clamp8((pred ? pred[y * pstride + x] : 0) + row[x]);
	}
}

/* --- Entropy coding -------------------------------------------------------------------------- */

static void put_coef(struct bw *b, const struct rl *t, unsigned last, unsigned run, int level) {
	unsigned a = (unsigned)(level < 0 ? -level : level), sign = level < 0;
	unsigned max = run < t->runs[last] ? t->max[last][run] : 0;
	if (a <= max) {
		unsigned i = t->start[last][run] + a - 1u;
		put(b, t->len[i], t->code[i]);
		put(b, 1, sign);
		return;
	}
	put(b, 7, 3); /* escape */
	if (max && a - max <= max) {
		unsigned i = t->start[last][run] + a - max - 1u;
		put(b, 1, 0); /* type 1: level minus LMAX */
		put(b, t->len[i], t->code[i]);
		put(b, 1, sign);
		return;
	}
	put(b, 2, 3); /* type 3: fixed length */
	put(b, 1, last);
	put(b, 6, run);
	put(b, 1, 1);
	put(b, 12, (uint32_t)level & 0xfff);
	put(b, 1, 1);
}

/* The block's coefficients from first, in zigzag order. */
static void put_block(struct bw *b, const struct rl *t, const int16_t *block, int first) {
	int last = -1;
	for (int i = 63; i >= first; i--)
		if (block[zigzag[i]]) {
			last = i;
			break;
		}
	unsigned run = 0;
	for (int i = first; i <= last; i++) {
		int l = block[zigzag[i]];
		if (!l) {
			run++;
			continue;
		}
		put_coef(b, t, i == last, run, l);
		run = 0;
	}
}

/* The intra DC: predicted from the left (A), above-left (B) or above (C) block's reconstructed
   DC (7.4.3), as a size and a differential. */
static void put_dc(struct bw *b, struct state *s, int16_t *dcs, unsigned stride, unsigned bx,
        unsigned by, int level, unsigned c) {
	int fa = bx ? dcs[by * stride + bx - 1] : NOT_INTRA;
	int fb = bx && by ? dcs[(by - 1) * stride + bx - 1] : NOT_INTRA;
	int fc = by ? dcs[(by - 1) * stride + bx] : NOT_INTRA;
	int fp = (fa - fb < 0 ? fb - fa : fa - fb) < (fb - fc < 0 ? fc - fb : fb - fc) ? fc : fa;
	int sc = (int)s->dc_scale[c ? 1 : 0];
	int diff = level - (fp + sc / 2) / sc;
	dcs[by * stride + bx] = (int16_t)(level * sc);
	unsigned a = (unsigned)(diff < 0 ? -diff : diff), size = 0;
	while (a >> size)
		size++;
	const uint8_t *v = c ? dc_chrom[size] : dc_lum[size];
	put(b, v[1], v[0]);
	if (size) {
		put(b, size, (uint32_t)(diff < 0 ? diff - 1 : diff));
		if (size > 8)
			put(b, 1, 1);
	}
}

static void put_mv_component(struct bw *b, int d) {
	if (!d) {
		put(b, 1, 1);
		return;
	}
	unsigned a = (unsigned)(d < 0 ? -d : d);
	put(b, mv_vlc[a][1], mv_vlc[a][0]);
	put(b, 1, d < 0);
}

static int median3(int a, int b, int c) {
	int lo = a < b ? a : b, hi = a < b ? b : a;
	return c < lo ? lo : c > hi ? hi : c;
}

/* The vector predictor (7.6.5): median of left, above and above-right, with the standard's rules
   for candidates outside the VOP. */
static void predict_mv(const struct state *s, unsigned mx, unsigned my, int p[2]) {
	if (!my) {
		for (int k = 0; k < 2; k++)
			p[k] = mx ? s->mv[mx - 1][k] : 0;
		return;
	}
	int8_t(*row)[2] = s->mv + my * s->mbw, (*up)[2] = row - s->mbw;
	for (int k = 0; k < 2; k++) {
		int a = mx ? row[mx - 1][k] : 0, b = up[mx][k];
		int c = mx + 1 < s->mbw ? up[mx + 1][k] : 0;
		p[k] = median3(a, b, c);
	}
}

static int wrap_mvd(int d) {
	return d < -32 ? d + 64 : d > 31 ? d - 64 : d;
}

/* --- Macroblocks ---------------------------------------------------------------------------- */

static unsigned sad16(const uint8_t *a, unsigned as, const uint8_t *b, unsigned bs, unsigned limit) {
	unsigned sum = 0;
	for (int y = 0; y < 16; y++, a += as, b += bs) {
		for (int x = 0; x < 16; x++) {
			int d = a[x] - b[x];
			sum += (unsigned)(d < 0 ? -d : d);
		}
		if (sum >= limit)
			return sum;
	}
	return sum;
}

static unsigned sad8(const uint8_t *a, unsigned as, const uint8_t *b, unsigned bs) {
	unsigned sum = 0;
	for (int y = 0; y < 8; y++, a += as, b += bs)
		for (int x = 0; x < 8; x++) {
			int d = a[x] - b[x];
			sum += (unsigned)(d < 0 ? -d : d);
		}
	return sum;
}

/* The chroma prediction for a luma vector (whole pels in half-pel units): half a pel where the
   luma vector is an odd number of pels, averaged with rounding_type 0. */
static void chroma_pred(const uint8_t *ref, unsigned stride, unsigned x, unsigned y, int mvx,
        int mvy, uint8_t *out) {
	int px = mvx / 2, py = mvy / 2; /* whole luma pels */
	int ix = (int)x + (px >> 1), iy = (int)y + (py >> 1), hx = px & 1, hy = py & 1;
	const uint8_t *p = ref + iy * (int)stride + ix;
	for (int r = 0; r < 8; r++, p += stride)
		for (int c = 0; c < 8; c++) {
			int v = p[c];
			if (hx && hy)
				v = (v + p[c + 1] + p[c + stride] + p[c + stride + 1] + 2) >> 2;
			else if (hx)
				v = (v + p[c + 1] + 1) >> 1;
			else if (hy)
				v = (v + p[c + stride] + 1) >> 1;
			out[r * 8 + c] = (uint8_t)v;
		}
}

static void copy_block(const uint8_t *src, unsigned ss, uint8_t *dst, unsigned ds, unsigned n) {
	for (unsigned y = 0; y < n; y++)
		memcpy(dst + y * ds, src + y * ss, n);
}

/* The macroblock's 6 source blocks (from the strip) into pix, minus pred when given. */
static void gather(const struct state *s, unsigned mx, const uint8_t *py, const uint8_t *pcb,
        const uint8_t *pcr, unsigned pys, int16_t pix[6][64]) {
	unsigned w = s->w;
	for (unsigned k = 0; k < 4; k++) {
		const uint8_t *src = s->ys + (k >> 1) * 8 * w + mx * 16 + (k & 1) * 8;
		const uint8_t *pr = py ? py + (k >> 1) * 8 * pys + (k & 1) * 8 : NULL;
		for (unsigned y = 0; y < 8; y++)
			for (unsigned x = 0; x < 8; x++)
				pix[k][y * 8 + x] = (int16_t)(src[y * w + x] - (pr ? pr[y * pys + x] : 0));
	}
	for (unsigned c = 0; c < 2; c++) {
		const uint8_t *src = (c ? s->crs : s->cbs) + mx * 8, *pr = c ? pcr : pcb;
		for (unsigned y = 0; y < 8; y++)
			for (unsigned x = 0; x < 8; x++)
				pix[4 + c][y * 8 + x] =
				        (int16_t)(src[y * (w / 2) + x] - (pr ? pr[y * 8 + x] : 0));
	}
}

static void intra_mb(struct state *s, struct bw *b, unsigned mx, unsigned my, bool p_vop) {
	int16_t pix[6][64];
	gather(s, mx, NULL, NULL, NULL, 0, pix);
	unsigned cbp = 0, w = s->w;
	for (unsigned k = 0; k < 6; k++)
		if (forward(s, pix[k], s->block[k], true, k >= 4))
			cbp |= 32u >> k;
	if (p_vop) {
		put(b, 1, 0); /* coded */
		put(b, mcbpc_p_intra[cbp & 3][1], mcbpc_p_intra[cbp & 3][0]);
	} else {
		put(b, mcbpc_i[cbp & 3][1], mcbpc_i[cbp & 3][0]);
	}
	put(b, 1, 0); /* ac_pred_flag */
	put(b, cbpy_vlc[cbp >> 2][1], cbpy_vlc[cbp >> 2][0]);
	for (unsigned k = 0; k < 6; k++) {
		if (k < 4)
			put_dc(b, s, s->dc_y, 2 * s->mbw, 2 * mx + (k & 1), 2 * my + (k >> 1),
			        s->block[k][0], 0);
		else
			put_dc(b, s, s->dc_c[k - 4], s->mbw, mx, my, s->block[k][0], 1);
		if (cbp & (32u >> k))
			put_block(b, &s->intra, s->block[k], 1);
	}
	for (unsigned k = 0; k < 4; k++)
		inverse(s, s->block[k], true, 0, NULL, 0,
		        s->cur.y + (my * 16 + (k >> 1) * 8) * w + mx * 16 + (k & 1) * 8, w);
	inverse(s, s->block[4], true, 1, NULL, 0, s->cur.cb + my * 8 * (w / 2) + mx * 8, w / 2);
	inverse(s, s->block[5], true, 1, NULL, 0, s->cur.cr + my * 8 * (w / 2) + mx * 8, w / 2);
	s->mv[my * s->mbw + mx][0] = s->mv[my * s->mbw + mx][1] = 0;
	s->stats.intra++;
}

/* Sum of |x - mean| over the macroblock's luma: how costly it is as intra. */
static unsigned deviation(const struct state *s, unsigned mx) {
	const uint8_t *p = s->ys + mx * 16;
	unsigned sum = 0;
	for (int y = 0; y < 16; y++)
		for (int x = 0; x < 16; x++)
			sum += p[y * s->w + x];
	int mean = (int)((sum + 128) >> 8);
	unsigned dev = 0;
	for (int y = 0; y < 16; y++)
		for (int x = 0; x < 16; x++) {
			int d = p[y * s->w + x] - mean;
			dev += (unsigned)(d < 0 ? -d : d);
		}
	return dev;
}

static void p_mb(struct state *s, struct bw *b, unsigned mx, unsigned my) {
	unsigned w = s->w, cw = w / 2;
	const uint8_t *cur = s->ys + mx * 16;
	const uint8_t *ref = s->ref.y + my * 16 * w + mx * 16;
	unsigned skip = 128 * s->qp;
	unsigned best = sad16(cur, w, ref, w, ~0u);
	int bx = 0, by = 0;
	int lo_x = -(int)(mx * 16) > -MV_RANGE ? -(int)(mx * 16) : -MV_RANGE;
	int hi_x = (int)(w - 16 - mx * 16) < MV_RANGE ? (int)(w - 16 - mx * 16) : MV_RANGE;
	int lo_y = -(int)(my * 16) > -MV_RANGE ? -(int)(my * 16) : -MV_RANGE;
	int hi_y = (int)(s->h - 16 - my * 16) < MV_RANGE ? (int)(s->h - 16 - my * 16) : MV_RANGE;
	int pred[2];
	predict_mv(s, mx, my, pred);
	if (best < skip) {
		/* Still: skip it unless the colour changed. */
		const uint8_t *ccb = s->cbs + mx * 8, *ccr = s->crs + mx * 8;
		unsigned csad = sad8(ccb, cw, s->ref.cb + my * 8 * cw + mx * 8, cw) +
		                sad8(ccr, cw, s->ref.cr + my * 8 * cw + mx * 8, cw);
		if (csad < skip / 2) {
			put(b, 1, 1); /* not_coded */
			copy_block(ref, w, s->cur.y + my * 16 * w + mx * 16, w, 16);
			copy_block(s->ref.cb + my * 8 * cw + mx * 8, cw, s->cur.cb + my * 8 * cw + mx * 8,
			        cw, 8);
			copy_block(s->ref.cr + my * 8 * cw + mx * 8, cw, s->cur.cr + my * 8 * cw + mx * 8,
			        cw, 8);
			s->mv[my * s->mbw + mx][0] = s->mv[my * s->mbw + mx][1] = 0;
			s->stats.skipped++;
			return;
		}
	}
	if (best >= skip) {
		/* The predictor, then a small diamond from the best, in whole pels. */
		int cand[2] = {pred[0] / 2, pred[1] / 2};
		if (cand[0] >= lo_x && cand[0] <= hi_x && cand[1] >= lo_y && cand[1] <= hi_y &&
		        (cand[0] || cand[1])) {
			unsigned d = sad16(cur, w, ref + cand[1] * (int)w + cand[0], w, best);
			if (d < best) {
				best = d;
				bx = cand[0];
				by = cand[1];
			}
		}
		static const int8_t dia[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
		for (int step = 0; step < 16; step++) {
			int nx = bx, ny = by;
			for (int k = 0; k < 4; k++) {
				int x = bx + dia[k][0], y = by + dia[k][1];
				if (x < lo_x || x > hi_x || y < lo_y || y > hi_y)
					continue;
				unsigned d = sad16(cur, w, ref + y * (int)w + x, w, best);
				if (d < best) {
					best = d;
					nx = x;
					ny = y;
				}
			}
			if (nx == bx && ny == by)
				break;
			bx = nx;
			by = ny;
		}
		if (best > deviation(s, mx) + 512) {
			intra_mb(s, b, mx, my, true);
			return;
		}
	}
	int mvx = 2 * bx, mvy = 2 * by;
	const uint8_t *py = ref + by * (int)w + bx;
	uint8_t pcb[64], pcr[64];
	chroma_pred(s->ref.cb, cw, mx * 8, my * 8, mvx, mvy, pcb);
	chroma_pred(s->ref.cr, cw, mx * 8, my * 8, mvx, mvy, pcr);
	int16_t pix[6][64];
	gather(s, mx, py, pcb, pcr, w, pix);
	unsigned cbp = 0;
	for (unsigned k = 0; k < 6; k++)
		if (forward(s, pix[k], s->block[k], false, k >= 4))
			cbp |= 32u >> k;
	uint8_t *oy = s->cur.y + my * 16 * w + mx * 16;
	if (!cbp && !mvx && !mvy) {
		put(b, 1, 1);
		copy_block(ref, w, oy, w, 16);
		copy_block(pcb, 8, s->cur.cb + my * 8 * cw + mx * 8, cw, 8);
		copy_block(pcr, 8, s->cur.cr + my * 8 * cw + mx * 8, cw, 8);
		s->mv[my * s->mbw + mx][0] = s->mv[my * s->mbw + mx][1] = 0;
		s->stats.skipped++;
		return;
	}
	put(b, 1, 0);
	put(b, mcbpc_p_inter[cbp & 3][1], mcbpc_p_inter[cbp & 3][0]);
	unsigned cbpy = (cbp >> 2) ^ 15;
	put(b, cbpy_vlc[cbpy][1], cbpy_vlc[cbpy][0]);
	put_mv_component(b, wrap_mvd(mvx - pred[0]));
	put_mv_component(b, wrap_mvd(mvy - pred[1]));
	for (unsigned k = 0; k < 6; k++)
		if (cbp & (32u >> k))
			put_block(b, &s->inter, s->block[k], 0);
	for (unsigned k = 0; k < 4; k++) {
		unsigned off = (k >> 1) * 8 * w + (k & 1) * 8;
		if (cbp & (32u >> k))
			inverse(s, s->block[k], false, 0, py + off, w, oy + off, w);
		else
			copy_block(py + off, w, oy + off, w, 8);
	}
	uint8_t *ocb = s->cur.cb + my * 8 * cw + mx * 8, *ocr = s->cur.cr + my * 8 * cw + mx * 8;
	if (cbp & 2)
		inverse(s, s->block[4], false, 1, pcb, 8, ocb, cw);
	else
		copy_block(pcb, 8, ocb, cw, 8);
	if (cbp & 1)
		inverse(s, s->block[5], false, 1, pcr, 8, ocr, cw);
	else
		copy_block(pcr, 8, ocr, cw, 8);
	s->mv[my * s->mbw + mx][0] = (int8_t)mvx;
	s->mv[my * s->mbw + mx][1] = (int8_t)mvy;
	s->stats.inter++;
}

/* --- VOPs ----------------------------------------------------------------------------------- */

/* The DC scaler of table 7-1 (nonlinear) for qp: luminance, chrominance. */
static void dc_scalers(unsigned qp, unsigned sc[2]) {
	sc[0] = qp <= 4 ? 8 : qp <= 8 ? 2 * qp : qp <= 24 ? qp + 8 : 2 * qp - 16;
	sc[1] = qp <= 4 ? 8 : qp <= 24 ? (qp + 13) / 2 : qp - 6;
}

/* One macroblock row of the picture into the strip, edges repeated past the image. */
static void load_strip(struct state *s, const struct siecamera_image *im, unsigned my) {
	unsigned w = s->w;
	for (unsigned k = 0; k < 8; k++) {
		unsigned p = my * 8 + k;
		uint8_t *y0 = s->ys + 2 * k * w, *cb = s->cbs + k * (w / 2), *cr = s->crs + k * (w / 2);
		if (2 * p < im->height)
			siecamera_image_pair(im, p, y0, y0 + w, cb, cr, s->pair_work);
		else {
			memcpy(y0, y0 - w, w);
			memcpy(y0 + w, y0 - w, w);
			memcpy(cb, cb - w / 2, w / 2);
			memcpy(cr, cr - w / 2, w / 2);
		}
	}
}

long siecamera_m4v_vop(void *work, const struct siecamera_image *im, uint32_t time_ms, bool key,
        unsigned qp, uint8_t *out, size_t cap, struct siecamera_m4v_stats *stats) {
	struct state *s = get(work);
	if (im->width != s->w || im->height != s->h || qp < 1 || qp > 31)
		return -EINVAL;
	bool p_vop = !key && s->have_ref;
	s->qp = qp;
	dc_scalers(qp, s->dc_scale);
	quantiser(s, qp);
	memset(&s->stats, 0, sizeof(s->stats));
	for (unsigned i = 0; i < 4 * s->mbw * s->mbh; i++)
		s->dc_y[i] = NOT_INTRA;
	for (unsigned i = 0; i < s->mbw * s->mbh; i++)
		s->dc_c[0][i] = s->dc_c[1][i] = NOT_INTRA;
	struct bw b = {out, out + cap, 0, 0, false};
	start_code(&b, 0xb6);
	put(&b, 2, p_vop ? 1 : 0);
	uint32_t second = time_ms / SIECAMERA_M4V_TIME_RESOLUTION;
	for (uint32_t i = s->last_second; i < second; i++)
		put(&b, 1, 1); /* modulo_time_base */
	put(&b, 1, 0);
	put(&b, 1, 1);
	put(&b, time_bits(), time_ms % SIECAMERA_M4V_TIME_RESOLUTION);
	put(&b, 1, 1);
	put(&b, 1, 1); /* vop_coded */
	if (p_vop)
		put(&b, 1, 0); /* vop_rounding_type */
	put(&b, 3, 0);     /* intra_dc_vlc_thr: DC VLCs at every qp */
	put(&b, 5, qp);
	if (p_vop)
		put(&b, 3, 1); /* vop_fcode_forward */
	for (unsigned my = 0; my < s->mbh && !b.full; my++) {
		load_strip(s, im, my);
		for (unsigned mx = 0; mx < s->mbw; mx++) {
			if (p_vop)
				p_mb(s, &b, mx, my);
			else
				intra_mb(s, &b, mx, my, false);
		}
	}
	stuffing(&b);
	if (b.full)
		return -ENOSPC;
	struct plane3 t = s->ref;
	s->ref = s->cur;
	s->cur = t;
	s->have_ref = true;
	s->last_second = second;
	s->stats.bytes = (uint32_t)(b.p - out);
	s->stats.qp = (uint8_t)qp;
	s->stats.key = !p_vop;
	if (stats)
		*stats = s->stats;
	return (long)(b.p - out);
}

void siecamera_m4v_reference(void *work, uint8_t **y, uint8_t **cb, uint8_t **cr) {
	struct state *s = get(work);
	*y = s->ref.y;
	*cb = s->ref.cb;
	*cr = s->ref.cr;
}
