# SPDX-License-Identifier: MIT
"""Decodes the JPEGs test_siecamera wrote and compares them with its reference pictures.

python3 tests/check_jpeg.py DIR    (needs Pillow; exits 77, "skipped", without it)
"""
import math
import sys
from pathlib import Path

try:
    from PIL import Image
except ImportError:
    print('check_jpeg: Pillow missing, skipped')
    sys.exit(77)

# The JPEG's own error at each quality, in PSNR (dB) against the 4:2:0 reference.
FLOOR = {'q50': 40.0, 'q100': 48.0}
DEFAULT = 42.0


def psnr(a, b):
    pa, pb = a.tobytes(), b.tobytes()
    err = sum((x - y) ** 2 for x, y in zip(pa, pb)) / len(pa)
    return 99.0 if not err else 10 * math.log10(255 * 255 / err)


def main():
    folder = Path(sys.argv[1])
    names = sorted(p.stem for p in folder.glob('*.jpg'))
    assert len(names) >= 7, names
    for name in names:
        jpeg = Image.open(folder / f'{name}.jpg')
        jpeg.load()
        ref = Image.open(folder / f'{name}.ppm').convert('RGB')
        assert jpeg.format == 'JPEG' and jpeg.mode == 'RGB', (name, jpeg.format, jpeg.mode)
        assert jpeg.size == ref.size, (name, jpeg.size, ref.size)
        assert 'progressive' not in jpeg.info, name
        db = psnr(jpeg.convert('RGB'), ref)
        floor = next((v for k, v in FLOOR.items() if name.endswith(k)), DEFAULT)
        print(f'{name}: {jpeg.size[0]}x{jpeg.size[1]} {(folder / (name + ".jpg")).stat().st_size} '
              f'bytes, {db:.1f} dB (floor {floor})')
        assert db >= floor, name


if __name__ == '__main__':
    main()
