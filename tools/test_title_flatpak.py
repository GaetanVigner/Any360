"""Tests for tools/title_flatpak.py: python -I -m unittest discover -s tools -p "test_*.py"."""
import contextlib
import gzip
import io
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile
import zlib
from pathlib import Path
from xml.etree import ElementTree

sys.path.insert(0, str(Path(__file__).parent))
import title_flatpak as tf  # noqa: E402

REPO = 'DemoRewrite'
TAG = 'v0.1.900.1'
TOP = f'{REPO}-{TAG}'
APP = 'io.github.gaetanvigner.any360.demo'


def png(width=64, height=64):
    ihdr = struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0)
    return tf.PNG_MAGIC + struct.pack('>I', 13) + b'IHDR' + ihdr + struct.pack('>I', zlib.crc32(b'IHDR' + ihdr))


def raw_zip(folder, files=None, name=f'{TOP}-linux-x64.zip'):
    """A raw Linux release zip: the exe, its start script, a library, lib/ and glyphs/."""
    files = files if files is not None else {
        'demo': (b'\x7fELF exe', 0o755),
        'demo.sh': (b'#!/bin/sh\n', 0o755),
        'librexruntime.so': (b'\x7fELF lib', 0o644),
        'lib/libstdc++.so.6': (b'\x7fELF cxx', 0o644),
        'glyphs/families.json': (b'{}', 0o644),
        'README.txt': (b'readme', 0o644),
    }
    path = Path(folder) / name
    with zipfile.ZipFile(path, 'w') as z:
        for rel, (data, mode) in files.items():
            info = zipfile.ZipInfo(f'{TOP}/{rel}')
            info.external_attr = (0o100000 | mode) << 16
            z.writestr(info, data)
    return path


class Names(unittest.TestCase):
    def test_zip_name_gives_repo_and_tag(self):
        self.assertEqual(tf.parse_zip_name(f'{TOP}-linux-x64.zip'), (REPO, TAG))
        self.assertEqual(tf.parse_zip_name('CrackdownRewrite-v2026.12.14-linux-x64.zip'),
                         ('CrackdownRewrite', 'v2026.12.14'))

    def test_other_packages_are_refused(self):
        for name in (f'{TOP}-linux-x64-standalone.zip', f'{TOP}-windows-x64.zip', 'demo.zip', f'{REPO}-latest-linux-x64.zip'):
            with self.assertRaises(ValueError, msg=name):
                tf.parse_zip_name(name)

    def test_app_id_from_the_title_id(self):
        self.assertEqual(tf.app_id('demo'), APP)
        self.assertEqual(tf.app_id('svr2009'), 'io.github.gaetanvigner.any360.svr2009')
        for bad in ('Demo', '2demo', 'de-mo', 'de.mo', ''):
            with self.assertRaises(ValueError, msg=bad):
                tf.app_id(bad)

    def test_png_header(self):
        self.assertTrue(tf.is_png(png()))
        self.assertEqual(tf.png_size(png(128, 64)), (128, 64))
        self.assertFalse(tf.is_png(b'GIF89a' + bytes(30)))


class Layout(unittest.TestCase):
    def test_the_exe_is_the_one_with_a_start_script(self):
        self.assertEqual(tf.zip_layout([f'{TOP}/', f'{TOP}/demo', f'{TOP}/demo.sh', f'{TOP}/x.so'], TOP), 'demo')

    def test_no_or_two_start_scripts_are_refused(self):
        with self.assertRaises(ValueError):
            tf.zip_layout([f'{TOP}/demo', f'{TOP}/x.so'], TOP)
        with self.assertRaises(ValueError):
            tf.zip_layout([f'{TOP}/a', f'{TOP}/a.sh', f'{TOP}/b', f'{TOP}/b.sh'], TOP)
        with self.assertRaises(ValueError):
            tf.zip_layout([f'{TOP}/demo.sh'], TOP)

    def test_files_outside_the_top_folder_are_refused(self):
        with self.assertRaises(ValueError):
            tf.zip_layout([f'{TOP}/demo', f'{TOP}/demo.sh', 'other/x'], TOP)


