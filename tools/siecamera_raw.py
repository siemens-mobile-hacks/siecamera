#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Renders a camera frame under every plausible pixel format, to PNGs (doc/format.md).

  siecamera_raw.py info  DUMP                       the dump's header and registers
  siecamera_raw.py render DUMP --out DIR            DUMP: a siecamera raw dump (SCAMRAW1)
  siecamera_raw.py render RAW --width W --height H --out DIR    headerless bytes
  siecamera_raw.py render BMP --from-bmp --out DIR  a 24-bit BMP saved by FW89 before the
        format fix (it read the frame as I420 with studio-range BT.601): the bytes it read are
        recovered by inverting that conversion, then rendered like a dump
  siecamera_raw.py unstripe PICTURE --out PNG       a BMP or JPEG FW89 saved with chroma stripes
        16 columns wide (2026-12-19 builds), with its colours put back (needs Pillow)

Each interpretation is written as <format>-<width>.png: line420-cb/-cr (the CIF's format 2,
either chroma first), i420, yv12, nv12, nv21, yuyv, uyvy, yvyu, vyuy, rgb565le, rgb565be and
gray, at the frame's width and at 160, 176, 320, 352, 640 and 1280. Needs numpy; Pillow is not
needed.
"""
import argparse
import struct
import sys
import zlib
from pathlib import Path

import numpy as np

MAGIC = b'SCAMRAW1'
WIDTHS = (160, 176, 320, 352, 640, 1280)
CIF_NAMES = {0x00: 'CLC', 0x08: 'ID', 0x20: 'CONTROL', 0x24: 'INPUT', 0x28: 'STATUS',
             0x2c: 'Y', 0x30: 'CB', 0x34: 'CR', 0x38: 'BYTES', 0x48: 'LINE', 0x70: 'SCALE_X',
             0x74: 'SCALE_Y', 0x7c: 'LINE2', 0x80: 'CROP_X', 0x84: 'CROP_Y', 0x88: 'CROP_W',
             0x8c: 'CROP_H', 0x94: 'ERROR', 0xa8: 'PENDING'}


def parse_dump(data):
    """The header fields, the CIF words, the sensor registers and the frame bytes."""
    if data[:8] != MAGIC:
        raise ValueError('not a siecamera raw dump')
    w, h, fmt, sensor, cr_first, reduced, size = struct.unpack_from('<HHBBBBI', data, 8)
    crop = struct.unpack_from('<HHHH', data, 20)
    n = 28
    (words,) = struct.unpack_from('<I', data, n)
    cif = struct.unpack_from(f'<{words}I', data, n + 4)
    n += 4 + 4 * words
    (count,) = struct.unpack_from('<I', data, n)
    regs = [struct.unpack_from('<BBH', data, n + 4 + 4 * i) for i in range(count)]
    n += 4 + 4 * count
    frame = data[n:n + size]
    if len(frame) != size:
        raise ValueError(f'dump truncated: {len(frame)} of {size} frame bytes')
    return dict(width=w, height=h, format=fmt, sensor=sensor, cr_first=bool(cr_first),
                reduced=bool(reduced), crop=crop, cif=cif, regs=regs, frame=frame)


def describe(d):
    lines = [f"{d['width']}x{d['height']} format {d['format']} sensor {d['sensor']} "
             f"chroma {'Cr' if d['cr_first'] else 'Cb'} first, crop {d['crop'][0]},{d['crop'][1]} "
             f"{d['crop'][2]}x{d['crop'][3]}{' reduced' if d['reduced'] else ''}, "
             f"{len(d['frame'])} bytes"]
    for i, v in enumerate(d['cif']):
        name = CIF_NAMES.get(4 * i)
        if name or v:
            lines.append(f'  CIF +{4 * i:02X} {name or "":8} {v:08X}')
    ctrl = d['cif'][0x20 // 4] if len(d['cif']) > 8 else 0
    lines.append(f'  CONTROL: mode {(ctrl >> 1) & 3}, reduced {(ctrl >> 4) & 1}, format '
                 f'{(ctrl >> 5) & 7}, bit8 {(ctrl >> 8) & 1}, bit9 {(ctrl >> 9) & 1}, '
                 f'bits11:10 {(ctrl >> 10) & 3}')
    for page, reg, value in d['regs']:
        lines.append(f'  sensor page {page} reg {reg:02X} = {value:04X}')
    return '\n'.join(lines)


def png(path, rgb):
    """An 8-bit RGB (h, w, 3) or grey (h, w) array as a PNG."""
    rgb = np.ascontiguousarray(rgb, dtype=np.uint8)
    h, w = rgb.shape[:2]
    kind = 2 if rgb.ndim == 3 else 0
    rows = b''.join(b'\0' + rgb[y].tobytes() for y in range(h))

    def chunk(tag, body):
        return struct.pack('>I', len(body)) + tag + body + struct.pack('>I', zlib.crc32(tag + body))

    Path(path).write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, kind, 0, 0, 0))
                           + chunk(b'IDAT', zlib.compress(rows, 6)) + chunk(b'IEND', b''))


def read_png(path):
    """The pixels of a PNG written by png()."""
    data = Path(path).read_bytes()
    w, h, _, kind = struct.unpack_from('>IIBB', data, 16)
    idat, n = b'', 8
    while n < len(data):
        (length,) = struct.unpack_from('>I', data, n)
        if data[n + 4:n + 8] == b'IDAT':
            idat += data[n + 8:n + 8 + length]
        n += 12 + length
    ch = 3 if kind == 2 else 1
    raw = np.frombuffer(zlib.decompress(idat), np.uint8).reshape(h, 1 + w * ch)[:, 1:]
    return raw.reshape(h, w, ch) if ch == 3 else raw.reshape(h, w)


def ycc_to_rgb(y, cb, cr):
    """Full-range BT.601 (JFIF), the stock's sensor setup."""
    y = y.astype(np.float32)
    u = cb.astype(np.float32) - 128
    v = cr.astype(np.float32) - 128
    rgb = np.stack([y + 1.402 * v, y - 0.344136 * u - 0.714136 * v, y + 1.772 * u], -1)
    return np.clip(np.rint(rgb), 0, 255).astype(np.uint8)


