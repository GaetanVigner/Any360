"""Tests for tools/release_check.py: python -I -m unittest discover -s tools -p "test_*.py"."""
import contextlib
import io
import json
import struct
import sys
import tempfile
import unittest
import zipfile
from unittest import mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import release_check as rc  # noqa: E402

REPO = 'DemoRewrite'
NEW = 'v0.1.847.1'
LEGACY = 'v2026.12.14'
CATALOG = {'titles': [{'id': 'demo', 'title': 'Demo: The Game', 'repo': f'{rc.OWNER}/{REPO}', 'glyphs': True, 'state': 'beta',
                       'assets': [{'os': 'windows', 'name': f'{REPO}-*-windows-x64.zip'},
                                  {'os': 'linux', 'name': f'{REPO}-*-linux-x64.zip'}],
                       'executable': [{'os': 'windows', 'path': 'demo.exe'}, {'os': 'linux', 'path': 'demo.sh'}]}]}
README_CFG = {}
README = '# Demo\n\nText.\n\n## Play it\n\n## License\n\nAGPL-3.0, see LICENSE.\n'


def four(tag=NEW):
    return [rc.asset_name(REPO, tag, p) for p in rc.PACKAGES]


def pe(icon=True, stamp=b'0.1.847\x00abcdef12\x00'):
    """A minimal PE32+ image: one .rsrc section whose root directory lists RT_GROUP_ICON (14) or RT_VERSION (16)."""
    data = bytearray(0x400)
    data[:2] = b'MZ'
    struct.pack_into('<I', data, 0x3C, 0x40)
    data[0x40:0x44] = b'PE\0\0'
    struct.pack_into('<HH', data, 0x44, 0x8664, 1)
    struct.pack_into('<H', data, 0x54, 240)
    optional = 0x58
    struct.pack_into('<H', data, optional, 0x20B)
    struct.pack_into('<II', data, optional + 112 + 16, 0x1000, 0x100)
    struct.pack_into('<8sIIII', data, optional + 240, b'.rsrc', 0x100, 0x1000, 0x100, 0x200)
    struct.pack_into('<HH', data, 0x200 + 12, 0, 1)
    struct.pack_into('<II', data, 0x200 + 16, 14 if icon else 16, 0x80000018)
    return bytes(data) + b'\x1a\x1a' + stamp + b'tail'


def binaries(title_image=False, version='0.1.847', launcher=False, tag=NEW):
    """title_image / launcher: whether the game exe / the micro-launcher carries the game's title image (None: not
    looked for); launcher None: no micro-launcher."""
    info = {'exe': 'top/demo.exe', 'icon': False, 'title_image': title_image, 'stamps': {(version, 'abcdef12')},
            'blobs': [], 'launchers': {}}
    out = {rc.asset_name(REPO, tag, p): dict(info) for p in rc.WINDOWS}
    if launcher is not None:
        out[rc.asset_name(REPO, tag, 'windows-x64-standalone')]['launchers'] = {'top/Demo.exe': launcher}
    return out


def run(names=None, tag=NEW, catalog=CATALOG, **kw):
    kw.setdefault('shown', '0.1.847' if tag == NEW else None)
    kw.setdefault('binaries', binaries())
    kw.setdefault('readme', README)
    kw.setdefault('readme_cfg', README_CFG)
    kw.setdefault('latest', tag)
    kw.setdefault('license_files', ['README.md', 'LICENSE', 'src'])
    kw.setdefault('license_id', 'AGPL-3.0')
    return rc.check(REPO, tag, four(tag) if names is None else names, catalog, **kw)


