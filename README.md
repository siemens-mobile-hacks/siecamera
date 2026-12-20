# siecamera

The camera of the Siemens EL71 and E71: the PMB8876 camera interface (CIF) and the stock's three
sensors (OV9650, OV9655, MT9M111 in the SEMCO AU70C module), driven exactly as the stock firmware
drives them, and what the CIF writes read back as pictures: planar 4:2:0 row pairs and preview
rows in BGR. siecamera is the driver only: encoders (JPEG, BMP, video) and containers are the
caller's (FW89 keeps its own in services/encode), fed from `siecamera_image_pair`.

- C17, MIT. The API is in `include/siecamera.h`.
- No operating system, no allocation, no static state. The caller supplies the hardware as a
  port (`struct siecamera_port`: CIF registers, pins, supply, master clock, sensor bus, cache,
  DMA addresses, time, log) and all memory, including the frame buffer.
- No stock code or data. The sensors' startup tables come from the user's own stock image
  (FW89 extracts them at build time); `doc/stock.md` lists the sequences with their addresses.

## Pieces

- **Session.** `siecamera_detect` probes the candidates in the stock's order and keeps the sensor
  found; `siecamera_power_up` applies its startup tables; `siecamera_capture` takes one frame the
  stock's single-frame way (also in halves, `siecamera_capture_start` and `_wait`, so a frame is
  read while the next is written); `siecamera_stream_*` takes the sensor's every frame into three
  buffers, the CIF restarted from its FRAME interrupt (`siecamera_stream_isr`, the port's `irq`);
  `siecamera_video_timing` switches the sensor between the stock's timing (stills) and its
  datasheet's SXGA rate for video, at least 15 frames/s (`doc/sensors.md`);
  `siecamera_power_down` stops and drains the CIF while the sensor still clocks, then releases.
  A CIF that will not stop leaves the session stalled, with the buffer still owned by the
  hardware, until the next power up drains it with the sensor clocking again.
- **Geometry.** `siecamera_geometry` is the stock's normalization of a request into crop, scaling
  and format; `siecamera_modes` are the stock's rows (1280x1024, 640x480, 320x240, and the recording row
  176x144 in format 4, captured raw only).
- **Frames.** The CIF's format 2 multiplexes 4:2:0 by row pairs (`doc/format.md`).
  `siecamera_frame_pair` splits a row pair into planes; `siecamera_image_pair` also halves and
  crops; `siecamera_scale_pair` reads a frame's whole height at another shape, scaled by the
  nearest sample straight from format 2; `siecamera_bgr_row` converts a row (full-range BT.601).
- **Raw dumps.** `siecamera_dump_header` records the CIF's registers and the sensor's format
  registers in front of a frame; `tools/siecamera_raw.py` renders such a dump, a headerless raw
  file, or a BMP saved by FW89 before the format was understood, under every plausible format.

## Building and testing

```
cmake -S . -B build && cmake --build build && ctest --test-dir build
```

`siecamera` runs the stock sequences against a fake port (with sanitizers) and checks the frame
layout, the halving and the crop; `siecamera.raw_tool` checks the renderer and the BMP recovery
(numpy). The Python test is skipped when numpy is missing.

## The tool

```
tools/siecamera_raw.py info DUMP
tools/siecamera_raw.py render DUMP --out DIR
tools/siecamera_raw.py render FRAME.raw --width 320 --out DIR
tools/siecamera_raw.py render IMG_0001.bmp --from-bmp --out DIR
tools/siecamera_raw.py unstripe IMG_0005.bmp --out IMG_0005.png
```

`unstripe` puts the colours back into a picture decoded with each chroma burst read as one
plane (green and magenta stripes 16 columns wide; FW89 builds of 2026-12-19). It needs Pillow.
