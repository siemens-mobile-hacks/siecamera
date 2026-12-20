/* SPDX-License-Identifier: MIT */
/* The PMB8876 CIF in the stock's order, doc/stock.md "CIF". */
#include <errno.h>
#include <string.h>
#include "internal.h"

#define CONTROL 0x20
#define INPUT   0x24
#define STATUS  0x28
#define PENDING 0xa8
#define FRAME   2u
#define ERROR   4u

const struct siecamera_mode siecamera_modes[SIECAMERA_MODES] = {
        {1280, 1024, 0, 0, 1280, 1024},
        {640, 480, 0, 32, 1280, 960},
        {320, 240, 0, 32, 1280, 960},
        {176, 144, 14, 0, 1252, 1024},
};

static uint32_t rd(struct siecamera *c, unsigned off) {
	return P(c)->read(P(c)->ctx, off);
}

static void wr(struct siecamera *c, unsigned off, uint32_t v) {
	P(c)->write(P(c)->ctx, off, v);
}

static void rmw(struct siecamera *c, unsigned off, uint32_t keep, uint32_t set) {
	wr(c, off, (rd(c, off) & keep) | set);
}

static void acknowledge(struct siecamera *c, uint32_t events) {
	wr(c, 0xac, events);
	(void)rd(c, 0xac);
}

static void clear_sources(struct siecamera *c) {
	unsigned long irq = P(c)->lock(P(c)->ctx);
	wr(c, 0xa4, 7);
	(void)rd(c, 0xa4);
	if (P(c)->irq_sync)
		P(c)->irq_sync(P(c)->ctx);
	acknowledge(c, 7);
	P(c)->unlock(P(c)->ctx, irq);
	rmw(c, 0x90, ~7u, 0);
	rmw(c, 0x98, ~0u, 7);
}

static int power_up(struct siecamera *c, bool probe) {
	P(c)->pins(P(c)->ctx, true);
	rmw(c, 0x00, 0xff003e, 0x100);
	uint32_t id = rd(c, 0x08);
	if (id != SIECAMERA_CIF_ID) {
		LOG(c, SIECAMERA_LOG_ERR, "camera: unexpected CIF ID %08lx", (unsigned long)id);
		P(c)->pins(P(c)->ctx, false);
		return -ENODEV;
	}
	rmw(c, INPUT, 0x7ef, 0x10);
	rmw(c, INPUT, 0x7f9, 0);
	rmw(c, INPUT, 0x3ff, 0x400);
	rmw(c, INPUT, 0x7fe, 1);
	rmw(c, INPUT, 0x67f, 0x100);
	rmw(c, CONTROL, 0xf1f, 0x80);
	rmw(c, CONTROL, 0xdff, 0);
	rmw(c, CONTROL, 0x3ff, 0x800);
	clear_sources(c);
	rmw(c, 0x90, ~0u, 6);
	rmw(c, 0xa4, ~0u, 7);
	P(c)->mclk(P(c)->ctx, 0);
	P(c)->supply(P(c)->ctx, true);
	P(c)->mclk(P(c)->ctx, probe ? 12000000 : c->sensor->mclk_hz);
	P(c)->sleep_ms(P(c)->ctx, ((probe ? 32 : 21) * STOCK_TICK_US + 999) / 1000);
	c->powered = true;
	return 0;
}

static int drain(struct siecamera *c) {
	rmw(c, CONTROL, 0xff9, 0);
	uint64_t start = P(c)->time_us(P(c)->ctx);
	while (rd(c, STATUS) & (1u << 16)) {
		if (P(c)->time_us(P(c)->ctx) - start >= 500000) {
			LOG(c, SIECAMERA_LOG_ERR, "camera: CIF drain timed out, restart required");
			c->stalled = true;
			return -ETIMEDOUT;
		}
		P(c)->sleep_ms(P(c)->ctx, 1);
	}
	return 0;
}

int siecamera_power_down(struct siecamera *c) {
	if (!c->powered)
		return c->stalled ? -ETIMEDOUT : 0;
	P(c)->mclk(P(c)->ctx, 0);
	P(c)->supply(P(c)->ctx, false);
	int ret = drain(c);
	clear_sources(c);
	P(c)->pins(P(c)->ctx, false);
	c->powered = false;
	return ret;
}

