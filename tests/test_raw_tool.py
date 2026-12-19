# SPDX-License-Identifier: MIT
"""tools/siecamera_raw.py: a dump of a synthetic scene in the CIF's format 2 renders back to the
scene, and so does a BMP that FW89 saved before the format fix (I420, studio range)."""
import struct
import sys
import tempfile
from pathlib import Path

try:
    import numpy as np
except ImportError:
    print('test_raw_tool: numpy missing, skipped')
    sys.exit(77)

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / 'tools'))
import siecamera_raw as tool  # noqa: E402

W, H = 320, 240


def scene():
    """Full-range Y, Cb, Cr (chroma at half resolution), kept away from clamping."""
    yy, xx = np.mgrid[0:H, 0:W]
    y = 60 + 100 * xx / W + 30 * ((xx // 24 + yy // 24) % 2)
    cb = 128 + 30 * np.sin(np.mgrid[0:H // 2, 0:W // 2][1] / 15)
    cr = 128 + 25 * np.cos(np.mgrid[0:H // 2, 0:W // 2][0] / 11)
    return [np.rint(a).astype(np.uint8) for a in (y, cb, cr)]


def format2(y, cb, cr, cr_first=False):
    out = bytearray()
    first, second = (cr, cb) if cr_first else (cb, cr)
    for p in range(H // 2):
        out += y[2 * p].tobytes()
        for x in range(0, W, 32):
            out += y[2 * p + 1, x:x + 16].tobytes() + first[p, x // 2:x // 2 + 16].tobytes()
            out += y[2 * p + 1, x + 16:x + 32].tobytes() + second[p, x // 2:x // 2 + 16].tobytes()
    return bytes(out)


def dump(frame, cr_first=False):
    head = tool.MAGIC + struct.pack('<HHBBBBI', W, H, 2, 10, cr_first, 1, len(frame))
    head += struct.pack('<HHHH', 0, 32, 1280, 960)
    cif = [0] * 44
    cif[0x20 // 4] = 0x550
    head += struct.pack('<I', 44) + struct.pack('<44I', *cif)
    head += struct.pack('<I', 1) + struct.pack('<BBH', 1, 0x3a, 0)
    return head + frame


def psnr(a, b):
    err = np.mean((a.astype(float) - b.astype(float)) ** 2)
    return 99.0 if not err else 10 * np.log10(255 ** 2 / err)


def old_fw89_bmp(frame, path):
    """What FW89 saved before the fix: the bytes read as I420, studio-range BT.601."""
    a = np.frombuffer(frame, np.uint8).astype(int)
    y = a[:W * H].reshape(H, W)
    cb = np.repeat(np.repeat(a[W * H:W * H * 5 // 4].reshape(H // 2, W // 2), 2, 0), 2, 1) - 128
    cr = np.repeat(np.repeat(a[W * H * 5 // 4:].reshape(H // 2, W // 2), 2, 0), 2, 1) - 128
    l = 298 * (y - 16) + 128
    bgr = np.stack([(l + 516 * cb) >> 8, (l - 100 * cb - 208 * cr) >> 8, (l + 409 * cr) >> 8], -1)
    bgr = np.clip(bgr, 0, 255).astype(np.uint8)[::-1]
    header = b'BM' + struct.pack('<IHHI', 54 + bgr.size, 0, 0, 54) + struct.pack(
        '<IiiHHIIiiII', 40, W, H, 1, 24, 0, bgr.size, 0, 0, 0, 0)
    Path(path).write_bytes(header + bgr.tobytes())
    return int(((bgr == 0) | (bgr == 255)).any(axis=2).sum())


def main():
    y, cb, cr = scene()
    want = tool.ycc_to_rgb(y, tool.up(cb, H, W), tool.up(cr, H, W))
    frame = format2(y, cb, cr)
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        (tmp / 'frame.raw').write_bytes(dump(frame))
        assert tool.main(['render', str(tmp / 'frame.raw'), '--out', str(tmp / 'dump')]) == 0
        got = tool.read_png(tmp / 'dump' / 'line420-cb-320.png')
        assert got.shape == (H, W, 3) and psnr(got, want) > 50, psnr(got, want)
        swapped = tool.read_png(tmp / 'dump' / 'line420-cr-320.png')
        assert psnr(swapped, want) < psnr(got, want) - 10
        assert (tmp / 'dump' / 'i420-320.png').exists() and (tmp / 'dump' / 'uyvy-640.png').exists()
        assert 'format 2 sensor 10' in tool.describe(tool.parse_dump(dump(frame)))

        clamped = old_fw89_bmp(frame, tmp / 'old.bmp')
        recovered, w, h, n = tool.from_bmp(tmp / 'old.bmp')
        assert (w, h, n) == (W, H, clamped) and len(recovered) == len(frame)
        rows = np.frombuffer((tmp / 'old.bmp').read_bytes()[54:], np.uint8).reshape(H, W, 3)[::-1]
        exact = ~((rows == 0) | (rows == 255)).any(axis=2).ravel()
        luma = np.frombuffer(frame, np.uint8)[:W * H]
        assert (np.frombuffer(recovered, np.uint8)[:W * H][exact] == luma[exact]).all()
        tool.render(recovered, W, tmp / 'bmp', widths=())
        back = tool.read_png(tmp / 'bmp' / 'line420-cb-320.png')
        print(f'dump {psnr(got, want):.1f} dB, from old BMP {psnr(back, want):.1f} dB, '
              f'{clamped} clamped pixels')
        assert psnr(back, want) > 35


if __name__ == '__main__':
    main()
