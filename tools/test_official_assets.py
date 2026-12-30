"""Tests for tools/official_assets.py: a throwaway git repository with images listed, unlisted and extracted.

    python -I tools/test_official_assets.py
"""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import official_assets as oa  # noqa: E402

PNG = b'\x89PNG\r\n\x1a\n' + bytes(range(64))
TITLE_IMAGE = b'\x89PNG\r\n\x1a\n' + b'title image from the XEX' * 4
URI = b'data:image/' + b'png;base64,iVBORw0KGgo='


class OfficialAssetsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = Path(self.tmp.name)
        subprocess.run(['git', 'init', '-q', str(self.repo)], check=True)
        self.known = {oa.blob_sha(TITLE_IMAGE): 'demo/icons/title.png'}

    def tearDown(self):
        self.tmp.cleanup()

    def write(self, path, data):
        target = self.repo / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data if isinstance(data, bytes) else data.encode('utf-8'))

    def check(self, tree=None):
        return oa.check(self.repo, tree, known=self.known)

    def commit(self):
        subprocess.run(['git', '-C', str(self.repo), 'add', '-A'], check=True)
        subprocess.run(['git', '-C', str(self.repo), '-c', 'user.name=t', '-c', 'user.email=t@t', 'commit', '-q', '-m',
                        'c'], check=True)

    def test_unlisted_image_refused_listed_kept(self):
        self.write('docs/shot.png', PNG)
        errors = self.check()
        self.assertEqual(len(errors), 1)
        self.assertIn('docs/shot.png: image not in .images_allowed.txt', errors[0])
        self.write('.images_allowed.txt', '# images\ndocs/*.png\trendered by the port\n')
        self.assertEqual(self.check(), [])

    def test_extracted_image_refused_even_listed(self):
        self.write('.images_allowed.txt', 'docs/*\trendered by the port\n')
        self.write('docs/icon.png', TITLE_IMAGE)
        errors = self.check()
        self.assertEqual(len(errors), 1)
        self.assertIn('the same image as demo/icons/title.png', errors[0])
        self.write('.images_allowed.txt', 'docs/*\tpublic box art (a store scan)\n')
        self.assertEqual(self.check(), [])

    def test_renamed_extracted_image_refused(self):
        self.write('.images_allowed.txt', '*\trendered by the port\n')
        self.write('a/b/whatever.jpg', TITLE_IMAGE)
        self.assertEqual(len(self.check()), 1)

    def test_base64_raster_refused(self):
        self.write('docs/page.html', b'<img src="' + URI + b'">')
        errors = self.check()
        self.assertEqual(len(errors), 1)
        self.assertIn('base64 raster image', errors[0])
        self.write('docs/page.html', b"<img src=\"data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg'/>\">")
        self.assertEqual(self.check(), [])

    def test_readme_json_icon_refused(self):
        self.write('titles/demo/readme.json', json.dumps({'game': 'Demo', 'icon': 'docs/icon.png'}))
        errors = self.check()
        self.assertEqual(errors, ['titles/demo/readme.json: "icon" key: no game artwork in a README'])
        self.write('titles/demo/readme.json', json.dumps({'game': 'Demo'}))
        self.assertEqual(self.check(), [])

    def test_allowlist_line_without_origin(self):
        self.write('.images_allowed.txt', 'docs/*.png\n')
        self.assertIn('has no origin', self.check()[0])

    def test_tree_mode_reads_the_commit(self):
        self.write('docs/icon.png', TITLE_IMAGE)
        self.commit()
        (self.repo / 'docs' / 'icon.png').unlink()
        self.assertEqual(self.check(), [])
        self.assertEqual(len(self.check('HEAD')), 1)

    def test_ignored_files_not_checked(self):
        self.write('.gitignore', 'build/\n')
        self.write('build/out.png', PNG)
        self.assertEqual(self.check(), [])


if __name__ == '__main__':
    unittest.main()
