#!/usr/bin/env python3
"""Pushes commits that change data only (db/, docs/, and in titles/<title>/ the files of TITLE_FILES), whatever main
received meanwhile: the generated files are made again on the new main, never merged.

Commit the source data (db/native_proofs.json, db/xdk_seed.json, docs/NATIVES_TRACKING.md ...), with or without the
generated files, on a clean tree, then:

    python -I tools/push_data.py            pushes
    python -I tools/push_data.py --dry-run  does all but the push, and leaves the commits as they were

A round: origin/main fetched; each commit's source files put on it, the files of one entry a line (ENTRIES) merged entry
by entry and field by field, the others by lines; the generators run (GENERATORS), the tests (TESTS, and NAME_TESTS when a
title's names change), and tools/push.py. A main that moved during the round starts another. Two sides that give one field
two values stop it, the commits left as they were; so do a failing test and a push refused on a main that has not moved. One
session of this machine pushes data at a time (a lock in the repository's common folder). Merge commits are refused."""
import argparse
import contextlib
import ctypes
import json
import os
import subprocess
import sys
import tempfile
import time
import uuid
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FOLDERS = ('db/', 'docs/')
# The files of titles/<title>/ no native and no title build is compiled from.
TITLE_FILES = ('d3d_names.json', 'crt_names.json', 'modules.json', 'library_evidence.json', 'library_inlined.json',
               'd3d_inventory.json', 'd3d.json', 'hot_functions.csv', 'HOT_FUNCTIONS.md')
GENERATED = ('db/system_calls.json', 'db/instructions.json', 'db/xdk.json', 'db/gpu.json', 'db/summary.json',
             'db/natives.json', 'db/native_versions.json', 'docs/NATIVES.md', 'docs/progress.html', 'docs/progress.json',
             'docs/progress.svg', 'docs/history.json')
GENERATORS = ('build_db.py', 'native_catalogue.py', 'progress_page.py')
TESTS = ('test_native_proofs.py', 'test_native_catalogue.py', 'test_library_progress.py', 'test_coverage_blockers.py')
# The names choose the functions the benches' reference models are made from: a change to one runs its tests too (some four
# minutes for d3d_names.json: the layout mapper runs on every title).
NAME_TESTS = {'d3d_names.json': ('test_d3d_title_rows.py', 'test_d3d_layout_map.py'), 'crt_names.json': ('test_crt_names.py',)}
# The files kept one entry a line, and what tells an entry from another.
ENTRIES = {'db/native_proofs.json': ('native', 'title', 'address', 'kind', 'version', 'note'),
           'db/xdk_seed.json': ('name',), 'db/native_bindings.json': ('native', 'handler', 'definition', 'file', 'commit')}
ROUNDS = 10
LOCK_WAIT = 900  # seconds


class Conflict(Exception):
    pass


def git(*args, root=ROOT, data=None, check=True):
    r = subprocess.run(['git', '-C', str(root), *args], input=data, capture_output=True)
    if check and r.returncode:
        raise RuntimeError(f"git {' '.join(args)}: {r.stderr.decode(errors='replace').strip()}")
    return r.stdout


def blob(commit, path, root=ROOT):
    """The file at a commit, or None."""
    r = subprocess.run(['git', '-C', str(root), 'show', f'{commit}:{path}'], capture_output=True)
    return r.stdout if r.returncode == 0 else None


def merge_values(base, ours, theirs, where):
    """The three-way merge of two values of one field: an object field by field, anything else whole."""
    if ours == theirs or theirs == base:
        return ours
    if ours == base:
        return theirs
    if isinstance(ours, dict) and isinstance(theirs, dict):
        base = base if isinstance(base, dict) else {}
        out = {}
        for k in [*ours, *(k for k in theirs if k not in ours)]:
            v = merge_values(base.get(k), ours.get(k), theirs.get(k), f'{where}, {k}')
            if v is not None:
                out[k] = v
        return out
    raise Conflict(f'{where}: {json.dumps(ours)[:120]} on main, {json.dumps(theirs)[:120]} here')


