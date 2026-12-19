/* SPDX-License-Identifier: MIT */
/* Encodes raw I420 frames with siecamera_m4v (fed through the CIF's format-2 layout) into an MP4
   with siecamera_mp4, for check_m4v.py; writes the encoder's own reconstruction too:
     m4venc IN.yuv W H FPS FRAMES QP GOP OUT.mp4 RECON.yuv [AUDIO.aac] */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "siecamera.h"

static int out(void *ctx, const void *data, size_t n) {
	return fwrite(data, 1, n, ctx) == n ? 0 : -5;
}

/* I420 to format 2: per row pair the first row's luma, then 16 luma of the second row, 16 Cb,
   16 luma, 16 Cr (doc/format.md). */
static void to_format2(const uint8_t *yuv, unsigned w, unsigned h, uint8_t *f) {
	const uint8_t *y = yuv, *cb = yuv + w * h, *cr = cb + w * h / 4;
	for (unsigned p = 0; p < h / 2; p++) {
		uint8_t *o = f + (size_t)p * 3 * w;
		memcpy(o, y + 2 * p * w, w);
		o += w;
		for (unsigned x = 0; x < w; x += 32, o += 64) {
			memcpy(o, y + (2 * p + 1) * w + x, 16);
			memcpy(o + 16, cb + p * (w / 2) + x / 2, 16);
			memcpy(o + 32, y + (2 * p + 1) * w + x + 16, 16);
			memcpy(o + 48, cr + p * (w / 2) + x / 2, 16);
		}
	}
}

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

int main(int argc, char **argv) {
	assert(argc == 10 || argc == 11);
	unsigned w = (unsigned)atoi(argv[2]), h = (unsigned)atoi(argv[3]);
	unsigned fps = (unsigned)atoi(argv[4]), frames = (unsigned)atoi(argv[5]);
	unsigned qp = (unsigned)atoi(argv[6]), gop = (unsigned)atoi(argv[7]);
	FILE *in = fopen(argv[1], "rb"), *mp4 = fopen(argv[8], "wb"), *rec = fopen(argv[9], "wb");
	assert(in && mp4 && rec);
	size_t an = 0;
	uint8_t *a = argc == 11 ? slurp(argv[10], &an) : NULL;
	size_t frame = (size_t)w * h * 3 / 2;
	uint8_t *yuv = malloc(frame), *f2 = malloc(frame), *vop = malloc(256 * 1024);
	void *work = malloc(siecamera_m4v_work(w, h, w));
	assert(yuv && f2 && vop && work);
	assert(!siecamera_m4v_init(work, w, h, w));
	uint8_t config[SIECAMERA_M4V_CONFIG_MAX];
	size_t config_len = siecamera_m4v_config(work, config);
	uint8_t asc[2] = {0};
	static const unsigned rates[] = {
	        96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000};
	if (a) {
		unsigned profile = (a[2] >> 6) + 1, rate = (a[2] >> 2) & 15;
		unsigned ch = (a[2] & 1) << 2 | a[3] >> 6;
		asc[0] = (uint8_t)(profile << 3 | rate >> 1);
		asc[1] = (uint8_t)((rate & 1) << 7 | ch << 3);
	}
	struct siecamera_mp4_config c = {(uint16_t)w, (uint16_t)h, (uint16_t)fps, 1000000, config,
	        config_len, a != NULL, a ? rates[(a[2] >> 2) & 15] : 0, 32000, 1, asc, 2};
	static struct siecamera_mp4 m;
	size_t cap = 512 * 1024;
	uint8_t *buf = malloc(cap);
	assert(!siecamera_mp4_begin(&m, &c, out, mp4, buf, cap));
	size_t ai = 0, total = 0;
	uint64_t at = 0;
	double ms = 0, worst = 0;
	unsigned keys = 0, intra = 0, inter = 0, skipped = 0;
	for (unsigned i = 0; i < frames; i++) {
		assert(fread(yuv, 1, frame, in) == frame);
		to_format2(yuv, w, h, f2);
		struct siecamera_image im = {{f2, (uint16_t)w, (uint16_t)h, false}, false, 0, 0,
		        (uint16_t)w, (uint16_t)h};
		struct siecamera_m4v_stats st;
		struct timespec t0, t1;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		long n = siecamera_m4v_vop(
		        work, &im, i * 1000u / fps, gop && i % gop == 0, qp, vop, 256 * 1024, &st);
		clock_gettime(CLOCK_MONOTONIC, &t1);
		double d = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
		ms += d;
		worst = d > worst ? d : worst;
		assert(n > 0);
		total += (size_t)n;
		keys += st.key;
		intra += st.intra;
		inter += st.inter;
		skipped += st.skipped;
		assert(!siecamera_mp4_video(&m, vop, (size_t)n, SIECAMERA_MP4_VIDEO_TIMESCALE / fps, st.key));
		uint8_t *ry, *rcb, *rcr;
		siecamera_m4v_reference(work, &ry, &rcb, &rcr);
		fwrite(ry, 1, (size_t)w * h, rec);
		fwrite(rcb, 1, (size_t)w * h / 4, rec);
		fwrite(rcr, 1, (size_t)w * h / 4, rec);
		uint64_t vt = (uint64_t)(i + 1) * SIECAMERA_MP4_VIDEO_TIMESCALE / fps;
		while (a && ai + 7 <= an && at * SIECAMERA_MP4_VIDEO_TIMESCALE < vt * c.sample_rate) {
			size_t len = (size_t)(a[ai + 3] & 3) << 11 | (size_t)a[ai + 4] << 3 | a[ai + 5] >> 5;
			size_t head = (a[ai + 1] & 1) ? 7 : 9;
			assert(len > head && ai + len <= an);
			assert(!siecamera_mp4_audio(&m, a + ai + head, len - head, 1024));
			at += 1024;
			ai += len;
		}
	}
	assert(!siecamera_mp4_flush(&m));
	fclose(mp4);
	fclose(rec);
	fclose(in);
	printf("m4venc: %u frames, %u key, %zu bytes (%.0f kbit/s), macroblocks %u intra %u inter %u "
	       "skipped, %.2f ms a frame (worst %.2f)\n",
	        frames, keys, total, total * 8.0 * fps / frames / 1000, intra, inter, skipped,
	        ms / frames, worst);
	free(yuv);
	free(f2);
	free(vop);
	free(work);
	free(buf);
	free(a);
	return 0;
}
