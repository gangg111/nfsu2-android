#!/usr/bin/env python3
"""Stage the owner's game files for a private full APK (gradle -PnfsBundleData=<out>).

  stage_bundle_data.py <game root> <out dir>

Writes <out>/game/<same layout as Internal storage/nfsu2> as hard links (same volume,
no extra disk space; falls back to copies) and <out>/game/manifest.txt with one
"size TAB relative/path" line per file, which the launcher (BundledData.java) uses
to copy the files to the device. The result contains game assets: never publish it.
"""
import hashlib, os, shutil, sys

ENTRIES = ['CARS', 'CREDITS', 'FRONTEND', 'GLOBAL', 'LANGUAGES', 'MOVIES', 'NIS',
           'SDATA', 'SOUND', 'SUBTITLES', 'TRACKS', 'memcard', 'SPEED2.EXE',
           '00000000.016', '00000000.256', 'filelist.txt', 'foobar', 'server.cfg', 'server.dll']
EXPECTED = 'f9dd86c054878ce6276beb07c1fd61874f7a1e4bf1f241b084c65b73e24168a7'


def main():
    root, out = sys.argv[1], sys.argv[2]
    exe = os.path.join(root, 'SPEED2.EXE')
    if hashlib.sha256(open(exe, 'rb').read()).hexdigest() != EXPECTED:
        sys.exit('This SPEED2.EXE is not the validated game build.')
    game = os.path.join(out, 'game')
    os.makedirs(out, exist_ok=True)
    if os.path.exists(game):
        shutil.rmtree(game)
    files = []
    for entry in ENTRIES:
        src = os.path.join(root, entry)
        if os.path.isfile(src):
            files.append(entry)
        elif os.path.isdir(src):
            for d, _, names in os.walk(src):
                for n in names:
                    files.append(os.path.relpath(os.path.join(d, n), root).replace(os.sep, '/'))
        else:
            print(f'[skip] not in this installation: {entry}')
    total = 0
    with open(os.path.join(out, 'manifest.tmp'), 'w', encoding='utf-8', newline='\n') as manifest:
        for rel in sorted(files):
            if '\t' in rel or '\n' in rel:
                sys.exit(f'Unsupported file name: {rel!r}')
            src = os.path.join(root, rel)
            dst = os.path.join(game, rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            try:
                os.link(src, dst)
            except OSError:
                shutil.copy2(src, dst)
            size = os.path.getsize(src)
            total += size
            manifest.write(f'{size}\t{rel}\n')
    os.replace(os.path.join(out, 'manifest.tmp'), os.path.join(game, 'manifest.txt'))
    print(f'{len(files)} files, {total} bytes staged in {game}')


if __name__ == '__main__':
    main()
