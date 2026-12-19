/* SPDX-License-Identifier: MIT */
/* The stock's sequences against a fake port, the frame layout, and JPEG and BMP files for
   check_jpeg.py. */
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "siecamera.h"

static uint32_t regs[64];
static uint64_t now;
static int transfers, fail_at = -1, frame_after = -1, error_after = -1;
static uint8_t version = 0x52, writes[64][4], *dma;
static bool pins_held, supply, missing, busy;
static uint32_t mclk_hz;
static unsigned delays[32], delay_count, cleans, invalidates;
static char last_log[160];

static uint32_t rd(void *ctx, unsigned off) {
	(void)ctx;
	assert(off < sizeof(regs) && off % 4 == 0);
	if (off == 0x08)
		return SIECAMERA_CIF_ID;
	return regs[off / 4];
}

static void wr(void *ctx, unsigned off, uint32_t v) {
	(void)ctx;
	assert(off < sizeof(regs) && off % 4 == 0 && off != 0x08);
	if (off == 0xac) {
		regs[0xa8 / 4] &= ~v;
		return;
	}
	if (off == 0x20 && ((v >> 1) & 3) == 1 && frame_after >= 0)
		regs[0xa8 / 4] = 0;
	regs[off / 4] = v;
}

static void pins(void *ctx, bool acquire) {
	(void)ctx;
	assert(pins_held != acquire);
	pins_held = acquire;
}
static void set_supply(void *ctx, bool on) {
	(void)ctx;
	assert(pins_held);
	supply = on;
}
static void mclk(void *ctx, uint32_t hz) {
	(void)ctx;
	assert(!hz || supply);
	mclk_hz = hz;
}

static int i2c(void *ctx, uint8_t addr, uint8_t reg, bool read, uint8_t *data, size_t n) {
	(void)ctx;
	assert(supply && mclk_hz);
	assert(n == (addr == 0x30 ? 1u : 2u));
	assert(transfers < 64);
	int index = transfers++;
	if (index == fail_at || missing)
		return -EIO;
	if (!read) {
		writes[index][0] = reg;
		memcpy(writes[index] + 1, data, n);
	} else if (addr == 0x30) {
		data[0] = reg == 10 ? 0x96 : reg == 11 ? version : reg;
	} else if (reg == 0xff) {
		data[0] = 0x14;
		data[1] = 0x3a;
	} else {
		data[0] = 0;
		data[1] = reg;
	}
	return 0;
}

static unsigned long lock(void *ctx) {
	(void)ctx;
	return 7;
}
static void unlock(void *ctx, unsigned long s) {
	(void)ctx;
	assert(s == 7);
}
static void clean(void *ctx, const void *p, size_t n) {
	(void)ctx;
	assert(p == dma && n);
	cleans++;
}
static void invalidate(void *ctx, void *p, size_t n) {
	(void)ctx;
	assert(p == dma && n);
	invalidates++;
}
static uint32_t dma_address(void *ctx, const void *p) {
	(void)ctx;
	return 0x10000000u + (uint32_t)((const uint8_t *)p - dma);
}
static uint64_t time_us(void *ctx) {
	(void)ctx;
	return now;
}
static void sleep_ms(void *ctx, uint32_t ms) {
	(void)ctx;
	if (ms > 1 && delay_count < 32)
		delays[delay_count++] = ms;
	now += ms * 1000ull;
	regs[0x28 / 4] = busy ? 1u << 16 : 0;
	if (((regs[0x20 / 4] >> 1) & 3) == 1) {
		if (frame_after >= 0 && !frame_after--)
			regs[0xa8 / 4] |= 2;
		if (error_after >= 0 && !error_after--)
			regs[0xa8 / 4] |= 4;
	}
}
static void log_line(void *ctx, enum siecamera_log l, const char *fmt, ...) {
	(void)ctx;
	(void)l;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(last_log, sizeof(last_log), fmt, ap);
	va_end(ap);
	if (getenv("SIECAMERA_TEST_LOG"))
		printf("%s\n", last_log);
}

static const struct siecamera_port port = {NULL, rd, wr, pins, set_supply, mclk, i2c, lock, unlock,
        NULL, clean, invalidate, dma_address, time_us, sleep_ms, log_line};

/* --- A synthetic scene and the CIF's format 2 written from it ------------------------------ */

