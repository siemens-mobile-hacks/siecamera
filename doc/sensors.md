# Sensor frame timing for video

The stock's startup tables run the sensors below their datasheets' SXGA rate.
`siecamera_video_timing(c, true)` switches to the datasheets' own SXGA timing for video and the
viewfinder, at the same 1280 x 1024 read-out, and `false` restores the stock's values for stills.
Exposure and flicker steps are counted in rows, so they are rescaled at each switch to keep their
time. After a switch (return value 1) the next frame may be mixed: skip it.

| Sensor | Stock | Video timing | Frame |
|---|---|---|---|
| OV9650 (9) | 320 dummy pixels (EXHCH 0x10, EXHCL 0x40): 80.5 ms | no dummy pixels; manual banding step MBD x 1840/1520; night mode at most 1/2 (COM11 = `(R & 0x1F) \| 0xA0`); AEC rescaled | 66.5 ms |
| OV9655 (8) | the same 320 dummy pixels | no dummy pixels (EXHCH[7:4]); night mode 1/2; AEC rescaled | 66.5 ms |
| MT9M111 (10) | HBLANK B 236, VBLANK B 54 (A 566) at 48 MHz: 69.0 ms | HBLANK B 202 (the full-power minimum), VBLANK B and A 22; zone-4 shutter widths and R9:0 rescaled | 65.4 ms |

- The OmniVision line is 1520 pixel times plus the dummy pixels, 2 PCLK each, 1050 lines, PCLK
  48 MHz (OV9650 Implementation Guide 1.1, 3.3-3.4; OV9650 datasheet 1.91; OV9655 datasheet 1.3).
- The MT9M111 row is (1288 + horizontal blanking) sensor clocks of CLKIN/2, a frame 1032 rows plus
  the vertical blanking (MT9M111 Developer Guide Rev. A, Tables 8 and 9).
- In the dark the frame rate may halve: on the OmniVision sensors through the night mode set here,
  on the MT9M111 through the stock's own AE zone limit (R0x237 0x0200, "alternate night mode").
- Night mode adds dummy lines through ADVFL/ADVFH (0x2D/0x2E); switching back restores those too.

**A transfer that fails partway.** The stock's values, read before the first write, are kept, and
the next switch in either direction writes every register again. The exposure is not rescaled then:
how far the failed switch got is unknown, and the sensor's own exposure control sets it within a few
frames.

**Log.** Each switch logs the values and the frame period the registers give. A stream's stop logs
the period measured between the CIF's FRAME interrupts.

FW89's `doc/hw/camera-sensors.md` has the facts with their sources, and says what has been verified
on a phone and what only in the emulator.
