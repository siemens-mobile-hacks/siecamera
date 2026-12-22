/* SPDX-License-Identifier: MIT */
/* The PMB8876 CIF in the stock's order, doc/stock.md "CIF". */
#include <errno.h>
#include <string.h>
#include "cif_regs.h"
#include "internal.h"

/* The bits the stock keeps in its read-modify-writes of CTRL and INPUT_CONFIG. */
#define CTRL_BITS  0xfffu
#define INPUT_BITS 0x7ffu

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

/* The stock's way of changing one field: the register's other bits it knows are kept. */
static void field(struct siecamera *c, unsigned off, uint32_t bits, uint32_t mask, uint32_t value) {
	rmw(c, off, bits & ~mask, value);
}

static void acknowledge(struct siecamera *c, uint32_t events) {
	wr(c, CIF_ICR, events);
	(void)rd(c, CIF_ICR);
}

static void clear_sources(struct siecamera *c) {
	unsigned long irq = P(c)->lock(P(c)->ctx);
	wr(c, CIF_IMSC, CIF_IRQ_ALL);
	(void)rd(c, CIF_IMSC);
	if (P(c)->irq_sync)
		P(c)->irq_sync(P(c)->ctx);
	acknowledge(c, CIF_IRQ_ALL);
	P(c)->unlock(P(c)->ctx, irq);
	rmw(c, CIF_ERRIRQSM, ~(uint32_t)CIF_IRQ_ALL, 0);
	rmw(c, CIF_ERRIRQSC, ~0u, CIF_IRQ_ALL);
}

static int power_up(struct siecamera *c, bool probe) {
	P(c)->pins(P(c)->ctx, true);
	rmw(c, CIF_CLC, 0xff003e, 0x100);
	uint32_t id = rd(c, CIF_ID);
	if (id != SIECAMERA_CIF_ID) {
		LOG(c, SIECAMERA_LOG_ERR, "camera: unexpected CIF ID %08lx", (unsigned long)id);
		P(c)->pins(P(c)->ctx, false);
		return -ENODEV;
	}
	field(c, CIF_INPUT_CONFIG, INPUT_BITS, CIF_INPUT_CONFIG_UNK4, CIF_INPUT_CONFIG_UNK4);
	field(c, CIF_INPUT_CONFIG, INPUT_BITS, CIF_INPUT_CONFIG_HREF_POL | CIF_INPUT_CONFIG_VSYNC_POL,
	        0);
	field(c, CIF_INPUT_CONFIG, INPUT_BITS, CIF_INPUT_CONFIG_SYNC_PCLK, CIF_INPUT_CONFIG_SYNC_PCLK);
	field(c, CIF_INPUT_CONFIG, INPUT_BITS, CIF_INPUT_CONFIG_EN, CIF_INPUT_CONFIG_EN);
	field(c, CIF_INPUT_CONFIG, INPUT_BITS, CIF_INPUT_CONFIG_MODE, CIF_INPUT_CONFIG_MODE_YUV);
	field(c, CIF_CTRL, CTRL_BITS, CIF_CTRL_FORMAT, CIF_CTRL_FORMAT_PLANAR420);
	field(c, CIF_CTRL, CTRL_BITS, CIF_CTRL_UNK9, 0);
	field(c, CIF_CTRL, CTRL_BITS, CIF_CTRL_PLANES, CIF_CTRL_PLANES_THREE);
	clear_sources(c);
	rmw(c, CIF_ERRIRQSM, ~0u, CIF_ERRIRQSM_OVERRUN | CIF_ERRIRQSM_UNK2);
	rmw(c, CIF_IMSC, ~0u, CIF_IRQ_ALL);
	P(c)->mclk(P(c)->ctx, 0);
	P(c)->supply(P(c)->ctx, true);
	P(c)->mclk(P(c)->ctx, probe ? 12000000 : c->sensor->mclk_hz);
	P(c)->sleep_ms(P(c)->ctx, ((probe ? 32 : 21) * STOCK_TICK_US + 999) / 1000);
	c->powered = true;
	return 0;
}

static void stream_log(struct siecamera *c, const struct siecamera_stream *s);

static int drain(struct siecamera *c) {
	field(c, CIF_CTRL, CTRL_BITS, CIF_CTRL_MODE, CIF_CTRL_MODE_STOP);
	uint64_t start = P(c)->time_us(P(c)->ctx);
	while (rd(c, CIF_STAT) & CIF_STAT_BUSY) {
		if (P(c)->time_us(P(c)->ctx) - start >= 500000) {
			LOG(c, SIECAMERA_LOG_ERR, "camera: CIF drain timed out, retried at the next start");
			c->stalled = true;
			return -ETIMEDOUT;
		}
		P(c)->sleep_ms(P(c)->ctx, 1);
	}
	return 0;
}

