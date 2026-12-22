/* SPDX-License-Identifier: MIT */
/* Sensor identity, startup tables and register reads, doc/stock.md "Sensors". */
#include <errno.h>
#include "internal.h"

#define OMNI   0x30
#define MICRON 0x5d

static const struct siecamera_sensor sensors[] = {
        {8, "OV9655", OMNI, 12000000, 1280, 1024, true},
        {9, "OV9650", OMNI, 12000000, 1280, 1024, false},
        {10, "MT9M111 (AU70C)", MICRON, 48000000, 1280, 1024, false},
};

const struct siecamera_sensor *siecamera_sensor(uint8_t id) {
	for (size_t i = 0; i < sizeof(sensors) / sizeof(sensors[0]); i++)
		if (sensors[i].id == id)
			return &sensors[i];
	return NULL;
}

static int page(struct siecamera *c, uint8_t number) {
	uint8_t value[] = {0, number};
	return P(c)->i2c(P(c)->ctx, MICRON, 0xf0, false, value, 2);
}

static int identify(struct siecamera *c, uint8_t id) {
	uint8_t value[2];
	int ret;
	if (id == 10) {
		ret = page(c, 0);
		if (!ret)
			ret = P(c)->i2c(P(c)->ctx, MICRON, 0xff, true, value, 2);
		if (ret)
			return ret;
		return value[0] == 0x14 && value[1] == 0x3a ? 0 : -ENODEV;
	}
	if (id != 8 && id != 9)
		return -EINVAL;
	ret = P(c)->i2c(P(c)->ctx, OMNI, 10, true, value, 1);
	if (ret || value[0] != 0x96)
		return ret ? ret : -ENODEV;
	ret = P(c)->i2c(P(c)->ctx, OMNI, 11, true, value, 1);
	if (ret)
		return ret;
	return value[0] == (id == 8 ? 0x57 : 0x52) ? 0 : -ENODEV;
}

int sensor_probe(struct siecamera *c) {
	for (const struct siecamera_script *s = c->candidates; s->id; s++) {
		int ret = siecamera_sensor(s->id) ? identify(c, s->id) : -EINVAL;
		if (!ret) {
			c->script = s;
			c->sensor = siecamera_sensor(s->id);
			return 0;
		}
		LOG(c, SIECAMERA_LOG_INFO, "camera: probe %u failed %d", s->id, ret);
		if (ret != -EIO && ret != -ENODEV)
			return ret;
	}
	return -ENODEV;
}

static void sleep_ticks(struct siecamera *c, unsigned ticks) {
	P(c)->sleep_ms(P(c)->ctx, (ticks * STOCK_TICK_US + 999) / 1000);
}

int sensor_program(struct siecamera *c) {
	const struct siecamera_script *s = c->script;
	bool paged = s->id == 10;
	size_t stride = paged ? 4 : 2, left = s->size;
	const uint8_t *p = s->data;
	unsigned tables = 0, writes = 0;
	while (left) {
		int current = -1;
		if (!*p || *p * stride > left - 1)
			return -EINVAL;
		unsigned count = *p++;
		left -= 1 + count * stride;
		for (; count; count--, p += stride) {
			if (p[0] == 0xff && (!paged || p[1] == 0xff)) {
				sleep_ticks(c, paged ? p[2] | (p[3] << 8) : p[1]);
				continue;
			}
			int ret = 0;
			if (paged && current != p[1]) {
				ret = page(c, p[1]);
				current = p[1];
			}
			uint8_t value[] = {paged ? p[3] : p[1], paged ? p[2] : 0};
			if (!ret)
				ret = P(c)->i2c(P(c)->ctx, c->sensor->address, p[0], false, value, paged ? 2 : 1);
			if (ret) {
				LOG(c, SIECAMERA_LOG_ERR, "camera: startup table %u reg %02x failed %d",
				        s->tables && tables < s->table_count ? s->tables[tables] : tables, p[0],
				        ret);
				return ret;
			}
			writes++;
		}
		tables++;
	}
	char list[64];
	size_t n = 0;
	for (unsigned i = 0; i < s->table_count && n + 5 < sizeof(list); i++)
		n += fmt_uint(list + n, s->tables[i], i ? ' ' : 0);
	list[n] = 0;
	LOG(c, SIECAMERA_LOG_INFO, "camera: %s tables %s applied, %u writes", c->sensor->name,
	        n ? list : "?", writes);
	return 0;
}

