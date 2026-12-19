/* SPDX-License-Identifier: MIT */
/*
 * A fragmented MP4 (ISO/IEC 14496-12) writer for recordings: ftyp and a moov with empty sample
 * tables and mvex first, then one moof + mdat per fragment, each starting at a key frame. A file
 * cut short by a power cut or a full card keeps every fragment written before the cut.
 */
#include <errno.h>
#include <string.h>
#include "siecamera.h"

struct box {
	uint8_t *p;
	size_t at;
};

static void put8(struct box *b, uint32_t v) {
	b->p[b->at++] = (uint8_t)v;
}
static void put16(struct box *b, uint32_t v) {
	put8(b, v >> 8);
	put8(b, v);
}
static void put32(struct box *b, uint32_t v) {
	put16(b, v >> 16);
	put16(b, v);
}
static void put64(struct box *b, uint64_t v) {
	put32(b, (uint32_t)(v >> 32));
	put32(b, (uint32_t)v);
}
static void putn(struct box *b, const void *d, size_t n) {
	memcpy(b->p + b->at, d, n);
	b->at += n;
}
static void zeros(struct box *b, size_t n) {
	memset(b->p + b->at, 0, n);
	b->at += n;
}

/* Opens a box; close() writes its size. */
static size_t open_box(struct box *b, const char *type) {
	size_t start = b->at;
	put32(b, 0);
	putn(b, type, 4);
	return start;
}
static size_t open_full(struct box *b, const char *type, uint32_t version_flags) {
	size_t start = open_box(b, type);
	put32(b, version_flags);
	return start;
}
static void close_box(struct box *b, size_t start) {
	size_t n = b->at - start;
	b->p[start] = (uint8_t)(n >> 24);
	b->p[start + 1] = (uint8_t)(n >> 16);
	b->p[start + 2] = (uint8_t)(n >> 8);
	b->p[start + 3] = (uint8_t)n;
}

static void matrix(struct box *b) {
	static const uint32_t m[9] = {0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000};
	for (unsigned i = 0; i < 9; i++)
		put32(b, m[i]);
}

/* An MPEG-4 descriptor's tag and size (one byte for sizes under 128). */
static void descr(struct box *b, uint8_t tag, size_t n) {
	put8(b, tag);
	put8(b, (uint32_t)n);
}

/* esds: ES_Descriptor > DecoderConfigDescriptor (object type, stream type) > the codec's
   config, then SLConfigDescriptor. */
static void esds(struct box *b, uint8_t object, uint8_t stream, uint32_t bitrate,
        const uint8_t *dsi, size_t dsi_len) {
	size_t e = open_full(b, "esds", 0);
	descr(b, 3, 3 + 2 + 13 + 2 + dsi_len + 3);
	put16(b, 0);
	put8(b, 0);
	descr(b, 4, 13 + 2 + dsi_len);
	put8(b, object);
	put8(b, (uint32_t)stream << 2 | 1);
	put8(b, 0);
	put16(b, 0);
	put32(b, bitrate);
	put32(b, bitrate);
	descr(b, 5, dsi_len);
	putn(b, dsi, dsi_len);
	descr(b, 6, 1);
	put8(b, 2);
	close_box(b, e);
}

