"""Log a phone's temperatures and clocks over adb while the game runs (no root).

Every --interval seconds one `adb shell` reads:
  dumpsys thermalservice   HAL temperatures (AP, SKIN, BAT, ...), in degrees C
  /sys/class/kgsl/kgsl-3d0 clock_mhz, gpu_busy_percentage, temp (milli-C)
  cpufreq policy*/scaling_cur_freq (kHz) per CPU cluster
  pidof <package>:game     whether the game process is alive
and appends one CSV row. Stops after --minutes, or when the game has been gone
for 3 samples after it was seen. Battery power is not readable by adb without
root; the game logs it ("Power sample") when /sdcard/nfsu2/bridge_profile exists.

Usage: phone_thermal_log.py <out.csv> [--minutes 15] [--interval 5] [--package com.nfsu2.androidevolved]
"""
import argparse
import csv
import os
import re
import subprocess
import sys
import time

PROBE = (
    "dumpsys thermalservice | sed -n '/Current temperatures from HAL/,/Current cooling/p'; "
    "echo GPU_MHZ $(cat /sys/class/kgsl/kgsl-3d0/clock_mhz 2>/dev/null); "
    "echo GPU_BUSY $(cat /sys/class/kgsl/kgsl-3d0/gpu_busy_percentage 2>/dev/null); "
    "echo GPU_TEMP $(cat /sys/class/kgsl/kgsl-3d0/temp 2>/dev/null); "
    "for p in /sys/devices/system/cpu/cpufreq/policy*; do echo CPU ${p##*policy} $(cat $p/scaling_cur_freq); done; "
    "echo PID $(pidof {package}:game)"
)
TEMP_RE = re.compile(r'Temperature\{mValue=([-0-9.]+), mType=\d+, mName=([A-Za-z0-9_]+)')


def parse_probe(text):
    """Probe output -> dict of column -> value (floats; game_running 0/1)."""
    row = {}
    in_hal = False
    for line in text.splitlines():
        if 'Current temperatures from HAL' in line:
            in_hal = True
            continue
        if 'Current cooling' in line:
            in_hal = False
        match = TEMP_RE.search(line)
        if match and in_hal:
            row['temp_' + match[2]] = float(match[1])
            continue
        parts = line.split()
        if not parts:
            continue
        if parts[0] == 'GPU_MHZ' and len(parts) > 1:
            row['gpu_mhz'] = float(parts[1])
        elif parts[0] == 'GPU_BUSY' and len(parts) > 1:
            row['gpu_busy'] = float(parts[1].rstrip('%'))
        elif parts[0] == 'GPU_TEMP' and len(parts) > 1:
            row['temp_GPU'] = float(parts[1]) / 1000.0
        elif parts[0] == 'CPU' and len(parts) > 2:
            row['cpu' + parts[1] + '_mhz'] = float(parts[2]) / 1000.0
        elif parts[0] == 'PID':
            row['game_running'] = 1.0 if len(parts) > 1 else 0.0
    return row


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('out')
    parser.add_argument('--minutes', type=float, default=15)
    parser.add_argument('--interval', type=float, default=5)
    parser.add_argument('--package', default='com.nfsu2.androidevolved')
    options = parser.parse_args()
    env = dict(os.environ, MSYS_NO_PATHCONV='1')
    columns, rows, seen, gone = None, [], False, 0
    deadline = time.time() + options.minutes * 60
    while time.time() < deadline:
        started = time.time()
        result = subprocess.run(['adb', 'shell', PROBE.replace('{package}', options.package)],
                                capture_output=True, text=True, env=env)
        row = {'time': time.strftime('%H:%M:%S')}
        row.update(parse_probe(result.stdout))
        rows.append(row)
        columns = list(dict.fromkeys((columns or []) + list(row)))
        with open(options.out, 'w', newline='') as file:
            writer = csv.DictWriter(file, fieldnames=columns)
            writer.writeheader()
            writer.writerows(rows)
        running = row.get('game_running') == 1.0
        seen = seen or running
        gone = 0 if running else gone + 1
        print(row, flush=True)
        if seen and gone >= 3:
            break
        time.sleep(max(0.0, options.interval - (time.time() - started)))
    return 0


if __name__ == '__main__':
    sys.exit(main())
