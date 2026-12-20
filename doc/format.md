# What the CIF writes

## Format 2: 4:2:0 multiplexed by row pairs

With the stock's register setup for every output larger than 0x6300 pixels (the CIF's
`+0x20` format field 2, bits 11:10 = 1; [stock.md](stock.md)), the PMB8876 CIF writes the
frame as one stream from the address in `+0x2C`, whatever `+0x30` and `+0x34` hold. For a
frame W pixels wide (W a multiple of 32), each pair of rows takes 3W bytes:

| Bytes | Content |
|---|---|
| 0 .. W-1 | the first row's luma, all W samples |
| W .. 3W-1 | W/32 groups of 64 bytes: 16 luma samples of the second row, 16 samples of the first chroma plane, the next 16 luma samples, 16 samples of the second chroma plane |

The chroma of a pair is the second row's: each chroma burst holds the 16 samples of the 32
pixels whose luma surrounds it. The first row's chroma is dropped. A frame is H/2 such pairs,
W x H x 3/2 bytes, the size the stock reserves for it.

Which chroma plane comes first follows the sensor's byte order: Cb first when the sensor sends
UYVY, Cr first for VYUY ([stock.md](stock.md), "Format registers").

**Evidence.** An EL71 (sensor 10, MT9M111 module) captured 320 x 240 frames with this setup
(FW89, 2026-12-19). FW89 read them as I420 and saved BMPs; inverting that conversion gives the
bytes the CIF wrote. Over the whole 115200 bytes the autocorrelation is 0.995 at a lag of 960
bytes (3W) and about 0.12 at 320 and 640. In every 960-byte period, bytes 0..319 are luma, then
luma and chroma (mean 127.3) alternate every 16 bytes. The luma bursts line up with the luma row
above them to 0.1 of a level. In a coloured scene, alternate chroma bursts differ in mean (132.1
and 128.6) and the chroma correlates more at a lag of 32 bytes (0.84) than of 16 (0.45): the
bursts alternate between Cb and Cr, they are not interleaved byte by byte. Decoded this way, the
two pictures show the scenes (a white wall, uniform; a basement with stairs and a handrail).

## Colour range

The stock's OmniVision tables set COM15 (`0x40`) to 0xC1 (OV9650) and 0xC0 (OV9655): bits 7:6 =
11, full-range output (00..FF). The frames are therefore treated as full-range BT.601, as JFIF
stores them: `siecamera_bgr_row` and the caller's encoders (FW89's JPEG) use them unchanged. The MT9M111 module's
tables do not touch its output-format registers; the raw dump records them (page 1 0x08, 0x3A,
0x9B) so that one hardware dump settles its range.

## Other formats

The stock uses format 4 only when the output is 0x6300 pixels or fewer (`A0603B40`): its
176 x 144 recording row and smaller previews. What format 4 writes has not been observed; siecamera
refuses to capture in it (-ENOTSUP). `tools/siecamera_raw.py` renders a dump under every
plausible layout (I420, YV12, NV12, NV21, the four packed 4:2:2 orders, RGB565 both ways, grey) at
several widths, for formats not yet understood.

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
| 20 | 2 x 4 | crop x, y, width, height |
| 28 | 4 | N, CIF words that follow (44: +0x00 .. +0xAC) |
| 32 | 4 N | the CIF's registers, read after the frame |
| 32 + 4N | 4 | M, sensor registers that follow |
| 36 + 4N | 4 M | page (0 for OmniVision), register, value (LE16) |
| 36 + 4N + 4M | | the frame |

The sensor registers are its identity and output-format registers: OmniVision 0x0A, 0x0B, 0x04,
0x0C, 0x11, 0x12, 0x15, 0x17..0x1A, 0x32, 0x03, 0x3A, 0x3D, 0x40; MT9M111 page 0 0x00, 0x03,
0x04, 0x20, 0x21, 0xC8 and page 1 0x06, 0x08, 0x3A, 0x9B, 0xA5..0xAA.
