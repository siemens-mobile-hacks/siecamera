/* SPDX-License-Identifier: MIT */
/* The stock's sequences against a fake port and the frame layout. */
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
/* A frame the CIF has begun: like the handset's, it ends only while the sensor clocks. */
static bool frame_open;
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

/* The sensors' registers: what was written, else the register's own number. */
static uint16_t omni_mem[256], micron_mem[3][256];
static bool omni_set[256], micron_set[3][256];
static unsigned micron_page;

static int i2c(void *ctx, uint8_t addr, uint8_t reg, bool read, uint8_t *data, size_t n) {
	(void)ctx;
	assert(supply && mclk_hz);
	assert(n == (addr == 0x30 ? 1u : 2u));
	int index = transfers++;
	if (index == fail_at || missing)
		return -EIO;
	if (!read) {
		if (index < 64) {
			writes[index][0] = reg;
			memcpy(writes[index] + 1, data, n);
		}
		if (addr == 0x30) {
			omni_mem[reg] = data[0];
			omni_set[reg] = true;
		} else if (reg == 0xf0) {
			micron_page = data[1] % 3;
		} else {
			micron_mem[micron_page][reg] = (uint16_t)(data[0] << 8 | data[1]);
			micron_set[micron_page][reg] = true;
		}
	} else if (addr == 0x30) {
		data[0] = reg == 10       ? 0x96
		          : reg == 11     ? version
		          : omni_set[reg] ? (uint8_t)omni_mem[reg]
		                          : reg;
	} else if (reg == 0xff) {
		data[0] = 0x14;
		data[1] = 0x3a;
	} else {
		uint16_t v = micron_set[micron_page][reg] ? micron_mem[micron_page][reg] : reg;
		data[0] = (uint8_t)(v >> 8);
		data[1] = (uint8_t)v;
	}
	return 0;
}

static void omni_preset(uint8_t reg, uint8_t v) {
	omni_mem[reg] = v;
	omni_set[reg] = true;
}

static void micron_preset(unsigned pg, uint8_t reg, uint16_t v) {
	micron_mem[pg][reg] = v;
	micron_set[pg][reg] = true;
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
	if (supply && mclk_hz)
		frame_open = false;
	regs[0x28 / 4] = busy || frame_open ? 1u << 16 : 0;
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
        NULL, clean, invalidate, dma_address, time_us, sleep_ms, log_line, NULL};

/* The same with interrupts, for streams: three buffers in one block. */
static uint8_t *streams;
static size_t stream_size;
static bool irq_on;
static void stream_cache(void *ctx, const void *p, size_t n) {
	(void)ctx;
	size_t off = (size_t)((const uint8_t *)p - streams);
	assert(off % stream_size == 0 && off / stream_size < SIECAMERA_STREAM_BUFFERS &&
	        n == stream_size);
}
static void stream_invalidate(void *ctx, void *p, size_t n) {
	stream_cache(ctx, p, n);
}
static uint32_t stream_address(void *ctx, const void *p) {
	(void)ctx;
	return 0x20000000u + (uint32_t)((const uint8_t *)p - streams);
}
static void irq(void *ctx, bool on) {
	(void)ctx;
	irq_on = on;
}
static const struct siecamera_port stream_port = {NULL, rd, wr, pins, set_supply, mclk, i2c, lock,
        unlock, NULL, stream_cache, stream_invalidate, stream_address, time_us, sleep_ms, log_line,
        irq};

static struct siecamera *stream_camera;
static void frame_irq(uint32_t source) {
	regs[0xa8 / 4] |= source;
	siecamera_stream_isr(stream_camera);
}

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
		for (unsigned x = 0; x < w; x += 16, o += 32) {
			for (unsigned i = 0; i < 16; i++)
				o[i] = scene_y(x + i, 2 * p + 1, w, h);
			for (unsigned i = 0; i < 8; i++) {
				uint8_t cb = scene_cb(x + 2 * i, 2 * p + 1, w, h);
				uint8_t cr = scene_cr(x + 2 * i, 2 * p + 1, w, h);
				o[16 + i] = cr_first ? cr : cb;
				o[24 + i] = cr_first ? cb : cr;
			}
		}
	}
}

/* A flat colour with Cb != Cr: the EL71's 1280x1024 stills of 2026-12-19 came out with green and
   magenta stripes 16 columns wide when each chroma burst was read as one plane. */
