import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cpu_e2e_parts  # noqa: E402


class Parts(unittest.TestCase):
    def files(self, *texts):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        paths = [Path(folder.name) / f'{k}.txt' for k in range(len(texts))]
        for path, text in zip(paths, texts):
            if text is not None:
                path.write_text(text, encoding='utf-8')
        return paths

    def test_adds_up(self):
        self.assertEqual(cpu_e2e_parts.check(self.files('left 5 aimed 3\n', 'left 5 aimed 2\n')), '')

    def test_short(self):
        self.assertIn('4 of the 5', cpu_e2e_parts.check(self.files('left 5 aimed 2\n', 'left 5 aimed 2\n')))

    def test_different_runs(self):
        self.assertIn('different', cpu_e2e_parts.check(self.files('left 5 aimed 3\n', 'left 6 aimed 3\n')))

    def test_missing(self):
        self.assertIn('no counts', cpu_e2e_parts.check(self.files('left 5 aimed 5\n', None)))


if __name__ == '__main__':
    unittest.main()
