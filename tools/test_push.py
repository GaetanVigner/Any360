"""tools/push.py's check of the line endings, on a repository made for the test."""

import contextlib
import io
import pathlib
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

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

    def clone(self):
        """A bare origin with one commit on main, and a clone with one commit to push; push.py works in the clone."""
        self.commit("base", a=b"1\n")
        self.git("branch", "-M", "main")
        origin, work = self.root / "origin.git", self.root / "work"
        self.git("clone", "--quiet", "--bare", str(self.root), str(origin))
        self.git("clone", "--quiet", str(origin), str(work))
        self.root = work
        self.commit("change", a=b"2\n")
        self.git("tag", "-d", "change")
        in_work = lambda *a: subprocess.run(["git", "-C", str(work), "-c", "user.name=t", "-c", "user.email=t@t",
                                                  *a], capture_output=True, text=True)
        for name, value in (("run", in_work), ("ROOT", work), ("WAIT_SECONDS", 0),
                            ("git", lambda *a: in_work(*a).stdout.strip()), ("version_of", lambda r: "0.1.2"),
                            ("tag_of", lambda v: "v" + v), ("turned_to_crlf", lambda a, b: [])):
            patch = mock.patch.object(push, name, value)
            patch.start()
            self.addCleanup(patch.stop)
        return in_work

    def quiet_push(self):
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            return push.main([])

    def test_game_artwork_refused(self):
        self.clone()
        self.commit("icon", **{"icon.png": b"\x89PNG\r\n\x1a\n" + bytes(32)})
        with self.assertRaises(SystemExit) as refused:
            self.quiet_push()
        self.assertIn("icon.png: image not in", str(refused.exception))

    def test_tag_of_a_push_in_progress(self):
        in_work = self.clone()
        in_work("tag", "v0.1.2", "HEAD^")
        with mock.patch.object(push.time, "sleep", lambda s: in_work("tag", "-d", "v0.1.2")):
            self.assertEqual(self.quiet_push(), 0)
        self.assertEqual(in_work("ls-remote", "origin", "refs/heads/main").stdout.split()[0],
                         in_work("rev-parse", "HEAD").stdout.strip())

    def test_stale_tag_stays(self):
        in_work = self.clone()
        in_work("tag", "v0.1.2", "HEAD^")
        with self.assertRaises(SystemExit):
            self.quiet_push()
        self.assertEqual(in_work("rev-parse", "v0.1.2").stdout, in_work("rev-parse", "HEAD^").stdout)

    def test_fetch_fails_once(self):
        in_work = self.clone()
        url = in_work("remote", "get-url", "origin").stdout.strip()
        in_work("remote", "set-url", "origin", url + "-missing")
        with mock.patch.object(push.time, "sleep", lambda s: in_work("remote", "set-url", "origin", url)):
            self.assertEqual(self.quiet_push(), 0)


if __name__ == "__main__":
    unittest.main()
