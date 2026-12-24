#!/usr/bin/env python3
"""Any360's ReXGlue patch series (sdk/rexglue-sdk/patches) against the pinned release (sdk/rexglue-sdk/baseline.env).

Every patch applies, in name order, to the release commit in a scratch index of the source clone sdk/build-rexglue.ps1
keeps (<shared>/src, the shared folder being $ANY360_REXGLUE_DIR or rexglue-sdk beside this checkout); the clone's files
and index are left as they are. The series changes only the code generator: its source and its embedded templates.
The Linux runtime patches (sdk/rexglue-sdk/runtime-linux, applied after the base runtime's set by
sdk/build-rexglue-linux.sh) are numbered in order, apply in order to the release with the base runtime's set before
them (taken from the Crackdown port's repository, the parent of port_src in titles/crackdown/pipeline.json, at the
commit sdk/rexglue-sdk/base/base.env names), and each adds a unit test to the release's unit_tests. The base folder's patches are those windows-base.txt lists, with the same SHA-256.
The install patches (sdk/rexglue-sdk/install, applied to an installed SDK by both build scripts) change only
lib/cmake/rexglue and apply to the release's files at their installed paths. The x86-64-v3 check the series adds to
the translated code's header refuses, with the suite's C++ compiler ($ANY360_CXX, else clang++ on the PATH), code
compiled with -msse4.1 or for x86-64-v2 and accepts the options the install patch gives translated code.
The fused vector multiply-add and dot product helpers the series adds to that header are built for x86-64-v3 and for
SSE4.1 (tools/test_sdk_series_vmadd.cpp): both give the same bits, and the reference's, on special and random values.
"""
import shutil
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


def simde_include():
    return source_clone().parent / ('win-amd64' if os.name == 'nt' else 'linux-amd64') / 'include'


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


INSTALLED_FILES = {'lib/cmake/rexglue/': 'cmake/'}


def added_lines(patch, path):
    """The lines a patch adds to path, in order."""
    lines, current = [], None
    for line in patch.read_text(encoding='utf-8').splitlines():
        if line.startswith('+++ '):
            current = line[6:] if line.startswith('+++ b/') else None
        elif current == path and line.startswith('+'):
            lines.append(line[1:])
    return lines


def compiler():
    return os.environ.get('ANY360_CXX') or shutil.which('clang++')


def changed_paths(patch):
    return re.findall(r'^diff --git a/(\S+) ', patch.read_text(encoding='utf-8'), re.M)


