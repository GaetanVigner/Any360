"""Tests for archive_profile: no path of the machine stays in an archived report."""
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import archive_profile  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent


class Scrub(unittest.TestCase):
    def test_a_path_keeps_what_follows_the_checkout(self):
        for before, after in (
                (r'`lambda at F:\Any360\any360-bind-x\layer\gfx\src\vulkan\renderer.cpp:12:3`',
                 r'`lambda at layer\gfx\src\vulkan\renderer.cpp:12:3`'),
                (r'lambda at F:\The game\recomp-bind-ready\tools\rexglue-sdk\src\a.cpp>', r'lambda at tools\rexglue-sdk\src\a.cpp>'),
                (r'at D:\x\out\rexglue-sdk-src\src\kernel\a.cpp', r'at rexglue-sdk\src\kernel\a.cpp'),
                (r'C:\Users\someone\AppData\Local\thing.exe', 'thing.exe'),
                ('F:/w/any360/layer/sys/src/a.cpp', 'layer/sys/src/a.cpp'),
                ('called,82A525C8,any360::sys::X::Y,9.031,,', 'called,82A525C8,any360::sys::X::Y,9.031,,')):
            self.assertEqual(archive_profile.scrub(before), after)

    def test_the_copy_is_named_and_keeps_its_line_ends(self):
        with tempfile.TemporaryDirectory() as folder:
            report = Path(folder) / 'profile.txt'
            report.write_bytes(b'a F:\\w\\layer\\b.cpp\r\nc\r\n')
            old, sys.argv = sys.argv, ['archive_profile', str(report), str(Path(folder) / 'out'), '--name', 'game']
            try:
                archive_profile.main()
            finally:
                sys.argv = old
            self.assertEqual((Path(folder) / 'out' / 'game.profile.txt').read_bytes(), b'a layer\\b.cpp\r\nc\r\n')

    def test_the_title_profiles_hold_no_path(self):
        for path in (ROOT / 'docs' / 'perf' / 'archive' / '2026-12-31-title-profiles').glob('*.profile.*'):
            self.assertIsNone(archive_profile.PATH.search(path.read_text(encoding='utf-8')), path.name)

    def test_no_account_name_in_the_repository(self):
        found = subprocess.run(['git', 'grep', '-noiE', r'\b[a-z]:[\\/]+users[\\/]+[a-z0-9<][^\\/ ]*'], cwd=ROOT,
                               capture_output=True, text=True, encoding='utf-8', errors='replace').stdout.splitlines()
        named = [line for line in found if not re.search(r'(?i)users[\\/]+(<user>|someone|public|default)', line)]
        self.assertEqual(named, [])


if __name__ == '__main__':
    unittest.main()