/* The identity and output-format registers, doc/stock.md "Format registers". */
static const uint8_t omni_regs[] = {0x0a, 0x0b, 0x04, 0x0c, 0x11, 0x12, 0x15, 0x17, 0x18, 0x19,
        0x1a, 0x32, 0x03, 0x3a, 0x3d, 0x40};
static const uint8_t micron_regs[][2] = {{0, 0x00}, {0, 0x03}, {0, 0x04}, {0, 0x20}, {0, 0x21},
        {0, 0xc8}, {1, 0x06}, {1, 0x08}, {1, 0x3a}, {1, 0x9b}, {1, 0xa5}, {1, 0xa6}, {1, 0xa7},
        {1, 0xa8}, {1, 0xa9}, {1, 0xaa}};

size_t sensor_registers(struct siecamera *c, uint8_t *out) {
	size_t n = 0;
	uint8_t v[2];
	if (!c->sensor)
		return 0;
	if (c->sensor->id == 10) {
		for (size_t i = 0; i < sizeof(micron_regs) / sizeof(micron_regs[0]); i++) {
			if (page(c, micron_regs[i][0]) ||
			        P(c)->i2c(P(c)->ctx, MICRON, micron_regs[i][1], true, v, 2))
				v[0] = v[1] = 0xff;
			uint8_t *e = out + 4 * n++;
			e[0] = micron_regs[i][0];
			e[1] = micron_regs[i][1];
			e[2] = v[1];
			e[3] = v[0];
		}
		page(c, 0);
	} else {
		for (size_t i = 0; i < sizeof(omni_regs); i++) {
			if (P(c)->i2c(P(c)->ctx, OMNI, omni_regs[i], true, v, 1))
				v[0] = 0xff;
			uint8_t *e = out + 4 * n++;
			e[0] = 0;
			e[1] = omni_regs[i];
			e[2] = v[0];
			e[3] = 0;
		}
	}
	return n;
}

/* --- Video timing (doc/sensors.md) ---------------------------------------------------------- */

static int omni_read(struct siecamera *c, uint8_t reg, uint8_t *v) {
	return P(c)->i2c(P(c)->ctx, OMNI, reg, true, v, 1);
}

static int omni_write(struct siecamera *c, uint8_t reg, uint8_t v) {
	return P(c)->i2c(P(c)->ctx, OMNI, reg, false, &v, 1);
}

static int micron_read(struct siecamera *c, uint8_t pg, uint8_t reg, uint16_t *v) {
	uint8_t b[2] = {0, 0};
	int ret = page(c, pg);
	if (!ret)
		ret = P(c)->i2c(P(c)->ctx, MICRON, reg, true, b, 2);
	*v = (uint16_t)(b[0] << 8 | b[1]);
	return ret;
}

static int micron_write(struct siecamera *c, uint8_t pg, uint8_t reg, uint16_t v) {
	uint8_t b[2] = {(uint8_t)(v >> 8), (uint8_t)v};
	int ret = page(c, pg);
	return ret ? ret : P(c)->i2c(P(c)->ctx, MICRON, reg, false, b, 2);
}

static uint32_t scale(uint32_t v, uint32_t num, uint32_t den) {
	return (v * num + den / 2) / den;
}

/* OV9650/OV9655 (datasheets: EXHCH/EXHCL, ADVFL/ADVFH, COM11, MBD, AEC; Implementation Guide
   3.3, 3.4): an SXGA line is 1520 pixel times plus the dummy pixels, a frame 1050 lines. */
#define OMNI_LINE 1520u
#define OMNI_ROWS 1050u
enum {
	O_EXHCH,
	O_EXHCL,
	O_COM11,
	O_MBD,
	O_ADVFL,
	O_ADVFH
};
static const uint8_t omni_saved[] = {0x2a, 0x2b, 0x3b, 0x6a, 0x2d, 0x2e};