int siecamera_detect(struct siecamera *c) {
	if (c->script)
		return 0;
	if (c->stalled)
		return -EBUSY;
	if (!c->candidates)
		return -ENODEV;
	int ret = power_up(c, true);
	if (ret)
		return ret;
	ret = sensor_probe(c);
	int stop = siecamera_power_down(c);
	if (!ret)
		ret = stop;
	if (ret) {
		c->script = NULL;
		c->sensor = NULL;
		return ret;
	}
	LOG(c, SIECAMERA_LOG_INFO, "camera: sensor %u %s, %lu MHz", c->sensor->id, c->sensor->name,
	        (unsigned long)(c->sensor->mclk_hz / 1000000));
	return 0;
}

int siecamera_power_up(struct siecamera *c) {
	if (c->stalled)
		return -EBUSY;
	if (!c->sensor)
		return -ENODEV;
	memset(&c->last, 0, sizeof(c->last));
	int ret = power_up(c, false);
	if (ret)
		return ret;
	ret = sensor_program(c);
	if (ret) {
		siecamera_power_down(c);
		c->script = NULL;
		c->sensor = NULL;
	}
	return ret;
}

void siecamera_geometry(const struct siecamera_mode *mode, uint16_t sensor_w, uint16_t sensor_h,
        struct siecamera_geometry *g) {
	uint32_t w = (mode->crop_w + 0x10u) & ~0x1fu;
	uint32_t h = (w * mode->crop_h / mode->crop_w + 1) & ~1u;
	uint32_t x = mode->crop_x & ~1u, y = mode->crop_y & ~1u;
	uint32_t iw = sensor_w & ~0x1fu, ih = sensor_h & ~1u;
	if (iw < x + w) {
		if (iw < w) {
			x = 0;
			w = iw;
		} else {
			x = ((iw - w) >> 1) & ~1u;
		}
	}
	if (ih < y + h) {
		if (ih < h) {
			y = 0;
			h = ih;
		} else {
			y = ((ih - h) >> 1) & ~1u;
		}
	}
	uint32_t ow =
	        mode->width < 0xb1 ? (mode->width + 0xfu) & 0x7f0 : (mode->width + 0x1fu) & ~0x1fu;
	uint32_t oh = (mode->height + 1u) & 0x7fe;
	bool reduced = ow && ow <= 0x160 && oh && oh <= 0x120 && w > ow && h > oh;
	if (!reduced) {
		ow = w;
		oh = h;
	}
	uint8_t format = 4;
	if (ow * oh > 0x6300)
		format = 2;
	*g = (struct siecamera_geometry){(uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)h,
	        (uint16_t)ow, (uint16_t)oh, reduced, format, (ow << 22) / w, (oh << 22) / h};
}

size_t siecamera_frame_bytes(const struct siecamera_geometry *g) {
	return (size_t)g->width * g->height * 3 / 2;
}

static void program(struct siecamera *c, const struct siecamera_geometry *g) {
	wr(c, 0x80, g->crop_x);
	wr(c, 0x84, g->crop_y);
	wr(c, 0x88, g->crop_w);
	wr(c, 0x8c, g->crop_h);
	rmw(c, CONTROL, 0xeff, 0x100);
	wr(c, 0x70, g->scale_x);
	wr(c, 0x74, g->scale_y);
	wr(c, 0x48, g->width);
	wr(c, 0x7c, g->width);
	rmw(c, CONTROL, 0xfef, g->reduced ? 0x10 : 0);
	rmw(c, CONTROL, 0xf1f, (uint32_t)g->format << 5);
	rmw(c, INPUT, 0x67f, 2u << 7);
	rmw(c, CONTROL, 0x3ff, (g->format == 4 ? 2u : 1u) << 10);
	rmw(c, CONTROL, 0xdff, 0);
	if (memcmp(&c->last, g, sizeof(*g))) {
		c->last = *g;
		LOG(c, SIECAMERA_LOG_INFO,
		        "camera: CIF crop %u,%u %ux%u -> %ux%u%s format %u ctrl %03lx input %03lx",
		        g->crop_x, g->crop_y, g->crop_w, g->crop_h, g->width, g->height,
		        g->reduced ? " reduced" : "", g->format, (unsigned long)rd(c, CONTROL),
		        (unsigned long)rd(c, INPUT));
	}
}

