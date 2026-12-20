# The stock's camera sequences that siecamera follows

Addresses are in the EL71 v45 image (E71 v45 where marked). The full write-up, with the stock's
other phones, is FW89's `doc/hw/camera-stock.md`. siecamera contains no stock code or data: the
sensors' startup tables are the caller's, read from the user's own image.

## Sensors

| Id | Sensor | Probe (`A060698C`, lists `A060695C`) | Master clock | Chroma first |
|---|---|---|---|---|
| 8 | OV9655 (E71) | 0x30: 0x0A = 0x96, 0x0B = 0x57, one byte per read | 12 MHz (`A06E9C14`) | Cr: TSLB 0x3A = 0x8C (bit 3), COM13 0x3D = 0x99 (bit 0): VYUY |
| 9 | OV9650 | 0x30: 0x0A = 0x96, 0x0B = 0x52 | 12 MHz (`A06E9358`) | Cb: TSLB = 0x0D, COM13 = 0x92: UYVY |
| 10 | MT9M111, SEMCO AU70C module | 0x5D: page 0 through 0xF0, 0xFF = 0x143A | 48 MHz (`A06EA5AC`) | Cb: the output-format registers keep their reset value (UYVY) |

Probing runs at 12 MHz and waits 32 stock ticks (4.615 ms each) after power-up (`A0606A30`,
`A0606A44`); a session waits 21 ticks before the startup tables (`A06E8EDC`, `A06EA04C`).
The OmniVision tables are reg,value pairs (FF,n sleeps n ticks, `A06E8EF0`); the Micron tables
are reg,page,lo,hi with the page written through 0xF0 when it changes, the value sent high byte
first, and FF,FF,lo,hi sleeping (`A06EA0C4`, `A06EA090`, `A06EA060`). Cold start: OmniVision
tables 0, 12, 1, 9, 19; Micron 0, 23, 28, 1, 17, 13 then 2, 10, 16 (`A06E94CC`, `A06EA650`).
A still without flash selects sensor mode 3, which keeps the setup (`A051AA98`; modes 4 and 5
follow the flash flags).

## CIF

Power-up (`A06035A4`, `A0603874`): pins, CLC `(R & 0x00FF003E) | 0x100`, ID 0xF052C012, then
`+0x24` and `+0x20` defaults in this order: `(R & 0x7EF) | 0x10`, `R & 0x7F9`,
`(R & 0x3FF) | 0x400`, `(R & 0x7FE) | 1`, `(R & 0x67F) | 0x100`; `(R & 0xF1F) | 0x80`,
`R & 0xDFF`, `(R & 0x3FF) | 0x800`. Interrupt registers: `A4 = 7`, `AC = 7`, `90 &= ~7`,
`98 |= 7`, `90 |= 6`, `A4 |= 7`. Then MCLK off, supply on, MCLK at the sensor's rate.

Geometry (`A0603B40`, `A0603CE8`): crop width to a multiple of 32, height scaled with it and
even, crop centred if it leaves the sensor; output width aligned to 16 below 177, else to 32,
height even. The CIF scales down only for an output of at most 352 x 288 that is smaller than
the crop both ways (`+0x20` bit 4); otherwise the output is the crop. Format 4 becomes 2 (5
becomes 3) above 0x6300 pixels. Writes: `+0x80..+0x8C` crop, `+0x20` bit 8, `+0x70`/`+0x74`
`(out << 22) / crop` computed in 32 bits (it wraps for an unscaled 1280: 0xCCCCC), `+0x48` and
`+0x7C` output width, `+0x20` bit 4, format at bits 7:5. Then `+0x24` bits 8:7 = 2 (every
sensor's input selector, vtable slot +0x2C), `+0x20` bits 11:10 = 2 for format 4 and 1 otherwise
(`A0519EEC`, `A06031FC`), bit 9 clear (`A060326C`).

The stock's driver rows (`A0819A34`, 0x20 bytes: output, sensor size, crop size, crop origin)
for its 1280 x 1024 sensors: 1280 x 1024 (crop the whole sensor), 640 x 480 and 320 x 240 (crop
1280 x 960 at y = 32), 176 x 144 (recording: 1252 x 1024 at x = 14).

Capture (`A0519C78`, `A06038EC`, `A060397C`): the buffer is width x height x 3/2 bytes
(`A0519C3C`); `+0x2C` = its start, `+0x30` = start + size - size/3, `+0x34` = that + size/6,
`+0x38` = size; mode 2 (prepare), then the addresses and mode 1 (one frame). Interrupt bit 1 of
`+0xA8` is the frame, bit 2 an error (`+0x94`), acknowledged through `+0xAC`. Stop: mode 0 and
`+0x28` bit 16 clear within 500 ms (`A0603A54`). Power-down drops MCLK and the supply first,
then drains and releases (`A051A644`); the stock stops and drains a running stream before that, on
its cancel path (`A051AFC4`) or the still preparation (`A051AA98`), while the sensor still clocks.
The CIF ends a frame only while the sensor clocks it: siecamera drains first, then powers down.
