# siecamera

The camera of the Siemens EL71 and E71: the PMB8876 camera interface (CIF) and the stock's three
sensors (OV9650, OV9655, and the MT9M111 in the SEMCO AU70C module), driven the way the stock
firmware drives them, and what the CIF writes read back as pictures: planar 4:2:0 row pairs and
preview rows in BGR. siecamera is the driver only. Encoders (JPEG, BMP, video) and containers are
the caller's, fed from `siecamera_image_pair`. The main user is the FW89 firmware.

- C17, MIT. The API is in `include/siecamera.h`.
- No operating system, no allocation, no static state. The caller supplies the hardware as a
  port (`struct siecamera_port`: CIF registers, pins, supply, master clock, sensor bus, cache,
  DMA addresses, interrupts, time, log) and all memory, including the frame buffers.
- No stock code or data. The sensors' startup tables come from the user's own stock image.

| Document | Covers |
|---|---|
| [doc/format.md](doc/format.md) | what the CIF writes, colour range, raw dump format |
| [doc/stock.md](doc/stock.md) | the stock sequences siecamera follows, with their addresses |
| [doc/sensors.md](doc/sensors.md) | the sensors' frame timing for video |

## Pieces

- **Session.** `siecamera_detect` probes the candidates in the stock's order and keeps the sensor
  found. `siecamera_power_up` applies its startup tables. `siecamera_power_down` stops and drains
  the CIF while the sensor still clocks, then releases. A CIF that will not stop leaves the
  session stalled, **with the buffer still owned by the hardware**, until a later power up drains
  it with the sensor clocking again.
- **Single frames.** `siecamera_capture` takes one frame the stock's single-frame way. It also comes
  in halves (`siecamera_capture_start`, `_wait`, `_cancel`), so one frame can be read while the next
  is written.
- **Streams.** `siecamera_stream_*` takes the sensor's every frame into three buffers. The CIF is
  restarted from its FRAME interrupt: the handler calls `siecamera_stream_isr`, and the port's `irq`
  switches the interrupts.
- **Video timing.** `siecamera_video_timing` switches the sensor between the stock's timing (stills)
  and its datasheet's SXGA rate for video: at least 15 frames/s, less in the dark
  ([doc/sensors.md](doc/sensors.md)).
- **Geometry.** `siecamera_geometry` is the stock's normalization of a request into crop, scaling
  and format. `siecamera_modes` are the stock's rows: 1280x1024, 640x480 (which the CIF writes
  unscaled, as 1280x960), 320x240, and the recording row 176x144, which is in format 4 and can only
  be captured raw.
- **Frames.** The CIF's format 2 multiplexes 4:2:0 by row pairs ([doc/format.md](doc/format.md)).
  `siecamera_frame_pair` splits a row pair into planes. `siecamera_image_pair` also halves and
  crops. `siecamera_scale_pair` reads a frame's whole height at another shape, scaled by the
  nearest sample straight from format 2. `siecamera_bgr_row` converts a row (full-range BT.601).
- **Raw dumps.** `siecamera_dump_header` records the CIF's registers and the sensor's format
  registers, to be stored in front of a frame.

## Building and testing

```
cmake -S . -B build && cmake --build build && ctest --test-dir build
```

- `siecamera` runs the stock sequences against a fake port (with sanitizers). It checks the frame
  layout, halving, cropping, scaling, streams, stall recovery and the video timing's registers.
- `siecamera.raw_tool` checks the renderer and the picture recovery below. It needs Python with
  numpy and is skipped without numpy.

## The tool

`tools/siecamera_raw.py` (numpy) shows a raw dump's registers and renders a frame under every
plausible pixel format, one PNG each.

```
tools/siecamera_raw.py info DUMP
tools/siecamera_raw.py render DUMP --out DIR
tools/siecamera_raw.py render FRAME.raw --width 320 --out DIR     # headerless frame bytes
```

Two modes recover pictures that early FW89 builds saved with the wrong pixel layout:

```
tools/siecamera_raw.py render IMG_0001.bmp --from-bmp --out DIR   # frame read as I420
tools/siecamera_raw.py unstripe IMG_0005.bmp --out IMG_0005.png   # green and magenta stripes
```

`unstripe` puts the colours back into a picture decoded with each 16-byte chroma burst read as one
plane, which gives stripes 16 columns wide. It also reads JPEGs, and needs Pillow.