class PackagesTest(unittest.TestCase):
    def test_four_pass(self):
        errors, _ = run()
        self.assertEqual(errors, [])

    def test_one_zip_fails(self):
        errors, _ = run([rc.asset_name(REPO, NEW, 'windows-x64')])
        self.assertEqual(sum('missing asset' in e for e in errors), 3)

    def test_misnamed_asset_fails(self):
        names = four()
        names[1] = f'{REPO}-{NEW}-win64.zip'
        errors, _ = run(names)
        self.assertTrue(any('missing asset' in e and 'windows-x64.zip' in e for e in errors))
        self.assertTrue(any('unexpected asset' in e and 'win64' in e for e in errors))

    def test_extra_stray_zip_fails(self):
        errors, _ = run(four() + [f'{REPO}-{NEW}-symbols.zip'])
        self.assertEqual(errors, [f'unexpected asset {REPO}-{NEW}-symbols.zip (a release is exactly its 4 packages)'])

    def test_other_tag_in_names_fails(self):
        errors, _ = run(four('v0.1.846.1'))
        self.assertEqual(sum('missing asset' in e for e in errors), 4)


class FlatpakTest(unittest.TestCase):
    BEFORE = 'v0.1.964.1'
    FROM = 'v0.1.965.1'

    def test_only_from_the_version_with_the_tool(self):
        self.assertFalse(rc.needs_flatpak(self.BEFORE))
        self.assertTrue(rc.needs_flatpak(self.FROM))
        self.assertTrue(rc.needs_flatpak('v0.2.1.1'))
        self.assertFalse(rc.needs_flatpak(LEGACY))
        self.assertFalse(rc.needs_flatpak('v0.1.965'))
        self.assertEqual(rc.flatpak_name(REPO, self.FROM), f'{REPO}-{self.FROM}-linux-x64.flatpak')

    def test_before_the_tool_four_zips_pass_and_a_flatpak_may_be_added(self):
        self.assertEqual(run(four(self.BEFORE), tag=self.BEFORE, shown='0.1.964', binaries=binaries(tag=self.BEFORE))[0], [])
        names = four(self.BEFORE) + [rc.flatpak_name(REPO, self.BEFORE)]
        self.assertEqual(run(names, tag=self.BEFORE, shown='0.1.964', binaries=binaries(tag=self.BEFORE))[0], [])
        errors, _ = run(names + [f'{REPO}-{self.BEFORE}-linux-x64.AppImage'], tag=self.BEFORE, shown='0.1.964', binaries=binaries(tag=self.BEFORE))
        self.assertEqual(errors, [f'unexpected asset {REPO}-{self.BEFORE}-linux-x64.AppImage (a release is exactly its 4 packages)'])

    def test_legacy_may_carry_it(self):
        errors, _ = run(four(LEGACY) + [rc.flatpak_name(REPO, LEGACY)], tag=LEGACY, binaries=None)
        self.assertFalse([e for e in errors if 'asset' in e])

    def test_from_the_tool_the_flatpak_is_required(self):
        errors, _ = run(four(self.FROM), tag=self.FROM, shown='0.1.965', binaries=binaries(tag=self.FROM))
        self.assertEqual(errors, [f'missing asset {REPO}-{self.FROM}-linux-x64.flatpak'])
        names = four(self.FROM) + [rc.flatpak_name(REPO, self.FROM)]
        self.assertEqual(run(names, tag=self.FROM, shown='0.1.965', binaries=binaries(tag=self.FROM))[0], [])
        errors, _ = run(names + [f'{REPO}-{self.FROM}-linux-x64.AppImage'], tag=self.FROM, shown='0.1.965', binaries=binaries(tag=self.FROM))
        self.assertEqual(errors, [f'unexpected asset {REPO}-{self.FROM}-linux-x64.AppImage (a release is exactly its 5 packages)'])

    def test_legacy_never_needs_it(self):
        errors, _ = run(four(LEGACY), tag=LEGACY, binaries=None)
        self.assertFalse([e for e in errors if 'flatpak' in e])

    def test_dist_checks_the_bundle(self):
        with tempfile.TemporaryDirectory(dir=Path(__file__).parent) as tmp:
            tmp = Path(tmp)
            for name in four(self.FROM):
                zipfile.ZipFile(tmp / name, 'w').close()
            bundle = tmp / rc.flatpak_name(REPO, self.FROM)
            catalog = tmp / 'catalog.json'
            catalog.write_text(json.dumps(CATALOG), encoding='utf-8')
            readme = tmp / 'README.md'
            readme.write_text(README, encoding='utf-8')

            def dist():
                out = io.StringIO()
                with contextlib.redirect_stdout(out), mock.patch.object(rc, 'root_files', return_value=(['LICENSE'], self.FROM)):
                    rc.main([REPO, self.FROM, '--dist', str(tmp), '--catalog', str(catalog), '--readme', str(readme),
                             '--any360', '0.1.965'])
                return out.getvalue()

            bundle.write_bytes(b'PK\x03\x04 not a bundle')
            self.assertIn(f'{bundle.name} is not a Flatpak bundle', dist())
            bundle.write_bytes(rc.FLATPAK_MAGIC + b'\x01\x00 ref')
            out = dist()
            self.assertNotIn('Flatpak bundle', out)
            self.assertNotIn('asset', out)


