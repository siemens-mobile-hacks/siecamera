# SPDX-License-Identifier: MIT
"""siecamera_m4v against FFmpeg: test scenes made by the host's ffmpeg are encoded by
tests/m4venc.c (through the CIF's format-2 layout) and muxed with siecamera_mp4. FFmpeg must
decode every frame without an error, the decoded frames must match the encoder's own
reconstruction (no drift) and the source, and a cut file must still play up to the cut.

python3 tests/check_m4v.py M4VENC DIR    (needs ffmpeg and ffprobe; exits 77 without them)
"""
import json
import re
import shutil
import subprocess
import sys
from pathlib import Path

W, H, FPS, SECONDS = 320, 240, 15, 4
FRAMES = FPS * SECONDS


def run(*args):
    return subprocess.run(args, check=True, capture_output=True).stdout


def psnr(a, b, folder):
    """Per-frame average PSNR of two raw I420 files."""
    log = folder / 'psnr.log'
    raw = ['-s', f'{W}x{H}', '-pix_fmt', 'yuv420p', '-f', 'rawvideo']
    run('ffmpeg', '-v', 'error', *raw, '-i', str(a), *raw, '-i', str(b), '-lavfi',
        f'psnr=stats_file={log}', '-f', 'null', '-')
    values = [re.search(r'psnr_avg:(\S+)', l).group(1) for l in log.read_text().splitlines()]
    return [99.0 if v == 'inf' else float(v) for v in values]


def decode(mp4, out, strict=True):
    args = ['-err_detect', 'explode', '-xerror'] if strict else []
    run('ffmpeg', '-v', 'error', *args, '-i', str(mp4), '-map', '0:v', '-f', 'rawvideo',
        '-pix_fmt', 'yuv420p', '-y', str(out))
    return out.stat().st_size // (W * H * 3 // 2)


def scene(name, source, folder):
    yuv = folder / f'{name}.yuv'
    run('ffmpeg', '-v', 'error', '-y', '-f', 'lavfi', '-i',
        f'{source}=size={W}x{H}:rate={FPS}:duration={SECONDS}', '-pix_fmt', 'yuv420p', '-f',
        'rawvideo', str(yuv))
    return yuv


def case(tool, folder, name, yuv, qp, gop, aac=None, min_src=30.0):
    mp4, rec, dec = folder / f'{name}.mp4', folder / f'{name}-rec.yuv', folder / f'{name}-dec.yuv'
    out = run(tool, str(yuv), str(W), str(H), str(FPS), str(FRAMES), str(qp), str(gop), str(mp4),
              str(rec), *([str(aac)] if aac else [])).decode().strip()
    info = json.loads(run('ffprobe', '-v', 'error', '-show_streams', '-show_format',
                          '-count_frames', '-of', 'json', str(mp4)))
    streams = {s['codec_type']: s for s in info['streams']}
    v = streams['video']
    assert v['codec_name'] == 'mpeg4' and (v['width'], v['height']) == (W, H), v
    assert int(v['nb_read_frames']) == FRAMES, v['nb_read_frames']
    assert abs(float(info['format']['duration']) - SECONDS) < 0.2, info['format']['duration']
    assert ('audio' in streams) == (aac is not None)
    assert decode(mp4, dec) == FRAMES
    drift = min(psnr(dec, rec, folder))
    source = psnr(dec, yuv, folder)
    assert drift >= 45, f'{name}: decoder and encoder differ, {drift:.1f} dB'
    assert min(source) >= min_src, f'{name}: {min(source):.1f} dB against the source'
    print(f'check_m4v: {name} qp {qp} gop {gop}: {out.split(": ", 1)[1]}; '
          f'decoded vs encoder {drift:.1f} dB, vs source {min(source):.1f}..{max(source):.1f} dB')
    return mp4


def main():
    if not shutil.which('ffmpeg') or not shutil.which('ffprobe'):
        print('check_m4v: ffmpeg missing, skipped')
        sys.exit(77)
    tool, folder = sys.argv[1], Path(sys.argv[2])
    folder.mkdir(parents=True, exist_ok=True)
    moving = scene('moving', 'testsrc2', folder)
    still = scene('still', 'smptehdbars', folder)
    aac = folder / 'sound.aac'
    run('ffmpeg', '-v', 'error', '-y', '-f', 'lavfi', '-i',
        f'sine=frequency=1000:sample_rate=8000:duration={SECONDS}', '-c:a', 'aac', '-b:a', '24k',
        '-ac', '1', '-f', 'adts', str(aac))
    case(tool, folder, 'q6', moving, 6, FPS, aac)
    case(tool, folder, 'q2', moving, 2, FPS, min_src=40)   # large levels: escape codes
    case(tool, folder, 'q31', moving, 31, FPS, min_src=22)
    case(tool, folder, 'one-key', moving, 8, 0)            # only the first VOP is an I-VOP
    mp4 = case(tool, folder, 'still', still, 6, FPS)
    cut = folder / 'q6-cut.mp4'
    data = (folder / 'q6.mp4').read_bytes()
    cut.write_bytes(data[:len(data) * 6 // 10])
    got = decode(cut, folder / 'cut.yuv', strict=False)
    assert FPS * 2 <= got < FRAMES, got
    print(f'check_m4v: q6.mp4 cut at 60%: {got} frames decode; still scene '
          f'{mp4.stat().st_size} bytes')


if __name__ == '__main__':
    main()