static uint8_t scene_y(unsigned x, unsigned y, unsigned w, unsigned h) {
	unsigned v = 30 + 180 * x / w;
	if ((x / 40 + y / 40) % 2)
		v = 255 - v;
	if (y > h * 3 / 4)
		v = 16 + 200 * y / h;
	return (uint8_t)v;
}
static uint8_t scene_cb(unsigned x, unsigned y, unsigned w, unsigned h) {
	(void)h;
	return (uint8_t)(64 + 128 * x / w + (y % 64 > 32 ? 8 : 0));
}
static uint8_t scene_cr(unsigned x, unsigned y, unsigned w, unsigned h) {
	(void)w;
	(void)x;
	return (uint8_t)(200 - 140 * y / h);
}

static void write_format2(uint8_t *out, unsigned w, unsigned h, bool cr_first) {
	for (unsigned p = 0; p < h / 2; p++) {
		uint8_t *o = out + (size_t)p * 3 * w;
		for (unsigned x = 0; x < w; x++)
			o[x] = scene_y(x, 2 * p, w, h);
		o += w;
		for (unsigned x = 0; x < w; x += 32, o += 64)
			for (unsigned i = 0; i < 16; i++) {
				uint8_t cb = scene_cb(x + 2 * i, 2 * p + 1, w, h);
				uint8_t cr = scene_cr(x + 2 * i, 2 * p + 1, w, h);
				o[i] = scene_y(x + i, 2 * p + 1, w, h);
				o[16 + i] = cr_first ? cr : cb;
				o[32 + i] = scene_y(x + 16 + i, 2 * p + 1, w, h);
				o[48 + i] = cr_first ? cb : cr;
			}
	}
}

static void test_session(void) {
	static const uint8_t tables[] = {0, 23};
	static const uint8_t micron[] = {
	        4, 0x0d, 0, 0x29, 0, 2, 0, 4, 3, 0xff, 0xff, 2, 0, 3, 1, 6, 5, 1, 0x20, 2, 0x34, 0x12};
	const struct siecamera_script list[] = {{8, NULL, 0, NULL, 0}, {9, NULL, 0, NULL, 0},
	        {10, micron, sizeof(micron), tables, 2}, {0, NULL, 0, NULL, 0}};
	struct siecamera c = {.port = &port, .candidates = list};

	version = 0;
	assert(!siecamera_detect(&c) && c.sensor->id == 10 && transfers == 6);
	assert(!pins_held && !supply && !mclk_hz && !c.powered && delays[0] == 148);
	assert(!siecamera_detect(&c) && transfers == 6);

	transfers = delay_count = 0;
	assert(!siecamera_power_up(&c) && mclk_hz == 48000000 && supply && c.powered);
	assert(delays[0] == 97 && delays[1] == 10 && transfers == 7);
	static const uint8_t expect[7][3] = {{0xf0, 0, 0}, {0x0d, 0, 0x29}, {2, 3, 4}, {0xf0, 0, 1},
	        {3, 5, 6}, {0xf0, 0, 2}, {0x20, 0x12, 0x34}};
	for (int i = 0; i < 7; i++)
		assert(!memcmp(writes[i], expect[i], 3));
	assert(strstr(last_log, "tables 0 23 applied, 4 writes"));

	struct siecamera_geometry g;
	siecamera_geometry(&siecamera_modes[2], 1280, 1024, &g);
	size_t size = siecamera_frame_bytes(&g);
	assert(size == 115200);
	dma = calloc(1, size);
	frame_after = 3;
	assert(!siecamera_capture(&c, &g, dma, NULL));
	assert(regs[0x80 / 4] == 0 && regs[0x84 / 4] == 32 && regs[0x88 / 4] == 1280 &&
	        regs[0x8c / 4] == 960);
	assert(regs[0x70 / 4] == 0x100000 && regs[0x74 / 4] == 0x100000);
	assert(regs[0x48 / 4] == 320 && regs[0x7c / 4] == 320);
	uint32_t ctrl = regs[0x20 / 4];
	assert((ctrl & 0x100) && (ctrl & 0x10) && ((ctrl >> 5) & 7) == 2 && ((ctrl >> 10) & 3) == 1);
	assert(!(ctrl & 0x200) && !((ctrl >> 1) & 3) && ((regs[0x24 / 4] >> 7) & 3) == 2);
	assert(regs[0x2c / 4] == 0x10000000 && regs[0x30 / 4] == 0x10000000 + 76800 &&
	        regs[0x34 / 4] == 0x10000000 + 96000 && regs[0x38 / 4] == 115200);
	assert(cleans == 1 && invalidates == 2 && c.frames == 1);

	frame_after = -1;
	error_after = 2;
	assert(siecamera_capture(&c, &g, dma, NULL) == -EIO);
	error_after = -1;
	uint64_t start = now;
	assert(siecamera_capture(&c, &g, dma, NULL) == -ETIMEDOUT && now - start >= 1000000);
	volatile bool abort = true;
	assert(siecamera_capture(&c, &g, dma, &abort) == -ECANCELED);

	uint8_t header[SIECAMERA_DUMP_HEADER_MAX];
	size_t n = siecamera_dump_header(&c, &g, header);
	assert(!memcmp(header, SIECAMERA_DUMP_MAGIC, 8) && header[8] == 64 && header[9] == 1);
	assert(header[13] == 10 && header[12] == 2 && n == 28 + 4 + 4 * 44 + 4 + 4 * 16);
	assert(header[28] == 44 && header[28 + 4 + 4 * 44] == 16);

	busy = true;
	regs[0x28 / 4] = 1u << 16;
	assert(siecamera_power_down(&c) == -ETIMEDOUT && c.stalled && !supply && !pins_held);
	assert(siecamera_power_up(&c) == -EBUSY);
	busy = false;
	free(dma);
	dma = NULL;

	struct siecamera none = {.port = &port, .candidates = list};
	missing = true;
	assert(siecamera_detect(&none) == -ENODEV && !pins_held && !supply);
	missing = false;
}

