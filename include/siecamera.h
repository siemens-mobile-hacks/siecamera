/* SPDX-License-Identifier: MIT */
/*
 * siecamera: the PMB8876 camera interface (CIF) of the Siemens EL71 and E71 and their sensors,
 * driven the way the stock firmware drives them (doc/stock.md), and what the CIF writes turned
 * into pictures (doc/format.md). The phone's side (registers, pins, clock, bus, memory, time) is
 * a port the caller supplies.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SIECAMERA_CIF_ID 0xf052c012u

/* --- Port ----------------------------------------------------------------------------------- */

enum siecamera_log {
	SIECAMERA_LOG_ERR,
	SIECAMERA_LOG_WARN,
	SIECAMERA_LOG_INFO
};

struct siecamera_port {
	void *ctx;
	/* CIF registers by offset from the block's base (0xF7000000 on the PMB8876). */
	uint32_t (*read)(void *ctx, unsigned offset);
	void (*write)(void *ctx, unsigned offset, uint32_t value);
	/* The CIF's 14 pins: acquire in the stock's configuration (keeping the old one), or give
	   back what acquire found. */
	void (*pins)(void *ctx, bool acquire);
	/* The sensor's supply gate. */
	void (*supply)(void *ctx, bool on);
	/* The sensor's master clock at hz; 0 stops it. */
	void (*mclk)(void *ctx, uint32_t hz);
	/* One whole transaction on the sensor bus: 7-bit address, 8-bit subaddress, n data bytes. */
	int (*i2c)(void *ctx, uint8_t addr, uint8_t reg, bool read, uint8_t *data, size_t n);
	/* Keeps the CIF's interrupt handler out between lock and unlock. */
	unsigned long (*lock)(void *ctx);
	void (*unlock)(void *ctx, unsigned long state);
	/* After the stock's write to the CIF's interrupt mask: its read of the interrupt
	   controller's current ID (may be NULL). */
	void (*irq_sync)(void *ctx);
	/* Before the CIF writes memory: clean, then invalidate. After: invalidate. */
	void (*clean)(void *ctx, const void *p, size_t n);
	void (*invalidate)(void *ctx, void *p, size_t n);
	/* The bus address the CIF writes to for p. */
	uint32_t (*dma_address)(void *ctx, const void *p);
	uint64_t (*time_us)(void *ctx);
	void (*sleep_ms)(void *ctx, uint32_t ms);
	void (*log)(void *ctx, enum siecamera_log level, const char *fmt, ...)
	        __attribute__((format(__printf__, 3, 4)));
};

/* --- Sensors -------------------------------------------------------------------------------- */

/*
 * A sensor's startup: count-prefixed tables in the stock's order, read from the user's own
 * stock image (no sensor data is part of this library). OmniVision entries are reg,value with
 * FF,n sleeping n stock ticks; Micron entries are reg,page,lo,hi with FF,FF,lo,hi sleeping the
 * LE16 tick count. tables names the stock's table numbers, for the log.
 */
struct siecamera_script {
	uint8_t id; /* the stock's sensor id: 8 OV9655, 9 OV9650, 10 MT9M111 (AU70C module) */
	const uint8_t *data;
	size_t size;
	const uint8_t *tables;
	uint8_t table_count;
};

struct siecamera_sensor {
	uint8_t id;
	const char *name;
	uint8_t address;  /* 7-bit */
	uint32_t mclk_hz; /* the session's master clock (probing is always at 12 MHz) */
	uint16_t width, height;
	bool cr_first; /* the stock's register setup sends Cr before Cb */
};

/* NULL for an unknown id. */
const struct siecamera_sensor *siecamera_sensor(uint8_t id);

/* --- Geometry ------------------------------------------------------------------------------- */

/* A row of the stock driver's geometry table: the output it is for and the sensor crop. */
struct siecamera_mode {
	uint16_t width, height;
	uint16_t crop_x, crop_y, crop_w, crop_h;
};

/* The stock's preview and still rows for a 1280 x 1024 sensor: 1280x1024, 640x480, 320x240. */
extern const struct siecamera_mode siecamera_modes[3];

/* What the CIF is programmed with, after the stock's normalization. */
struct siecamera_geometry {
	uint16_t crop_x, crop_y, crop_w, crop_h;
	uint16_t width, height; /* what the CIF writes */
	bool reduced;           /* the CIF scales down (+0x20 bit 4) */
	uint8_t format;         /* +0x20 bits 7:5 */
	uint32_t scale_x, scale_y;
};

/* The stock's normalization of a request (format 4) for a sensor_w x sensor_h sensor. */
void siecamera_geometry(const struct siecamera_mode *mode, uint16_t sensor_w, uint16_t sensor_h,
        struct siecamera_geometry *g);
