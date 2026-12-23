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
	/* The CIF's FRAME and ERR interrupts at the interrupt controller, whose handler calls
	   siecamera_stream_isr; NULL without interrupts (no streams). */
	void (*irq)(void *ctx, bool on);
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

/* The stock's preview and still rows for a 1280 x 1024 sensor: 1280x1024, 640x480, 320x240,
   and its recording row, 176x144 (row 6 of the stock's table), which the CIF writes in format 4:
   three planes, W x H and two of W x H / 4, the order of the samples in them unchecked. It is
   captured only raw (siecamera_capture, a dump). */
#define SIECAMERA_MODES 4
extern const struct siecamera_mode siecamera_modes[SIECAMERA_MODES];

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
	uint8_t *pending; /* the buffer of the frame started and not yet waited for */
	size_t pending_size;
	uint64_t pending_us;
	struct siecamera_stream *stream; /* while one runs */
	bool video;                      /* the video timing is on (siecamera_video_timing) */
	bool timing_mixed;               /* a switch failed partway: saved still holds the stock's */
	uint16_t saved[8];               /* the stock's timing registers it replaced */
	uint32_t frame_us;               /* the sensor's frame period the registers give, 0: unknown */
};

/* A stream: one frame after another into three buffers, each restarted from the FRAME interrupt
   in the vertical blanking, so the sensor's every frame can be taken while the caller reads
   another (the bsp's CIF tests: a buffer set after FRAME takes the next frame). Indices are
   -1 for none; the interrupt handler and the reader share them under the port's lock. */
#define SIECAMERA_STREAM_BUFFERS 3
struct siecamera_stream {
	struct siecamera_geometry g;
	uint8_t *buf[SIECAMERA_STREAM_BUFFERS];
	size_t size;
	volatile int writing, ready, held;
	volatile int error;
	volatile uint64_t ready_us; /* when the ready frame ended */
	volatile uint32_t frames, missed;
	volatile uint64_t first_us;    /* when the first frame ended */
	volatile uint32_t shortest_us; /* the shortest time between two frames: the sensor's period */
};

/* Powers up for probing, probes the candidates in order, powers down. Keeps what it found; a
   second call returns at once. -ENODEV when none answers. */
int siecamera_detect(struct siecamera *c);
/* Power, master clock and the sensor's startup tables, in the stock's order. After a stall the
   CIF is drained again with the sensor clocking: -EBUSY if it still would not stop (each call
   tries again), else the stall is over and the buffer it was writing is the caller's again. */
int siecamera_power_up(struct siecamera *c);
/* The stream or pending frame stopped and the CIF drained while the sensor still clocks, then
   clock and supply off and the CIF released. -ETIMEDOUT if it would not stop: then the buffer
   it was writing must stay allocated until a power up ends the stall (stalled). */
int siecamera_power_down(struct siecamera *c);
/*
 * One frame into buf (siecamera_frame_bytes(g), cache-line aligned, DMA reachable), the stock's
 * single-frame path, in format 2 or (for raw dumps) format 4, with the stock's three plane
 * addresses. abort, if not NULL, is polled: -ECANCELED. -EIO for a CIF error,
 * -ETIMEDOUT when no frame came within a second.
 */
int siecamera_capture(struct siecamera *c, const struct siecamera_geometry *g, uint8_t *buf,
        const volatile bool *abort);
/* The same in two halves, so the caller can use the previous frame while the CIF writes the
   next: start programs the CIF and returns at once (-EINVAL while a frame is pending), wait
   ends the frame started (as siecamera_capture, whose results it returns; -EINVAL with none
   pending). cancel stops a pending frame (-ETIMEDOUT and stalled if the CIF would not stop: the
   buffer must stay allocated); power down cancels one too. One frame is pending at most. */
int siecamera_capture_start(struct siecamera *c, const struct siecamera_geometry *g, uint8_t *buf);
int siecamera_capture_wait(struct siecamera *c, const volatile bool *abort);
int siecamera_capture_cancel(struct siecamera *c);
/* Starts s on g's mode with three buffers (each siecamera_frame_bytes(g), as for capture):
   -ENOTSUP without the port's irq. A pending single frame is cancelled first. */