class TagTest(unittest.TestCase):
    def test_kinds(self):
        self.assertEqual(rc.tag_kind('v0.1.847.1'), ('new', '0.1.847'))
        self.assertEqual(rc.tag_kind('v0.1.847.12'), ('new', '0.1.847'))
        self.assertEqual(rc.tag_kind('v2026.12.14')[0], 'legacy')
        self.assertEqual(rc.tag_kind('v2026.12.15')[0], 'legacy')
        for bad in ('v2026.12.16', 'v0.1.847', 'v0.1.847.0', '0.1.847.1', 'v1.0'):
            self.assertIsNone(rc.tag_kind(bad)[0], bad)

    def test_bad_tag_fails(self):
        errors, _ = run(four('v0.1.847'), tag='v0.1.847', shown='0.1.847')
        self.assertTrue(any('is not v<Any360 version>' in e for e in errors))

    def test_version_mismatch_fails(self):
        errors, _ = run(shown='0.1.846')
        self.assertEqual(errors, ['tag v0.1.847.1 is for Any360 0.1.847 but the build shows Any360 0.1.846'])

    def test_version_not_read_fails(self):
        errors, _ = run(shown=None)
        self.assertEqual(errors, ['the Any360 version the build shows was not read'])

    def test_not_latest_fails(self):
        errors, _ = run(latest='v2026.12.14')
        self.assertTrue(errors and 'not the Latest release' in errors[0])

    def test_legacy_reports_only(self):
        legacy_catalog = {'titles': [dict(CATALOG['titles'][0], glyphs=None, state=None)]}
        errors, notes = run(tag=LEGACY, catalog=legacy_catalog, binaries=None, readme_cfg={})
        self.assertEqual(errors, [])
        self.assertTrue(any('"glyphs"' in n for n in notes))
        self.assertTrue(any('game artwork' in n for n in notes))

    def test_legacy_still_needs_the_four(self):
        errors, _ = run([rc.asset_name(REPO, LEGACY, 'windows-x64')], tag=LEGACY, binaries=None)
        self.assertEqual(sum('missing asset' in e for e in errors), 3)