/* A CIF left busy ends its frame once the sensor clocks again (it writes the frame's buffer
   meanwhile, which the caller has kept). */
static int recover(struct siecamera *c) {
	if (!c->stalled)
		return 0;
	if (drain(c))
		return -EBUSY;
	c->stalled = false;
	LOG(c, SIECAMERA_LOG_INFO, "camera: CIF stopped after the sensor clock returned");
	return 0;
}

static void power_off(struct siecamera *c) {
	P(c)->mclk(P(c)->ctx, 0);
	P(c)->supply(P(c)->ctx, false);
	clear_sources(c);
	P(c)->pins(P(c)->ctx, false);
	c->powered = false;
}

/* The CIF finishes its frame only while the sensor clocks it, so it is stopped before the
   stock's power-down order (MCLK and supply off, then the drain, which finds it idle). */
int siecamera_power_down(struct siecamera *c) {
	if (!c->powered)
		return c->stalled ? -ETIMEDOUT : 0;
	int ret = c->stream ? siecamera_stream_stop(c) : drain(c);
	if (!ret)
		c->stalled = false;
	c->pending = NULL;
	power_off(c);
	return ret;
}

int siecamera_detect(struct siecamera *c) {
	if (c->script)
		return 0;
	if (!c->candidates)
		return -ENODEV;
	int ret = power_up(c, true);
	if (ret)
		return ret;
	ret = recover(c);
	if (ret) {
		power_off(c);
		return ret;
	}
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
	if (!c->sensor)
		return -ENODEV;
	memset(&c->last, 0, sizeof(c->last));
	c->video = c->timing_mixed = false;
	c->frame_us = 0;
	int ret = power_up(c, false);
	if (ret)
		return ret;
	ret = sensor_program(c);
	if (ret) {
		siecamera_power_down(c);
		c->script = NULL;
		c->sensor = NULL;
		return ret;
	}
	ret = recover(c);
	if (ret)
		power_off(c);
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
	wr(c, CIF_WIN_X, g->crop_x);
	wr(c, CIF_WIN_Y, g->crop_y);
	wr(c, CIF_WIN_W, g->crop_w);
	wr(c, CIF_WIN_H, g->crop_h);
	field(c, CIF_CTRL, CTRL_BITS, CIF_CTRL_WIN_EN, CIF_CTRL_WIN_EN);
	wr(c, CIF_HSCALE, g->scale_x);
	wr(c, CIF_VSCALE, g->scale_y);
	wr(c, CIF_OUT_WIDTH0, g->width);
	wr(c, CIF_OUT_WIDTH1, g->width);
	field(c, CIF_CTRL, CTRL_BITS, CIF_CTRL_SCALE_EN, g->reduced ? CIF_CTRL_SCALE_EN : 0);
	field(c, CIF_CTRL, CTRL_BITS, CIF_CTRL_FORMAT, (uint32_t)g->format << CIF_CTRL_FORMAT_SHIFT);
	field(c, CIF_INPUT_CONFIG, INPUT_BITS, CIF_INPUT_CONFIG_MODE, CIF_INPUT_CONFIG_MODE_YUV);
	field(c, CIF_CTRL, CTRL_BITS, CIF_CTRL_PLANES,
	        g->format == 4 ? CIF_CTRL_PLANES_THREE : CIF_CTRL_PLANES_ONE);
	field(c, CIF_CTRL, CTRL_BITS, CIF_CTRL_UNK9, 0);
	if (memcmp(&c->last, g, sizeof(*g))) {
		c->last = *g;
		LOG(c, SIECAMERA_LOG_INFO,
		        "camera: CIF crop %u,%u %ux%u -> %ux%u%s format %u ctrl %03lx input %03lx",
		        g->crop_x, g->crop_y, g->crop_w, g->crop_h, g->width, g->height,
		        g->reduced ? " reduced" : "", g->format, (unsigned long)rd(c, CIF_CTRL),
		        (unsigned long)rd(c, CIF_INPUT_CONFIG));
	}
}

