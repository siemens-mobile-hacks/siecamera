/* SPDX-License-Identifier: MIT */
#pragma once

#include "siecamera.h"

#define P(c)           ((c)->port)
#define LOG(c, l, ...) P(c)->log(P(c)->ctx, l, __VA_ARGS__)
/* One stock OS tick (doc/stock.md). */
#define STOCK_TICK_US 4615u

/* cos(k pi / 16) sqrt(2), k > 0, and 1 for k = 0; times 2^14. */
extern const uint16_t siecamera_aan[8];
/* In place, rows then columns. With input samples times 4, coefficient (u, v) comes out as the
   DCT's (JPEG and MPEG-4 normalisation, DC = 8 x mean) times siecamera_aan[u] siecamera_aan[v]
   / 2^23. */
void siecamera_fdct(int32_t *d);

int sensor_probe(struct siecamera *c);
int sensor_program(struct siecamera *c);
/* Up to SIECAMERA_DUMP_SENSOR_MAX entries of page, reg, value high, value low. */
size_t sensor_registers(struct siecamera *c, uint8_t *out);

/* Writes value in decimal after an optional separator; returns the characters written. */
static inline size_t fmt_uint(char *out, unsigned value, char sep) {
	char digits[10];
	size_t n = 0, len = 0;
	if (sep)
		out[len++] = sep;
	do
		digits[n++] = (char)('0' + value % 10);
	while ((value /= 10));
	while (n)
		out[len++] = digits[--n];
	return len;
}