class TitleTest(unittest.TestCase):
    def test_game_name_and_tag_pass(self):
        errors, _ = run(title=f'Demo: The Game {NEW}')
        self.assertEqual(errors, [])

    def test_not_read_passes(self):
        errors, _ = run(title=None)
        self.assertEqual(errors, [])

    def test_free_text_fails(self):
        for bad in (f'Demo: The Game {NEW} (Any360 0.1.847)', f'DemoRewrite {NEW}', f'Demo for Any360 ({NEW})',
                    NEW, f'demo: the game {NEW}', f'Demo: The Game  {NEW}', f'Demo: The Game v0.1.846.1'):
            errors, _ = run(title=bad)
            self.assertEqual(len(errors), 1, bad)
            self.assertIn(f'not "Demo: The Game {NEW}"', errors[0])
            self.assertIn(f'gh release edit {NEW} --title', errors[0])

    def test_legacy_title_refused(self):
        legacy_catalog = {'titles': [dict(CATALOG['titles'][0], glyphs=None, state=None)]}
        errors, _ = run(tag=LEGACY, catalog=legacy_catalog, binaries=None, readme_cfg={},
                        title=f'Demo for Any360 Launcher ({LEGACY})')
        self.assertEqual(errors, [f'the release title is "Demo for Any360 Launcher ({LEGACY})", not '
                                  f'"Demo: The Game {LEGACY}" (<Game name> <tag>): '
                                  f'gh release edit {LEGACY} --title "Demo: The Game {LEGACY}"'])
        errors, _ = run(tag=LEGACY, catalog=legacy_catalog, binaries=None, readme_cfg={}, title=f'Demo: The Game {LEGACY}')
        self.assertEqual(errors, [])

    def test_catalog_without_title_fails(self):
        catalog = {'titles': [{k: v for k, v in CATALOG['titles'][0].items() if k != 'title'}]}
        errors, _ = run(catalog=catalog, title=f'Demo: The Game {NEW}')
        self.assertTrue(any('no "title"' in e for e in errors))


class CatalogTest(unittest.TestCase):
    def test_title_missing_fails_even_legacy(self):
        for tag in (NEW, LEGACY):
            errors, _ = run(tag=tag, catalog={'titles': []})
            self.assertTrue(any('is not in the catalog' in e for e in errors), tag)

    def test_new_needs_glyphs_and_state(self):
        catalog = {'titles': [dict(CATALOG['titles'][0], state='gold')]}
        del catalog['titles'][0]['glyphs']
        errors, _ = run(catalog=catalog)
        self.assertEqual(len(errors), 2)

    def test_pattern_must_pick_the_raw_zip(self):
        catalog = {'titles': [dict(CATALOG['titles'][0], assets=[{'os': 'windows', 'name': f'{REPO}-*-windows-x64*.zip'},
                                                                 {'os': 'linux', 'name': f'{REPO}-*-linux-x64.zip'}])]}
        errors, _ = run(catalog=catalog)
        self.assertEqual(len(errors), 1)
        self.assertIn('picks', errors[0])

    def test_store_pattern_with_both_tag_formats(self):
        for tag in (NEW, LEGACY):
            for os_name, package in rc.RAW.items():
                picked = [n for n in four(tag) if rc.asset_matches(f'{REPO}-*-{package}.zip', n)]
                self.assertEqual(picked, [rc.asset_name(REPO, tag, package)], (tag, os_name))


class GameArtworkTest(unittest.TestCase):
    PNG = b'\x89PNG\r\n\x1a\n' + bytes(40)

    def test_exe_with_the_title_image_fails(self):
        errors, _ = run(binaries=binaries(title_image=True))
        self.assertEqual(len(errors), 2)
        self.assertTrue(all("carries the game's title image" in e for e in errors))

    def test_exe_not_compared_is_reported(self):
        errors, _ = run(binaries=binaries(title_image=None))
        self.assertEqual(len(errors), 2)
        self.assertTrue(all('not compared' in e for e in errors))

    def test_readme_showing_the_icon_fails(self):
        errors, _ = run(readme='# Demo\n\n<img src="docs/icon.png" width="128">\n\n## License\n\nAGPL-3.0\n')
        self.assertEqual(len(errors), 1)
        self.assertIn('docs/icon.png', errors[0])

    def test_readme_keeps_its_playported_badge(self):
        cfg = dict(README_CFG, playported='https://playported.com/ports/1-demo/')
        errors, _ = run(readme_cfg=cfg)
        self.assertEqual(errors, ['the README has lost its PlayPorted badge (https://playported.com/ports/1-demo/)'])
        badge = '[![Listed on PlayPorted](https://playported.com/badge.svg)](https://playported.com/ports/1-demo/)'
        self.assertEqual(run(readme_cfg=cfg, readme=README.replace('Text.', badge))[0], [])

    def test_readme_json_with_icon_fails(self):
        errors, _ = run(readme_cfg={'icon': 'docs/icon.png'})
        self.assertEqual(errors, ['titles/<id>/readme.json has "icon": no game artwork in a README'])

    def test_title_image_found_in_bytes(self):
        import title_icon
        png = title_icon.encode_png(64, 64, bytes([200, 30, 30, 255]) * 64 * 64)
        needles = rc.title_image_needles(png)
        entry = needles[3]
        self.assertEqual(len(needles), 1 + len(title_icon.SIZES))
        self.assertTrue(rc.carries(pe() + entry + b'tail', needles))
        self.assertTrue(rc.carries(b'xx' + png, needles))
        self.assertFalse(rc.carries(pe(), needles))
        self.assertIsNone(rc.carries(pe(), rc.title_image_needles(None)))

    def test_pe_parser(self):
        self.assertTrue(rc.has_group_icon(pe(icon=True)))
        self.assertFalse(rc.has_group_icon(pe(icon=False)))
        self.assertIsNone(rc.has_group_icon(b'\x7fELF' + bytes(64)))