def up(c, h, w):
    return np.repeat(np.repeat(c, 2, 0), 2, 1)[:h, :w]


def line420(buf, w, cr_first):
    """The CIF's format 2: per row pair, a luma row; then per 16 pixels of the second row, 16
    luma, 8 samples of the first chroma plane, 8 of the second."""
    pairs = len(buf) // (3 * w)
    if w % 16 or not pairs:
        return None
    p = np.frombuffer(buf[:pairs * 3 * w], np.uint8).reshape(pairs, 3 * w)
    y = np.empty((2 * pairs, w), np.uint8)
    y[0::2] = p[:, :w]
    groups = p[:, w:].reshape(pairs, w // 16, 32)
    y[1::2] = groups[:, :, :16].reshape(pairs, w)
    a = groups[:, :, 16:24].reshape(pairs, w // 2)
    b = groups[:, :, 24:].reshape(pairs, w // 2)
    cb, cr = (b, a) if cr_first else (a, b)
    return ycc_to_rgb(y, up(cb, 2 * pairs, w), up(cr, 2 * pairs, w))


def unstripe(rgb):
    """A picture FW89 decoded between 2026-12-19 and the layout fix, which read each 16-byte
    chroma burst as one plane (green and magenta stripes 16 columns wide), with the chroma put
    back. Exact up to rounding for BMPs; JPEGs keep their compression error."""
    h, w = rgb.shape[0] // 2 * 2, rgb.shape[1] // 32 * 32
    f = rgb[:h, :w].astype(np.float64)
    y = 0.299 * f[..., 0] + 0.587 * f[..., 1] + 0.114 * f[..., 2]
    half = lambda c: c.reshape(h // 2, 2, w // 2, 2).mean((1, 3))
    a = half((f[..., 2] - y) / 1.772).reshape(h // 2, w // 32, 2, 8) + 128
    b = half((f[..., 0] - y) / 1.402).reshape(h // 2, w // 32, 2, 8) + 128
    cb = np.stack([a[:, :, 0], b[:, :, 0]], 2).reshape(h // 2, w // 2)
    cr = np.stack([a[:, :, 1], b[:, :, 1]], 2).reshape(h // 2, w // 2)
    return ycc_to_rgb(y, up(cb, h, w), up(cr, h, w))


def planar420(buf, w, swap, semi):
    h = (len(buf) * 2 // 3) // w // 2 * 2
    if h < 2:
        return None
    a = np.frombuffer(buf, np.uint8)
    y = a[:w * h].reshape(h, w)
    n = (w // 2) * (h // 2)
    if semi:
        c = a[w * h:w * h + 2 * n].reshape(h // 2, w // 2, 2)
        cb, cr = c[..., 0], c[..., 1]
    else:
        cb = a[w * h:w * h + n].reshape(h // 2, w // 2)
        cr = a[w * h + n:w * h + 2 * n].reshape(h // 2, w // 2)
    if swap:
        cb, cr = cr, cb
    return ycc_to_rgb(y, up(cb, h, w), up(cr, h, w))


def packed422(buf, w, order):
    h = len(buf) // (2 * w)
    if h < 1 or w % 2:
        return None
    a = np.frombuffer(buf[:2 * w * h], np.uint8).reshape(h, w // 2, 4)
    pos = {c: order.index(c) for c in 'YUV'}
    first_y = order.index('Y')
    second_y = order.index('Y', first_y + 1)
    y = np.empty((h, w), np.uint8)
    y[:, 0::2] = a[..., first_y]
    y[:, 1::2] = a[..., second_y]
    cb = np.repeat(a[..., pos['U']], 2, 1)
    cr = np.repeat(a[..., pos['V']], 2, 1)
    return ycc_to_rgb(y, cb, cr)


def rgb565(buf, w, big):
    h = len(buf) // (2 * w)
    if h < 1:
        return None
    v = np.frombuffer(buf[:2 * w * h], '>u2' if big else '<u2').reshape(h, w).astype(np.uint32)
    r, g, b = (v >> 11) & 31, (v >> 5) & 63, v & 31
    return np.stack([r * 255 // 31, g * 255 // 63, b * 255 // 31], -1).astype(np.uint8)


def gray(buf, w):
    h = len(buf) // w
    return np.frombuffer(buf[:w * h], np.uint8).reshape(h, w) if h else None


INTERPRETATIONS = {
    'line420-cb': lambda b, w: line420(b, w, False),
    'line420-cr': lambda b, w: line420(b, w, True),
    'i420': lambda b, w: planar420(b, w, False, False),
    'yv12': lambda b, w: planar420(b, w, True, False),
    'nv12': lambda b, w: planar420(b, w, False, True),
    'nv21': lambda b, w: planar420(b, w, True, True),
    'yuyv': lambda b, w: packed422(b, w, 'YUYV'),
    'uyvy': lambda b, w: packed422(b, w, 'UYVY'),
    'yvyu': lambda b, w: packed422(b, w, 'YVYU'),
    'vyuy': lambda b, w: packed422(b, w, 'VYUY'),
    'rgb565le': lambda b, w: rgb565(b, w, False),
    'rgb565be': lambda b, w: rgb565(b, w, True),
    'gray': gray,
}


def render(buf, width, out, widths=WIDTHS):
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    written = []
    for w in dict.fromkeys((width, *widths)):
        if not w:
            continue
        for name, fn in INTERPRETATIONS.items():
            img = fn(buf, w)
            if img is None or img.shape[0] < 8:
                continue
            path = out / f'{name}-{w}.png'
            png(path, img)
            written.append(path)
    return written


def from_bmp(path):
    """The bytes FW89 before the format fix read, from the BMP it saved: Y plane, Cb, Cr as it
    took them, recovered by inverting its conversion (l = 298(y-16)+128; B=(l+516u)>>8,
    G=(l-100u-208v)>>8, R=(l+409v)>>8). Pixels it clamped cannot be recovered exactly."""
    data = Path(path).read_bytes()
    if data[:2] != b'BM':
        raise ValueError('not a BMP')
    off, = struct.unpack_from('<I', data, 10)
    w, h, _, bpp = struct.unpack_from('<iiHH', data, 18)
    if bpp != 24 or w % 4:
        raise ValueError('only 24-bit BMPs with unpadded rows')
    rows = np.frombuffer(data[off:off + 3 * w * abs(h)], np.uint8).reshape(abs(h), w, 3)
    if h > 0:
        rows = rows[::-1]
    bgr = rows.astype(np.float64) * 256 + 128
    m = np.array([[298, 516, 0], [298, -100, -208], [298, 0, 409]], np.float64)
    rhs = bgr.reshape(-1, 3) + 298 * 16 - 128
    sol = np.linalg.solve(m, rhs.T).T
    h = abs(h)
    y = sol[:, 0].reshape(h, w)
    blocks = lambda c: np.median(c.reshape(h // 2, 2, w // 2, 2).transpose(0, 2, 1, 3)
                                 .reshape(h // 2, w // 2, 4), axis=2) + 128
    cb, cr = blocks(sol[:, 1].reshape(h, w)), blocks(sol[:, 2].reshape(h, w))
    raw = np.concatenate([y.ravel(), cb.ravel(), cr.ravel()])
    clamped = int(((rows == 0) | (rows == 255)).any(axis=2).sum())
    return np.clip(np.rint(raw), 0, 255).astype(np.uint8).tobytes(), w, h, clamped


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('command', choices=('info', 'render', 'unstripe'))
    ap.add_argument('file')
    ap.add_argument('--out')
    ap.add_argument('--width', type=int)
    ap.add_argument('--height', type=int)
    ap.add_argument('--from-bmp', action='store_true')
    a = ap.parse_args(argv)
    if a.command == 'unstripe':
        if not a.out:
            ap.error('unstripe needs --out')
        from PIL import Image
        png(a.out, unstripe(np.asarray(Image.open(a.file).convert('RGB'))))
        print(a.out)
        return 0
    data = Path(a.file).read_bytes()
    if a.from_bmp:
        buf, width, height, clamped = from_bmp(a.file)
        print(f'recovered {len(buf)} bytes of a {width}x{height} frame; {clamped} pixels were '
              f'clamped and are approximate')
    elif data[:8] == MAGIC:
        d = parse_dump(data)
        print(describe(d))
        buf, width = d['frame'], d['width']
    else:
        if not a.width:
            ap.error('a headerless file needs --width')
        buf, width = data, a.width
    if a.command == 'info':
        return 0
    if not a.out:
        ap.error('render needs --out')
    for path in render(buf, width, a.out):
        print(path)
    return 0


if __name__ == '__main__':
    sys.exit(main())
