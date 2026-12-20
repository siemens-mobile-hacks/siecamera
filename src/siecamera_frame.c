/* SPDX-License-Identifier: MIT */
/* The CIF's format-2 frame, doc/format.md. */
#include <errno.h>
#include <string.h>
#include "siecamera.h"

void siecamera_frame_pair(const struct siecamera_frame *f, unsigned p, uint8_t *y0, uint8_t *y1,
        uint8_t *cb, uint8_t *cr) {
	unsigned w = f->width;
	const uint8_t *s = f->data + (size_t)p * 3 * w;
	uint8_t *first = f->cr_first ? cr : cb, *second = f->cr_first ? cb : cr;
	memcpy(y0, s, w);
	s += w;
	for (unsigned x = 0; x < w; x += 16, s += 32) {
		memcpy(y1 + x, s, 16);
		memcpy(first + x / 2, s + 16, 8);
		memcpy(second + x / 2, s + 24, 8);
	}
}

static void halve(const uint8_t *a, const uint8_t *b, unsigned from, unsigned n, uint8_t *out) {
	a += 2 * from;
	b += 2 * from;
	for (unsigned i = 0; i < n; i++, a += 2, b += 2)
		out[i] = (uint8_t)((a[0] + a[1] + b[0] + b[1] + 2) >> 2);
}

void siecamera_image_pair(const struct siecamera_image *im, unsigned p, uint8_t *y0, uint8_t *y1,
        uint8_t *cb, uint8_t *cr, uint8_t *work) {
	unsigned w = im->frame.width;
	uint8_t *ya = work, *yb = ya + w, *cba = yb + w, *cra = cba + w / 2;
	if (!im->half) {
		siecamera_frame_pair(&im->frame, p + im->y / 2, ya, yb, cba, cra);
		memcpy(y0, ya + im->x, im->width);
		memcpy(y1, yb + im->x, im->width);
		memcpy(cb, cba + im->x / 2, im->width / 2);
		memcpy(cr, cra + im->x / 2, im->width / 2);
		return;
	}
	uint8_t *yc = cra + w / 2, *yd = yc + w, *cbb = yd + w, *crb = cbb + w / 2;
	unsigned src = 2 * (p + im->y / 2);
	siecamera_frame_pair(&im->frame, src, ya, yb, cba, cra);
	siecamera_frame_pair(&im->frame, src + 1, yc, yd, cbb, crb);
	halve(ya, yb, im->x, im->width, y0);
	halve(yc, yd, im->x, im->width, y1);
	halve(cba, cbb, im->x / 2, im->width / 2, cb);
	halve(cra, crb, im->x / 2, im->width / 2, cr);
}

int siecamera_scale_init(struct siecamera_scale *s, const struct siecamera_frame *f, unsigned width,
        unsigned height) {
	if (!width || !height || width % 2 || height % 2 || width > SIECAMERA_SCALE_MAX_WIDTH ||
	        width > f->width || height > f->height)
		return -EINVAL;
	unsigned w = f->width, src_w = (width * f->height + height / 2) / height;
	if (src_w > w)
		src_w = w;
	unsigned x0 = (w - src_w) / 2;
	s->frame = *f;
	s->width = (uint16_t)width;
	s->height = (uint16_t)height;
	for (unsigned x = 0; x < width; x++) {
		unsigned col = x0 + (2 * x + 1) * src_w / (2 * width);
		s->luma0[x] = (uint16_t)col;
		s->luma1[x] = (uint16_t)(w + col / 16 * 32 + col % 16);
		if (x % 2 == 0)
			s->chroma[x / 2] = (uint16_t)(w + col / 16 * 32 + 16 + col % 16 / 2);
	}
	return 0;
}

void siecamera_scale_pair(const struct siecamera_scale *s, unsigned p, uint8_t *y0, uint8_t *y1,
        uint8_t *cb, uint8_t *cr) {
	const struct siecamera_frame *f = &s->frame;
	unsigned a = (4 * p + 1) * f->height / (2u * s->height);
	unsigned b = (4 * p + 3) * f->height / (2u * s->height);
	const uint8_t *pa = f->data + (size_t)(a / 2) * 3 * f->width;
	const uint8_t *pb = f->data + (size_t)(b / 2) * 3 * f->width;
	const uint16_t *la = a & 1 ? s->luma1 : s->luma0, *lb = b & 1 ? s->luma1 : s->luma0;
	for (unsigned x = 0; x < s->width; x++) {
		y0[x] = pa[la[x]];
		y1[x] = pb[lb[x]];
	}
	uint8_t *first = f->cr_first ? cr : cb, *second = f->cr_first ? cb : cr;
	for (unsigned x = 0; x < s->width / 2u; x++) {
		first[x] = pa[s->chroma[x]];
		second[x] = pa[s->chroma[x] + 8];
	}
}

static uint8_t clamp(int n) {
	return n < 0 ? 0 : n > 255 ? 255 : (uint8_t)n;
}

void siecamera_bgr_row(
        const uint8_t *y, const uint8_t *cb, const uint8_t *cr, unsigned width, uint8_t *bgr) {
	for (unsigned x = 0; x < width; x++) {
		int u = cb[x / 2] - 128, v = cr[x / 2] - 128, l = y[x] * 256 + 128;
		*bgr++ = clamp((l + 454 * u) >> 8);
		*bgr++ = clamp((l - 88 * u - 183 * v) >> 8);
		*bgr++ = clamp((l + 359 * v) >> 8);
	}
}