/* The stock's single frame: prepare, the three plane addresses, events cleared, go. */
static void arm(struct siecamera *c, uint8_t *buf, size_t size) {
	field(c, CIF_CTRL, CTRL_BITS, CIF_CTRL_MODE, CIF_CTRL_MODE_PREPARE);
	uint32_t y = P(c)->dma_address(P(c)->ctx, buf), cb = y + size - size / 3;
	wr(c, CIF_BUF_Y, y);
	wr(c, CIF_BUF_CB, cb);
	wr(c, CIF_BUF_CR, cb + size / 3 / 2);
	wr(c, CIF_BUF_SIZE, size);
	acknowledge(c, CIF_IRQ_ALL);
	field(c, CIF_CTRL, CTRL_BITS, CIF_CTRL_MODE, CIF_CTRL_MODE_SINGLE);
}

int siecamera_capture_start(struct siecamera *c, const struct siecamera_geometry *g, uint8_t *buf) {
	if (!c->powered || c->stalled || !buf || c->pending)
		return -EINVAL;
	if (c->stream) {
		int stopped = siecamera_stream_stop(c);
		if (stopped)
			return stopped;
	}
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
	arm(c, buf, size);
	c->pending = buf;
	c->pending_size = size;
	c->pending_us = P(c)->time_us(P(c)->ctx);
	return 0;
}