/* Bytes the CIF writes for g: width x height x 3/2. */
size_t siecamera_frame_bytes(const struct siecamera_geometry *g);

/* --- Session -------------------------------------------------------------------------------- */

struct siecamera {
	const struct siecamera_port *port;
	const struct siecamera_script *candidates; /* the stock's probe order, ending with id 0 */
	const struct siecamera_script *script;     /* the sensor found, after siecamera_detect */
	const struct siecamera_sensor *sensor;
	bool powered, stalled;
	struct siecamera_geometry last; /* the geometry last logged */
	uint32_t frames;
};

/* Powers up for probing, probes the candidates in order, powers down. Keeps what it found; a
   second call returns at once. -ENODEV when none answers. */
int siecamera_detect(struct siecamera *c);
/* Power, master clock and the sensor's startup tables, in the stock's order. */
int siecamera_power_up(struct siecamera *c);
/* Clock and supply off, the CIF drained and released. -ETIMEDOUT if it would not stop: then
   the buffer it was writing must stay allocated and the camera stays unusable (stalled). */
int siecamera_power_down(struct siecamera *c);
/*
 * One frame into buf (siecamera_frame_bytes(g), cache-line aligned, DMA reachable), the stock's
 * single-frame path. abort, if not NULL, is polled: -ECANCELED. -EIO for a CIF error,
 * -ETIMEDOUT when no frame came within a second.
 */
int siecamera_capture(struct siecamera *c, const struct siecamera_geometry *g, uint8_t *buf,
        const volatile bool *abort);

/* --- Frames --------------------------------------------------------------------------------- */

/*
 * A frame as the CIF writes it in format 2 (doc/format.md): per pair of rows, the first row's
 * luma, then the second row's luma in 16-byte bursts each followed by 16 bytes of chroma,
 * alternating between the two chroma planes. width is a multiple of 32.
 */
struct siecamera_frame {
	const uint8_t *data;
	uint16_t width, height;
	bool cr_first;
};

/* Row pair p (rows 2p and 2p+1): both luma rows and the pair's chroma (width/2 each). */
void siecamera_frame_pair(const struct siecamera_frame *f, unsigned p, uint8_t *y0, uint8_t *y1,
        uint8_t *cb, uint8_t *cr);

/* A picture cut from a frame: optionally halved (2x2 average), then cropped at (x, y), both
   even, in the halved frame's coordinates. width and height are even. */
struct siecamera_image {
	struct siecamera_frame frame;
	bool half;
	uint16_t x, y, width, height;
};

#define SIECAMERA_IMAGE_WORK(frame_width) (6u * (frame_width))
void siecamera_image_pair(const struct siecamera_image *im, unsigned p, uint8_t *y0, uint8_t *y1,
        uint8_t *cb, uint8_t *cr, uint8_t *work);

/* One row to 24-bit BGR, full-range BT.601 as JFIF (the stock sets the sensors to full range,
   doc/format.md); cb and cr have width/2 samples. */
void siecamera_bgr_row(
        const uint8_t *y, const uint8_t *cb, const uint8_t *cr, unsigned width, uint8_t *bgr);

/* --- JPEG ----------------------------------------------------------------------------------- */

typedef int (*siecamera_write_fn)(void *ctx, const void *data, size_t n);

/* Work memory for siecamera_jpeg: the encoder's state and one 16-row strip. */
size_t siecamera_jpeg_work(const struct siecamera_image *im);
/* A baseline JFIF, 4:2:0, quality 1..100 (the IJG scale of the standard's tables), written
   through write in pieces of at most 1 KiB. The first error of write is returned. */
int siecamera_jpeg(const struct siecamera_image *im, unsigned quality, siecamera_write_fn write,
        void *ctx, void *work);

/* --- BMP ------------------------------------------------------------------------------------ */

#define SIECAMERA_BMP_HEADER 54

/* Work memory for siecamera_bmp: two rows of BGR and one row pair's samples. */
size_t siecamera_bmp_work(const struct siecamera_image *im);
/* The file's length. */
size_t siecamera_bmp_size(const struct siecamera_image *im);
/* A 24-bit bottom-up BMP (BITMAPINFOHEADER, rows padded to 4 bytes), written through write: the
   header, then two rows at a time from the bottom. The first error of write is returned. */
int siecamera_bmp(
        const struct siecamera_image *im, siecamera_write_fn write, void *ctx, void *work);

/* --- MPEG-4 Part 2 video ------------------------------------------------------------------- */

#define SIECAMERA_M4V_CONFIG_MAX      32
#define SIECAMERA_M4V_TIME_RESOLUTION 1000 /* vop_time_increment units a second */

struct siecamera_m4v_stats {
	uint16_t intra, inter, skipped; /* macroblocks */
	uint32_t bytes;
	uint8_t qp;
	bool key;
};

