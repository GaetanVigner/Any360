#!/usr/bin/env python3
"""Any360's ReXGlue patch series (sdk/rexglue-sdk/patches) against the pinned release (sdk/rexglue-sdk/baseline.env).

Every patch applies, in name order, to the release commit in a scratch index of the source clone sdk/build-rexglue.ps1
keeps (<shared>/src, the shared folder being $ANY360_REXGLUE_DIR or rexglue-sdk beside this checkout); the clone's files
and index are left as they are. The series changes only the code generator: its source and its embedded templates.
The Linux runtime patches (sdk/rexglue-sdk/runtime-linux, applied after the base runtime's set by
sdk/build-rexglue-linux.sh) are numbered in order, apply in order to the release with the base runtime's set before
them (taken from the Crackdown port's repository, the parent of port_src in titles/crackdown/pipeline.json, at the
commit sdk/rexglue-sdk/base/base.env names), and each adds a unit test to the release's unit_tests. The base folder's patches are those windows-base.txt lists, with the same SHA-256.
"""
import hashlib
import io
import json
import tarfile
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


def patches(folder='patches'):
    return sorted((SERIES / folder).glob('*.patch'))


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


def base_series(scratch):
    """The base runtime's patch files, as sdk/build-rexglue-linux.sh applies them, written to scratch."""
    env = {}
    for line in (SERIES / 'base' / 'base.env').read_text(encoding='utf-8').splitlines():
        if line.strip() and not line.startswith('#'):
            key, value = line.split('=', 1)
            env[key] = value.strip()
    pipeline = json.loads((ROOT / 'titles' / 'crackdown' / 'pipeline.json').read_text(encoding='utf-8'))
    repo = Path(pipeline['port_src']).parent
    archive = subprocess.run(['git', '-C', str(repo), 'archive', env['BASE_COMMIT'], env['BASE_PATCH_DIR']],
                             capture_output=True, check=True).stdout
    out = Path(scratch)
    with tarfile.open(fileobj=io.BytesIO(archive)) as tar:
        for member in tar.getmembers():
            if member.isfile() and member.name.endswith('.patch'):
                (out / Path(member.name).name).write_bytes(tar.extractfile(member).read())
    for patch in patches('base'):
        (out / patch.name).write_bytes(patch.read_bytes())
    return [p for p in sorted(out.glob('*.patch')) if not p.name.endswith('.windows.patch')]


def changed_paths(patch):
    return re.findall(r'^diff --git a/(\S+) ', patch.read_text(encoding='utf-8'), re.M)


class Series(unittest.TestCase):
    def test_names_are_numbered_in_order(self):
        for folder in ('patches', 'runtime-linux'):
            names = [p.name for p in patches(folder)]
            self.assertTrue(names, folder)
            numbers = [int(re.match(r'(\d{4})-', n).group(1)) for n in names]
            self.assertEqual(numbers, list(range(1, len(names) + 1)), names)

    def test_linux_runtime_patches_add_a_unit_test(self):
        for patch in patches('runtime-linux'):
            paths = changed_paths(patch)
            self.assertIn('tests/unit/CMakeLists.txt', paths, patch.name)
            self.assertTrue(any(p.startswith('tests/unit/') and p.endswith('_test.cpp') for p in paths), patch.name)
            self.assertIn('[any360]', patch.read_text(encoding='utf-8'), patch.name)

    def test_base_patches_are_the_windows_base(self):
        listed = dict(line.split('=', 1) for line in
                      (SERIES / 'base' / 'windows-base.txt').read_text(encoding='utf-8').split())
        self.assertTrue(listed)
        for patch in patches('base'):
            self.assertEqual(hashlib.sha256(patch.read_bytes()).hexdigest().upper(), listed.get(patch.name), patch.name)

    def test_patches_change_only_the_code_generator(self):
        for patch in patches():
            for path in changed_paths(patch):
                self.assertTrue(path.startswith(CODEGEN_PATHS), f'{patch.name} changes {path}')

    def test_series_applies_to_the_release(self):
        src = source_clone()
        self.assertTrue((src / '.git').exists(), f'no ReXGlue source at {src}: run sdk/build-rexglue.ps1 once')
        failure = apply_series(src, baseline()['SDK_COMMIT'], patches())
        self.assertIsNone(failure)
        print(f'sdk_series_tests: {len(patches())} patches apply to ReXGlue {baseline()["SDK_TAG"]}')

    def test_linux_runtime_patches_apply_to_the_release(self):
        src = source_clone()
        self.assertTrue((src / '.git').exists(), f'no ReXGlue source at {src}: run sdk/build-rexglue.ps1 once')
        with tempfile.TemporaryDirectory() as scratch:
            base = base_series(scratch)
            self.assertIsNone(apply_series(src, baseline()['SDK_COMMIT'], base + patches('runtime-linux')))
        print(f'sdk_series_tests: {len(base)} base and {len(patches("runtime-linux"))} Linux runtime patches apply')


if __name__ == '__main__':
    unittest.main()
