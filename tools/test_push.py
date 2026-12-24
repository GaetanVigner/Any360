"""tools/push.py's check of the line endings, on a repository made for the test."""

import pathlib
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import push  # noqa: E402


class PushTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = pathlib.Path(self.tmp.name)
        self.git("init", "--quiet")

    def git(self, *args):
        subprocess.run(["git", "-C", str(self.root), "-c", "core.autocrlf=false", "-c", "user.name=t",
                        "-c", "user.email=t@t", *args], check=True, capture_output=True)

    def commit(self, tag, **files):
        for name, data in files.items():
            (self.root / name).write_bytes(data)
        self.git("add", "-A")
        self.git("commit", "--quiet", "-m", tag)
        self.git("tag", tag)

    def test_line_endings(self):
        self.commit("base", lf=b"a\nb\n", crlf=b"a\r\nb\r\n", binary=b"\0\n")
        self.commit("edits", lf=b"a\nc\n", crlf=b"a\r\nc\r\n", binary=b"\0\r\n", added=b"x\r\n")
        self.commit("turned", lf=b"a\r\nc\r\n")
        self.assertEqual(push.turned_to_crlf("base", "base", self.root), [])
        self.assertEqual(push.turned_to_crlf("base", "edits", self.root), [])
        self.assertEqual(push.turned_to_crlf("edits", "turned", self.root), ["lf"])
        self.assertEqual(push.turned_to_crlf("turned", "edits", self.root), [])


if __name__ == "__main__":
    unittest.main()