static void test_flat_colour(void) {
	const unsigned w = 1280;
	uint8_t pair[3 * 1280], y0[1280], y1[1280], cb[640], cr[640];
	for (unsigned x = 0; x < w; x++)
		pair[x] = 120;
	for (unsigned g = 0; g < w / 16; g++) {
		memset(pair + w + 32 * g, 121, 16);
		memset(pair + w + 32 * g + 16, 110, 8);
		memset(pair + w + 32 * g + 24, 150, 8);
	}
	struct siecamera_frame f = {pair, 1280, 2, false};
	siecamera_frame_pair(&f, 0, y0, y1, cb, cr);
	for (unsigned x = 0; x < w / 2; x++)
		assert(cb[x] == 110 && cr[x] == 150);
	for (unsigned x = 0; x < w; x++)
		assert(y0[x] == 120 && y1[x] == 121);
}

/* The video timing: the stock's tables' timing registers swapped for the datasheets' and back,
   the exposure and flicker step rescaled to keep their time. */
static void test_video_timing(void) {
	static const uint8_t one[] = {1, 0x12, 0x00};
	static const uint8_t tables[] = {0};
	const struct siecamera_script ov[] = {{9, one, sizeof(one), tables, 1}, {0, NULL, 0, NULL, 0}};
	struct siecamera c = {.port = &port, .candidates = ov};
	version = 0x52;
	assert(!siecamera_detect(&c) && c.sensor->id == 9);
	assert(siecamera_video_timing(&c, true) == -EINVAL);
	assert(!siecamera_power_up(&c));
	omni_preset(0x2a, 0x10); /* 320 dummy pixels */
	omni_preset(0x2b, 0x40);
	omni_preset(0x3b, 0x01); /* manual banding */
	omni_preset(0x6a, 0x3e);
	omni_preset(0x2d, 0);
	omni_preset(0x2e, 0);
	omni_preset(0x11, 0x80);
	omni_preset(0xa1, 0x00); /* 256 rows of exposure */
	omni_preset(0x10, 0x40);
	omni_preset(0x04, 0x00);
	assert(siecamera_video_timing(&c, true) == 1 && c.video && c.frame_us == 66500);
	assert(omni_mem[0x2a] == 0 && omni_mem[0x2b] == 0 && omni_mem[0x6a] == 75);
	assert(omni_mem[0x3b] == 0xa1);
	/* 256 rows of 1840 pixel times are 310 of 1520. */
	assert(omni_mem[0x10] == 310 >> 2 && (omni_mem[0x04] & 3) == (310 & 3) && !omni_mem[0xa1]);
	assert(strstr(last_log, "OV9650 video timing on: dummy pixels 0, banding 75 rows"));
	assert(!siecamera_video_timing(&c, true));
	omni_preset(0x2d, 0x40); /* night mode added dummy lines */
	assert(siecamera_video_timing(&c, false) == 1 && !c.video && c.frame_us == 80500);
	assert(omni_mem[0x2a] == 0x10 && omni_mem[0x2b] == 0x40 && omni_mem[0x6a] == 0x3e);
	assert(omni_mem[0x3b] == 0x01 && omni_mem[0x2d] == 0 && omni_mem[0x10] == 0x40);
	assert(!siecamera_power_down(&c));

	static const uint8_t micron[] = {1, 0x0d, 0, 0x08, 0};
	const struct siecamera_script mt[] = {
	        {10, micron, sizeof(micron), tables, 1}, {0, NULL, 0, NULL, 0}};
	struct siecamera m = {.port = &port, .candidates = mt};
	assert(!siecamera_detect(&m) && m.sensor->id == 10 && !siecamera_power_up(&m));
	micron_preset(0, 0x05, 236);
	micron_preset(0, 0x06, 54);
	micron_preset(0, 0x08, 566);
	micron_preset(2, 0x57, 524);
	micron_preset(2, 0x58, 629);
	micron_preset(2, 0x59, 524);
	micron_preset(2, 0x5a, 629);
	micron_preset(0, 0x09, 1000);
	micron_preset(0, 0xc8, 0x000b);
	assert(siecamera_video_timing(&m, true) == 1 && m.frame_us == 65435);
	assert(micron_mem[0][0x05] == 202 && micron_mem[0][0x06] == 22 && micron_mem[0][0x08] == 22);
	assert(micron_mem[2][0x57] == 536 && micron_mem[2][0x58] == 643 && micron_mem[2][0x5a] == 643);
	assert(micron_mem[0][0x09] == 1023 && micron_page == 0);
	assert(strstr(last_log, "horizontal blanking 202, vertical 22 (A 22), context 000b, 65.4 ms"));
	assert(siecamera_video_timing(&m, false) == 1 && m.frame_us == 68961);
	assert(micron_mem[0][0x05] == 236 && micron_mem[0][0x06] == 54 && micron_mem[0][0x08] == 566);
	assert(micron_mem[2][0x58] == 629 && micron_mem[0][0x09] == 1000);
	/* Power up starts again from the stock's timing. */
	assert(!siecamera_power_down(&m) && !siecamera_power_up(&m) && !m.video);
	assert(!siecamera_power_down(&m));
	memset(omni_set, 0, sizeof(omni_set));
	memset(micron_set, 0, sizeof(micron_set));
	transfers = delay_count = 0;
}

