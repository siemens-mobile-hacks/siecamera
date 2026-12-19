# SPDX-License-Identifier: MIT
"""siecamera_mp4 against FFmpeg: MPEG-4 Part 2 and AAC made by the host's ffmpeg are muxed with
tests/mp4mux.c; ffprobe must read both tracks with their sizes, rates and durations, every frame
must decode, and the file cut in the middle (a power cut) must still give the fragments before
the cut.

python3 tests/check_mp4.py MP4MUX DIR    (needs ffmpeg and ffprobe; exits 77 without them)
"""
import json
import shutil
import subprocess
import sys
from pathlib import Path

W, H, FPS, SECONDS = 320, 240, 15, 4


def run(*args):
    return subprocess.run(args, check=True, capture_output=True).stdout


def probe(path):
    out = run('ffprobe', '-v', 'error', '-show_streams', '-show_format', '-count_frames',
              '-of', 'json', str(path))
    return json.loads(out)


def decoded_frames(path, strict=True):
    """Video frames decoded; strict: an error fails (a cut file's last fragment is partial)."""
    out = run('ffmpeg', '-v', 'error', *(['-xerror'] if strict else []), '-i', str(path), '-map',
              '0:v', '-f', 'null', '-', '-progress', 'pipe:1')
    frames = [int(l.split('=')[1]) for l in out.decode().splitlines() if l.startswith('frame=')]
    return frames[-1] if frames else 0


def main():
    if not shutil.which('ffmpeg') or not shutil.which('ffprobe'):
        print('check_mp4: ffmpeg missing, skipped')
        sys.exit(77)
    tool, folder = sys.argv[1], Path(sys.argv[2])
    folder.mkdir(parents=True, exist_ok=True)
    m4v, aac = folder / 'in.m4v', folder / 'in.aac'
    run('ffmpeg', '-v', 'error', '-y', '-f', 'lavfi', '-i',
        f'testsrc2=size={W}x{H}:rate={FPS}:duration={SECONDS}', '-c:v', 'mpeg4', '-g', str(FPS),
        '-bf', '0', '-q:v', '5', '-f', 'm4v', str(m4v))
    run('ffmpeg', '-v', 'error', '-y', '-f', 'lavfi', '-i',
        f'sine=frequency=1000:sample_rate=16000:duration={SECONDS}', '-c:a', 'aac', '-b:a', '32k',
        '-ac', '1', '-f', 'adts', str(aac))
    for name, extra in (('video', []), ('av', [str(aac)])):
        out = folder / f'{name}.mp4'
        print(run(tool, str(out), str(W), str(H), str(FPS), str(m4v), *extra).decode().strip())
        info = probe(out)
        streams = {s['codec_type']: s for s in info['streams']}
        v = streams['video']
        assert v['codec_name'] == 'mpeg4' and (v['width'], v['height']) == (W, H), v
        assert int(v['nb_read_frames']) == FPS * SECONDS, v['nb_read_frames']
        assert v['avg_frame_rate'] == f'{FPS}/1', v['avg_frame_rate']
        assert abs(float(info['format']['duration']) - SECONDS) < 0.2, info['format']['duration']
        assert decoded_frames(out) == FPS * SECONDS
        if extra:
            a = streams['audio']
            assert a['codec_name'] == 'aac' and int(a['sample_rate']) == 16000, a
            assert abs(float(a['duration']) - SECONDS) < 0.2, a['duration']
            assert int(a['nb_read_frames']) >= SECONDS * 16000 // 1024, a['nb_read_frames']
        else:
            assert 'audio' not in streams
        cut = folder / f'{name}-cut.mp4'
        data = out.read_bytes()
        cut.write_bytes(data[:len(data) * 6 // 10])
        got = decoded_frames(cut, strict=False)
        assert FPS * 2 <= got < FPS * SECONDS, got
        print(f'check_mp4: {name}.mp4 {len(data)} bytes, {FPS * SECONDS} frames; cut at 60%: '
              f'{got} frames decode')


if __name__ == '__main__':
    main()