class LauncherIconTest(unittest.TestCase):
    def test_launcher_with_the_title_image_fails(self):
        errors, _ = run(binaries=binaries(launcher=True))
        self.assertEqual(len(errors), 1)
        self.assertIn("micro-launcher top/Demo.exe carries the game's title image", errors[0])

    def test_standalone_without_launcher_fails(self):
        errors, _ = run(binaries=binaries(launcher=None))
        self.assertEqual(len(errors), 1)
        self.assertIn('no micro-launcher exe', errors[0])

    def test_legacy_launcher_with_the_title_image_still_fails(self):
        read = {rc.asset_name(REPO, LEGACY, p): v for p, v in zip(rc.WINDOWS, binaries(launcher=True).values())}
        errors, _ = run(tag=LEGACY, binaries=read)
        self.assertTrue(any('micro-launcher' in e and "title image" in e for e in errors))


class LicenseTest(unittest.TestCase):
    def test_license_variants_pass(self):
        for files in (['LICENSE'], ['LICENSE.md'], ['licence.txt'], ['COPYING']):
            self.assertEqual(run(license_files=files)[0], [], files)

    def test_no_license_fails_new_and_legacy(self):
        for tag in (NEW, LEGACY):
            errors, _ = run(tag=tag, binaries=None if tag == LEGACY else binaries(), license_files=['README.md'],
                            license_ref=tag)
            self.assertTrue(any(f'has no LICENSE file at {tag}' in e for e in errors), tag)

    def test_license_not_read_fails(self):
        errors, _ = run(license_files=None)
        self.assertEqual(errors, ['LICENSE not checked'])

    def test_readme_license_line(self):
        for text in ('## License\n\nAGPL-3.0\n', '## Licence\n\nGNU Affero General Public License v3\n',
                     'License: AGPLv3\n', '**License**: AGPL-3.0 (third-party code keeps its own notice)\n'):
            self.assertEqual(run(readme=README.split('## License')[0] + text)[0], [], text)
        errors, _ = run(readme=README.split('## License')[0] + '## Legal\n\nSee the licensing terms.\n')
        self.assertEqual(len(errors), 1)
        self.assertIn('no License line', errors[0])

    def test_license_of_text(self):
        for text, spdx in (('GNU AFFERO GENERAL PUBLIC LICENSE\n Version 3, 19 November 2007', 'AGPL-3.0'),
                           ('GNU GENERAL PUBLIC LICENSE\n Version 3, 29 June 2007\n ... version 3 of the GNU Affero '
                            'General Public License into', 'GPL-3.0'),
                           ('GNU GENERAL PUBLIC LICENSE\n Version 2, June 1991', 'GPL-2.0'),
                           ('Redistribution ... 3. Neither the name of the copyright holder', 'BSD-3-Clause'),
                           ('Permission is hereby granted, free of charge, to any person', 'MIT'),
                           ('All rights reserved.', None)):
            self.assertEqual(rc.license_of(text), spdx, spdx)

    def test_readme_names_the_files_license(self):
        cases = (('AGPL-3.0', 'AGPL-3.0', True), ('AGPL-3.0', 'GPL-3.0', False), ('GPL-3.0', 'AGPL-3.0', False),
                 ('GPL-2.0', 'GPL v2', True), ('GPL-2.0', 'GNU General Public License version 2', True),
                 ('GPL-3.0', 'GPLv3', True), ('BSD-3-Clause', 'BSD 3-Clause', True), ('GPL-2.0', 'GPL-3.0', False))
        for spdx, line, ok in cases:
            readme = README.split('## License')[0] + f'## License\n\n{line}\n'
            errors, _ = run(readme=readme, license_id=spdx)
            self.assertEqual(errors == [], ok, (spdx, line, errors))
            if not ok:
                self.assertIn(f'does not name {spdx}', errors[0])

    def test_unrecognised_license_fails_new_notes_legacy(self):
        errors, _ = run(license_id=None)
        self.assertEqual(errors, ["the LICENSE file's license is not recognised: the README License line is not checked"])
        errors, notes = run(tag=LEGACY, binaries=None, license_id=None)
        self.assertEqual(errors, [])

    def test_legacy_readme_license_is_a_note(self):
        errors, notes = run(tag=LEGACY, binaries=None, readme=README.split('## License')[0])
        self.assertEqual(errors, [])
        self.assertTrue(any('no License line' in n for n in notes))


