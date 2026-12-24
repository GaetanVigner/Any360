"""Any360's version (tools/any360_version.py) on a throwaway repository: base from VERSION, one number a commit."""

import io
import os
import pathlib
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import any360_version  # noqa: E402

CMAKE = os.environ.get("ANY360_CMAKE") or shutil.which("cmake")
SCRIPT = any360_version.ROOT / "layer" / "sys" / "cmake"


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



@unittest.skipUnless(CMAKE, "cmake not found (ctest passes ANY360_CMAKE)")
class ArchiveVersionTests(unittest.TestCase):
    """layer/sys/cmake/any360_version.cmake on a `git archive` snapshot, which has no history to count."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = pathlib.Path(self.tmp.name) / "repo"
        (self.repo / "layer" / "sys" / "cmake").mkdir(parents=True)
        for name in ("any360_version.cmake", "version_archive.txt"):
            shutil.copy(SCRIPT / name, self.repo / "layer" / "sys" / "cmake" / name)
        shutil.copy(any360_version.ROOT / ".gitattributes", self.repo / ".gitattributes")
        (self.repo / "VERSION").write_text("0.1\n")
        git(self.repo, "init", "--quiet")
        git(self.repo, "config", "user.email", "test@example.invalid")
        git(self.repo, "config", "user.name", "test")
        git(self.repo, "config", "core.autocrlf", "false")
        git(self.repo, "add", ".")
        git(self.repo, "commit", "--quiet", "-m", "one")
        git(self.repo, "commit", "--quiet", "--allow-empty", "-m", "two")

    def tearDown(self):
        self.tmp.cleanup()

    def header_of(self, root):
        out = pathlib.Path(self.tmp.name) / "version_generated.h"
        out.unlink(missing_ok=True)
        subprocess.run([CMAKE, f"-DROOT={root}", f"-DOUT={out}", "-P", str(SCRIPT / "any360_version.cmake")],
                       check=True, capture_output=True, text=True)
        text = out.read_text()
        return (text.split('ANY360_VERSION "')[1].split('"')[0], text.split('ANY360_VERSION_COMMIT "')[1].split('"')[0])

    def snapshot(self, name):
        data = subprocess.run(["git", "-C", str(self.repo), "archive", "--format=tar", "HEAD"], check=True,
                              capture_output=True).stdout
        root = pathlib.Path(self.tmp.name) / name
        with tarfile.open(fileobj=io.BytesIO(data)) as tar:
            tar.extractall(root, **({"filter": "data"} if hasattr(tarfile, "data_filter") else {}))
        return root

    def short(self):
        return subprocess.run(["git", "-C", str(self.repo), "rev-parse", "--short", "HEAD"], check=True,
                              capture_output=True, text=True).stdout.strip()

    def test_the_repository_counts_its_commits(self):
        self.assertEqual(self.header_of(self.repo), ("0.1.2", self.short()))

    def test_a_tagged_snapshot_takes_the_tags_number(self):
        git(self.repo, "tag", "v0.1.2")
        root = self.snapshot("tagged")
        self.assertFalse((root / ".git").exists())
        self.assertEqual(self.header_of(root), ("0.1.2", self.short()))

    def test_an_untagged_snapshot_keeps_its_commit(self):
        git(self.repo, "tag", "v0.2.9")
        self.assertEqual(self.header_of(self.snapshot("untagged")), ("0.1.0", self.short()))

    def test_an_unfilled_file_says_unknown(self):
        root = pathlib.Path(self.tmp.name) / "copy"
        shutil.copytree(self.repo, root, ignore=shutil.ignore_patterns(".git"))
        self.assertEqual(self.header_of(root), ("0.1.0", "unknown"))

if __name__ == "__main__":
    unittest.main()