int siecamera_stream_start(struct siecamera *c, struct siecamera_stream *s,
        const struct siecamera_geometry *g, uint8_t *const buf[SIECAMERA_STREAM_BUFFERS]);
/* The newest frame not taken yet (waiting for one, abort polled; -ETIMEDOUT after a second
   without one, -EIO after a CIF error), and when it ended (time_us). The frame taken before is
   given back to the CIF; this one stays the caller's until the next take or the stop. */
int siecamera_stream_take(
        struct siecamera *c, const volatile bool *abort, uint8_t **frame, uint64_t *ended_us);
/* Stops the stream and drains the CIF (-ETIMEDOUT and stalled if it would not stop). Stills,
   power down and a new start stop it first. */
int siecamera_stream_stop(struct siecamera *c);
/* The CIF's FRAME or ERR interrupt. */
void siecamera_stream_isr(struct siecamera *c);
/*
 * The sensor's timing for video (doc/sensors.md), on or back to the stock's for stills. The
 * stock's tables run the sensors below their datasheets' SXGA rate (OV9650/OV9655: 320 dummy
 * pixels a line, 12.4 frames/s; MT9M111: 69 ms a frame); on, they read out at least 15 frames/s
 * at the same size and field of view: the OmniVision sensors without dummy pixels (and in night
 * mode, which may halve the rate in the dark), the MT9M111 with the least horizontal and less
 * vertical blanking. The exposure, in rows, is rescaled both ways so it keeps its time, and so
 * is the flicker filter's step. Returns 1 when the timing changed (the next frame may be mixed:
 * skip it), 0 when it already was so, or an I2C error: the next call in either direction then
 * writes every register again (the exposure is left to the sensor's AEC). Power up starts with
 * the stock's.
 */
int siecamera_video_timing(struct siecamera *c, bool on);

/* --- Frames --------------------------------------------------------------------------------- */

/*
 * A frame as the CIF writes it in format 2 (doc/format.md): per pair of rows, the first row's
 * luma, then for every 16 pixels of the second row their 16 luma samples followed by their 8
 * samples of each chroma plane. width is a multiple of 16.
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

/* A frame's whole height at another shape, centred and scaled to width x height by the nearest
   sample (a 320x240 preview to 176x144: its centre 293x240 at 3/5), read straight from format 2
   through per-column offsets: no unpacking. width is even and at most
   SIECAMERA_SCALE_MAX_WIDTH, at most the frame's. */
#define SIECAMERA_SCALE_MAX_WIDTH 320
struct siecamera_scale {
	struct siecamera_frame frame;
	uint16_t width, height;
	uint16_t luma0[SIECAMERA_SCALE_MAX_WIDTH], luma1[SIECAMERA_SCALE_MAX_WIDTH];
	uint16_t chroma[SIECAMERA_SCALE_MAX_WIDTH / 2]; /* the first plane's; the second's is +8 */
};
int siecamera_scale_init(struct siecamera_scale *s, const struct siecamera_frame *f, unsigned width,
        unsigned height);
void siecamera_scale_pair(const struct siecamera_scale *s, unsigned p, uint8_t *y0, uint8_t *y1,
        uint8_t *cb, uint8_t *cr);

/* One row to 24-bit BGR, full-range BT.601 as JFIF (the stock sets the sensors to full range,
   doc/format.md); cb and cr have width/2 samples. */
void siecamera_bgr_row(
        const uint8_t *y, const uint8_t *cb, const uint8_t *cr, unsigned width, uint8_t *bgr);

/* --- Raw dumps ------------------------------------------------------------------------------ */

#define SIECAMERA_DUMP_MAGIC      "SCAMRAW1"
#define SIECAMERA_DUMP_CIF_WORDS  44 /* +0x00 .. +0xAC */
#define SIECAMERA_DUMP_SENSOR_MAX 32
#define SIECAMERA_DUMP_HEADER_MAX \
	(28 + 4 * SIECAMERA_DUMP_CIF_WORDS + 4 + 4 * SIECAMERA_DUMP_SENSOR_MAX)

/* The header of a raw dump (doc/format.md) of a frame just captured with g: the CIF's
   registers and the sensor's identity and format registers, read now. Returns its length. */
size_t siecamera_dump_header(struct siecamera *c, const struct siecamera_geometry *g, uint8_t *out);