static void test_geometry(void) {
	struct siecamera_geometry g;
	siecamera_geometry(&siecamera_modes[0], 1280, 1024, &g);
	assert(g.crop_w == 1280 && g.crop_h == 1024 && g.width == 1280 && g.height == 1024 &&
	        !g.reduced && g.format == 2 && g.scale_x == 0xccccc);
	siecamera_geometry(&siecamera_modes[1], 1280, 1024, &g);
	assert(g.crop_y == 32 && g.width == 1280 && g.height == 960 && !g.reduced && g.format == 2);
	assert(siecamera_frame_bytes(&g) == 1843200);
	const struct siecamera_mode video = {176, 144, 14, 0, 1252, 1024};
	siecamera_geometry(&video, 1280, 1024, &g);
	assert(g.crop_w == 1248 && g.width == 176 && g.height == 144 && g.reduced && g.format == 4);
}

static void test_frames(void) {
	const unsigned w = 320, h = 240;
	uint8_t *buf = malloc(w * h * 3 / 2), y0[320], y1[320], cb[160], cr[160];
	for (int order = 0; order < 2; order++) {
		write_format2(buf, w, h, order);
		struct siecamera_frame f = {buf, (uint16_t)w, (uint16_t)h, order};
		for (unsigned p = 0; p < h / 2; p++) {
			siecamera_frame_pair(&f, p, y0, y1, cb, cr);
			for (unsigned x = 0; x < w; x++)
				assert(y0[x] == scene_y(x, 2 * p, w, h) && y1[x] == scene_y(x, 2 * p + 1, w, h));
			for (unsigned x = 0; x < w / 2; x++)
				assert(cb[x] == scene_cb(2 * x, 2 * p + 1, w, h) &&
				        cr[x] == scene_cr(2 * x, 2 * p + 1, w, h));
		}
	}
	struct siecamera_image im = {{buf, 320, 240, true}, true, 20, 10, 100, 60};
	uint8_t work[SIECAMERA_IMAGE_WORK(320)], a[100], b[100], c[50], d[50];
	siecamera_image_pair(&im, 3, a, b, c, d, work);
	unsigned sy = 2 * (10 + 6), sx = 2 * 20;
	assert(a[0] == ((scene_y(sx, sy, w, h) + scene_y(sx + 1, sy, w, h) + scene_y(sx, sy + 1, w, h) +
	                        scene_y(sx + 1, sy + 1, w, h) + 2) >>
	                       2));
	assert(c[0] == ((scene_cb(sx, sy + 1, w, h) + scene_cb(sx + 2, sy + 1, w, h) +
	                        scene_cb(sx, sy + 3, w, h) + scene_cb(sx + 2, sy + 3, w, h) + 2) >>
	                       2));
	assert(d[0] == ((scene_cr(sx, sy + 1, w, h) + scene_cr(sx + 2, sy + 1, w, h) +
	                        scene_cr(sx, sy + 3, w, h) + scene_cr(sx + 2, sy + 3, w, h) + 2) >>
	                       2));
	uint8_t bgr[6], grey[2] = {126, 126}, mid = 128;
	siecamera_bgr_row(grey, &mid, &mid, 2, bgr);
	assert(bgr[0] == bgr[1] && bgr[1] == bgr[2] && bgr[0] > 120 && bgr[0] < 130);
	free(buf);
}

struct sink {
	FILE *f;
	int fail;
};

