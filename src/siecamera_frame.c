/* SPDX-License-Identifier: MIT */
/* The CIF's format-2 frame, doc/format.md. */
#include <string.h>
#include "siecamera.h"

void siecamera_frame_pair(const struct siecamera_frame *f, unsigned p, uint8_t *y0, uint8_t *y1,
        uint8_t *cb, uint8_t *cr) {
	unsigned w = f->width;
	const uint8_t *s = f->data + (size_t)p * 3 * w;
	uint8_t *first = f->cr_first ? cr : cb, *second = f->cr_first ? cb : cr;
	memcpy(y0, s, w);
	s += w;
	for (unsigned x = 0; x < w; x += 32, s += 64) {
		memcpy(y1 + x, s, 16);
		memcpy(first + x / 2, s + 16, 16);
		memcpy(y1 + x + 16, s + 32, 16);
		memcpy(second + x / 2, s + 48, 16);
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