int siecamera_capture_wait(struct siecamera *c, const volatile bool *abort) {
	uint8_t *buf = c->pending;
	size_t size = c->pending_size;
	if (!buf)
		return -EINVAL;
	c->pending = NULL;
	int ret = 0;
	uint64_t start = c->pending_us;
	for (;;) {
		uint32_t pending = rd(c, CIF_MIS) & CIF_IRQ_ALL;
		if (pending)
			acknowledge(c, pending);
		if (pending & CIF_MIS_ERR) {
			LOG(c, SIECAMERA_LOG_ERR, "camera: CIF error %lx", (unsigned long)rd(c, CIF_ERRIRQSS));
			ret = -EIO;
			break;
		}
		if (pending & CIF_MIS_FRAME)
			break;
		if (abort && *abort) {
			ret = -ECANCELED;
			break;
		}
		if (P(c)->time_us(P(c)->ctx) - start >= 1000000) {
			LOG(c, SIECAMERA_LOG_ERR, "camera: frame timeout ctrl=%lx status=%lx pending=%lx",
			        (unsigned long)rd(c, CIF_CTRL), (unsigned long)rd(c, CIF_STAT),
			        (unsigned long)rd(c, CIF_MIS));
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

int siecamera_capture_cancel(struct siecamera *c) {
	if (!c->pending)
		return 0;
	c->pending = NULL;
	return drain(c);
}

int siecamera_capture(struct siecamera *c, const struct siecamera_geometry *g, uint8_t *buf,
        const volatile bool *abort) {
	int ret = siecamera_capture_start(c, g, buf);
	return ret ? ret : siecamera_capture_wait(c, abort);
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

/* --- Streams -------------------------------------------------------------------------------- */

/* A buffer neither the reader's nor the newest frame's; under the lock. */
static int free_buffer(const struct siecamera_stream *s) {
	for (int i = 0; i < SIECAMERA_STREAM_BUFFERS; i++)
		if (i != s->held && i != s->ready)
			return i;
	return -1;
}

/* The next frame into a free buffer, if the CIF has stopped; under the lock. */
static void stream_next(struct siecamera *c, struct siecamera_stream *s) {
	s->writing = -1;
	if (s->error || (rd(c, CIF_STAT) & CIF_STAT_BUSY))
		return;
	int next = free_buffer(s);
	arm(c, s->buf[next], s->size);
	s->writing = next;
}

int siecamera_stream_start(struct siecamera *c, struct siecamera_stream *s,
        const struct siecamera_geometry *g, uint8_t *const buf[SIECAMERA_STREAM_BUFFERS]) {
	if (!P(c)->irq)
		return -ENOTSUP;
	if (!c->powered || c->stalled)
		return -EINVAL;
	if (g->format != 2 || g->width % 32 || g->height % 2)
		return -ENOTSUP;
	int ret = siecamera_capture_cancel(c);
	if (!ret && c->stream)
		ret = siecamera_stream_stop(c);
	if (!ret)
		ret = drain(c);
	if (ret)
		return ret;
	*s = (struct siecamera_stream){
	        .g = *g, .size = siecamera_frame_bytes(g), .writing = -1, .ready = -1, .held = -1};
	program(c, g);
	for (unsigned i = 0; i < SIECAMERA_STREAM_BUFFERS; i++) {
		s->buf[i] = buf[i];
		P(c)->clean(P(c)->ctx, buf[i], s->size);
		P(c)->invalidate(P(c)->ctx, buf[i], s->size);
	}
	unsigned long irq = P(c)->lock(P(c)->ctx);
	c->stream = s;
	stream_next(c, s);
	P(c)->unlock(P(c)->ctx, irq);
	P(c)->irq(P(c)->ctx, true);
	return 0;
}

void siecamera_stream_isr(struct siecamera *c) {
	struct siecamera_stream *s = c->stream;
	uint32_t pending = rd(c, CIF_MIS) & (CIF_MIS_FRAME | CIF_MIS_ERR);
	if (!pending)
		return;
	acknowledge(c, pending);
	if (!s)
		return;
	if (pending & CIF_MIS_ERR) {
		s->error = -EIO;
		field(c, CIF_CTRL, CTRL_BITS, CIF_CTRL_MODE, CIF_CTRL_MODE_STOP);
		s->writing = -1;
		return;
	}
	if (s->writing >= 0) {
		if (s->ready >= 0)
			s->missed++;
		uint64_t now = P(c)->time_us(P(c)->ctx);
		if (!s->frames)
			s->first_us = now;
		else if (!s->shortest_us || now - s->ready_us < s->shortest_us)
			s->shortest_us = (uint32_t)(now - s->ready_us);
		s->ready = s->writing;
		s->ready_us = now;
		s->frames++;
		c->frames++;
	}
	stream_next(c, s);
}

int siecamera_stream_take(
        struct siecamera *c, const volatile bool *abort, uint8_t **frame, uint64_t *ended_us) {
	struct siecamera_stream *s = c->stream;
	if (!s)
		return -EINVAL;
	uint64_t start = P(c)->time_us(P(c)->ctx);
	for (;;) {
		uint8_t *got = NULL;
		uint64_t ended = 0;
		unsigned long irq = P(c)->lock(P(c)->ctx);
		int ret = s->error;
		if (!ret) {
			/* The CIF was still busy at the interrupt: start it from here. */
			if (s->writing < 0)
				stream_next(c, s);
			if (s->ready >= 0) {
				s->held = s->ready;
				s->ready = -1;
				got = s->buf[s->held];
				ended = s->ready_us;
			}
		}
		P(c)->unlock(P(c)->ctx, irq);
		if (ret) {
			LOG(c, SIECAMERA_LOG_ERR, "camera: CIF error %lx", (unsigned long)rd(c, CIF_ERRIRQSS));
			return ret;
		}
		if (got) {
			P(c)->invalidate(P(c)->ctx, got, s->size);
			*frame = got;
			if (ended_us)
				*ended_us = ended;
			return 0;
		}
		if (abort && *abort)
			return -ECANCELED;
		if (P(c)->time_us(P(c)->ctx) - start >= 1000000) {
			LOG(c, SIECAMERA_LOG_ERR, "camera: stream frame timeout ctrl=%lx status=%lx",
			        (unsigned long)rd(c, CIF_CTRL), (unsigned long)rd(c, CIF_STAT));
			return -ETIMEDOUT;
		}
		P(c)->sleep_ms(P(c)->ctx, 1);
	}
}

static void stream_log(struct siecamera *c, const struct siecamera_stream *s) {
	if (s->frames > 1) {
		uint32_t mean = (uint32_t)((s->ready_us - s->first_us) / (s->frames - 1));
		LOG(c, SIECAMERA_LOG_INFO,
		        "camera: stream %lu frames, %lu.%lu ms apart (shortest %lu.%lu), %lu not taken",
		        (unsigned long)s->frames, (unsigned long)(mean / 1000),
		        (unsigned long)(mean / 100 % 10), (unsigned long)(s->shortest_us / 1000),
		        (unsigned long)(s->shortest_us / 100 % 10), (unsigned long)s->missed);
	}
}

int siecamera_stream_stop(struct siecamera *c) {
	struct siecamera_stream *s = c->stream;
	if (!s)
		return 0;
	P(c)->irq(P(c)->ctx, false);
	unsigned long irq = P(c)->lock(P(c)->ctx);
	c->stream = NULL;
	P(c)->unlock(P(c)->ctx, irq);
	stream_log(c, s);
	return drain(c);
}

int siecamera_video_timing(struct siecamera *c, bool on) {
	if (!c->powered || !c->sensor)
		return -EINVAL;
	if (c->video == on && !c->timing_mixed)
		return 0;
	int ret = sensor_video(c, on);
	if (ret)
		return ret;
	c->video = on;
	c->timing_mixed = false;
	return 1;
}