static void track(struct box *b, const struct siecamera_mp4_config *c, bool video) {
	size_t trak = open_box(b, "trak");
	size_t t = open_full(b, "tkhd", 3); /* enabled, in movie */
	put32(b, 0);
	put32(b, 0);
	put32(b, video ? 1 : 2);
	put32(b, 0);
	put32(b, 0);
	zeros(b, 8);
	put16(b, 0);
	put16(b, 0);
	put16(b, video ? 0 : 0x100);
	put16(b, 0);
	matrix(b);
	put32(b, video ? (uint32_t)c->width << 16 : 0);
	put32(b, video ? (uint32_t)c->height << 16 : 0);
	close_box(b, t);

	size_t mdia = open_box(b, "mdia");
	t = open_full(b, "mdhd", 0);
	put32(b, 0);
	put32(b, 0);
	put32(b, video ? SIECAMERA_MP4_VIDEO_TIMESCALE : c->sample_rate);
	put32(b, 0);
	put16(b, 0x55c4); /* "und" */
	put16(b, 0);
	close_box(b, t);
	t = open_full(b, "hdlr", 0);
	put32(b, 0);
	putn(b, video ? "vide" : "soun", 4);
	zeros(b, 12);
	putn(b, video ? "Video" : "Sound", 6);
	close_box(b, t);

	size_t minf = open_box(b, "minf");
	if (video) {
		t = open_full(b, "vmhd", 1);
		zeros(b, 8);
	} else {
		t = open_full(b, "smhd", 0);
		zeros(b, 4);
	}
	close_box(b, t);
	size_t dinf = open_box(b, "dinf");
	t = open_full(b, "dref", 0);
	put32(b, 1);
	size_t u = open_full(b, "url ", 1);
	close_box(b, u);
	close_box(b, t);
	close_box(b, dinf);

	size_t stbl = open_box(b, "stbl");
	t = open_full(b, "stsd", 0);
	put32(b, 1);
	if (video) {
		size_t e = open_box(b, "mp4v");
		zeros(b, 6);
		put16(b, 1);
		zeros(b, 16);
		put16(b, c->width);
		put16(b, c->height);
		put32(b, 0x480000);
		put32(b, 0x480000);
		put32(b, 0);
		put16(b, 1);
		zeros(b, 32);
		put16(b, 24);
		put16(b, 0xffff);
		esds(b, 0x20, 4, c->video_bitrate, c->video_config, c->video_config_len);
		close_box(b, e);
	} else {
		size_t e = open_box(b, "mp4a");
		zeros(b, 6);
		put16(b, 1);
		zeros(b, 8);
		put16(b, c->channels);
		put16(b, 16);
		put32(b, 0);
		put32(b, c->sample_rate << 16);
		esds(b, 0x40, 5, c->audio_bitrate, c->audio_config, c->audio_config_len);
		close_box(b, e);
	}
	close_box(b, t);
	static const char *const empty[] = {"stts", "stsc", "stco"};
	for (unsigned i = 0; i < 3; i++) {
		t = open_full(b, empty[i], 0);
		put32(b, 0);
		close_box(b, t);
	}
	t = open_full(b, "stsz", 0);
	put32(b, 0);
	put32(b, 0);
	close_box(b, t);
	close_box(b, stbl);
	close_box(b, minf);
	close_box(b, mdia);
	close_box(b, trak);
}

int siecamera_mp4_begin(struct siecamera_mp4 *m, const struct siecamera_mp4_config *c,
        siecamera_write_fn write, void *ctx, uint8_t *buf, size_t cap) {
	if (!c->width || !c->height || !c->fps || c->video_config_len > 64 ||
	        (c->audio && (!c->sample_rate || !c->channels || c->audio_config_len > 16)) ||
	        cap < SIECAMERA_MP4_HEADER_MAX + 4096)
		return -EINVAL;
	memset(m, 0, sizeof(*m));
	m->config = *c;
	m->write = write;
	m->ctx = ctx;
	m->buf = buf;
	m->cap = cap;
	m->audio_cap = c->audio ? (cap - SIECAMERA_MP4_HEADER_MAX) / 8 : 0;
	struct box b = {buf, 0};
	size_t t = open_box(&b, "ftyp");
	putn(&b, "iso5", 4);
	put32(&b, 0);
	putn(&b, "iso5iso6mp41", 12);
	close_box(&b, t);
	size_t moov = open_box(&b, "moov");
	t = open_full(&b, "mvhd", 0);
	put32(&b, 0);
	put32(&b, 0);
	put32(&b, 1000);
	put32(&b, 0);
	put32(&b, 0x10000);
	put16(&b, 0x100);
	zeros(&b, 10);
	matrix(&b);
	zeros(&b, 24);
	put32(&b, c->audio ? 3 : 2);
	close_box(&b, t);
	track(&b, c, true);
	if (c->audio)
		track(&b, c, false);
	size_t mvex = open_box(&b, "mvex");
	for (uint32_t id = 1; id <= (c->audio ? 2u : 1u); id++) {
		t = open_full(&b, "trex", 0);
		put32(&b, id);
		put32(&b, 1);
		put32(&b, 0);
		put32(&b, 0);
		put32(&b, 0);
		close_box(&b, t);
	}
	close_box(&b, mvex);
	close_box(&b, moov);
	return write(ctx, buf, b.at);
}

/* moof's size for the samples held. */
static size_t moof_size(const struct siecamera_mp4 *m) {
	size_t n = 8 + 16;
	for (unsigned k = 0; k < 2; k++)
		if (m->count[k])
			n += 8 + 16 + 20 + 20 + 12 * m->count[k];
	return n;
}