def entries_of(text, fields):
    """[(key, line, entry)] of a file kept one entry a line: a line that is no entry has itself as its key."""
    out, section = [], ''
    for line in text.split('\n'):
        body = line.strip().rstrip(',')
        entry = None
        if body.startswith('{') and body.endswith('}'):
            entry = json.loads(body)
            key = (section, *(str(entry.get(f, '')) for f in fields))
        else:
            if body.endswith('['):
                section = body
            key = ('', section, body.split(':', 1)[0] if body.startswith('"') else body)
        out.append((key, line, entry))
    keys = [k for k, _, e in out if e is not None]
    if len(keys) != len(set(keys)):
        twice = next(k for k in keys if keys.count(k) > 1)
        raise Conflict(f'two entries for one key: {twice}')
    return out


def merge_entries(base, ours, theirs, path):
    """`theirs`' changes since `base` put in `ours`, entry by entry: added after the entry they follow, removed, or merged
    field by field."""
    fields = ENTRIES[path]
    b, o, t = (entries_of(x, fields) for x in (base, ours, theirs))
    in_base, in_ours, in_theirs = ({k: (line, e) for k, line, e in x} for x in (b, o, t))
    out = []
    for key, line, entry in o:
        if key not in in_base:
            if entry is not None and key in in_theirs and in_theirs[key][1] != entry:
                line = as_line(merge_values(None, entry, in_theirs[key][1], f'{path}: {key}'), line)
        elif key not in in_theirs:
            if entry is not None:
                if entry != in_base[key][1]:
                    raise Conflict(f'{path}: {key} changed on main and removed here')
                continue
        elif entry is not None:
            merged = merge_values(in_base[key][1], entry, in_theirs[key][1], f'{path}: {key}')
            line = line if merged == entry else in_theirs[key][0] if merged == in_theirs[key][1] else as_line(merged, line)
        elif in_theirs[key][0].rstrip(',') != in_base[key][0].rstrip(','):
            if line.rstrip(',') not in (in_base[key][0].rstrip(','), in_theirs[key][0].rstrip(',')):
                raise Conflict(f'{path}: {key} changed on main and here')
            line = in_theirs[key][0]
        out.append((key, line, entry))
    before = None
    for key, line, entry in t:
        if entry is not None and key not in in_base and key not in in_ours:
            keys = [k for k, _, _ in out]
            out.insert(keys.index(before) + 1, (key, line, entry))
        elif entry is not None and key in in_base and key not in in_ours and entry != in_base[key][1]:
            raise Conflict(f'{path}: {key} removed on main and changed here')
        elif entry is None and key not in in_base and key not in in_ours:
            raise Conflict(f'{path}: a new section here ({line.strip()[:60]})')
        if any(k == key for k, _, _ in out):
            before = key
    lines = []
    for i, (_, line, entry) in enumerate(out):
        if entry is not None:
            line = line.rstrip().rstrip(',') + (',' if i + 1 < len(out) and out[i + 1][2] is not None else '')
        lines.append(line)
    text = '\n'.join(lines)
    json.loads(text)
    return text


def as_line(entry, like):
    return like[:len(like) - len(like.lstrip())] + json.dumps(entry, ensure_ascii=False)


def merge_text(base, ours, theirs, path):
    with tempfile.TemporaryDirectory(dir=ROOT / 'tools') as tmp:
        files = []
        for name, data in (('main', ours), ('base', base), ('here', theirs)):
            files.append(Path(tmp) / name)
            files[-1].write_bytes(data)
        r = subprocess.run(['git', 'merge-file', '-p', *map(str, files)], capture_output=True)
    if r.returncode:
        raise Conflict(f'{path}: the same lines changed on main and here')
    return r.stdout


def merged(base, ours, theirs, path):
    """A source file's bytes with this side's change on main's (None: no file)."""
    if ours == base or ours == theirs:
        return theirs
    if theirs == base:
        return ours
    if None in (ours, theirs):
        raise Conflict(f'{path}: removed on one side, changed on the other')
    if path in ENTRIES and base is not None:
        return merge_entries(*(x.decode('utf-8') for x in (base, ours, theirs)), path).encode('utf-8')
    return merge_text(base or b'', ours, theirs, path)


def changed_files(commit, root=ROOT):
    out = git('diff-tree', '-r', '-z', '--no-renames', '--no-commit-id', '--name-only', commit, root=root)
    return [p.decode('utf-8') for p in out.split(b'\0') if p]


