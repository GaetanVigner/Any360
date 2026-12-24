#!/usr/bin/env python3
"""Turns a title's evidence windows into named ranges: titles/<title>/library_evidence.json lists, for each library
or middleware, a window of the image and what proves a function belongs to it (a regular expression over the
function's line as tools/library_scan.py --functions prints it: the address of the identical function in another
title, a system call it makes, a string it refers to). The range runs from the first to the last proven function
of the window, up to the start of the function after it (or the end of the last proven function when the next
function starts beyond the window, as at the end of a code module); {"exact": true} takes the window as it is. Prints the
ranges with how many of their functions are proven, and writes them as a "modules" list to paste into
titles/<title>/modules.json (whose _comment says in words what names each).

The image is the decrypted image of the title's code; a title made of several code modules (an executable and its
XEX DLLs, each loaded at its own address) gives each image with its load address, `path@0x88000000`, the images
separated by `;`; `-` when no decrypted image is at hand (the proofs then rest on the other titles' functions only).

  python tools/library_ranges.py <title> <decrypted image>[@base][;<image>@base ...] titles/<title>/library_evidence.json <out.json>
"""
import bisect
import json
import re
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))  # library_scan
import library_scan as ls  # noqa: E402


def images(spec):
    """[(path, base)] from `path[@base];path@base`."""
    out = []
    for part in spec.split(';'):
        path, _, base = part.partition('@')
        out.append((path, int(base, 0) if base else ls.BASE))
    return out


class Title:
    """A title's functions, the same functions in the other titles and the strings each function refers to."""

    def __init__(self, title, image_spec):
        data = {}
        for path in sorted((ROOT / 'titles').glob('*/progress.json')):
            cfg = json.loads(path.read_text(encoding='utf-8'))
            data[path.parent.name] = ls.scan(path.parent.name, cfg['generated'])
        self.target = data[title]
        self.starts = sorted(self.target)
        self.others = {name: defaultdict(list) for name in data if name != title}
        for name in self.others:
            for address, (count, digest, _) in data[name].items():
                if count >= ls.MIN:
                    self.others[name][digest].append(address)
        self.texts = defaultdict(list)
        last = self.starts[-1] + 4 * self.target[self.starts[-1]][0]
        for path, base in images(image_spec) if image_spec != '-' else []:
            for at, text in ls.string_references(Path(path).read_bytes(), self.starts[0], last, base):
                self.texts[self.starts[bisect.bisect_right(self.starts, at) - 1]].append(text)

    def line(self, address):
        count, digest, imports = self.target[address]
        marks = [f'{name} {self.others[name][digest][0]:08X}' for name in self.others
                 if count >= ls.MIN and digest in self.others[name]]
        return f'{"; ".join(marks)} calls {" ".join(imports)} ' + ' '.join(f'"{t}"' for t in self.texts[address])

    def ranges(self, entries, report=print):
        modules = []
        starts = self.starts
        for entry in entries:
            lo, hi = int(entry['from'], 16), int(entry['to'], 16)
            if entry.get('exact'):
                first, end, proven, n = lo, hi, 0, sum(1 for a in starts if lo <= a < hi)
            else:
                pattern = re.compile(entry['proof'])
                inside = [a for a in starts if lo <= a < hi]
                hits = [a for a in inside if pattern.search(self.line(a))]
                if not hits:
                    report(f'!! no proof for {entry["name"]} in {entry["from"]}-{entry["to"]}')
                    continue
                first = hits[0]
                after = bisect.bisect_right(starts, hits[-1])
                within = after < len(starts) and starts[after] <= hi
                end = starts[after] if within else hits[-1] + 4 * self.target[hits[-1]][0]
                proven, n = len(hits), sum(1 for a in starts if first <= a < end)
            report(f'{first:08X}-{end:08X} {entry["name"]:42s} {entry["kind"]:10s} {proven:4d} proven of {n:5d} functions')
            modules.append({'start': f'0x{first:08X}', 'end': f'0x{end:08X}', 'name': entry['name'],
                            'kind': entry['kind']})
        return modules


def main():
    title, image_spec, spec_path, out_path = sys.argv[1:5]
    modules = Title(title, image_spec).ranges(json.loads(Path(spec_path).read_text(encoding='utf-8')))
    Path(out_path).write_text(json.dumps({'modules': modules}, indent=1), encoding='utf-8')


if __name__ == '__main__':
    main()
