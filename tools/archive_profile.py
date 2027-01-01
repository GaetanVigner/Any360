#!/usr/bin/env python3
"""Copies profile reports into an archive folder without the paths of the machine that made them: a lambda's source path
("lambda at X:\\...\\layer\\gfx\\src\\file.cpp") keeps what follows the checkout ("layer\\gfx\\src\\file.cpp").

  python -I tools/archive_profile.py <report>... <docs/perf/archive/date-step> [--name title]

--name names the copy of a single report's files <title>.<file name>.
"""
import argparse
import re
from pathlib import Path

# A path from its drive to its last name; folder names may hold spaces and parentheses, the last name may not.
PATH = re.compile(r'\b[A-Za-z]:[\\/](?:[^\\/:*?"<>|,\r\n\']+[\\/])*[^\\/:*?"<>|,\r\n\'\s()`]*')
# The folders a path is kept from: the first of them it goes through.
KEPT = ('layer', 'rexglue-sdk', 'rexglue-sdk-src', 'src', 'include', 'tools', 'generated', 'bench', 'docs')


def relative(match):
    parts = re.split(r'([\\/])', match.group(0))
    names, separator = parts[2::2], parts[1]
    for i, name in enumerate(names[:-1]):
        if name.lower() in KEPT:
            rest = names[i:]
            if rest[0].lower() == 'rexglue-sdk-src':
                rest[0] = 'rexglue-sdk'
            return separator.join(rest)
    return names[-1]


def scrub(text):
    return PATH.sub(relative, text)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('reports', type=Path, nargs='+')
    parser.add_argument('folder', type=Path)
    parser.add_argument('--name')
    args = parser.parse_args()
    args.folder.mkdir(parents=True, exist_ok=True)
    for report in args.reports:
        out = args.folder / (f'{args.name}.{report.name}' if args.name else report.name)
        # newline='' keeps the report's own line ends
        with open(report, encoding='utf-8', errors='replace', newline='') as f:
            text = f.read()
        with open(out, 'w', encoding='utf-8', newline='') as f:
            f.write(scrub(text))
        print(out)


if __name__ == '__main__':
    main()