def replay(commits, root=ROOT):
    """Puts each commit's source files on the tree checked out, a commit each with its message and author."""
    for c in commits:
        touched = []
        for path in changed_files(c, root):
            if path in GENERATED:
                continue
            new = merged(blob(f'{c}^', path, root), blob('HEAD', path, root), blob(c, path, root), path)
            target = root / path
            if new is None:
                if target.exists():
                    target.unlink()
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(new)
            touched.append(path)
        if touched:
            git('add', '-A', '--', *touched, root=root)
        if subprocess.run(['git', '-C', str(root), 'diff', '--cached', '--quiet']).returncode:
            git('commit', '-q', '-C', c, root=root)


def run_tools(names):
    for name in names:
        r = subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / name)], cwd=str(ROOT), capture_output=True, text=True,
                           encoding='utf-8', errors='replace')
        if r.returncode:
            raise Conflict(f'{name} fails on the new main:\n{(r.stdout + r.stderr)[-2000:]}')


def process_start(pid):
    """What tells the running process of this id from an earlier one of the same id, or None when none runs."""
    if os.name != 'nt':
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return None
        except PermissionError:
            pass
        try:
            return Path(f'/proc/{pid}/stat').read_text().rsplit(')', 1)[1].split()[19]
        except OSError:
            return 'running'
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.OpenProcess.restype = ctypes.c_void_p
    handle = kernel.OpenProcess(0x1000 | 0x100000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE
    if not handle:
        return None if ctypes.get_last_error() == 87 else 'running'  # ERROR_INVALID_PARAMETER: no such process
    handle = ctypes.c_void_p(handle)
    try:
        if kernel.WaitForSingleObject(handle, 0) == 0:
            return None
        times = [ctypes.c_uint64() for _ in range(4)]
        return str(times[0].value) if kernel.GetProcessTimes(handle, *map(ctypes.byref, times)) else 'running'
    finally:
        kernel.CloseHandle(handle)


@contextlib.contextmanager
def alone(path):
    """One process at a time in the block; the system lets go of it when a process ends."""
    with open(path, 'a+b') as f:
        if os.name == 'nt':
            import msvcrt
            f.seek(0)
            msvcrt.locking(f.fileno(), msvcrt.LK_LOCK, 1)
        else:
            import fcntl
            fcntl.flock(f, fcntl.LOCK_EX)
        try:
            yield
        finally:
            if os.name == 'nt':
                f.seek(0)
                msvcrt.locking(f.fileno(), msvcrt.LK_UNLCK, 1)


class Lock:
    """One data push at a time over the worktrees of this repository. The file holds the process id, its start and a token:
    it is left over once that process has ended, and only the token's owner removes it."""

    def __init__(self, path, wait=LOCK_WAIT):
        self.path, self.wait, self.token = Path(path), wait, uuid.uuid4().hex
        self.guard = self.path.with_name(self.path.name + '.guard')

    def owner(self):
        try:
            return json.loads(self.path.read_text(encoding='utf-8'))
        except (FileNotFoundError, ValueError):
            return None

    def __enter__(self):
        until = time.time() + self.wait
        while True:
            with alone(self.guard):
                held = self.owner()
                started = held and process_start(held['pid'])
                if not started or 'running' not in (started, held['started']) and started != held['started']:
                    mine = {'pid': os.getpid(), 'started': process_start(os.getpid()), 'token': self.token}
                    self.path.write_text(json.dumps(mine), encoding='utf-8')
                    return self
            if time.time() > until:
                raise Conflict(f"process {held['pid']} has pushed data for {self.wait} s ({self.path})")
            time.sleep(2)

    def __exit__(self, *_):
        with alone(self.guard):
            if (self.owner() or {}).get('token') == self.token:
                self.path.unlink()


def not_data(paths):
    """The files whose change has to go through the suite."""
    def data(path):
        parts = path.split('/')
        return path.startswith(FOLDERS) or len(parts) == 3 and parts[0] == 'titles' and parts[2] in TITLE_FILES
    return sorted(p for p in paths if not data(p))


def commits_to_push(root=ROOT):
    merges = git('rev-list', '--merges', 'origin/main..HEAD', root=root).decode().split()
    if merges:
        raise Conflict(f"merge commits ({', '.join(c[:8] for c in merges[:5])}): their conflict resolutions would be lost; "
                       'rebase on origin/main first')
    commits = git('rev-list', '--reverse', 'origin/main..HEAD', root=root).decode().split()
    other = not_data({p for c in commits for p in changed_files(c, root)})
    if other:
        raise Conflict(f"not data only ({', '.join(other[:5])}): regenerate, run the suite and push with tools/push.py")
    return commits


def push(base, root=ROOT, tool=(sys.executable, '-I', str(ROOT / 'tools' / 'push.py'))):
    """What one_round returns, once `tool` has pushed; Conflict with its message when it fails on a main still at `base`."""
    tip = git('rev-parse', 'HEAD', root=root)
    r = subprocess.run(tool, cwd=str(root), stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    said = r.stdout.decode('utf-8', 'replace').strip()
    print(said)
    if r.returncode:
        git('fetch', '--quiet', 'origin', root=root)
        if git('rev-parse', 'origin/main', root=root).decode().strip() == base:
            raise Conflict(f'tools/push.py failed and main has not moved:\n{said}')
        return 'moved'
    return 'done' if git('rev-parse', 'HEAD', root=root) == tip else 'pushed'


def tests_for(paths):
    changed = {p.rsplit('/', 1)[1] for p in paths if p.startswith('titles/')}
    return TESTS + tuple(t for name, tests in NAME_TESTS.items() if name in changed for t in tests)


def one_round(commits, tests, dry_run):
    """'done', 'moved' (main moved before the push) or 'pushed' (it moved during tools/push.py, which put the commits on
    the new main: the generated files are to make again)."""
    git('fetch', '--quiet', '--tags', 'origin')
    base = git('rev-parse', 'origin/main').decode().strip()
    git('reset', '--quiet', '--hard', base)
    replay(commits)
    run_tools(GENERATORS)
    run_tools(tests)
    git('add', '--', *GENERATED)
    if subprocess.run(['git', '-C', str(ROOT), 'diff', '--cached', '--quiet']).returncode:
        if git('rev-parse', 'HEAD').decode().strip() == base:
            git('commit', '-q', '-m', 'Database, catalogue and progress page regenerated')
        else:
            git('commit', '-q', '--amend', '--no-edit')
    left = git('status', '--porcelain', '--untracked-files=no').decode().strip()
    if left:
        raise Conflict(f'the generators changed other files:\n{left}')
    if git('rev-parse', 'HEAD').decode().strip() == base:
        print('push_data: nothing left to push')
        return 'done'
    if dry_run:
        print(git('log', '--oneline', '--stat', f'{base}..HEAD').decode('utf-8', 'replace').strip())
        return 'done'
    git('fetch', '--quiet', 'origin')
    if git('rev-parse', 'origin/main').decode().strip() != base:
        return 'moved'
    return push(base)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--dry-run', action='store_true')
    args = parser.parse_args()
    if git('status', '--porcelain', '--untracked-files=no').strip():
        sys.exit('push_data: commit your changes first')
    git('fetch', '--quiet', '--tags', 'origin')
    before = git('rev-parse', 'HEAD').decode().strip()
    try:
        commits = commits_to_push()
    except Conflict as e:
        sys.exit(f'push_data: {e}')
    tests = tests_for({p for c in commits for p in changed_files(c)})
    state = 'moved'
    try:
        with Lock(Path(git('rev-parse', '--path-format=absolute', '--git-common-dir').decode().strip()) / 'any360-push-data.lock'):
            for n in range(ROUNDS):
                now = one_round(commits, tests, args.dry_run)
                if now == 'pushed':
                    commits, before = [], git('rev-parse', 'HEAD').decode().strip()
                state = 'done' if now == 'done' else 'pushed' if 'pushed' in (state, now) else 'moved'
                if state == 'done':
                    break
                print(f'push_data: main moved, round {n + 2}', file=sys.stderr)
    except (Conflict, RuntimeError) as e:
        print(f'push_data: {e}', file=sys.stderr)
    finally:
        if state != 'done' or args.dry_run:
            git('reset', '--quiet', '--hard', before)
    if state == 'pushed':
        sys.exit('push_data: pushed, but the generated files are out of date on main: run this again')
    if state != 'done':
        sys.exit(f'push_data: not pushed; your commits are as they were ({before[:8]})')
    return 0


if __name__ == '__main__':
    sys.exit(main())