class BinariesTest(unittest.TestCase):
    def test_read_zips(self):
        with tempfile.TemporaryDirectory(dir=Path(__file__).parent) as tmp:
            tmp = Path(tmp)
            top = f'{REPO}-{NEW}'
            for package, members in (('windows-x64', {f'{top}/demo.exe': pe()}),
                                     ('windows-x64-standalone', {f'{top}/Demo.exe': pe(stamp=b''),
                                                                 f'{top}/games/demo/build/demo.exe': pe()}),
                                     ('linux-x64', {f'{top}/demo': b'\0' * 5000 + b'\x000.1.847\x00..abcdef12\x00'})):
                with zipfile.ZipFile(tmp / rc.asset_name(REPO, NEW, package), 'w') as z:
                    for name, data in members.items():
                        z.writestr(name, data)
            zips = [tmp / rc.asset_name(REPO, NEW, p) for p in ('windows-x64', 'windows-x64-standalone', 'linux-x64')]
            import title_icon
            png = title_icon.encode_png(64, 64, bytes([10, 200, 30, 255]) * 64 * 64)
            read = rc.read_binaries(zips, 'demo.exe', png)
            self.assertEqual(read[zips[1].name]['exe'], f'{top}/games/demo/build/demo.exe')
            version, errors, _ = rc.shown_version(read, REPO, NEW)
            self.assertEqual((version, errors), ('0.1.847', []))
            self.assertEqual(run(binaries=read, shown=version)[0], [])

            with zipfile.ZipFile(zips[1], 'w') as z:
                z.writestr(f'{top}/Demo.exe', pe(stamp=b'') + rc.title_image_needles(png)[1])
                z.writestr(f'{top}/games/demo/build/demo.exe', pe())
            errors = run(binaries=rc.read_binaries(zips, 'demo.exe', png), shown=version)[0]
            self.assertEqual(len(errors), 1)
            self.assertIn("micro-launcher", errors[0])

            with zipfile.ZipFile(zips[2], 'w') as z:
                z.writestr(f'{top}/demo', b'\0' * 5000 + b'\x000.1.846\x00abcdef12\x00')
            _, errors, _ = rc.shown_version(rc.read_binaries(zips, 'demo.exe'), REPO, NEW)
            self.assertTrue(errors and 'Linux build does not show' in errors[0])

    def test_any360_flag_cannot_override_a_read_stamp(self):
        version, errors, _ = rc.given_version('0.1.847', '0.1.846', [], [])
        self.assertEqual((version, errors), ('0.1.846', ['--any360 0.1.847 but the build shows Any360 0.1.846']))
        version, errors, _ = rc.given_version('v0.1.847', None, ['... pass --any360 <X.Y.N>'], [])
        self.assertEqual((version, errors), ('0.1.847', []))

    def test_dist_reads_only_the_tag(self):
        with tempfile.TemporaryDirectory(dir=Path(__file__).parent) as tmp:
            tmp = Path(tmp)
            for name in four('v0.1.846.1') + four():
                zipfile.ZipFile(tmp / name, 'w').close()
            catalog = tmp / 'catalog.json'
            catalog.write_text(json.dumps(CATALOG), encoding='utf-8')
            readme = tmp / 'README.md'
            readme.write_text(README, encoding='utf-8')
            out = io.StringIO()
            with contextlib.redirect_stdout(out), mock.patch.object(rc, 'root_files', return_value=(['LICENSE'], NEW)):
                rc.main([REPO, NEW, '--dist', str(tmp), '--catalog', str(catalog), '--readme', str(readme),
                         '--any360', '0.1.847'])
            self.assertNotIn('unexpected asset', out.getvalue())
            self.assertNotIn('missing asset', out.getvalue())

    def test_ambiguous_stamp_asks_for_any360(self):
        read = {rc.asset_name(REPO, NEW, 'windows-x64'): {'exe': 'demo.exe', 'icon': True, 'blobs': [],
                                                          'stamps': {('0.1.847', 'abcdef12'), ('1.2.3', 'deadbeef')}}}
        version, errors, _ = rc.shown_version(read, REPO, NEW)
        self.assertIsNone(version)
        self.assertIn('--any360', errors[0])


