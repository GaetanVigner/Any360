"""Pushes the current branch to main with its version tag: fetch, rebase on origin/main, tag vMAJOR.MINOR.N, push both.

The commit and its tag go in one atomic push, so main never has a commit without its version. When another session
pushed in between, the push is refused, the local tag is dropped and the whole step runs again on the new main. The
worktrees share their refs: a fetch that fails or a tag that exists while another one pushes is tried again too.
A push that turns a file's line endings from LF to CRLF is refused, and so is one whose commit carries a game's
official artwork (tools/official_assets.py: an image the allowlist does not name, or one extracted from a disc).

    python -I tools/push.py            run layer/sys/test.ps1 yourself before; this script does not build or test
    python -I tools/push.py --dry-run  print the version the push would get, change nothing
"""

import argparse
import pathlib
import subprocess
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from any360_version import ROOT, git, tag_of, version_of
import official_assets

ATTEMPTS = 5
WAIT_SECONDS = 2  # before the second attempt, one more time each attempt after


def run(*args):
    return subprocess.run(["git", "-C", str(ROOT), *args], capture_output=True, text=True)


def turned_to_crlf(base, head, root=ROOT):
    """The files without a carriage return in `base` that have one in `head`."""
    def with_cr(tree):
        out = subprocess.run(["git", "-C", str(root), "grep", "-lIz", "\r", tree, "--"], capture_output=True)
        if out.returncode > 1:
            sys.exit("push: git grep failed: " + out.stderr.decode(errors="replace"))
        return {p.split(b":", 1)[1].decode() for p in out.stdout.split(b"\0") if p}
    changed = subprocess.run(["git", "-C", str(root), "diff", "--no-renames", "--diff-filter=M", "--name-only", "-z",
                              base, head], capture_output=True, check=True).stdout
    changed = {p.decode() for p in changed.split(b"\0") if p}
    return sorted((with_cr(head) - with_cr(base)) & changed) if changed else []


def push_once(dry_run):
    fetched = run("fetch", "--quiet", "origin")
    if fetched.returncode:
        sys.stderr.write(fetched.stderr)
        return False
    if run("rebase", "--quiet", "origin/main").returncode:
        run("rebase", "--abort")
        sys.exit("push: the rebase on origin/main has conflicts; rebase by hand, then run this again")
    crlf = turned_to_crlf("origin/main", "HEAD")
    if crlf:
        sys.exit(f"push: {len(crlf)} file(s) went from LF to CRLF line endings ({', '.join(crlf[:5])}...); "
                 "commit them again in LF")
    artwork = official_assets.check(ROOT, "HEAD")
    if artwork:
        sys.exit("push: game artwork in the commit (tools/official_assets.py):\n" + "\n".join(f"  {e}" for e in artwork))
    version = version_of("HEAD")
    tag = tag_of(version)
    if dry_run:
        print(f"would push {git('rev-parse', '--short', 'HEAD')} as {tag}")
        return True
    if run("tag", "-a", tag, "-m", f"Any360 {version}").returncode:
        print(f"push: tag {tag} exists already: another worktree is pushing that version, or a stale tag "
              f"(git tag -d {tag})", file=sys.stderr)
        return False
    result = run("push", "--atomic", "origin", "HEAD:main", f"refs/tags/{tag}")
    if result.returncode == 0:
        print(f"pushed {git('rev-parse', '--short', 'HEAD')} as Any360 {version} ({tag})")
        return True
    run("tag", "-d", tag)
    sys.stderr.write(result.stderr)
    return False


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--dry-run", action="store_true")
    args = parser.parse_args(argv)
    if git("status", "--porcelain", "--untracked-files=no"):
        sys.exit("push: commit or set aside your tracked changes first (never stash another session's files)")
    for attempt in range(ATTEMPTS):
        if push_once(args.dry_run):
            return 0
        print(f"push: not done (attempt {attempt + 1} of {ATTEMPTS})", file=sys.stderr)
        if attempt + 1 < ATTEMPTS:
            time.sleep(WAIT_SECONDS * (attempt + 1))
    sys.exit("push: not pushed; look at the messages above")


if __name__ == "__main__":
    sys.exit(main())
