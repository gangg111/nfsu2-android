"""Map host-divergence hits (NFS_HOST_DIVERGENCE builds) to game instructions.

Input:
  log   logcat text with lines written by host_divergence::report():
        "Host divergence float-cast-overflow site=+0x1234 func=004e1740 hits=10 new=3"
  lib   the UNSTRIPPED libnfsu2_android.so of the same build (line tables), e.g.
        android/app/build/intermediates/cxx/Debug/<hash>/obj/arm64-v8a/libnfsu2_android.so

Each site is a return address after a call to the sanitizer handler; the call is
the instruction before it (AArch64: 4 bytes). llvm-symbolizer resolves it with
inline frames; the innermost frame in a generated recomp_*.c file is the lifted
statement, which carries the guest instruction as "/* 0xVA: mnemonic ... */".

Usage: host_divergence_sites.py <log> <lib> [--symbolizer PATH]
"""
import argparse
import re
import subprocess
import sys
from pathlib import Path

DEFAULT_SYMBOLIZER = r'C:\Android\sdk\ndk\28.2.13676358\toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-symbolizer.exe'
SITE_RE = re.compile(r'Host divergence float-cast-overflow site=\+0x([0-9a-fA-F]+) func=([0-9a-fA-F]{8}) hits=(\d+)')
GUEST_RE = re.compile(r'/\* (0x[0-9A-Fa-f]{8}): ([^*]*?) \*/')
FUNC_RE = re.compile(r'^void sub_([0-9A-F]{8})\(void\)')


def parse_log(lines):
    """{offset: (guest function at first hit, highest total hits)} from report lines."""
    sites = {}
    for line in lines:
        match = SITE_RE.search(line)
        if not match:
            continue
        offset, func, hits = int(match[1], 16), int(match[2], 16), int(match[3])
        known = sites.get(offset)
        sites[offset] = (known[0] if known else func, max(hits, known[1] if known else 0))
    return sites


def parse_symbolizer(text):
    """llvm-symbolizer output -> list per address of [(function, file, line)] innermost first."""
    blocks, frames, pending = [], [], None
    for line in text.splitlines():
        if not line.strip():
            if frames or pending is not None:
                blocks.append(frames)
            frames, pending = [], None
            continue
        if pending is None:
            pending = line.strip()
            continue
        location = line.strip()
        match = re.match(r'^(.*):(\d+):(\d+)$', location) or re.match(r'^(.*):(\d+)$', location)
        frames.append((pending, match[1] if match else location, int(match[2]) if match else 0))
        pending = None
    if frames:
        blocks.append(frames)
    return blocks


def pick_frame(frames):
    """Innermost frame in a generated game file (recomp_NNNN.c), else None."""
    for function, path, line in frames:
        if re.search(r'recomp_\d+\.c$', path.replace('\\', '/')) and line > 0:
            return function, path, line
    return None


def guest_instruction(source_lines, line):
    """(VA, instruction) on the lifted statement at 1-based `line`; the lifter puts the
    comment on the same line, or (multi-statement SIMD) on the line after."""
    for index in (line - 1, line):
        if 0 <= index < len(source_lines):
            match = GUEST_RE.search(source_lines[index])
            if match:
                return int(match[1], 16), match[2].strip()
    return None, None


def enclosing_function(source_lines, line):
    for index in range(min(line, len(source_lines)) - 1, -1, -1):
        match = FUNC_RE.match(source_lines[index])
        if match:
            return int(match[1], 16)
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('log')
    parser.add_argument('lib')
    parser.add_argument('--symbolizer', default=DEFAULT_SYMBOLIZER)
    options = parser.parse_args()
    sites = parse_log(Path(options.log).read_text(errors='replace').splitlines())
    if not sites:
        print('no "Host divergence" lines in the log')
        return 1
    offsets = sorted(sites)
    query = '\n'.join(hex(offset - 4) for offset in offsets) + '\n'
    result = subprocess.run([options.symbolizer, '--obj', options.lib, '--inlines', '--relativenames'],
                            input=query, capture_output=True, text=True, check=True)
    blocks = parse_symbolizer(result.stdout)
    if len(blocks) != len(offsets):
        raise SystemExit(f'symbolizer returned {len(blocks)} answers for {len(offsets)} sites')
    cache = {}
    rows = []
    for offset, frames in zip(offsets, blocks):
        func_at_hit, hits = sites[offset]
        frame = pick_frame(frames)
        va = text = owner = None
        where = frames[0][1] + ':' + str(frames[0][2]) if frames else '?'
        if frame:
            path = Path(frame[1])
            if path.exists():
                source = cache.setdefault(path, path.read_text(errors='replace').splitlines())
                va, text = guest_instruction(source, frame[2])
                owner = enclosing_function(source, frame[2])
            where = f'{path.name}:{frame[2]}'
        rows.append((hits, offset, va, text, owner, func_at_hit, where, frames[0][0] if frames else '?'))
    print(f'{"hits":>8}  {"guest VA":>10}  {"function":>10}  instruction / location')
    for hits, offset, va, text, owner, func_at_hit, where, innermost in sorted(rows, reverse=True):
        guest = f'0x{va:08X}' if va is not None else '?'
        function = f'{owner:08X}' if owner is not None else f'~{func_at_hit:08X}'
        print(f'{hits:>8}  {guest:>10}  {function:>10}  {text or "(no guest comment)"}  [{where}, +0x{offset:x}, {innermost}]')
    return 0


if __name__ == '__main__':
    sys.exit(main())