class Stage(unittest.TestCase):
    def setUp(self):
        self.dir = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.work = self.dir / 'work'

    def test_stage_writes_the_manifest_and_the_files(self):
        icon = self.dir / 'title.png'
        icon.write_bytes(png())
        app, repo, tag, exe = tf.stage(raw_zip(self.dir), 'demo', 'Demo: The "Game"', icon, self.work)
        self.assertEqual((app, repo, tag, exe), (APP, REPO, TAG, 'demo'))
        m = json.loads((self.work / f'{APP}.json').read_text())
        self.assertEqual((m['id'], m['runtime'], m['runtime-version'], m['sdk'], m['command']),
                         (APP, 'org.freedesktop.Platform', '26.08', 'org.freedesktop.Sdk', 'any360-title'))
        self.assertEqual(m['finish-args'], tf.FINISH_ARGS)
        self.assertNotIn('--share=network', m['finish-args'])
        self.assertFalse([a for a in m['finish-args'] if a.startswith('--filesystem=') and not a.endswith(':ro')])
        self.assertFalse([a for a in m['finish-args'] if a in ('--filesystem=home', '--filesystem=host')])
        self.assertIn('chmod 755 /app/lib/any360-title/demo', m['modules'][0]['build-commands'])
        stage = self.work / 'stage'
        shipped = sorted(p.relative_to(stage / 'title').as_posix() for p in (stage / 'title').rglob('*') if p.is_file())
        self.assertEqual(shipped, ['README.txt', 'demo', 'glyphs/families.json', 'librexruntime.so'])
        self.assertEqual((stage / 'title' / 'demo').read_bytes(), b'\x7fELF exe')
        if os.name == 'posix':
            self.assertTrue(os.access(stage / 'title' / 'demo', os.X_OK))
        desktop = (stage / f'{APP}.desktop').read_text()
        self.assertIn('Name=Demo: The "Game"\n', desktop)
        self.assertIn(f'Icon={APP}\n', desktop)
        self.assertIn('Exec=any360-title\n', desktop)
        self.assertEqual((stage / 'icon.size').read_text(), '64x64')
        self.assertIn('Demo: The "Game"', (stage / f'{APP}.metainfo.xml').read_text())
        script = (stage / 'any360-title').read_bytes()
        self.assertNotIn(b'\r', script)
        self.assertIn(b'Demo: The \\"Game\\": no game folder with default.xex', script)
        self.assertIn(f'.var/app/{tf.LAUNCHER_APP}/data/Any360/titles/demo/game'.encode(), script)

    def test_without_icon_the_desktop_entry_has_none(self):
        tf.stage(raw_zip(self.dir), 'demo', 'Demo', None, self.work)
        self.assertNotIn('Icon=', (self.work / 'stage' / f'{APP}.desktop').read_text())
        self.assertFalse((self.work / 'stage' / 'icon.png').exists())

    def appstream(self, icon_size=None, name='Demo & Co'):
        icon = None
        if icon_size:
            icon = self.dir / 'title.png'
            icon.write_bytes(png(*icon_size))
        tf.stage(raw_zip(self.dir), 'demo', name, icon, self.work)
        data = (self.work / 'stage' / f'{APP}.xml.gz').read_bytes()
        return data, ElementTree.fromstring(gzip.decompress(data))

    def test_the_appstream_catalog_names_the_app_and_its_desktop_entry(self):
        data, root = self.appstream()
        self.assertEqual((root.tag, root.get('origin')), ('components', APP))
        components = root.findall('component')
        self.assertEqual(len(components), 1)
        c = components[0]
        self.assertEqual(c.get('type'), 'desktop-application')
        self.assertEqual(c.findtext('id'), APP)
        self.assertEqual(c.findtext('name'), 'Demo & Co')
        self.assertEqual([(l.get('type'), l.text) for l in c.findall('launchable')], [('desktop-id', f'{APP}.desktop')])
        self.assertEqual([(b.get('type'), b.text) for b in c.findall('bundle')], [('flatpak', f'app/{APP}/x86_64/master')])
        self.assertEqual(c.findall('icon'), [])
        self.assertEqual(data[4:8], b'\0\0\0\0')
        m = json.loads((self.work / f'{APP}.json').read_text())
        self.assertIn(f'install -Dm644 {APP}.xml.gz -t /app/share/app-info/xmls', m['modules'][0]['build-commands'])

    def test_a_64_or_128_icon_is_cached_in_the_catalog(self):
        for size in ((64, 64), (128, 128)):
            _, root = self.appstream(size)
            icons = root.find('component').findall('icon')
            self.assertEqual([(i.get('type'), i.get('width'), i.get('height'), i.text) for i in icons],
                             [('cached', str(size[0]), str(size[1]), f'{APP}.png')], size)

    def test_another_icon_size_is_the_stock_icon(self):
        _, root = self.appstream((256, 256))
        icons = root.find('component').findall('icon')
        self.assertEqual([(i.get('type'), i.text) for i in icons], [('stock', APP)])

    def test_a_metainfo_with_two_components_is_refused(self):
        with self.assertRaises(ValueError):
            tf.catalog('<?xml version="1.0"?>\n<component/></component></component>\n', APP, None)

    def test_a_non_png_icon_is_refused(self):
        icon = self.dir / 'title.png'
        icon.write_bytes(b'not a png')
        with self.assertRaises(ValueError):
            tf.stage(raw_zip(self.dir), 'demo', 'Demo', icon, self.work)

    def test_a_work_folder_it_did_not_make_is_kept(self):
        self.work.mkdir()
        (self.work / 'keep.txt').write_text('x')
        with self.assertRaises(ValueError):
            tf.stage(raw_zip(self.dir), 'demo', 'Demo', None, self.work)
        self.assertTrue((self.work / 'keep.txt').exists())

    def test_its_own_work_folder_is_made_again(self):
        tf.stage(raw_zip(self.dir), 'demo', 'Demo', None, self.work)
        (self.work / 'stale').write_text('x')
        tf.stage(raw_zip(self.dir), 'demo', 'Demo', None, self.work)
        self.assertFalse((self.work / 'stale').exists())

    def test_icon_needs_private(self):
        icon = self.dir / 'title.png'
        icon.write_bytes(png())
        args = [str(raw_zip(self.dir)), '--id', 'demo', '--name', 'Demo', '--work', str(self.work), '--stage-only',
                '--icon', str(icon)]
        with contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(tf.main(args), 2)
        self.assertFalse((self.work / 'stage' / 'icon.png').exists())
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(tf.main(args + ['--private']), 0)
        self.assertTrue((self.work / 'stage' / 'icon.png').exists())

    def test_main_stage_only(self):
        code = tf.main([str(raw_zip(self.dir)), '--id', 'demo', '--name', 'Demo', '--work', str(self.work), '--stage-only'])
        self.assertEqual(code, 0)
        self.assertTrue((self.work / f'{APP}.json').is_file())
        self.assertEqual(tf.main([str(self.dir / 'nope-linux-x64.zip'), '--id', 'demo', '--name', 'Demo', '--stage-only']), 1)


