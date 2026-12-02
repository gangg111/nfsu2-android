"""Count click-like single-sample errors in captured game audio.

Input: raw captures written by the Android audio capture (guest_audio.inc, flag
/sdcard/nfsu2/audio_dump):
  audio_src_s16.raw     the stream the game publishes, interleaved stereo int16
  audio_out_48k_f32.raw the mixer output, interleaved stereo float32

A spike is a sample far from what its four neighbours predict (the cubic
through i-2, i-1, i+1, i+2: (-x[i-2] + 4x[i-1] + 4x[i+1] - x[i+2]) / 6). For a
tone of amplitude A and angular step w per sample the prediction error is at
most A*(1 - (4cos w - cos 2w)/3): 0.035 for a full-scale 5 kHz tone at 44.1 kHz,
while one wrong sample of size d leaves an error d at its own position (and
2d/3 at its neighbours, merged into the same event). Loud content above about
7 kHz can reach the threshold. Units are full scale (1.0 = 32768).

Usage:
  audio_clicks.py <capture> [--format s16|f32] [--rate N]
  audio_clicks.py <before> <after> ...   compares two captures of the same format
"""
import argparse
import sys
from pathlib import Path

import numpy as np

DEVIATION = 0.075   # 2458 in int16
MERGE_SECONDS = 0.005


def load(path, fmt):
    data = np.fromfile(path, dtype=np.int16 if fmt == 's16' else np.float32)
    data = data[:len(data) // 2 * 2].reshape(-1, 2).astype(np.float64)
    return data / 32768.0 if fmt == 's16' else data


def find_spikes(mono, rate):
    """Sample index of the largest prediction error of each event; candidates closer
    than 5 ms are one event."""
    mono = np.asarray(mono, dtype=np.float64)
    if len(mono) < 5:
        return []
    predicted = (-mono[:-4] + 4 * mono[1:-3] + 4 * mono[3:-1] - mono[4:]) / 6
    error = np.abs(mono[2:-2] - predicted)
    candidates = np.where(error > DEVIATION)[0]
    spikes, last = [], None
    for index in candidates:
        if last is None or index - last > rate * MERGE_SECONDS:
            spikes.append(int(index))
        elif error[index] > error[spikes[-1]]:
            spikes[-1] = int(index)
        last = index
    return [index + 2 for index in spikes]


def summarize(path, fmt, rate):
    stereo = load(path, fmt)
    spikes = find_spikes(stereo.mean(axis=1), rate)
    seconds = len(stereo) / rate
    return {'seconds': seconds, 'spikes': len(spikes), 'per_minute': len(spikes) / seconds * 60 if seconds else 0,
            'peak': float(np.abs(stereo).max()) if len(stereo) else 0.0, 'times': [s / rate for s in spikes]}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('captures', nargs='+')
    parser.add_argument('--format', choices=('s16', 'f32'))
    parser.add_argument('--rate', type=int)
    options = parser.parse_args()
    for path in options.captures:
        fmt = options.format or ('f32' if 'f32' in Path(path).name else 's16')
        rate = options.rate or (48000 if fmt == 'f32' else 44100)
        result = summarize(path, fmt, rate)
        first = ', '.join(f'{t:.3f}' for t in result['times'][:8])
        print(f'{path}: {result["seconds"]:.1f} s, {result["spikes"]} spikes ({result["per_minute"]:.0f}/min), '
              f'peak {result["peak"]:.3f}; first at {first or "-"} s')
    return 0


if __name__ == '__main__':
    sys.exit(main())
