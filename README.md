# siecamera

The camera of the Siemens EL71 and E71: the PMB8876 camera interface (CIF) and the stock's three
sensors (OV9650, OV9655, MT9M111 in the SEMCO AU70C module), driven exactly as the stock firmware
drives them, and what the CIF writes turned into pictures: preview rows in BGR, and stills as
baseline JPEG streamed in 16-row strips or 24-bit BMP streamed two rows at a time.

- C17, MIT. The API is in `include/siecamera.h`.
- No operating system, no allocation, no static state. The caller supplies the hardware as a
  port (`struct siecamera_port`: CIF registers, pins, supply, master clock, sensor bus, cache,
  DMA addresses, time, log) and all memory, including the frame buffer.
- No stock code or data. The sensors' startup tables come from the user's own stock image
  (FW89 extracts them at build time); `doc/stock.md` lists the sequences with their addresses.

## Pieces

- **Session.** `siecamera_detect` probes the candidates in the stock's order and keeps the sensor
  found; `siecamera_power_up` applies its startup tables; `siecamera_capture` takes one frame the
  stock's single-frame way; `siecamera_power_down` stops and releases. A CIF that will not stop
  leaves the session stalled, with the buffer still owned by the hardware.
- **Geometry.** `siecamera_geometry` is the stock's normalization of a request into crop, scaling
  and format; `siecamera_modes` are the stock's rows (1280x1024, 640x480, 320x240).
- **Frames.** The CIF's format 2 multiplexes 4:2:0 by row pairs (`doc/format.md`).
  `siecamera_frame_pair` splits a row pair into planes; `siecamera_image_pair` also halves and
  crops; `siecamera_bgr_row` converts a row (full-range BT.601).
- **JPEG.** `siecamera_jpeg` writes a baseline JFIF (4:2:0, Annex K tables, IJG quality scale)
  through a write callback, reading the frame 16 rows at a time: no RGB or planar copy of the
  picture. Work memory: `siecamera_jpeg_work` (about 43 KiB for 1280 wide).
- **BMP.** `siecamera_bmp` writes a 24-bit bottom-up BMP the same way, two rows at a time from
  the bottom. Work memory: `siecamera_bmp_work` (19200 bytes for 1280 wide).
- **Raw dumps.** `siecamera_dump_header` records the CIF's registers and the sensor's format
  registers in front of a frame; `tools/siecamera_raw.py` renders such a dump, a headerless raw
  file, or a BMP saved by FW89 before the format was understood, under every plausible format.

## Building and testing

```
cmake -S . -B build && cmake --build build && ctest --test-dir build
```

`siecamera` runs the stock sequences against a fake port (with sanitizers) and writes JPEGs of a
test scene at 1280x1024, 640x480, 320x240, 160x120 and 240x320, and BMPs at the same sizes
(header, length and rows checked in C); `siecamera.jpeg_decode` decodes them with Pillow and
compares them with the 4:2:0 reference (JPEG: at least 42 dB at quality 90; BMP: identical);
`siecamera.raw_tool` checks the renderer and the BMP recovery (numpy). The Python tests are
skipped when their module is missing.

## The tool

```
tools/siecamera_raw.py info DUMP
tools/siecamera_raw.py render DUMP --out DIR
tools/siecamera_raw.py render FRAME.raw --width 320 --out DIR
tools/siecamera_raw.py render IMG_0001.bmp --from-bmp --out DIR
```
