# The stock's camera sequences that siecamera follows

The probe, startup, capture and power sequences of the stock firmware, with the addresses they were
read from in the EL71 v45 image, and where siecamera departs from them. The full write-up, with the
stock's other phones, is FW89's `doc/hw/camera-stock.md`. siecamera contains no stock code or data:
the sensors' startup tables are the caller's, read from the user's own image.

## Sensors

| Id | Sensor | Probe (`A060698C`, lists `A060695C`) | Master clock | Chroma first |
|---|---|---|---|---|
| 8 | OV9655 (E71) | 0x30: 0x0A = 0x96, 0x0B = 0x57, one byte per read | 12 MHz (`A06E9C14`) | Cr: TSLB 0x3A = 0x8C (bit 3), COM13 0x3D = 0x99 (bit 0): VYUY |
| 9 | OV9650 | 0x30: 0x0A = 0x96, 0x0B = 0x52 | 12 MHz (`A06E9358`) | Cb: TSLB = 0x0D, COM13 = 0x92: UYVY |
| 10 | MT9M111, SEMCO AU70C module | 0x5D: page 0 through 0xF0, 0xFF = 0x143A | 48 MHz (`A06EA5AC`) | Cb: the output-format registers keep their reset value (UYVY) |

**Power-up waits.** Probing runs at 12 MHz and waits 32 stock ticks (4.615 ms each) after power-up
(`A0606A30`, `A0606A44`). A session waits 21 ticks before the startup tables (`A06E8EDC`,
`A06EA04C`).

**Startup tables.**

| | OmniVision | Micron |
|---|---|---|
| Entry | reg, value | reg, page, lo, hi |
| Sleep | FF, n: n ticks (`A06E8EF0`) | FF, FF, lo, hi: the LE16 count in ticks |
| Write | one byte | the page through 0xF0 when it changes, then the value high byte first (`A06EA0C4`, `A06EA090`, `A06EA060`) |
| Cold start | tables 0, 12, 1, 9, 19 (`A06E94CC`) | tables 0, 23, 28, 1, 17, 13, then 2, 10, 16 (`A06EA650`) |

A still without flash selects sensor mode 3, which keeps the setup (`A051AA98`; modes 4 and 5
follow the flash flags).

## CIF

Register offsets are from the block's base, 0xF7000000.

**Power-up** (`A06035A4`, `A0603874`):

1. the pins;
2. CLC `(R & 0x00FF003E) | 0x100`; the ID reads 0xF052C012;
3. `+0x24`: `(R & 0x7EF) | 0x10`, `R & 0x7F9`, `(R & 0x3FF) | 0x400`, `(R & 0x7FE) | 1`,
   `(R & 0x67F) | 0x100`;
4. `+0x20`: `(R & 0xF1F) | 0x80`, `R & 0xDFF`, `(R & 0x3FF) | 0x800`;
5. the interrupt registers: `A4 = 7`, `AC = 7`, `90 &= ~7`, `98 |= 7`, `90 |= 6`, `A4 |= 7`;
6. MCLK off, supply on, MCLK at the sensor's rate.

**Geometry** (`A0603B40`, `A0603CE8`):

- Crop: the width goes to the nearest multiple of 32, the height is scaled with it and made even,
  and the crop is centred if it leaves the sensor.
- Output: the width is rounded up to a multiple of 16 below 177, else of 32; the height is made
  even.
- The CIF scales down only for an output of at most 352 x 288 that is smaller than the crop both
  ways (`+0x20` bit 4). Otherwise the output is the crop.
- Format 4 becomes 2 (5 becomes 3) above 0x6300 pixels.

The writes, in order:

1. `+0x80..+0x8C` crop, `+0x20` bit 8;
2. `+0x70`/`+0x74` = `(out << 22) / crop`, computed in 32 bits (it wraps for an unscaled 1280:
   0xCCCCC);
3. `+0x48` and `+0x7C` output width, `+0x20` bit 4, the format at `+0x20` bits 7:5;
4. `+0x24` bits 8:7 = 2 (every sensor's input selector, vtable slot +0x2C);
5. `+0x20` bits 11:10 = 2 for format 4 and 1 otherwise (`A0519EEC`, `A06031FC`), then bit 9 clear
   (`A060326C`).

The stock's driver rows (`A0819A34`, 0x20 bytes each: output, sensor size, crop size, crop origin)
for its 1280 x 1024 sensors:

| Output | Crop |
|---|---|
| 1280 x 1024 | the whole sensor |
| 640 x 480 and 320 x 240 | 1280 x 960 at y = 32 |
| 176 x 144 (recording) | 1252 x 1024 at x = 14 |

**Capture** (`A0519C78`, `A06038EC`, `A060397C`). The buffer is width x height x 3/2 bytes
(`A0519C3C`). The mode is `+0x20` bits 2:1.

1. Mode 2 (prepare).
2. The addresses: `+0x2C` = the buffer's start, `+0x30` = start + size - size/3, `+0x34` = that +
   size/6, `+0x38` = size.
3. Mode 1 (one frame).

Interrupt bit 1 of `+0xA8` is the frame, bit 2 an error (details in `+0x94`), both acknowledged
through `+0xAC`.

**Stop** (`A0603A54`): mode 0, then `+0x28` bit 16 clear within 500 ms.

**Power-down.** The stock drops MCLK and the supply first, then drains and releases (`A051A644`). It
has already stopped and drained a running stream by then, on its cancel path (`A051AFC4`) or in the
still preparation (`A051AA98`), while the sensor still clocks. **The CIF ends a frame only while the
sensor clocks it**, so siecamera always drains first and then powers down.
