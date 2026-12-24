"""Any360's version: MAJOR.MINOR from the VERSION file, then the number of commits up to the revision.

Every commit on main has its own number, so every push is a new version: 0.1.504 is the 504th commit. The same rule
is applied by layer/sys/cmake/any360_version.cmake to the binaries a build links (any360::sys::Version()).

    python -I tools/any360_version.py              the version of HEAD
    python -I tools/any360_version.py <rev>        the version of a revision (a commit, a branch, a tag)
    python -I tools/any360_version.py --long       with the short commit and ", modified" for uncommitted changes
"""

import argparse
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def git(*args, repo=ROOT):
    return subprocess.run(["git", "-C", str(repo), *args], check=True, capture_output=True, text=True).stdout.strip()


def base_of(text):
    parts = text.strip().split(".")
    if len(parts) != 2 or not all(p.isdigit() for p in parts):
        raise ValueError(f"VERSION must be MAJOR.MINOR, not {text.strip()!r}")
    return ".".join(str(int(p)) for p in parts)


def version_of(rev="HEAD", repo=ROOT):
    base = base_of(git("show", f"{rev}:VERSION", repo=repo))
    count = int(git("rev-list", "--count", rev, repo=repo))
    return f"{base}.{count}"


def tag_of(version):
    return f"v{version}"


def long_version(rev="HEAD", repo=ROOT):
    text = f"{version_of(rev, repo)} ({git('rev-parse', '--short', rev, repo=repo)}"
    if rev == "HEAD" and git("status", "--porcelain", "--untracked-files=no", repo=repo):
        text += ", modified"
    return text + ")"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("rev", nargs="?", default="HEAD")
    parser.add_argument("--long", action="store_true")
    args = parser.parse_args(argv)
    print(long_version(args.rev) if args.long else version_of(args.rev))
    return 0


if __name__ == "__main__":
    sys.exit(main())
