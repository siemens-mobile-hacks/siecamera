/* SPDX-License-Identifier: MIT */
/* Muxes an MPEG-4 Part 2 elementary stream and an ADTS AAC stream with siecamera_mp4, for
   check_mp4.py:  mp4mux OUT.mp4 W H FPS VIDEO.m4v [AUDIO.aac] */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "siecamera.h"

static uint8_t *slurp(const char *path, size_t *n) {
	FILE *f = fopen(path, "rb");
	assert(f);
	fseek(f, 0, SEEK_END);
	*n = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	uint8_t *d = malloc(*n);
	assert(d && fread(d, 1, *n, f) == *n);
	fclose(f);
	return d;
}

static int out(void *ctx, const void *data, size_t n) {
	return fwrite(data, 1, n, ctx) == n ? 0 : -5;
}

/* The next start code 00 00 01 xx at or after i, or n. */
static size_t next_code(const uint8_t *d, size_t n, size_t i, uint8_t code) {
	for (; i + 4 <= n; i++)
		if (!d[i] && !d[i + 1] && d[i + 2] == 1 && d[i + 3] == code)
			return i;
	return n;
}

int main(int argc, char **argv) {
	assert(argc == 6 || argc == 7);
	unsigned w = (unsigned)atoi(argv[2]), h = (unsigned)atoi(argv[3]),
	         fps = (unsigned)atoi(argv[4]);
	size_t vn, an = 0;
	uint8_t *v = slurp(argv[5], &vn), *a = argc == 7 ? slurp(argv[6], &an) : NULL;
	size_t first = next_code(v, vn, 0, 0xb6);
	assert(first < vn && first <= 64);
	uint8_t asc[2] = {0};
	if (a) {
		unsigned profile = (a[2] >> 6) + 1, rate = (a[2] >> 2) & 15;
		unsigned ch = (a[2] & 1) << 2 | a[3] >> 6;
		asc[0] = (uint8_t)(profile << 3 | rate >> 1);
		asc[1] = (uint8_t)((rate & 1) << 7 | ch << 3);
	}
	static const unsigned rates[] = {
	        96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000};
	struct siecamera_mp4_config c = {(uint16_t)w, (uint16_t)h, (uint16_t)fps, 500000, v, first,
	        a != NULL, a ? rates[(a[2] >> 2) & 15] : 0, 64000, 1, asc, 2};
	FILE *f = fopen(argv[1], "wb");
	assert(f);
	static struct siecamera_mp4 m;
	size_t cap = 256 * 1024;
	uint8_t *buf = malloc(cap);
	assert(!siecamera_mp4_begin(&m, &c, out, f, buf, cap));
	size_t ai = 0;
	uint64_t vt = 0, at = 0;
	for (size_t i = first; i < vn;) {
		size_t end = next_code(v, vn, i + 4, 0xb6);
		bool key = (v[i + 4] >> 6) == 0;
		assert(!siecamera_mp4_video(&m, v + i, end - i, SIECAMERA_MP4_VIDEO_TIMESCALE / fps, key));
		vt += SIECAMERA_MP4_VIDEO_TIMESCALE / fps;
		/* The sound up to the video's time, interleaved as a recording would be. */
		while (a && ai + 7 <= an && at * SIECAMERA_MP4_VIDEO_TIMESCALE < vt * c.sample_rate) {
			size_t len = (size_t)(a[ai + 3] & 3) << 11 | (size_t)a[ai + 4] << 3 | a[ai + 5] >> 5;
			size_t head = (a[ai + 1] & 1) ? 7 : 9;
			assert(len > head && ai + len <= an);
			assert(!siecamera_mp4_audio(&m, a + ai + head, len - head, 1024));
			at += 1024;
			ai += len;
		}
		i = end;
	}
	assert(!siecamera_mp4_flush(&m));
	fclose(f);
	printf("mp4mux: %u fragments\n", (unsigned)m.sequence);
	free(buf);
	free(v);
	free(a);
	return 0;
}
