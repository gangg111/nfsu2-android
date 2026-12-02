"""audio_clicks: spike detection on synthetic signals with known click positions.

Input: generated mono/stereo signals at 44.1 kHz (the game's stream rate), and a
small int16 stereo file in the capture format (interleaved little-endian).
"""
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import audio_clicks as tool  # noqa: E402

RATE = 44100


def tone(seconds=1.0, frequency=440.0, amplitude=0.5):
    t = np.arange(int(RATE * seconds)) / RATE
    return amplitude * np.sin(2 * np.pi * frequency * t)


def test_clean_loud_tones_have_no_spikes():
    # źródło: błąd przewidywania sześcianem z 4 sąsiadów dla A*sin(wn) wynosi najwyżej
    # A*(1-(4cos w - cos 2w)/3); f=5 kHz, fs=44.1 kHz: w=0.712, cos w=0.757, cos 2w=0.146
    # -> 0.9*(1-0.961) = 0.035 < 0.075 (próg); dla 440 Hz jeszcze mniej.
    assert tool.find_spikes(tone(frequency=440, amplitude=0.9), RATE) == []
    assert tool.find_spikes(tone(frequency=5000, amplitude=0.9), RATE) == []


def test_injected_wrapped_samples_are_found_at_their_positions():
    signal = tone()
    # źródło: zawinięta próbka 16-bit przy głośności głosu 0.1 = skok 65536*0.1/32768 = 0.2.
    for index in (10000, 30000):
        signal[index] += 0.2
    assert tool.find_spikes(signal, RATE) == [10000, 30000]


def test_spikes_closer_than_5ms_merge():
    signal = tone()
    # źródło: 5 ms przy 44.1 kHz = 220.5 próbki; 100 próbek odstępu to jedno zdarzenie,
    # wskazane w miejscu większego skoku (0.3 w 20000 wobec 0.15 w 20100).
    signal[20000] += 0.3
    signal[20100] -= 0.15
    assert tool.find_spikes(signal, RATE) == [20000]


def test_capture_file_summary(tmp_path):
    left = tone(seconds=2.0)
    left[44100] += 0.25
    stereo = np.stack([left, left], axis=1)
    path = tmp_path / 'audio_src_s16.raw'
    (np.round(stereo * 32767).astype('<i2')).tofile(path)
    result = tool.summarize(path, 's16', RATE)
    # źródło: 2 s sygnału, jedna wstawiona próbka w sekundzie 1.0 -> 30 na minutę.
    assert result['spikes'] == 1
    assert abs(result['times'][0] - 1.0) < 1e-9
    assert abs(result['seconds'] - 2.0) < 1e-9
    assert abs(result['per_minute'] - 30.0) < 1e-9
