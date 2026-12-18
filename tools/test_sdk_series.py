#!/usr/bin/env python3
"""Any360's ReXGlue patch series (sdk/rexglue-sdk/patches) against the pinned release (sdk/rexglue-sdk/baseline.env).

Every patch applies, in name order, to the release commit in a scratch index of the source clone sdk/build-rexglue.ps1
keeps (<shared>/src, the shared folder being $ANY360_REXGLUE_DIR or rexglue-sdk beside this checkout); the clone's files
and index are left as they are. The series changes only the code generator: its source and its embedded templates.
"""
import os
import re
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SERIES = ROOT / 'sdk' / 'rexglue-sdk'
CODEGEN_PATHS = ('src/codegen/', 'resources/templates/codegen/')


def baseline():
    values = {}
    for line in (SERIES / 'baseline.env').read_text(encoding='utf-8').splitlines():
        if line.strip() and not line.lstrip().startswith('#'):
            key, value = line.split('=', 1)
            values[key.strip()] = value.strip()
    return values


def patches():
    return sorted((SERIES / 'patches').glob('*.patch'))


def source_clone():
    shared = Path(os.environ['ANY360_REXGLUE_DIR']) if os.environ.get('ANY360_REXGLUE_DIR') else ROOT.parent / 'rexglue-sdk'
    return shared / 'src'


def apply_series(src, commit, series):
    """The first patch that does not apply after the ones before it, with git's message; None when all apply."""
    with tempfile.TemporaryDirectory() as scratch:
        env = dict(os.environ, GIT_INDEX_FILE=str(Path(scratch) / 'index'))
        subprocess.run(['git', '-C', str(src), 'read-tree', commit], env=env, check=True, capture_output=True)
        for patch in series:
            run = subprocess.run(['git', '-C', str(src), 'apply', '--cached', str(patch)], env=env,
                                 capture_output=True, text=True)
            if run.returncode:
                return f'{patch.name}: {run.stderr.strip()}'
    return None


class Series(unittest.TestCase):
    def test_names_are_numbered_in_order(self):
        names = [p.name for p in patches()]
        self.assertTrue(names)
        numbers = [int(re.match(r'(\d{4})-', n).group(1)) for n in names]
        self.assertEqual(numbers, list(range(1, len(names) + 1)), names)

    def test_patches_change_only_the_code_generator(self):
        for patch in patches():
            for path in re.findall(r'^diff --git a/(\S+) ', patch.read_text(encoding='utf-8'), re.M):
                self.assertTrue(path.startswith(CODEGEN_PATHS), f'{patch.name} changes {path}')

    def test_series_applies_to_the_release(self):
        src = source_clone()
        self.assertTrue((src / '.git').exists(), f'no ReXGlue source at {src}: run sdk/build-rexglue.ps1 once')
        failure = apply_series(src, baseline()['SDK_COMMIT'], patches())
        self.assertIsNone(failure)
        print(f'sdk_series_tests: {len(patches())} patches apply to ReXGlue {baseline()["SDK_TAG"]}')


if __name__ == '__main__':
    unittest.main()