static unsigned omni_dummy(const struct siecamera *c, uint16_t exhch, uint16_t exhcl) {
	/* The MSBs: EXHCH[6:4] on the OV9650, [7:4] on the OV9655. */
	unsigned msb = c->sensor->id == 9 ? (exhch >> 4) & 7 : exhch >> 4;
	return msb << 8 | exhcl;
}

/* The exposure in rows (AECHM[5:0], AECH, COM1[1:0]) times num/den. */
static int omni_exposure(struct siecamera *c, uint32_t num, uint32_t den) {
	uint8_t hm, h, com1;
	int ret = omni_read(c, 0xa1, &hm);
	if (!ret)
		ret = omni_read(c, 0x10, &h);
	if (!ret)
		ret = omni_read(c, 0x04, &com1);
	if (ret)
		return ret;
	uint32_t rows = scale((uint32_t)(hm & 0x3f) << 10 | (uint32_t)h << 2 | (com1 & 3), num, den);
	if (rows > 0xffff)
		rows = 0xffff;
	ret = omni_write(c, 0xa1, (uint8_t)((hm & 0xc0) | rows >> 10));
	if (!ret)
		ret = omni_write(c, 0x10, (uint8_t)(rows >> 2));
	if (!ret)
		ret = omni_write(c, 0x04, (uint8_t)((com1 & 0xfc) | (rows & 3)));
	return ret;
}

static int omni_video(struct siecamera *c, bool on) {
	uint16_t *s = c->saved;
	int ret = 0;
	bool mixed = c->timing_mixed;
	if (on && !mixed) {
		for (unsigned i = 0; !ret && i < sizeof(omni_saved); i++) {
			uint8_t v;
			ret = omni_read(c, omni_saved[i], &v);
			s[i] = v;
		}
	}
	if (ret)
		return ret;
	unsigned dummy = omni_dummy(c, s[O_EXHCH], s[O_EXHCL]);
	uint32_t stock = OMNI_LINE + dummy;
	/* Manual banding (OV9650 COM11[0]): MBD rows of the stock's line, the same time in ours. */
	bool manual = c->sensor->id == 9 && (s[O_COM11] & 1);
	uint32_t mbd = scale(s[O_MBD], stock, OMNI_LINE);
	c->timing_mixed = true;
	if (on) {
		ret = omni_write(c, 0x2a, (uint8_t)(s[O_EXHCH] & 0x0f));
		if (!ret)
			ret = omni_write(c, 0x2b, 0);
		if (!ret && manual)
			ret = omni_write(c, 0x6a, (uint8_t)(mbd > 0xff ? 0xff : mbd));
		/* Night mode, at most half the frame rate: COM11[7], [6:5] = 01. */
		if (!ret)
			ret = omni_write(c, 0x3b, (uint8_t)((s[O_COM11] & 0x1f) | 0xa0));
		if (!ret && !mixed)
			ret = omni_exposure(c, stock, OMNI_LINE);
	} else {
		for (unsigned i = 0; !ret && i < sizeof(omni_saved); i++)
			ret = omni_write(c, omni_saved[i], (uint8_t)s[i]);
		if (!ret && !mixed)
			ret = omni_exposure(c, OMNI_LINE, stock);
	}
	if (ret)
		return ret;
	/* PCLK: the 4x PLL of the stock's DBLV after CLKRC's halving or doubling and prescaler. */
	uint8_t clkrc;
	if (!omni_read(c, 0x11, &clkrc)) {
		uint64_t pclk =
		        (uint64_t)c->sensor->mclk_hz * 4 / ((clkrc & 0x80) ? 1 : 2) / ((clkrc & 0x3f) + 1u);
		c->frame_us = (uint32_t)(2ull * (on ? OMNI_LINE : stock) * OMNI_ROWS * 1000000 / pclk);
	}
	LOG(c, SIECAMERA_LOG_INFO,
	        "camera: %s video timing %s: dummy pixels %u, banding %lu rows, night mode %s, "
	        "%lu.%lu ms a frame",
	        c->sensor->name, on ? "on" : "off", on ? 0 : dummy,
	        (unsigned long)(manual ? (on ? mbd : s[O_MBD]) : 0), on ? "1/2" : "stock",
	        (unsigned long)(c->frame_us / 1000), (unsigned long)(c->frame_us / 100 % 10));
	return 0;
}

