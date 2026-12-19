/* SPDX-License-Identifier: MIT */
/* The forward DCT the JPEG and MPEG-4 encoders share: the AAN factorisation in fixed point. */
#include "internal.h"

const uint16_t siecamera_aan[8] = {16384, 22725, 21407, 19266, 16384, 12873, 8867, 4520};

#define M(x, k) (((x) * (k)) >> 8)

void siecamera_fdct(int32_t *d) {
	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; i < 8; i++) {
			int32_t *p = pass ? d + i : d + 8 * i;
			int st = pass ? 8 : 1;
			int32_t t0 = p[0] + p[7 * st], t7 = p[0] - p[7 * st];
			int32_t t1 = p[st] + p[6 * st], t6 = p[st] - p[6 * st];
			int32_t t2 = p[2 * st] + p[5 * st], t5 = p[2 * st] - p[5 * st];
			int32_t t3 = p[3 * st] + p[4 * st], t4 = p[3 * st] - p[4 * st];
			int32_t t10 = t0 + t3, t13 = t0 - t3, t11 = t1 + t2, t12 = t1 - t2;
			p[0] = t10 + t11;
			p[4 * st] = t10 - t11;
			int32_t z1 = M(t12 + t13, 181);
			p[2 * st] = t13 + z1;
			p[6 * st] = t13 - z1;
			t10 = t4 + t5;
			t11 = t5 + t6;
			t12 = t6 + t7;
			int32_t z5 = M(t10 - t12, 98), z2 = M(t10, 139) + z5, z4 = M(t12, 334) + z5;
			int32_t z3 = M(t11, 181), z11 = t7 + z3, z13 = t7 - z3;
			p[5 * st] = z13 + z2;
			p[3 * st] = z13 - z2;
			p[st] = z11 + z4;
			p[7 * st] = z11 - z4;
		}
}