int siecamera_capture(struct siecamera *c, const struct siecamera_geometry *g, uint8_t *buf,
        const volatile bool *abort) {
	if (!c->powered || c->stalled || !buf)
		return -EINVAL;
	if ((g->format != 2 && g->format != 4) || g->width % (g->format == 2 ? 32 : 16) ||
	        g->height % 2)
		return -ENOTSUP;
	size_t size = siecamera_frame_bytes(g);
	int ret = drain(c);
	if (ret)
		return ret;
	program(c, g);
	P(c)->clean(P(c)->ctx, buf, size);
	P(c)->invalidate(P(c)->ctx, buf, size);
	rmw(c, CONTROL, 0xff9, 2u << 1);
	uint32_t y = P(c)->dma_address(P(c)->ctx, buf), cb = y + size - size / 3;
	wr(c, 0x2c, y);
	wr(c, 0x30, cb);
	wr(c, 0x34, cb + size / 3 / 2);
	wr(c, 0x38, size);
	acknowledge(c, 7);
	rmw(c, CONTROL, 0xff9, 1u << 1);
	uint64_t start = P(c)->time_us(P(c)->ctx);
	for (;;) {
		uint32_t pending = rd(c, PENDING) & 7;
		if (pending)
			acknowledge(c, pending);
		if (pending & ERROR) {
			LOG(c, SIECAMERA_LOG_ERR, "camera: CIF error %lx", (unsigned long)rd(c, 0x94));
			ret = -EIO;
			break;
		}
		if (pending & FRAME)
			break;
		if (abort && *abort) {
			ret = -ECANCELED;
			break;
		}
		if (P(c)->time_us(P(c)->ctx) - start >= 1000000) {
			LOG(c, SIECAMERA_LOG_ERR, "camera: frame timeout ctrl=%lx status=%lx pending=%lx",
			        (unsigned long)rd(c, CONTROL), (unsigned long)rd(c, STATUS),
			        (unsigned long)rd(c, PENDING));
			ret = -ETIMEDOUT;
			break;
		}
		P(c)->sleep_ms(P(c)->ctx, 1);
	}
	if (drain(c))
		return -ETIMEDOUT;
	if (!ret) {
		P(c)->invalidate(P(c)->ctx, buf, size);
		c->frames++;
	}
	return ret;
}

static void le16(uint8_t *p, unsigned v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static void le32(uint8_t *p, uint32_t v) {
	le16(p, v & 0xffff);
	le16(p + 2, v >> 16);
}

size_t siecamera_dump_header(
        struct siecamera *c, const struct siecamera_geometry *g, uint8_t *out) {
	memset(out, 0, SIECAMERA_DUMP_HEADER_MAX);
	memcpy(out, SIECAMERA_DUMP_MAGIC, 8);
	le16(out + 8, g->width);
	le16(out + 10, g->height);
	out[12] = g->format;
	out[13] = c->sensor ? c->sensor->id : 0;
	out[14] = c->sensor && c->sensor->cr_first;
	out[15] = g->reduced;
	le32(out + 16, (uint32_t)siecamera_frame_bytes(g));
	le16(out + 20, g->crop_x);
	le16(out + 22, g->crop_y);
	le16(out + 24, g->crop_w);
	le16(out + 26, g->crop_h);
	size_t n = 28;
	le32(out + n, SIECAMERA_DUMP_CIF_WORDS);
	n += 4;
	for (unsigned i = 0; i < SIECAMERA_DUMP_CIF_WORDS; i++, n += 4)
		le32(out + n, rd(c, 4 * i));
	size_t count = c->powered ? sensor_registers(c, out + n + 4) : 0;
	le32(out + n, (uint32_t)count);
	return n + 4 + 4 * count;
}
