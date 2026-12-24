"""The reference runtime's exports that do no work (REX_EXPORT_STUB in its source), one name a line.

A stub computes nothing and returns, so it is no reference for a call's speed: tools/perf_index.py shows such a row's
versus as "stub", with no speedup and no ceiling, and tools/abi_limits.py leaves it out.
  python -I tools/reference_stubs.py <the reference SDK's source folder>   (writes docs/perf/reference_stubs.txt)
"""
import pathlib
import re
import sys

STUB = re.compile(r'REX_EXPORT_STUB\(__imp__([A-Za-z0-9_]+)\)')
OUT = pathlib.Path(__file__).resolve().parent.parent / 'docs' / 'perf' / 'reference_stubs.txt'


def main():
    source = pathlib.Path(sys.argv[1])
    names = set()
    for path in source.rglob('*.cpp'):
        names.update(STUB.findall(path.read_text(encoding='utf-8', errors='replace')))
    if not names:
        sys.exit(f'reference_stubs: no REX_EXPORT_STUB under {source}')
    OUT.write_text(''.join(f'{n}\n' for n in sorted(names)), encoding='utf-8')
    print(f'reference_stubs: {len(names)} stubs to {OUT}')


if __name__ == '__main__':
    main()
