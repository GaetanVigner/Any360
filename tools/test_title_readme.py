"""Tests for tools/title_readme.py: python -m unittest discover -s tools -p "test_*.py"."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import title_readme as tr  # noqa: E402

CFG = {'game': 'Game (Xbox 360, 2008)', 'pitch': 'Its own pitch.', 'own_copy': 'Your own disc.',
       'screens': [{'src': 'docs/a.jpg', 'scene': 'a match'}, {'src': 'docs/b.jpg', 'alt': 'old alt'}],
       'state': {'recompiled': 'r', 'library': 'l', 'game': 'g'}, 'run': ['run'], 'build': ['build'],
       'credits': ['c'], 'legal': ['l']}
PROGRESS = {'name': 'Game', 'github': 'Owner/GameRewrite', 'sys': {'where': 's'}, 'gfx': {'where': 'x'}}
BENCH = {'machine': 'PC', 'route': 'route', 'columns': [
    {'any360': '0.1.700 (aaaaaaa)', 'date': '2026-12-01', 'fps': 50.0, 'p1': 40.0, 'launches': 5, 'raw': 'docs/a'},
    {'any360': '0.1.726 (bbbbbbb)', 'date': '2026-12-12', 'fps': 60.25, 'p1': 45.0, 'p10': 52.0, 'launches': 6,
     'raw': 'docs/b', 'note': 'first 1440p column'}]}


class RenderTest(unittest.TestCase):
    def setUp(self):
        self.text = '\n'.join(tr.render('game', CFG, PROGRESS, BENCH))

    def test_sections_in_spec_order(self):
        order = ['# Game (Xbox 360) — native PC recompilation (static recomp) on Any360', '## Screenshots',
                 '## Play it', '## Benchmark', '## Progress', '<!-- progress:begin -->', '## Built on',
                 '## Legal and licence']
        positions = [self.text.index(heading) for heading in order]
        self.assertEqual(positions, sorted(positions))

    def test_keywords_and_links(self):
        for text in ('Xbox 360 recompilation', 'static', 'recomp', 'native PC port', 'Vulkan', 'Steam Deck',
                     'decompilation', tr.ANY360, tr.LAUNCHER, 'https://github.com/Owner/GameRewrite/releases/latest'):
            self.assertIn(text, self.text)

    def test_screenshot_alt_text(self):
        self.assertIn('alt="Game Xbox 360 recompiled PC screenshot – a match"', self.text)
        self.assertIn('alt="Game Xbox 360 recompiled PC screenshot – old alt"', self.text)

    def test_bench_columns_oldest_first_newest_bold(self):
        table = tr.bench_table(BENCH)
        self.assertEqual(table[0], '| | Any360 0.1.700 (2026-12-01) | Any360 0.1.726 (2026-12-12) |')
        self.assertIn('| Average FPS | 50.0 | **60.2** |', table)  # format() rounds half to even
        self.assertIn('| 10% low FPS | – | **52.0** |', table)  # a figure an old column lacks is a dash
        self.assertIn('| Raw runs | [logs](docs/a) | [logs](docs/b) |', table)
        self.assertNotIn('Median FPS', '\n'.join(table))  # a row no column has is left out
        self.assertIn('- Any360 0.1.726: first 1440p column', self.text)

    def test_badges(self):
        self.assertIn('img.shields.io/github/v/release/Owner/GameRewrite', self.text)
        self.assertIn(tr.badge('Any360', '0.1.726', 'blue'), self.text)
        self.assertEqual(tr.badge('a-b', 'c d', 'x'), 'https://img.shields.io/badge/a--b-c%20d-x')

    def test_badge_shows_the_release_version(self):
        cfg = dict(CFG, release={'any360': '0.1.824 (781573ef)'})
        text = '\n'.join(tr.render('game', cfg, PROGRESS, BENCH))
        self.assertIn(tr.badge('Any360', '0.1.824', 'blue'), text)
        self.assertNotIn(tr.badge('Any360', '0.1.726', 'blue'), text)
        self.assertIn('| | Any360 0.1.700 (2026-12-01) | Any360 0.1.726 (2026-12-12) |', text)  # columns keep theirs
        text = '\n'.join(tr.render('game', cfg, PROGRESS, {}))
        self.assertIn(tr.badge('Any360', '0.1.824', 'blue'), text)  # a release without a bench yet
        self.assertEqual(tr.release_any360(CFG, BENCH), '0.1.726')  # no release: the newest column's
        self.assertIsNone(tr.release_any360(CFG, {}))

    def test_no_bench_yet(self):
        text = '\n'.join(tr.render('game', CFG, PROGRESS, {}))
        self.assertIn('Not measured yet.', text)
        self.assertNotIn('img.shields.io/badge/Any360', text)


def fresh(cfg=CFG):
    return tr.sections('game', cfg, PROGRESS, BENCH)


class KeepEditsTest(unittest.TestCase):
    """Regenerating a README keeps every line outside the managed sections and the progress block."""

    def readme_with_edits(self):
        lines = tr.merge(None, fresh())
        lines.insert(0, 'A line of my own above everything.')
        at = lines.index(tr.PROGRESS_BEGIN)
        lines[at + 1:at + 1] = ['Progress filled by title_progress.', '| a | b |']
        lines.insert(lines.index('<!-- title_readme:badges end -->') + 1, '[![Mine](https://example.com/b.svg)](x)')
        lines.append('My footer.')
        return lines

    def test_edits_kept_and_idempotent(self):
        before = self.readme_with_edits()
        cfg = dict(CFG, pitch='A new pitch.')
        once = tr.merge(before, fresh(cfg))
        twice = tr.merge(once, fresh(cfg))
        self.assertEqual(once, twice)
        for line in ('A line of my own above everything.', '[![Mine](https://example.com/b.svg)](x)', 'My footer.'):
            self.assertIn(line, once)
        self.assertEqual(once[0], 'A line of my own above everything.')
        self.assertEqual(once[-1], 'My footer.')
        self.assertTrue(any('A new pitch.' in line for line in once))
        self.assertFalse(any('Its own pitch.' in line for line in once))

    def test_progress_block_not_emptied(self):
        once = tr.merge(self.readme_with_edits(), fresh())
        self.assertEqual(tr.progress_block(once), ['Progress filled by title_progress.', '| a | b |'])
        legacy = [line for line in self.readme_with_edits() if not tr.BEGIN.fullmatch(line)
                  and not line.startswith('<!-- title_readme:')]  # a README from before the markers
        legacy = [line for line in legacy if 'my own' not in line and 'Mine' not in line and 'footer' not in line]
        out = tr.merge(legacy, fresh())
        self.assertEqual(tr.progress_block(out), ['Progress filled by title_progress.', '| a | b |'])

    def test_hand_edit_inside_a_section_refused(self):
        lines = tr.merge(None, fresh())
        at = lines.index('<!-- title_readme:badges end -->')
        lines[at - 2] += ' [![Mine](https://example.com/b.svg)](x)'
        with self.assertRaises(tr.Refused) as caught:
            tr.merge(lines, fresh())
        self.assertIn('[badges]', str(caught.exception))
        self.assertNotIn('Mine', '\n'.join(tr.merge(lines, fresh(), force=True)))

    def test_legacy_readme_line_not_dropped_silently(self):
        legacy = [line for line in tr.merge(None, fresh()) if not line.startswith('<!-- title_readme:')]
        legacy.insert(3, 'Listed somewhere.')
        with self.assertRaises(tr.Refused) as caught:
            tr.merge(legacy, fresh())
        self.assertIn('Listed somewhere.', str(caught.exception))
        out = tr.merge(legacy, fresh(), adopt=True)
        self.assertNotIn('Listed somewhere.', out)
        self.assertEqual(tr.merge(out, fresh()), out)  # markers in from then on

    def test_new_section_inserted_in_order(self):
        lines = tr.merge(None, fresh())
        a, b = lines.index('<!-- title_readme:fork end -->'), lines.index([l for l in lines if 'title_readme:fork begin' in l][0])
        del lines[b:a + 1]
        out = tr.merge(lines, fresh())
        self.assertEqual(out, tr.merge(None, fresh()))

    def test_no_icon_even_when_asked(self):
        text = '\n'.join(tr.render('game', dict(CFG, icon='docs/icon.png'), PROGRESS, BENCH))
        self.assertNotIn('icon.png', text)
        self.assertNotIn('title_readme:icon', text)

    def test_retired_icon_section_removed(self):
        out = tr.merge(None, fresh())
        icon = ['<img src="docs/icon.png" alt="Game icon" width="128" height="128" align="right"/>', '']
        before = [f'<!-- title_readme:icon begin {tr.digest(icon)} -->', *icon, '<!-- title_readme:icon end -->', *out]
        self.assertEqual(tr.merge(before, fresh()), out)
        edited = [f'<!-- title_readme:icon begin {tr.digest(icon)} -->', 'edited', '<!-- title_readme:icon end -->', *out]
        self.assertEqual(tr.merge(edited, fresh()), out)

    def test_release_check_reads_the_license(self):
        import release_check as rc
        cfg = dict(CFG, legal=list(CFG.get('legal', [])) + ['License: [GNU Affero General Public License v3.0](LICENSE).'])
        text = '\n'.join(tr.render('game', cfg, PROGRESS, BENCH))
        self.assertFalse(rc.readme_shows_title_icon(text))
        self.assertTrue(rc.names_license(rc.readme_license_section(text), 'AGPL-3.0'))

    def test_playported_and_platforms(self):
        cfg = dict(CFG, playported='https://playported.com/ports/1-game/', platforms=['Windows', 'Linux'])
        text = '\n'.join(tr.render('game', cfg, PROGRESS, BENCH))
        self.assertIn('[![Listed on PlayPorted](https://playported.com/badge.svg)](https://playported.com/ports/1-game/)',
                      text)
        self.assertIn(tr.badge('platform', 'Windows | Linux', 'lightgrey'), text)
        text = '\n'.join(tr.render('game', CFG, PROGRESS, BENCH))
        self.assertNotIn('PlayPorted', text)
        self.assertIn(tr.badge('platform', 'Windows', 'lightgrey'), text)

    def test_cli_keeps_crlf_and_edits(self):
        root = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / 'README.md'
            run = [sys.executable, '-I', str(root / 'tools' / 'title_readme.py'), 'crackdown', '--out', str(out)]
            subprocess.run(run, check=True, capture_output=True)
            text = out.read_text(encoding='utf-8').replace('<!-- progress:end -->', 'kept\n<!-- progress:end -->')
            out.write_bytes(('Mine.\n' + text).replace('\n', '\r\n').encode('utf-8'))
            subprocess.run(run, check=True, capture_output=True)
            raw = out.read_bytes().decode('utf-8')
            self.assertTrue(raw.startswith('Mine.\r\n'))
            self.assertIn('kept\r\n<!-- progress:end -->', raw)
            self.assertNotIn('\n', raw.replace('\r\n', ''))

    def test_cli_refuses_a_port_keeping_artwork(self):
        root = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as tmp:
            port = Path(tmp)
            subprocess.run(['git', 'init', '-q', str(port)], check=True)
            (port / 'docs').mkdir()
            (port / 'docs' / 'icon.png').write_bytes(b'\x89PNG\r\n\x1a\n not allowed')
            run = [sys.executable, '-I', str(root / 'tools' / 'title_readme.py'), 'crackdown', '--out',
                   str(port / 'README.md')]
            done = subprocess.run(run, capture_output=True, text=True)
            self.assertEqual(done.returncode, 1)
            self.assertIn('docs/icon.png', done.stderr)
            (port / '.images_allowed.txt').write_text('docs/icon.png\town drawing\n', encoding='utf-8')
            self.assertEqual(subprocess.run(run, capture_output=True).returncode, 0)

class TitlesTest(unittest.TestCase):
    def test_every_title_renders(self):
        """Every title's own files render (no missing key), each listing itself."""
        root = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as tmp:
            for folder in sorted((root / 'titles').iterdir()):
                if not (folder / 'readme.json').exists():
                    continue
                out = Path(tmp) / f'{folder.name}.md'
                subprocess.run([sys.executable, '-I', str(root / 'tools' / 'title_readme.py'), folder.name,
                                '--out', str(out)], check=True, capture_output=True)
                text = out.read_text(encoding='utf-8')
                self.assertIn('(this repository)', text, folder.name)
                self.assertFalse(any(ord(c) < 32 and c not in '\n' for c in text), folder.name)  # no stray JSON escape
                release = json.loads((folder / 'readme.json').read_text(encoding='utf-8')).get('release')
                if release:  # the badge is the release's Any360, whatever the bench's newest column says
                    version = tr.short_version(release['any360'])
                    self.assertIn(tr.badge('Any360', version, 'blue'), text, folder.name)
                    self.assertEqual(text.count('img.shields.io/badge/Any360-'), 1, folder.name)


if __name__ == '__main__':
    unittest.main()