class Series(unittest.TestCase):
    def test_names_are_numbered_in_order(self):
        for folder in ('patches', 'runtime-linux', 'install'):
            names = [p.name for p in patches(folder)]
            self.assertTrue(names, folder)
            numbers = [int(re.match(r'(\d{4})-', n).group(1)) for n in names]
            self.assertEqual(numbers, list(range(1, len(names) + 1)), names)

    def test_install_patches_change_only_the_cmake_package(self):
        self.assertTrue(patches('install'))
        for patch in patches('install'):
            for path in changed_paths(patch):
                self.assertTrue(path.startswith(tuple(INSTALLED_FILES)), f'{patch.name} changes {path}')

    def test_install_patches_apply_to_the_release_files(self):
        src = source_clone()
        self.assertTrue((src / '.git').exists(), f'no ReXGlue source at {src}: run sdk/build-rexglue.ps1 once')
        with tempfile.TemporaryDirectory() as scratch:
            for patch in patches('install'):
                for path in changed_paths(patch):
                    prefix = next(p for p in INSTALLED_FILES if path.startswith(p))
                    source = INSTALLED_FILES[prefix] + path[len(prefix):]
                    blob = subprocess.run(['git', '-C', str(src), 'show', f'{baseline()["SDK_COMMIT"]}:{source}'],
                                          capture_output=True, check=True).stdout
                    target = Path(scratch) / path
                    target.parent.mkdir(parents=True, exist_ok=True)
                    target.write_bytes(blob)
            env = dict(os.environ, GIT_CEILING_DIRECTORIES=str(Path(scratch).parent))
            for patch in patches('install'):
                run = subprocess.run(['git', 'apply', str(patch)], cwd=scratch, env=env, capture_output=True,
                                     text=True)
                self.assertEqual(run.returncode, 0, f'{patch.name}: {run.stderr.strip()}')

    def test_translated_code_requires_x86_64_v3(self):
        cxx = compiler()
        self.assertTrue(cxx, 'no C++ compiler: set ANY360_CXX or put clang++ on the PATH')
        guard = added_lines(SERIES / 'patches' / '0003-translated-code-x86-64-v3-check.patch',
                            'resources/templates/codegen/pch_h.inja')
        self.assertIn('#error "translated code is compiled for x86-64-v3 (-march=x86-64-v3)"', guard)
        options = None
        for line in added_lines(patches('install')[0], 'lib/cmake/rexglue/rexglue_helpers.cmake'):
            match = re.search(r'target_compile_options\(\$\{target_name\} PRIVATE (-march=[^)]*)\)', line)
            if match:
                options = match.group(1).split()
        self.assertEqual(options, ['-march=x86-64-v3', '-ffp-contract=off'])
        with tempfile.TemporaryDirectory() as scratch:
            source = Path(scratch) / 'guard.cpp'
            source.write_text('\n'.join(guard) + '\nint main() { return 0; }\n', encoding='utf-8')
            def compile_with(flags):
                return subprocess.run([cxx, '-fsyntax-only', *flags, str(source)], capture_output=True, text=True)
            accepted = compile_with(options)
            self.assertEqual(accepted.returncode, 0, accepted.stderr)
            for flags in (['-msse4.1'], ['-march=x86-64-v2'], ['-march=x86-64-v3', '-mno-movbe']):
                refused = compile_with(flags)
                self.assertNotEqual(refused.returncode, 0, flags)
                self.assertIn('x86-64-v3', refused.stderr, flags)

    def test_vector_multiply_add_rounds_once(self):
        cxx = compiler()
        self.assertTrue(cxx, 'no C++ compiler: set ANY360_CXX or put clang++ on the PATH')
        helpers = added_lines(SERIES / 'patches' / '0004-fused-vector-multiply-add.patch',
                              'resources/templates/codegen/pch_h.inja')
        self.assertIn('inline simde__m128 simde_mm_vmaddfp(simde__m128 a, simde__m128 b, simde__m128 c) {', helpers)
        builders = added_lines(SERIES / 'patches' / '0004-fused-vector-multiply-add.patch',
                               'src/codegen/builders/vector.cpp')
        for helper in ('vmaddfp', 'vnmsubfp', 'vmsum3fp', 'vmsum4fp'):
            self.assertTrue(any(f'rex::ppc::simde_mm_{helper}(' in line for line in builders), helper)
        include = simde_include()
        self.assertTrue((include / 'simde' / 'x86' / 'fma.h').exists(), f'no SIMDe headers under {include}')
        with tempfile.TemporaryDirectory() as scratch:
            (Path(scratch) / 'vmadd.h').write_text('\n'.join(helpers) + '\n', encoding='utf-8')
            common = ['-std=c++17', '-O2', '-ffp-contract=off', f'-I{scratch}', f'-I{include}',
                      str(ROOT / 'tools' / 'test_sdk_series_vmadd.cpp')]
            macros = subprocess.run([cxx, '-E', '-dM', '-march=x86-64-v3', f'-I{include}',
                                     str(Path(scratch) / 'vmadd.h')], capture_output=True, text=True)
            self.assertIn('REX_PPC_FMA_ASM', macros.stdout, macros.stderr)
            outputs = {}
            for name, flags in (('v3', ['-march=x86-64-v3']), ('emulated', ['-msse4.1'])):
                exe = Path(scratch) / f'vmadd_{name}.exe'
                built = subprocess.run([cxx, *flags, *common, '-o', str(exe)], capture_output=True, text=True)
                self.assertEqual(built.returncode, 0, built.stderr)
                run = subprocess.run([str(exe)], capture_output=True, text=True)
                self.assertEqual(run.returncode, 0, f'{name}: ' + run.stdout[-2000:])
                outputs[name] = run.stdout
            self.assertEqual(outputs['v3'], outputs['emulated'])
            print(f'sdk_series_tests: vmaddfp/vnmsubfp/vmsum fused and emulated agree on '
                  f'{outputs["v3"].count(chr(10)) - 1} values, 0 different from the reference')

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