/* One failed transfer at every point of a switch: the stock's registers come back all the same,
   from a retry in either direction. */
static void test_video_timing_error(void) {
	static const uint8_t one[] = {1, 0x12, 0x00}, micron[] = {1, 0x0d, 0, 0x08, 0};
	static const uint8_t tables[] = {0};
	static const uint8_t omni[][2] = {
	        {0x2a, 0x10}, {0x2b, 0x40}, {0x3b, 0x01}, {0x6a, 0x3e}, {0x2d, 0}, {0x2e, 0}};
	static const uint16_t mt[][3] = {{0, 0x05, 236}, {0, 0x06, 54}, {0, 0x08, 566}, {2, 0x57, 524},
	        {2, 0x58, 629}, {2, 0x59, 524}, {2, 0x5a, 629}};
	const struct siecamera_script scripts[2][2] = {
	        {{9, one, sizeof(one), tables, 1}, {0, NULL, 0, NULL, 0}},
	        {{10, micron, sizeof(micron), tables, 1}, {0, NULL, 0, NULL, 0}}};
	version = 0x52;
	for (unsigned way = 0; way < 6; way++) {
		bool is_micron = way & 1, off = way / 2 == 1, retry = way / 2 == 2;
		for (int k = 0;; k++) {
			struct siecamera c = {.port = &port, .candidates = scripts[is_micron]};
			assert(!siecamera_detect(&c) && !siecamera_power_up(&c));
			for (unsigned i = 0; i < sizeof(omni) / sizeof(omni[0]); i++)
				omni_preset(omni[i][0], omni[i][1]);
			for (unsigned i = 0; i < sizeof(mt) / sizeof(mt[0]); i++)
				micron_preset(mt[i][0], (uint8_t)mt[i][1], mt[i][2]);
			if (off)
				assert(siecamera_video_timing(&c, true) == 1);
			fail_at = transfers + k;
			int ret = siecamera_video_timing(&c, !off);
			fail_at = -1;
			if (retry && ret < 0)
				assert(siecamera_video_timing(&c, true) == 1);
			assert(siecamera_video_timing(&c, false) >= 0 && !c.video);
			for (unsigned i = 0; !is_micron && i < sizeof(omni) / sizeof(omni[0]); i++)
				assert(omni_mem[omni[i][0]] == omni[i][1]);
			for (unsigned i = 0; is_micron && i < sizeof(mt) / sizeof(mt[0]); i++)
				assert(micron_mem[mt[i][0]][mt[i][1]] == mt[i][2]);
			assert(!siecamera_video_timing(&c, false));
			assert(!siecamera_power_down(&c));
			if (ret == 1 && k > 40)
				break;
		}
	}
	memset(omni_set, 0, sizeof(omni_set));
	memset(micron_set, 0, sizeof(micron_set));
	transfers = delay_count = 0;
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

	/* Two halves: one frame pending at most, waited for once, cancelled by a stop. */
	assert(siecamera_capture_wait(&c, NULL) == -EINVAL);
	frame_after = 3;
	uint32_t frames = c.frames;
	assert(!siecamera_capture_start(&c, &g, dma) && c.pending == dma);
	assert(siecamera_capture_start(&c, &g, dma) == -EINVAL);
	assert(!siecamera_capture_wait(&c, NULL) && !c.pending && c.frames == frames + 1);
	assert(siecamera_capture_wait(&c, NULL) == -EINVAL);
	assert(!siecamera_capture_start(&c, &g, dma));
	assert(!siecamera_capture_cancel(&c) && !c.pending && !siecamera_capture_cancel(&c));
	assert(c.frames == frames + 1);

	/* Streams: restarted from each FRAME into a buffer neither held nor the newest. */
	struct siecamera_stream s;
	stream_size = size;
	streams = calloc(SIECAMERA_STREAM_BUFFERS, size);
	uint8_t *three[SIECAMERA_STREAM_BUFFERS] = {streams, streams + size, streams + 2 * size};
	assert(siecamera_stream_start(&c, &s, &g, three) == -ENOTSUP);
	c.port = &stream_port;
	stream_camera = &c;
	frame_after = -1;
	assert(!siecamera_stream_start(&c, &s, &g, three) && irq_on && c.stream == &s);
	assert(s.writing == 0 && regs[0x2c / 4] == 0x20000000 && ((regs[0x20 / 4] >> 1) & 3) == 1);
	uint8_t *f = NULL;
	uint64_t ended = 0;
	now += 5000;
	frame_irq(2);
	assert(s.ready == 0 && s.writing == 1 && regs[0x2c / 4] == 0x20000000 + size);
	assert(!siecamera_stream_take(&c, NULL, &f, &ended) && f == three[0] && ended == now);
	assert(s.held == 0 && s.ready == -1);
	frame_irq(2);
	frame_irq(2);
	assert(s.missed == 1 && s.ready == 2 && s.writing == 1);
	assert(!siecamera_stream_take(&c, NULL, &f, NULL) && f == three[2] && s.held == 2);
	frame_irq(2);
	assert(s.ready == 1 && s.writing == 0);
	assert(!siecamera_stream_take(&c, NULL, &f, NULL) && f == three[1]);
	uint64_t waited = now;
	assert(siecamera_stream_take(&c, NULL, &f, NULL) == -ETIMEDOUT && now - waited >= 1000000);
	abort = true;
	assert(siecamera_stream_take(&c, &abort, &f, NULL) == -ECANCELED);
	frame_irq(4);
	assert(siecamera_stream_take(&c, NULL, &f, NULL) == -EIO);
	assert(!siecamera_stream_stop(&c) && !irq_on && !c.stream && !siecamera_stream_stop(&c));
	assert(siecamera_stream_take(&c, NULL, &f, NULL) == -EINVAL);
	/* Power down mid-frame: the stream is stopped and drained before the clock goes. */
	assert(!siecamera_stream_start(&c, &s, &g, three));
	frame_open = true;
	regs[0x28 / 4] = 1u << 16;
	assert(!siecamera_power_down(&c) && !frame_open && !c.stalled && !irq_on && !c.stream);
	assert(!supply && !mclk_hz && !pins_held);
	assert(!siecamera_power_up(&c));
	c.port = &port;
	free(streams);

	uint8_t header[SIECAMERA_DUMP_HEADER_MAX];
	size_t n = siecamera_dump_header(&c, &g, header);
	assert(!memcmp(header, SIECAMERA_DUMP_MAGIC, 8) && header[8] == 64 && header[9] == 1);
	assert(header[13] == 10 && header[12] == 2 && n == 28 + 4 + 4 * 44 + 4 + 4 * 16);
	assert(header[28] == 44 && header[28 + 4 + 4 * 44] == 16);

	busy = true;
	regs[0x28 / 4] = 1u << 16;
	assert(siecamera_power_down(&c) == -ETIMEDOUT && c.stalled && !supply && !pins_held);
	assert(siecamera_power_down(&c) == -ETIMEDOUT);
	/* Each start drains it again with the sensor clocking; once it stops the stall is over. */
	assert(siecamera_power_up(&c) == -EBUSY && c.stalled && !c.powered && !supply && !pins_held);
	busy = false;
	frame_open = true;
	regs[0x28 / 4] = 1u << 16;
	assert(!siecamera_power_up(&c) && !c.stalled && c.powered && !frame_open);
	assert(strstr(last_log, "CIF stopped after the sensor clock returned"));
	assert(!siecamera_power_down(&c) && !c.powered);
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
	siecamera_geometry(&siecamera_modes[3], 1280, 1024, &g);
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
	/* 176x144 of the 320x240 frame: the unpacked pairs' samples at the nearest columns and rows
	   of its centre 293x240. */
	struct siecamera_frame whole = {buf, 320, 240, true};
	struct siecamera_scale *sc = malloc(sizeof(*sc));
	assert(siecamera_scale_init(sc, &whole, 176, 145) == -EINVAL &&
	        !siecamera_scale_init(sc, &whole, 176, 144));
	uint8_t ra[320], rb[320], rc[160], rd2[160], sy0[176], sy1[176], scb[88], scr[88];
	for (unsigned p = 0; p < 72; p++) {
		siecamera_scale_pair(sc, p, sy0, sy1, scb, scr);
		for (unsigned r = 0; r < 2; r++) {
			unsigned row = (2 * (2 * p + r) + 1) * 240 / 288;
			siecamera_frame_pair(&whole, row / 2, ra, rb, rc, rd2);
			for (unsigned x = 0; x < 176; x++) {
				unsigned col = 13 + (2 * x + 1) * 293 / 352;
				assert((r ? sy1 : sy0)[x] == (row & 1 ? rb : ra)[col]);
				if (!r && x % 2 == 0)
					assert(scb[x / 2] == rc[col / 2] && scr[x / 2] == rd2[col / 2]);
			}
		}
	}
	free(sc);
	uint8_t bgr[6], grey[2] = {126, 126}, mid = 128;
	siecamera_bgr_row(grey, &mid, &mid, 2, bgr);
	assert(bgr[0] == bgr[1] && bgr[1] == bgr[2] && bgr[0] > 120 && bgr[0] < 130);
	free(buf);
}

int main(void) {
	test_video_timing();
	test_video_timing_error();
	test_geometry();
	test_session();
	test_frames();
	test_flat_colour();
	printf("siecamera tests passed\n");
	return 0;
}
