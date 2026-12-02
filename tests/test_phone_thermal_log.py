"""phone_thermal_log: parsing one probe result.

Input: the text one `adb shell` probe prints on the SM-F966B (format copied from
a real run on 2026-11-30: dumpsys thermalservice HAL section, kgsl and cpufreq).
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import phone_thermal_log as tool  # noqa: E402

SAMPLE = """Current temperatures from HAL:
\tTemperature{mValue=37.6, mType=0, mName=AP, mStatus=0}
\tTemperature{mValue=31.3, mType=2, mName=BAT, mStatus=0}
\tTemperature{mValue=37.1, mType=3, mName=SKIN, mStatus=0}
Current cooling devices from HAL:
\tCoolingDevice{mValue=0, mType=2, mName=gpu}
GPU_MHZ 160
GPU_BUSY 8 %
GPU_TEMP 39600
CPU 0 1017600
CPU 6 2745600
PID 12345
"""


def test_parse_probe_values():
    row = tool.parse_probe(SAMPLE)
    # źródło: wartości przepisane ręcznie z SAMPLE (kHz/1000 = MHz, mC/1000 = C).
    assert row == {'temp_AP': 37.6, 'temp_BAT': 31.3, 'temp_SKIN': 37.1, 'gpu_mhz': 160.0, 'gpu_busy': 8.0,
                   'temp_GPU': 39.6, 'cpu0_mhz': 1017.6, 'cpu6_mhz': 2745.6, 'game_running': 1.0}


def test_game_not_running():
    # źródło: pusty pidof daje samo "PID".
    assert tool.parse_probe('PID\n')['game_running'] == 0.0
