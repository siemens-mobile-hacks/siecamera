# What the CIF writes

The byte layout of the frames the PMB8876 camera interface (CIF) writes to memory, their colour
range, and the raw dump format siecamera defines for examining them.

## Format 2: 4:2:0 multiplexed by row pairs

With the stock's register setup for every output larger than 0x6300 pixels (`+0x20` format field,
bits 7:5, = 2 and bits 11:10 = 1; [stock.md](stock.md#cif)), the CIF writes the frame as one stream
from the address in `+0x2C`, whatever `+0x30` and `+0x34` hold. For a frame W pixels wide (the
stock's widths in this format are multiples of 32), each pair of rows takes 3W bytes:

| Bytes | Content |
|---|---|
| 0 .. W-1 | the first row's luma, all W samples |
| W .. 3W-1 | W/16 groups of 32 bytes, one per 16 pixels of the second row: their 16 luma samples, then 8 samples of the first chroma plane, then 8 of the second |

Each group is the 16 pixels' 4:2:2 chroma, de-interleaved: the CIF takes the sensor's
U, V, U, V ... and writes the 8 samples that came first, then the other 8. The chroma of a pair
is the second row's; the first row's chroma is dropped. A frame is H/2 such pairs,
W x H x 3/2 bytes, the size the stock reserves for it.

Which chroma plane comes first follows the sensor's byte order: Cb first when the sensor sends
UYVY, Cr first for VYUY ([stock.md](stock.md#sensors)).

The pmb887x bsp, which names this format `MBL420`, reads it the same way from its own hardware
probes (`mbl420_chroma` in unit/cif/input.c at commit dcbb44a). `src/cif_regs.h` mirrors the bsp's
register and field names.

**Evidence.** Frames from an EL71 with sensor 10 (MT9M111 module), captured with this setup.

- *Row pairs.* Over a whole 320 x 240 frame (115200 bytes) the autocorrelation is 0.995 at a lag of
  960 bytes (3W) and about 0.12 at 320 and 640. In every 960-byte period, bytes 0..319 are luma,
  then luma and chroma (mean 127.3) alternate every 16 bytes. The luma bursts line up with the luma
  row above them to 0.1 of a level.
- *Two planes in each 16-byte chroma burst.* Call a group's chroma burst A, the next one B, and
  their halves A0, A1, B0, B1. The 8-sample means over every group of a picture correlate:

  | Picture | A0-B0 | A1-B1 | A0-A1 | B0-B1 |
  |---|---|---|---|---|
  | 320 x 240 white wall (BMP, unclamped groups) | 0.88 | 0.87 | -0.13 | -0.01 |
  | 320 x 240 dim room (BMP, 544 unclamped groups) | 0.93 | 0.95 | -0.90 | -0.91 |
  | 1280 x 1024 white wall (BMP) | 0.85 | 0.85 | -0.42 | -0.41 |
  | 1280 x 1024 ceiling (JPEG) | 0.77 | 0.85 | -0.53 | -0.55 |
  | 1280 x 1024 monitor (JPEG) | 0.77 | 0.85 | -0.60 | -0.65 |

  If a burst were one plane, A0 and A1 would be neighbouring samples of it and correlate most.
- *The stripes a wrong reading gives.* Reading each burst as 16 samples of one plane gives green and
  magenta stripes 16 columns wide: Cb and Cr come out equal to within 0.5 of a level in every
  16-column block, while neighbouring blocks differ by 3 to 8 levels. With the halves as planes, the
  steps between neighbouring blocks fall from 3.2 to 0.2 (wall), 3.6 to 0.25 (ceiling) and 7.3 to
  0.4 (monitor) levels.
- *Cb first on sensor 10.* With the first half as Cb, a fingertip in the ceiling picture has Cb 121,
  Cr 131 (skin); with Cr first it would be teal. This agrees with the MT9M111's reset byte order.

The Cr-first order of the OV9655 comes from its register setup and has not been checked on a phone.

## Colour range

The stock's OmniVision tables set COM15 (`0x40`) to 0xC1 (OV9650) and 0xC0 (OV9655): bits 7:6 = 11,
full-range output (00..FF). The frames are therefore treated as full-range BT.601, as JFIF stores
them: `siecamera_bgr_row` and the caller's encoders use the samples unchanged. The MT9M111 module's
tables do not touch its output-format registers, so its range is assumed, not established. A raw
dump records those registers (page 1 0x08, 0x3A, 0x9B).

## Other formats

The stock uses format 4 only when the output is 0x6300 pixels or fewer (`A0603B40`): its
176 x 144 recording row and smaller previews. The bsp names it `PLANAR420`. Its hardware probe
(unit/cif/format.c at commit dcbb44a) finds that it writes three planes, W x H bytes at `+0x2C` and
W x H / 4 at each of `+0x30` and `+0x34`. How the samples are ordered within the planes has not been
checked on a phone's frame, and siecamera does not decode this format:

- `siecamera_capture` takes a format 4 frame, for raw dumps only;
- `siecamera_stream_start` refuses it (-ENOTSUP), and so does any capture in a format other than
  2 or 4.

`tools/siecamera_raw.py` renders a dump under every plausible layout (format 2 with either chroma
first, I420, YV12, NV12, NV21, the four packed 4:2:2 orders, RGB565 both ways, grey) at several
widths.

## Raw dumps

`siecamera_dump_header` followed by the frame's bytes. Little-endian:

| Offset | Size | Field |
|---|---|---|
| 0 | 8 | `SCAMRAW1` |
| 8 | 2+2 | width, height |
| 12 | 1 | CIF format field |
| 13 | 1 | sensor id (8, 9, 10; 0 unknown) |
| 14 | 1 | 1 when the sensor's setup sends Cr first |
| 15 | 1 | 1 when the CIF scaled down |
| 16 | 4 | frame bytes |
| 20 | 4 x 2 | crop x, y, width, height |
| 28 | 4 | N, CIF words that follow (44: +0x00 .. +0xAC) |
| 32 | 4 N | the CIF's registers, read after the frame |
| 32 + 4N | 4 | M, sensor registers that follow (0 when the camera is off) |
| 36 + 4N | 4 M | page (0 for OmniVision), register, value (LE16) |
| 36 + 4N + 4M | | the frame |

The sensor registers are its identity and output-format registers. One that could not be read has
the value 0xFFFF (MT9M111) or 0x00FF (OmniVision).

- OmniVision: 0x0A, 0x0B, 0x04, 0x0C, 0x11, 0x12, 0x15, 0x17..0x1A, 0x32, 0x03, 0x3A, 0x3D, 0x40.
- MT9M111: page 0 0x00, 0x03, 0x04, 0x20, 0x21, 0xC8 and page 1 0x06, 0x08, 0x3A, 0x9B, 0xA5..0xAA.
