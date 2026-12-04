"""Any360's version (tools/any360_version.py) on a throwaway repository: base from VERSION, one number a commit."""

import pathlib
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import any360_version  # noqa: E402


def git(repo, *args):
    subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True, text=True)


class VersionTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = pathlib.Path(self.tmp.name)
        git(self.repo, "init", "--quiet")
        git(self.repo, "config", "user.email", "test@example.invalid")
        git(self.repo, "config", "user.name", "test")

    def tearDown(self):
        self.tmp.cleanup()

    def commit(self, name, text):
        (self.repo / name).write_text(text)
        git(self.repo, "add", name)
        git(self.repo, "commit", "--quiet", "-m", name)

    def test_one_number_a_commit(self):
        self.commit("VERSION", "0.1\n")
        self.assertEqual(any360_version.version_of("HEAD", self.repo), "0.1.1")
        self.commit("a.txt", "a")
        self.commit("b.txt", "b")
        self.assertEqual(any360_version.version_of("HEAD", self.repo), "0.1.3")
        self.assertEqual(any360_version.version_of("HEAD~1", self.repo), "0.1.2")

    def test_base_from_the_revision(self):
        self.commit("VERSION", "0.1\n")
        self.commit("VERSION", "1.02\n")
        self.assertEqual(any360_version.version_of("HEAD", self.repo), "1.2.2")
        self.assertEqual(any360_version.version_of("HEAD~1", self.repo), "0.1.1")

    def test_long_form_says_modified(self):
        self.commit("VERSION", "0.1\n")
        self.assertNotIn("modified", any360_version.long_version("HEAD", self.repo))
        (self.repo / "VERSION").write_text("0.1\n\n")
        self.assertIn(", modified)", any360_version.long_version("HEAD", self.repo))

    def test_bad_base_refused(self):
        for text in ("1", "1.2.3", "a.b", ""):
            with self.assertRaises(ValueError):
                any360_version.base_of(text)

    def test_tag(self):
        self.assertEqual(any360_version.tag_of("0.1.504"), "v0.1.504")


if __name__ == "__main__":
    unittest.main()