@unittest.skipUnless(os.name == 'posix' and shutil.which('sh'), 'the start script runs under a POSIX sh')
class StartScript(unittest.TestCase):
    """The staged start script, run from an /app-like tree with an exe that prints its arguments."""

    def setUp(self):
        self.dir = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.dir, True)
        work = self.dir / 'work'
        tf.stage(raw_zip(self.dir), 'demo', 'Demo', None, work)
        app = self.dir / 'app'
        (app / 'bin').mkdir(parents=True)
        (app / 'lib' / 'any360-title').mkdir(parents=True)
        shutil.copy(work / 'stage' / 'any360-title', app / 'bin' / 'any360-title')
        exe = app / 'lib' / 'any360-title' / 'demo'
        tf.write_lf(exe, '#!/bin/sh\nfor a in "$@"; do echo "$a"; done\necho "cwd=$(pwd)"\n')
        for f in (exe, app / 'bin' / 'any360-title'):
            f.chmod(0o755)
        self.script = app / 'bin' / 'any360-title'
        self.home = self.dir / 'home'
        self.data = self.home / '.var' / 'app' / APP / 'data'
        self.data.mkdir(parents=True)

    def run_script(self, *args, **env):
        environment = {'PATH': os.environ.get('PATH', '/usr/bin:/bin'), 'HOME': str(self.home),
                       'XDG_DATA_HOME': str(self.data), **env}
        r = subprocess.run([str(self.script), *args], capture_output=True, text=True, env=environment)
        return r.returncode, r.stdout.splitlines(), r.stderr

    def game(self, folder):
        folder.mkdir(parents=True)
        (folder / 'default.xex').write_bytes(b'XEX2')
        return folder

    def test_no_game_folder_exits_2_and_says_so(self):
        (self.data / 'game').mkdir()
        code, out, err = self.run_script()
        self.assertEqual((code, out), (2, []))
        self.assertIn('no game folder', err)

    def test_an_upper_case_default_xex_is_found(self):
        game = self.data / 'game'
        game.mkdir()
        (game / 'DEFAULT.XEX').write_bytes(b'XEX2')
        (game / 'default.xex.txt').write_bytes(b'')
        code, out, _ = self.run_script()
        self.assertEqual(code, 0)
        self.assertEqual(out[0], f'--game_data_root={game}')

    def test_a_folder_named_default_xex_is_no_game(self):
        game = self.data / 'game'
        (game / 'Default.Xex').mkdir(parents=True)
        code, out, err = self.run_script()
        self.assertEqual((code, out), (2, []))
        self.assertIn('no game folder', err)

    def test_the_launchers_activated_game_is_found(self):
        (self.data / 'game').mkdir()
        game = self.game(self.home / '.var' / 'app' / tf.LAUNCHER_APP / 'data' / 'Any360' / 'titles' / 'demo' / 'game')
        code, out, _ = self.run_script('--x=1')
        self.assertEqual(code, 0)
        self.assertEqual(out, [f'--game_data_root={game}', f'--user_data_root={self.data}/user_data',
                               f'--log_file={self.data}/logs/demo.log', '--x=1', f'cwd={self.data}'])
        self.assertTrue((self.data / 'user_data').is_dir())
        self.assertTrue((self.data / 'logs').is_dir())

    def test_the_sandbox_game_folder_wins_over_the_launchers(self):
        self.game(self.home / '.local' / 'share' / 'Any360' / 'titles' / 'demo' / 'game')
        self.game(self.data / 'game')
        _, out, _ = self.run_script()
        self.assertIn(f'--game_data_root={self.data}/game', out)

    def test_any360_game_dir_wins(self):
        self.game(self.data / 'game')
        mine = self.game(self.dir / 'mine')
        _, out, _ = self.run_script(ANY360_GAME_DIR=str(mine))
        self.assertIn(f'--game_data_root={mine}', out)

    def test_given_folders_are_kept(self):
        code, out, _ = self.run_script('--game_data_root=/g', '--user_data_root=/u', '--log_file=/l')
        self.assertEqual((code, out), (0, ['--game_data_root=/g', '--user_data_root=/u', '--log_file=/l', f'cwd={self.data}']))


if __name__ == '__main__':
    unittest.main()
