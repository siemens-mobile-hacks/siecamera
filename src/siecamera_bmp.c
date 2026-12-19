/* SPDX-License-Identifier: MIT */
/* 24-bit BMPs of siecamera's frames, bottom-up, written two rows at a time straight from the
   CIF's frame. */
#include <errno.h>
#include <string.h>
#include "siecamera.h"

static size_t stride(const struct siecamera_image *im) {
	return (3u * im->width + 3u) & ~(size_t)3;
}

static void le32(uint8_t *p, uint32_t v) {
	for (unsigned i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

size_t siecamera_bmp_work(const struct siecamera_image *im) {
	return 3u * im->width + SIECAMERA_IMAGE_WORK(im->frame.width) + 2 * stride(im);
}

size_t siecamera_bmp_size(const struct siecamera_image *im) {
	return SIECAMERA_BMP_HEADER + stride(im) * im->height;
}

int siecamera_bmp(
        const struct siecamera_image *im, siecamera_write_fn write, void *ctx, void *work) {
	if (!im->width || !im->height || im->width % 2 || im->height % 2 || im->x % 2 || im->y % 2)
		return -EINVAL;
	unsigned w = im->width;
	size_t row = stride(im);
	uint8_t header[SIECAMERA_BMP_HEADER] = {'B', 'M'};
	le32(header + 2, (uint32_t)siecamera_bmp_size(im));
	le32(header + 10, SIECAMERA_BMP_HEADER);
	le32(header + 14, 40);
	le32(header + 18, w);
	le32(header + 22, im->height);
	header[26] = 1;
	header[28] = 24;
	le32(header + 34, (uint32_t)(row * im->height));
	int ret = write(ctx, header, sizeof(header));
	uint8_t *y0 = work, *y1 = y0 + w, *cb = y1 + w, *cr = cb + w / 2, *scratch = cr + w / 2;
	uint8_t *out = scratch + SIECAMERA_IMAGE_WORK(im->frame.width);
	memset(out, 0, 2 * row);
	for (unsigned p = im->height / 2u; !ret && p-- > 0;) {
		siecamera_image_pair(im, p, y0, y1, cb, cr, scratch);
		siecamera_bgr_row(y1, cb, cr, w, out);
		siecamera_bgr_row(y0, cb, cr, w, out + row);
		ret = write(ctx, out, 2 * row);
	}
	return ret;
}