static int sink(void *ctx, const void *data, size_t n) {
	struct sink *s = ctx;
	assert(n && n <= 1024);
	if (s->fail)
		return s->fail;
	return fwrite(data, 1, n, s->f) == n ? 0 : -EIO;
}

static void write_reference(const char *path, const struct siecamera_image *im) {
	FILE *f = fopen(path, "wb");
	assert(f);
	fprintf(f, "P6\n%u %u\n255\n", im->width, im->height);
	uint8_t *y0 = malloc(im->width), *y1 = malloc(im->width), *cb = malloc(im->width / 2),
	        *cr = malloc(im->width / 2), *bgr = malloc(3 * im->width),
	        *work = malloc(SIECAMERA_IMAGE_WORK(im->frame.width));
	for (unsigned p = 0; p < im->height / 2u; p++) {
		siecamera_image_pair(im, p, y0, y1, cb, cr, work);
		for (int r = 0; r < 2; r++) {
			siecamera_bgr_row(r ? y1 : y0, cb, cr, im->width, bgr);
			for (unsigned x = 0; x < im->width; x++) {
				uint8_t t = bgr[3 * x];
				bgr[3 * x] = bgr[3 * x + 2];
				bgr[3 * x + 2] = t;
			}
			fwrite(bgr, 3, im->width, f);
		}
	}
	free(y0), free(y1), free(cb), free(cr), free(bgr), free(work);
	fclose(f);
}

static void test_jpeg(const char *dir) {
	static const struct {
		const char *name;
		unsigned fw, fh;
		bool half;
		unsigned x, y, w, h, quality;
	} sizes[] = {{"1280x1024", 1280, 1024, false, 0, 0, 1280, 1024, 90},
	        {"640x480", 1280, 960, true, 0, 0, 640, 480, 90},
	        {"320x240", 320, 240, false, 0, 0, 320, 240, 90},
	        {"160x120", 320, 240, true, 0, 0, 160, 120, 90},
	        {"240x320", 1280, 960, true, 200, 80, 240, 320, 90},
	        {"320x240-q50", 320, 240, false, 0, 0, 320, 240, 50},
	        {"100x58-q100", 320, 240, false, 10, 20, 100, 58, 100}};
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		uint8_t *buf = malloc(sizes[i].fw * sizes[i].fh * 3 / 2);
		write_format2(buf, sizes[i].fw, sizes[i].fh, false);
		struct siecamera_image im = {{buf, (uint16_t)sizes[i].fw, (uint16_t)sizes[i].fh, false},
		        sizes[i].half, (uint16_t)sizes[i].x, (uint16_t)sizes[i].y, (uint16_t)sizes[i].w,
		        (uint16_t)sizes[i].h};
		void *work = malloc(siecamera_jpeg_work(&im));
		char path[512];
		snprintf(path, sizeof(path), "%s/%s.jpg", dir, sizes[i].name);
		struct sink s = {fopen(path, "wb"), 0};
		assert(s.f);
		assert(!siecamera_jpeg(&im, sizes[i].quality, sink, &s, work));
		fclose(s.f);
		snprintf(path, sizeof(path), "%s/%s.ppm", dir, sizes[i].name);
		write_reference(path, &im);
		if (!i) {
			s.fail = -ENOSPC;
			assert(siecamera_jpeg(&im, 90, sink, &s, work) == -ENOSPC);
		}
		free(work);
		free(buf);
	}
}

struct mem {
	uint8_t *data;
	size_t len, cap;
	unsigned writes;
};

static int mem_write(void *ctx, const void *data, size_t n) {
	struct mem *m = ctx;
	assert(n && m->len + n <= m->cap);
	memcpy(m->data + m->len, data, n);
	m->len += n;
	m->writes++;
	return 0;
}

static uint32_t get32(const uint8_t *p) {
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint8_t clamp(double v) {
	return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)(v + 0.5);
}

/* Every still size and an odd stride: the header, the length, the rows bottom-up against the
   decoder's own rows and, unscaled, against full-range BT.601 of the scene itself. The files go
   to dir for check_jpeg.py, which decodes them with Pillow. */
