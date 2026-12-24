#!/usr/bin/env python3
"""tools/d3d_layout_map.py run afresh on each title with a committed layout (titles/<title>/d3d_layout.json): every
field the committed layout reads is still read, with the same value (skipped when the title's generated code, or that
of the reference, Crackdown, is not on this machine). A field the mapper stops reading would be
0xFFFFFFFF in the title's generated header, and the natives that read it would stop being bound.

    python tools/test_d3d_layout_map.py
"""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import inventory  # noqa: E402  (a title's generated folders)

ROOT = Path(__file__).resolve().parent.parent


def generated(title):
    for config in ('progress.json', 'pipeline.json'):
        path = ROOT / 'titles' / title / config
        if path.exists():
            folder = json.loads(path.read_text(encoding='utf-8')).get('generated')
            if isinstance(folder, list):
                return False
            if folder:
                return bool(inventory.generated_files(folder, '*recomp*.cpp'))
    return False


def main():
    failures = 0
    titles = sorted(p.parent.name for p in (ROOT / 'titles').glob('*/d3d_layout.json'))
    with tempfile.TemporaryDirectory() as tmp:
        for title in titles:
            if not generated(title) or not generated('crackdown'):
                print(f'{title}: skipped, its generated code is not on this machine')
                continue
            committed = json.loads((ROOT / 'titles' / title / 'd3d_layout.json').read_text(encoding='utf-8'))['fields']
            out = Path(tmp) / f'{title}.json'
            run = subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'd3d_layout_map.py'), title, '--out', str(out)],
                                 capture_output=True, text=True)
            if run.returncode:
                print(f'{title}: the mapper failed\n{run.stdout}{run.stderr}')
                failures += 1
                continue
            fresh = json.loads(out.read_text(encoding='utf-8'))['fields']
            missing = sorted(f for f in committed if f not in fresh)
            changed = sorted(f for f in committed if f in fresh and fresh[f]['value'] != committed[f]['value'])
            added = sorted(f for f in fresh if f not in committed)
            print(f'{title}: {len(committed)} fields committed, {len(fresh)} read now; missing {missing}; '
                  f'changed {changed}; new {len(added)}')
            failures += bool(missing) + bool(changed)
    print(f'test_d3d_layout_map: {len(titles)} titles, {failures} failing')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