/* Work memory of an encoder for width x height pictures (multiples of 16) taken from frames
   frame_width wide: the state, two pictures (the reference and the one being coded) and one
   macroblock row of the source; 2 x 115200 + about 20 KiB at 320 x 240. */
size_t siecamera_m4v_work(unsigned width, unsigned height, unsigned frame_width);
int siecamera_m4v_init(void *work, unsigned width, unsigned height, unsigned frame_width);
/* The visual object sequence, visual object and video object layer headers (Simple Profile @
   Level 3, H.263 quantisation, no resync markers): the MP4's decoder configuration. Returns the
   length, at most SIECAMERA_M4V_CONFIG_MAX. */
size_t siecamera_m4v_config(void *work, uint8_t *out);
/*
 * Codes im (the encoder's size) as one VOP into out: an I-VOP when key or before the first, else
 * a P-VOP predicted from the last VOP coded. qp 1..31; time_ms is the picture's time (only its
 * second and millisecond go into the VOP). Returns the length, or -ENOSPC when it doesn't fit
 * in cap: the reference is unchanged then, so the picture can be coded again (with a larger qp
 * or as a key frame).
 */
long siecamera_m4v_vop(void *work, const struct siecamera_image *im, uint32_t time_ms, bool key,
        unsigned qp, uint8_t *out, size_t cap, struct siecamera_m4v_stats *stats);
/* The last VOP as the decoder reconstructs it: planar Y, Cb and Cr (for tests). */
void siecamera_m4v_reference(void *work, uint8_t **y, uint8_t **cb, uint8_t **cr);

/* --- Fragmented MP4 ------------------------------------------------------------------------- */

#define SIECAMERA_MP4_VIDEO_TIMESCALE  90000
#define SIECAMERA_MP4_FRAGMENT_SAMPLES 64
#define SIECAMERA_MP4_HEADER_MAX       2048

struct siecamera_mp4_config {
	uint16_t width, height, fps;
	uint32_t video_bitrate;      /* bits a second, for esds */
	const uint8_t *video_config; /* MPEG-4 Part 2: VOS, VO and VOL headers (at most 64 bytes) */
	size_t video_config_len;
	bool audio; /* an AAC track */
	uint32_t sample_rate, audio_bitrate;
	uint16_t channels;
	const uint8_t *audio_config; /* AudioSpecificConfig (at most 16 bytes) */
	size_t audio_config_len;
};

struct siecamera_mp4_sample {
	uint32_t size, duration;
	bool key;
};

struct siecamera_mp4 {
	struct siecamera_mp4_config config;
	siecamera_write_fn write;
	void *ctx;
	uint8_t *buf;
	size_t cap, audio_cap, used, bytes[2];
	unsigned count[2];
	uint32_t sequence;
	uint64_t decode_time[2], written;
	bool written_key;
	struct siecamera_mp4_sample samples[2][SIECAMERA_MP4_FRAGMENT_SAMPLES];
};

/* Writes ftyp and moov. buf (cap bytes, at least SIECAMERA_MP4_HEADER_MAX + 4096) holds one
   fragment: the video's samples, an eighth of it the sound's. */
int siecamera_mp4_begin(struct siecamera_mp4 *m, const struct siecamera_mp4_config *c,
        siecamera_write_fn write, void *ctx, uint8_t *buf, size_t cap);
/* A video sample (one VOP); duration in SIECAMERA_MP4_VIDEO_TIMESCALE units. A key frame starts a
   new fragment; the first sample must be one. */
int siecamera_mp4_video(
        struct siecamera_mp4 *m, const void *data, size_t n, uint32_t duration, bool key);
/* A sound sample (one raw AAC frame); duration in samples. */
int siecamera_mp4_audio(struct siecamera_mp4 *m, const void *data, size_t n, uint32_t duration);
/* Writes the samples held as one moof + mdat (also at the end of a recording). */
int siecamera_mp4_flush(struct siecamera_mp4 *m);

/* --- Raw dumps ------------------------------------------------------------------------------ */

#define SIECAMERA_DUMP_MAGIC      "SCAMRAW1"
#define SIECAMERA_DUMP_CIF_WORDS  44 /* +0x00 .. +0xAC */
#define SIECAMERA_DUMP_SENSOR_MAX 32
#define SIECAMERA_DUMP_HEADER_MAX \
	(28 + 4 * SIECAMERA_DUMP_CIF_WORDS + 4 + 4 * SIECAMERA_DUMP_SENSOR_MAX)

/* The header of a raw dump (doc/format.md) of a frame just captured with g: the CIF's
   registers and the sensor's identity and format registers, read now. Returns its length. */
size_t siecamera_dump_header(struct siecamera *c, const struct siecamera_geometry *g, uint8_t *out);