static void test_bmp(const char *dir) {
	static const struct {
		const char *name;
		unsigned fw, fh;
		bool half;
		unsigned x, y, w, h;
	} sizes[] = {{"1280x1024", 1280, 1024, false, 0, 0, 1280, 1024},
	        {"640x480", 1280, 960, true, 0, 0, 640, 480},
	        {"320x240", 320, 240, false, 0, 0, 320, 240},
	        {"160x120", 320, 240, true, 0, 0, 160, 120},
	        {"240x320", 1280, 960, true, 200, 80, 240, 320},
	        {"102x58", 320, 240, false, 10, 20, 102, 58}};
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		unsigned w = sizes[i].w, h = sizes[i].h, stride = (3 * w + 3) & ~3u;
		uint8_t *buf = malloc(sizes[i].fw * sizes[i].fh * 3 / 2);
		write_format2(buf, sizes[i].fw, sizes[i].fh, i == 2);
		struct siecamera_image im = {{buf, (uint16_t)sizes[i].fw, (uint16_t)sizes[i].fh, i == 2},
		        sizes[i].half, (uint16_t)sizes[i].x, (uint16_t)sizes[i].y, (uint16_t)w,
		        (uint16_t)h};
		size_t work_size = siecamera_bmp_work(&im);
		if (i == 0)
			assert(work_size == 3 * 1280 + SIECAMERA_IMAGE_WORK(1280) + 2 * 3 * 1280);
		void *work = malloc(work_size);
		struct mem m = {malloc(siecamera_bmp_size(&im)), 0, siecamera_bmp_size(&im), 0};
		assert(!siecamera_bmp(&im, mem_write, &m, work));
		const uint8_t *f = m.data;
		assert(m.len == 54 + (size_t)stride * h && m.writes == 1 + h / 2);
		assert(f[0] == 'B' && f[1] == 'M' && get32(f + 2) == m.len && get32(f + 10) == 54);
		assert(get32(f + 14) == 40 && get32(f + 18) == w && get32(f + 22) == h);
		assert(f[26] == 1 && f[27] == 0 && f[28] == 24 && f[29] == 0 && get32(f + 30) == 0);
		assert(get32(f + 34) == stride * h);

		uint8_t *y0 = malloc(w), *y1 = malloc(w), *cb = malloc(w / 2), *cr = malloc(w / 2),
		        *bgr = malloc(3 * w), *scratch = malloc(SIECAMERA_IMAGE_WORK(im.frame.width));
		const unsigned rows[] = {0, 1, h / 2 - 1, h / 2, h - 2, h - 1};
		for (size_t r = 0; r < sizeof(rows) / sizeof(rows[0]); r++) {
			unsigned y = rows[r];
			siecamera_image_pair(&im, y / 2, y0, y1, cb, cr, scratch);
			siecamera_bgr_row(y % 2 ? y1 : y0, cb, cr, w, bgr);
			const uint8_t *line = f + 54 + (size_t)(h - 1 - y) * stride;
			assert(!memcmp(line, bgr, 3 * w));
			for (unsigned x = 3 * w; x < stride; x++)
				assert(!line[x]);
			if (sizes[i].half)
				continue;
			for (unsigned x = 0; x < w; x += w / 4 - 1) {
				unsigned sx = x + sizes[i].x, sy = y + sizes[i].y, fw = sizes[i].fw;
				unsigned fh = sizes[i].fh, cx = sx & ~1u, cy = sy | 1u;
				double Y = scene_y(sx, sy, fw, fh), U = scene_cb(cx, cy, fw, fh) - 128.0,
				       V = scene_cr(cx, cy, fw, fh) - 128.0;
				uint8_t want[3] = {clamp(Y + 1.772 * U), clamp(Y - 0.344136 * U - 0.714136 * V),
				        clamp(Y + 1.402 * V)};
				for (int c = 0; c < 3; c++)
					assert(abs(line[3 * x + c] - want[c]) <= 1);
			}
		}
		free(y0), free(y1), free(cb), free(cr), free(bgr), free(scratch);

		char path[512];
		snprintf(path, sizeof(path), "%s/%s.bmp", dir, sizes[i].name);
		FILE *out = fopen(path, "wb");
		assert(out && fwrite(m.data, 1, m.len, out) == m.len);
		fclose(out);
		snprintf(path, sizeof(path), "%s/%s-bmp.ppm", dir, sizes[i].name);
		write_reference(path, &im);
		if (!i) {
			struct sink s = {NULL, -ENOSPC};
			assert(siecamera_bmp(&im, sink, &s, work) == -ENOSPC);
			im.width = 101;
			assert(siecamera_bmp(&im, sink, &s, work) == -EINVAL);
		}
		free(m.data);
		free(work);
		free(buf);
	}
}

int main(int argc, char **argv) {
	test_geometry();
	test_session();
	test_frames();
	if (argc > 1) {
		test_jpeg(argv[1]);
		test_bmp(argv[1]);
	}
	printf("siecamera tests passed\n");
	return 0;
}
