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
                release = json.loads((folder / 'readme.json').read_text(encoding='utf-8')).get('release')
                if release:  # the badge is the release's Any360, whatever the bench's newest column says
                    version = tr.short_version(release['any360'])
                    self.assertIn(tr.badge('Any360', version, 'blue'), text, folder.name)
                    self.assertEqual(text.count('img.shields.io/badge/Any360-'), 1, folder.name)


if __name__ == '__main__':
    unittest.main()
