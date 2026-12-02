#!/usr/bin/env python3
"""Merge seed lists for the catalog step (README pipeline step 3 -> step 4).

  merge_seeds.py <out.json> <seeds.json> [<seeds.json> ...]

Keeps the first entry of every address, in input order (vtable seeds, then RTTI).
"""
import json, sys


def main(out, inputs):
    seen, merged = set(), []
    for path in inputs:
        with open(path, encoding='utf-8') as fh:
            for seed in json.load(fh):
                if seed['address'] not in seen:
                    seen.add(seed['address'])
                    merged.append(seed)
    with open(out, 'w', encoding='utf-8', newline='\n') as fh:
        json.dump(merged, fh, indent=1)
    print(f'[*] {len(merged)} seeds -> {out}')


if __name__ == '__main__':
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2:])