static int put_traf(struct siecamera_mp4 *m, struct box *b, unsigned k, size_t data_offset) {
	size_t traf = open_box(b, "traf");
	size_t t = open_full(b, "tfhd", 0x020000); /* default-base-is-moof */
	put32(b, k + 1);
	close_box(b, t);
	t = open_full(b, "tfdt", 0x01000000);
	put64(b, m->decode_time[k]);
	close_box(b, t);
	t = open_full(b, "trun", 0x701); /* data offset, duration, size, flags */
	put32(b, m->count[k]);
	put32(b, (uint32_t)data_offset);
	for (unsigned i = 0; i < m->count[k]; i++) {
		const struct siecamera_mp4_sample *s = &m->samples[k][i];
		put32(b, s->duration);
		put32(b, s->size);
		/* sample_depends_on 2 and not a sync sample, unless a key frame */
		put32(b, s->key ? 0x02000000 : 0x01010000);
		m->decode_time[k] += s->duration;
	}
	close_box(b, t);
	close_box(b, traf);
	return 0;
}

int siecamera_mp4_flush(struct siecamera_mp4 *m) {
	if (!m->count[0] && !m->count[1])
		return 0;
	/* The header goes in front of the data held in buf, which starts at SIECAMERA_MP4_HEADER_MAX.
	 */
	size_t moof = moof_size(m), data = m->used;
	if (moof + 8 > SIECAMERA_MP4_HEADER_MAX)
		return -E2BIG;
	struct box b = {m->buf + SIECAMERA_MP4_HEADER_MAX - moof - 8, 0};
	size_t box = open_box(&b, "moof");
	size_t t = open_full(&b, "mfhd", 0);
	put32(&b, ++m->sequence);
	close_box(&b, t);
	size_t offset = moof + 8;
	for (unsigned k = 0; k < 2; k++) {
		if (!m->count[k])
			continue;
		put_traf(m, &b, k, offset);
		offset += m->bytes[k];
	}
	close_box(&b, box);
	put32(&b, (uint32_t)(8 + data));
	putn(&b, "mdat", 4);
	/* The video's data follows the header in buf; the sound's has an area of its own. */
	int ret = m->write(m->ctx, b.p, b.at + m->bytes[0]);
	if (!ret && m->bytes[1])
		ret = m->write(m->ctx, m->buf + m->cap - m->audio_cap, m->bytes[1]);
	m->written += b.at + data;
	m->count[0] = m->count[1] = 0;
	m->bytes[0] = m->bytes[1] = 0;
	m->used = 0;
	return ret;
}

/* Video data follows SIECAMERA_MP4_HEADER_MAX; the sound's area is the last audio_cap bytes. */
static int add(struct siecamera_mp4 *m, unsigned k, const void *data, size_t n, uint32_t duration,
        bool key) {
	if (k == 0 && key && m->count[0]) {
		int ret = siecamera_mp4_flush(m);
		if (ret)
			return ret;
	}
	size_t room = k ? m->audio_cap : m->cap - SIECAMERA_MP4_HEADER_MAX - m->audio_cap;
	if (m->bytes[k] + n > room || m->count[k] == SIECAMERA_MP4_FRAGMENT_SAMPLES) {
		int ret = siecamera_mp4_flush(m);
		if (ret)
			return ret;
		if (n > room)
			return -E2BIG;
	}
	uint8_t *area = k ? m->buf + m->cap - m->audio_cap : m->buf + SIECAMERA_MP4_HEADER_MAX;
	memcpy(area + m->bytes[k], data, n);
	struct siecamera_mp4_sample *s = &m->samples[k][m->count[k]++];
	s->size = (uint32_t)n;
	s->duration = duration;
	s->key = key;
	m->bytes[k] += n;
	m->used += n;
	return 0;
}

int siecamera_mp4_video(
        struct siecamera_mp4 *m, const void *data, size_t n, uint32_t duration, bool key) {
	if (!m->count[0] && !m->written_key && !key)
		return -EINVAL;
	m->written_key = true;
	return add(m, 0, data, n, duration, key);
}

int siecamera_mp4_audio(struct siecamera_mp4 *m, const void *data, size_t n, uint32_t duration) {
	if (!m->config.audio)
		return -EINVAL;
	return add(m, 1, data, n, duration, true);
}
