"""Pushes the current branch to main with its version tag: fetch, rebase on origin/main, tag vMAJOR.MINOR.N, push both.

The commit and its tag go in one atomic push, so main never has a commit without its version. When another session
pushed in between, the push is refused, the local tag is dropped and the whole step runs again on the new main.

    python -I tools/push.py            run layer/sys/test.ps1 yourself before; this script does not build or test
    python -I tools/push.py --dry-run  print the version the push would get, change nothing
"""

import argparse
import pathlib
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from any360_version import ROOT, git, tag_of, version_of

ATTEMPTS = 5


def run(*args):
    return subprocess.run(["git", "-C", str(ROOT), *args], capture_output=True, text=True)


def push_once(dry_run):
    git("fetch", "--quiet", "origin")
    if run("rebase", "--quiet", "origin/main").returncode:
        run("rebase", "--abort")
        sys.exit("push: the rebase on origin/main has conflicts; rebase by hand, then run this again")
    version = version_of("HEAD")
    tag = tag_of(version)
    if dry_run:
        print(f"would push {git('rev-parse', '--short', 'HEAD')} as {tag}")
        return True
    if run("tag", "-a", tag, "-m", f"Any360 {version}").returncode:
        sys.exit(f"push: tag {tag} already exists locally; delete it if it is stale (git tag -d {tag})")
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
        print(f"push: refused (attempt {attempt + 1} of {ATTEMPTS}), trying again on the new main", file=sys.stderr)
    sys.exit("push: still refused; look at the messages above")


if __name__ == "__main__":
    sys.exit(main())
