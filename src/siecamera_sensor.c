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