/* MT9M111 (Developer Guide, "Tuning Frame Rates", "Blanking Calculations", "Exposure and Sensor
   Context Switching"): a full-power row is (1288 + horizontal blanking) sensor clocks of 2 master
   clocks, a frame 1032 rows plus the vertical blanking. The least full-power horizontal blanking
   is 202; 22 rows of vertical blanking give 15.3 frames/s at 48 MHz. */
#define MICRON_ROW    1288u
#define MICRON_ROWS   1032u
#define MICRON_HBLANK 202u
#define MICRON_VBLANK 22u
enum {
	M_HB_B,
	M_VB_B,
	M_VB_A,
	M_Z60A,
	M_Z50A,
	M_Z60B,
	M_Z50B
};
static const uint8_t micron_saved[][2] = {
        {0, 0x05}, {0, 0x06}, {0, 0x08}, {2, 0x57}, {2, 0x58}, {2, 0x59}, {2, 0x5a}};
#define MICRON_SAVED (sizeof(micron_saved) / sizeof(micron_saved[0]))

static int micron_video(struct siecamera *c, bool on) {
	uint16_t *s = c->saved;
	int ret = 0;
	bool mixed = c->timing_mixed;
	for (unsigned i = 0; on && !mixed && !ret && i < MICRON_SAVED; i++)
		ret = micron_read(c, micron_saved[i][0], micron_saved[i][1], &s[i]);
	if (ret)
		return ret;
	uint32_t stock = MICRON_ROW + s[M_HB_B], ours = MICRON_ROW + MICRON_HBLANK;
	if (s[M_HB_B] < MICRON_HBLANK)
		ours = stock;
	uint32_t from = on ? stock : ours, to = on ? ours : stock;
	c->timing_mixed = true;
	if (on) {
		uint16_t v[MICRON_SAVED] = {(uint16_t)(ours - MICRON_ROW), MICRON_VBLANK, MICRON_VBLANK};
		/* The flicker filter's zone 4 widths, in rows: the same time with the shorter row. */
		for (unsigned i = M_Z60A; i < MICRON_SAVED; i++)
			v[i] = (uint16_t)scale(s[i], stock, ours);
		for (unsigned i = 0; !ret && i < MICRON_SAVED; i++)
			ret = micron_write(c, micron_saved[i][0], micron_saved[i][1], v[i]);
	} else {
		for (unsigned i = 0; !ret && i < MICRON_SAVED; i++)
			ret = micron_write(c, micron_saved[i][0], micron_saved[i][1], s[i]);
	}
	/* The shutter width (R9:0), in rows. */
	uint16_t shutter;
	if (!ret && !mixed)
		ret = micron_read(c, 0, 0x09, &shutter);
	if (!ret && !mixed) {
		uint32_t rows = scale(shutter, from, to);
		ret = micron_write(c, 0, 0x09, (uint16_t)(rows > 0xffff ? 0xffff : rows));
	}
	uint16_t gccr = 0;
	if (!ret)
		ret = micron_read(c, 0, 0xc8, &gccr);
	page(c, 0);
	if (ret)
		return ret;
	uint32_t vb = on ? MICRON_VBLANK : s[M_VB_B];
	c->frame_us = (uint32_t)(2ull * to * (MICRON_ROWS + vb) * 1000000 / c->sensor->mclk_hz);
	LOG(c, SIECAMERA_LOG_INFO,
	        "camera: %s video timing %s: horizontal blanking %lu, vertical %lu (A %u), context "
	        "%04x, %lu.%lu ms a frame",
	        c->sensor->name, on ? "on" : "off", (unsigned long)(to - MICRON_ROW), (unsigned long)vb,
	        on ? MICRON_VBLANK : s[M_VB_A], gccr, (unsigned long)(c->frame_us / 1000),
	        (unsigned long)(c->frame_us / 100 % 10));
	return 0;
}

int sensor_video(struct siecamera *c, bool on) {
	return c->sensor->id == 10 ? micron_video(c, on) : omni_video(c, on);
}