class HoldsTest(unittest.TestCase):
    HOLD = {'name': 'async-io', 'reason': 'r', 'override': 'any360_sys_async_io = false',
            'ranges': [['0.1.611', '0.1.623', ''], ['0.1.823', None, '']]}

    def test_ranges_are_inclusive_and_open_ended(self):
        held = lambda v: bool(rc.holds_on(v, [self.HOLD]))
        self.assertEqual([held(v) for v in ('0.1.610', '0.1.611', '0.1.623', '0.1.624', '0.1.823', '0.1.900')],
                         [False, True, True, False, True, True])

    def test_override_line(self):
        self.assertTrue(rc.overrides('a = 1\n  any360_sys_async_io=false  # off\n', self.HOLD['override']))
        self.assertFalse(rc.overrides('any360_sys_async_io = true\n', self.HOLD['override']))
        self.assertFalse(rc.overrides('# any360_sys_async_io = false\n', self.HOLD['override']))

    def test_held_release_needs_the_override_in_every_zip(self):
        ok = {'configs': {'Demo/demo.toml': 'any360_sys_async_io = false'}}
        errors, notes = rc.check_holds('0.1.830', [self.HOLD], {'a.zip': ok, 'b.zip': {'configs': {}}})
        self.assertEqual(len(errors), 1)
        self.assertIn('b.zip', errors[0])
        errors, notes = rc.check_holds('0.1.830', [self.HOLD], {'a.zip': ok})
        self.assertEqual(errors, [])
        self.assertEqual(len(notes), 1)
        self.assertTrue(rc.check_holds('0.1.830', [self.HOLD], None)[0])  # zips not read: refused
        self.assertEqual(rc.check_holds('0.1.700', [self.HOLD], None), ([], []))

    def test_the_holds_file(self):
        holds = json.loads(rc.HOLDS.read_text(encoding='utf-8'))['holds']
        held = lambda v: bool(rc.holds_on(v, holds))
        # async-io on: 0.1.823-0.1.855 held; off from 0.1.856; on again from 0.1.863 with the infinite-delay fix
        self.assertEqual([held(v) for v in ('0.1.808', '0.1.824', '0.1.855', '0.1.856', '0.1.863')],
                         [False, True, True, False, False])


if __name__ == '__main__':
    unittest.main()
