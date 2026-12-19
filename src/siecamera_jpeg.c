/* SPDX-License-Identifier: MIT */
/*
 * A baseline JPEG encoder for siecamera's frames: JFIF, 4:2:0, the example tables of ITU-T T.81
 * Annex K scaled by the IJG quality formula, a fixed-point AAN forward DCT whose output scale is
 * folded into the quantizer, and 16-row strips taken straight from the CIF's frame.
 */
#include <errno.h>
#include <string.h>
#include "siecamera.h"

static const uint8_t zigzag[64] = {0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19,
        26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29,
        22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

static const uint8_t base_q[2][64] = {
        {16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69,
                56, 14, 17, 22, 29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55,
                64, 81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100,
                103, 99},
        {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99,
                99, 47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
                99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99}};

static const uint8_t dc_bits[2][16] = {{0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0},
        {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0}};
static const uint8_t dc_vals[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
static const uint8_t ac_bits[2][16] = {{0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d},
        {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77}};
static const uint8_t ac_vals[2][162] = {
        {0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61,
                0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15,
                0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19,
                0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a,
                0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
                0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76,
                0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93,
                0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8,
                0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4,
                0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9,
                0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3,
                0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa},
        {0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61,
                0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23,
                0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1,
                0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39,
                0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57,
                0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75,
                0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a,
                0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6,
                0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2,
                0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7,
                0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3,
                0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa}};

/* cos(k pi / 16) sqrt(2), k > 0, and 1 for k = 0; times 2^14. */
static const uint16_t aan[8] = {16384, 22725, 21407, 19266, 16384, 12873, 8867, 4520};

struct huff {
	uint16_t code[256];
	uint8_t size[256];
};

struct state {
	siecamera_write_fn write;
	void *ctx;
	int error;
	uint32_t acc;
	unsigned bits, used;
	int dc[3];
	uint8_t q[2][64]; /* zigzag order, as written to DQT */
	uint32_t recip[2][64];
	struct huff dc_huff[2], ac_huff[2];
	uint8_t out[1024];
	int32_t block[64];
};

static void flush(struct state *s) {
	if (s->used && !s->error)
		s->error = s->write(s->ctx, s->out, s->used);
	s->used = 0;
}

static void put(struct state *s, uint8_t b) {
	if (s->used == sizeof(s->out))
		flush(s);
	s->out[s->used++] = b;
}

static void put16(struct state *s, unsigned v) {
	put(s, (uint8_t)(v >> 8));
	put(s, (uint8_t)v);
}

static void bits(struct state *s, uint32_t code, unsigned n) {
	s->acc = (s->acc << n) | (code & ((1u << n) - 1));
	s->bits += n;
	while (s->bits >= 8) {
		uint8_t b = (uint8_t)(s->acc >> (s->bits - 8));
		put(s, b);
		if (b == 0xff)
			put(s, 0);
		s->bits -= 8;
	}
	s->acc &= (1u << s->bits) - 1;
}

static void build(struct huff *h, const uint8_t *count, const uint8_t *vals) {
	unsigned code = 0, k = 0;
	for (unsigned len = 1; len <= 16; len++, code <<= 1)
		for (unsigned i = 0; i < count[len - 1]; i++, k++, code++) {
			h->code[vals[k]] = (uint16_t)code;
			h->size[vals[k]] = (uint8_t)len;
		}
}

static void tables(struct state *s, unsigned quality) {
	if (quality < 1)
		quality = 1;
	if (quality > 100)
		quality = 100;
	unsigned scale = quality < 50 ? 5000 / quality : 200 - 2 * quality;
	for (int t = 0; t < 2; t++)
		for (int i = 0; i < 64; i++) {
			unsigned q = (base_q[t][i] * scale + 50) / 100;
			q = q < 1 ? 1 : q > 255 ? 255 : q;
			s->q[t][i] = (uint8_t)q;
			/* Coefficient i (natural order) comes out of the DCT scaled by
			   aan[u] aan[v] / 2^28 * 8 * 4; quantized = coef * recip >> 18. */
			unsigned n = zigzag[i];
			uint64_t d = (uint64_t)q * aan[n >> 3] * aan[n & 7];
			s->recip[t][n] = (uint32_t)(((1ull << 41) + d / 2) / d);
		}
	build(&s->dc_huff[0], dc_bits[0], dc_vals);
	build(&s->dc_huff[1], dc_bits[1], dc_vals);
	build(&s->ac_huff[0], ac_bits[0], ac_vals[0]);
	build(&s->ac_huff[1], ac_bits[1], ac_vals[1]);
}

#define M(x, k) (((x) * (k)) >> 8)

static void fdct(int32_t *d) {
	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; i < 8; i++) {
			int32_t *p = pass ? d + i : d + 8 * i;
			int st = pass ? 8 : 1;
			int32_t t0 = p[0] + p[7 * st], t7 = p[0] - p[7 * st];
			int32_t t1 = p[st] + p[6 * st], t6 = p[st] - p[6 * st];
			int32_t t2 = p[2 * st] + p[5 * st], t5 = p[2 * st] - p[5 * st];
			int32_t t3 = p[3 * st] + p[4 * st], t4 = p[3 * st] - p[4 * st];
			int32_t t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
			p[0] = t10 + t11;
			p[4 * st] = t10 - t11;
			int32_t z1 = M(t12 + t13, 181);
			p[2 * st] = t13 + z1;
			p[6 * st] = t13 - z1;
			t10 = t4 + t5;
			t11 = t5 + t6;
			t12 = t6 + t7;
			int32_t z5 = M(t10 - t12, 98), z2 = M(t10, 139) + z5, z4 = M(t12, 334) + z5;
			int32_t z3 = M(t11, 181), z11 = t7 + z3, z13 = t7 - z3;
			p[5 * st] = z13 + z2;
			p[3 * st] = z13 - z2;
			p[st] = z11 + z4;
			p[7 * st] = z11 - z4;
		}
}

static void emit(struct state *s, const struct huff *h, unsigned symbol) {
	bits(s, h->code[symbol], h->size[symbol]);
}

static unsigned magnitude(int v, uint32_t *code) {
	unsigned a = (unsigned)(v < 0 ? -v : v), n = 0;
	while (a >> n)
		n++;
	*code = (uint32_t)(v < 0 ? v - 1 : v);
	return n;
}

/* An 8x8 block at p (stride) of component c. */
static void block(struct state *s, const uint8_t *p, unsigned stride, int c) {
	int t = c ? 1 : 0;
	int32_t *d = s->block;
	for (int r = 0; r < 8; r++, p += stride)
		for (int x = 0; x < 8; x++)
			d[8 * r + x] = (p[x] - 128) * 4;
	fdct(d);
	int z[64];
	for (int i = 0; i < 64; i++) {
		int32_t v = d[zigzag[i]];
		uint32_t r = s->recip[t][zigzag[i]];
		int64_t m = (int64_t)(v < 0 ? -v : v) * r + (1 << 17);
		int q = (int)(m >> 18);
		z[i] = v < 0 ? -q : q;
	}
	uint32_t code;
	int diff = z[0] - s->dc[c];
	s->dc[c] = z[0];
	unsigned n = magnitude(diff, &code);
	emit(s, &s->dc_huff[t], n);
	if (n)
		bits(s, code, n);
	unsigned run = 0;
	for (int i = 1; i < 64; i++) {
		if (!z[i]) {
			run++;
			continue;
		}
		for (; run >= 16; run -= 16)
			emit(s, &s->ac_huff[t], 0xf0);
		n = magnitude(z[i], &code);
		emit(s, &s->ac_huff[t], (run << 4) | n);
		bits(s, code, n);
		run = 0;
	}
	if (run)
		emit(s, &s->ac_huff[t], 0);
}

static void headers(struct state *s, unsigned w, unsigned h) {
	static const uint8_t jfif[] = {
	        0xff, 0xd8, 0xff, 0xe0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0};
	for (size_t i = 0; i < sizeof(jfif); i++)
		put(s, jfif[i]);
	put16(s, 0xffdb);
	put16(s, 2 + 2 * 65);
	for (int t = 0; t < 2; t++) {
		put(s, (uint8_t)t);
		for (int i = 0; i < 64; i++)
			put(s, s->q[t][i]);
	}
	static const uint8_t sof[] = {3, 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1};
	put16(s, 0xffc0);
	put16(s, 17);
	put(s, 8);
	put16(s, h);
	put16(s, w);
	for (size_t i = 0; i < sizeof(sof); i++)
		put(s, sof[i]);
	put16(s, 0xffc4);
	put16(s, 2 + 2 * (17 + 12) + 2 * (17 + 162));
	for (int t = 0; t < 2; t++) {
		put(s, (uint8_t)t);
		for (int i = 0; i < 16; i++)
			put(s, dc_bits[t][i]);
		for (int i = 0; i < 12; i++)
			put(s, dc_vals[i]);
		put(s, (uint8_t)(0x10 | t));
		for (int i = 0; i < 16; i++)
			put(s, ac_bits[t][i]);
		for (int i = 0; i < 162; i++)
			put(s, ac_vals[t][i]);
	}
	static const uint8_t sos[] = {0xff, 0xda, 0, 12, 3, 1, 0, 2, 0x11, 3, 0x11, 0, 63, 0};
	for (size_t i = 0; i < sizeof(sos); i++)
		put(s, sos[i]);
}

static unsigned padded(unsigned n) {
	return (n + 15) & ~15u;
}

size_t siecamera_jpeg_work(const struct siecamera_image *im) {
	return sizeof(struct state) + 24u * padded(im->width) + SIECAMERA_IMAGE_WORK(im->frame.width) +
	       8;
}

int siecamera_jpeg(const struct siecamera_image *im, unsigned quality, siecamera_write_fn write,
        void *ctx, void *work) {
	if (!im->width || !im->height || im->width % 2 || im->height % 2 || im->x % 2 || im->y % 2)
		return -EINVAL;
	struct state *s = (struct state *)(((uintptr_t)work + 7) & ~(uintptr_t)7);
	memset(s, 0, sizeof(*s));
	s->write = write;
	s->ctx = ctx;
	tables(s, quality);
	unsigned w = im->width, h = im->height, pw = padded(w);
	uint8_t *ys = (uint8_t *)(s + 1), *cbs = ys + 16 * pw, *crs = cbs + 8 * (pw / 2);
	uint8_t *tmp = crs + 8 * (pw / 2);
	headers(s, w, h);
	for (unsigned top = 0; top < h; top += 16) {
		for (unsigned k = 0; k < 8; k++) {
			uint8_t *y0 = ys + 2 * k * pw, *y1 = y0 + pw;
			uint8_t *cb = cbs + k * (pw / 2), *cr = crs + k * (pw / 2);
			if (top + 2 * k < h) {
				siecamera_image_pair(im, top / 2 + k, y0, y1, cb, cr, tmp);
				for (unsigned x = w; x < pw; x++) {
					y0[x] = y0[w - 1];
					y1[x] = y1[w - 1];
				}
				for (unsigned x = w / 2; x < pw / 2; x++) {
					cb[x] = cb[w / 2 - 1];
					cr[x] = cr[w / 2 - 1];
				}
			} else {
				memcpy(y0, y0 - pw, pw);
				memcpy(y1, y0 - pw, pw);
				memcpy(cb, cb - pw / 2, pw / 2);
				memcpy(cr, cr - pw / 2, pw / 2);
			}
		}
		for (unsigned x = 0; x < pw; x += 16) {
			block(s, ys + x, pw, 0);
			block(s, ys + x + 8, pw, 0);
			block(s, ys + 8 * pw + x, pw, 0);
			block(s, ys + 8 * pw + x + 8, pw, 0);
			block(s, cbs + x / 2, pw / 2, 1);
			block(s, crs + x / 2, pw / 2, 2);
		}
		if (s->error)
			return s->error;
	}
	if (s->bits)
		bits(s, 0x7f, 8 - s->bits);
	put16(s, 0xffd9);
	flush(s);
	return s->error;
}
