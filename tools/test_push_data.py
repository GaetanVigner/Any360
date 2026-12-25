#!/usr/bin/env python3
"""tools/push_data.py: the entry by entry merge, and commits put on a main that moved, in a repository of its own.

    python -I tools/test_push_data.py
"""
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import push_data as pd

SEED, PROOFS = 'db/xdk_seed.json', 'db/native_proofs.json'


def seed(*entries):
    return '{\n "functions": [\n' + ',\n'.join('  ' + json.dumps(e) for e in entries) + '\n]\n}\n'


def fn(name, **titles):
    return {'name': name, 'library': 'CRT', 'titles': titles, 'note': 'n'}


def refused(*args):
    try:
        pd.merge_entries(*args)
    except pd.Conflict as e:
        return str(e)
    raise AssertionError('no conflict')


def test_merge_entries():
    base = seed(fn('a', x='1'), fn('b', x='2'), fn('c', x='3'))
    main = seed(fn('a', x='1', y='9'), fn('b', x='2'), fn('c', x='3'), fn('m'))
    here = seed(fn('a', x='1', z='8'), fn('b', x='2'), fn('h'), fn('c', x='3'), fn('last'))
    text = pd.merge_entries(base, main, here, SEED)
    rows = json.loads(text)['functions']
    assert [r['name'] for r in rows] == ['a', 'b', 'h', 'c', 'last', 'm'], rows
    assert rows[0]['titles'] == {'x': '1', 'y': '9', 'z': '8'}
    assert text == seed(*rows), 'the layout is kept'
    assert pd.merge_entries(base, main, base, SEED) == main and pd.merge_entries(base, base, here, SEED) == here
    assert pd.merge_entries(base, main, seed(fn('a', x='1'), fn('c', x='3')), SEED) == seed(
        fn('a', x='1', y='9'), fn('c', x='3'), fn('m')), 'an entry removed here'


def test_conflicts():
    base = seed(fn('a', x='1'))
    assert 'x: "2" on main, "3" here' in refused(base, seed(fn('a', x='2')), seed(fn('a', x='3')), SEED)
    assert 'removed here' in refused(base, seed(fn('a', x='2')), seed(), SEED)
    assert 'removed on main' in refused(base, seed(), seed(fn('a', x='2')), SEED)
    assert 'two entries' in refused(base, base, seed(fn('a'), fn('a')), SEED)
    assert 'the same lines' in str(_text_conflict())


def _text_conflict():
    try:
        pd.merged(b'a\nb\n', b'a\nc\n', b'a\nd\n', 'docs/x.md')
    except pd.Conflict as e:
        return e
    raise AssertionError('no conflict')


def proofs(*rows, findings=()):
    def part(entries):
        return ',\n'.join('  ' + json.dumps(e) for e in entries) + ('\n ]' if entries else ' ]')
    return '{\n "proofs": [\n' + part(rows) + ',\n "findings": [\n' + part(findings) + '\n}\n'


def proof(title, compared, version='0.1.2'):
    return {'native': 'floor', 'title': title, 'address': '0x82000000', 'kind': 'verify', 'compared': compared, 'version': version}


def test_the_same_proof_twice():
    base = proofs(proof('a', 1))
    both = proofs(proof('a', 1), proof('b', 5))
    assert pd.merge_entries(base, both, both, PROOFS) == both, 'the same entry added on both sides is kept once'
    assert 'compared: 5 on main, 6 here' in refused(base, both, proofs(proof('a', 1), proof('b', 6)), PROOFS)
    found = {'native': 'floor', 'title': 'a', 'kind': 'trap', 'note': 'x'}
    text = pd.merge_entries(base, both, proofs(proof('a', 1), findings=[found]), PROOFS)
    assert json.loads(text) == json.loads(proofs(proof('a', 1), proof('b', 5), findings=[found]))


class Repository:
    """A repository of its own beside a bare origin, main pushed there."""

    def __init__(self, tmp):
        self.root = Path(tmp) / 'work'
        subprocess.run(['git', 'init', '-q', '--bare', '-b', 'main', str(Path(tmp) / 'origin')], check=True)
        subprocess.run(['git', 'init', '-q', '-b', 'main', str(self.root)], check=True)
        for name, value in (('user.name', 't'), ('user.email', 't@t'), ('core.autocrlf', 'false')):
            self.git('config', name, value)
        self.git('remote', 'add', 'origin', str(Path(tmp) / 'origin'))

    def git(self, *args):
        return subprocess.run(['git', '-C', str(self.root), *args], check=True, capture_output=True).stdout.decode().strip()

    def commit(self, message, files):
        for name, text in files.items():
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(text.encode())
        self.git('add', '-A')
        self.git('commit', '-q', '-m', message)
        return self.git('rev-parse', 'HEAD')

    def publish(self):
        self.git('push', '-q', 'origin', 'HEAD:main')
        self.git('fetch', '-q', 'origin')


def scratch():
    return tempfile.TemporaryDirectory(dir=str(pd.ROOT / 'tools'))


def conflict(call, *args, **named):
    try:
        call(*args, **named)
    except pd.Conflict as e:
        return str(e)
    raise AssertionError('no conflict')


def test_replay():
    natives, rows = 'db/natives.json', 'docs/rows.md'
    with scratch() as tmp:
        r = Repository(tmp)
        base = r.commit('base', {SEED: seed(fn('a')), natives: '1', rows: 'x\n\n\n\ny\n'})
        mine = r.commit('mine', {SEED: seed(fn('a', t='1')), natives: '2', rows: 'x\n\n\n\ny mine\n'})
        r.git('checkout', '-q', '--detach', base)
        r.commit('theirs', {SEED: seed(fn('a', u='2')), natives: '3', rows: 'x theirs\n\n\n\ny\n'})
        pd.replay([mine], r.root)
        assert r.git('log', '-1', '--format=%s') == 'mine' and r.git('status', '--porcelain') == ''
        assert json.loads((r.root / SEED).read_text())['functions'][0]['titles'] == {'u': '2', 't': '1'}
        assert (r.root / natives).read_text() == '3', "a generated file stays main's until the generators run"
        assert (r.root / rows).read_text() == 'x theirs\n\n\n\ny mine\n'


def test_data_files():
    data = ['db/xdk_seed.json', 'docs/perf/archive/x/runs.txt', 'titles/tdu/d3d_names.json', 'titles/tdu/crt_names.json',
            'titles/tdu/modules.json']
    built = ['layer/sys/CMakeLists.txt', 'titles/tdu/cpu_bind.txt', 'titles/tdu/d3d_layout.json',
             'titles/tdu/d3d_layout_read.json', 'titles/tdu/new.json', 'titles/tdu/pipeline.json', 'titles/tdu/progress.json',
             'titles/tdu/sub/modules.json', 'tools/push_data.py']
    assert pd.not_data(data + built) == built


def test_tests_for_names():
    assert pd.tests_for(['db/xdk_seed.json', 'titles/tdu/modules.json', 'docs/d3d_names.json']) == pd.TESTS
    d3d, crt = pd.NAME_TESTS['d3d_names.json'], pd.NAME_TESTS['crt_names.json']
    assert pd.tests_for(['db/xdk_seed.json', 'titles/tdu/d3d_names.json']) == pd.TESTS + d3d
    assert pd.tests_for(['titles/tdu/crt_names.json']) == pd.TESTS + crt
    assert pd.tests_for(['titles/tdu/crt_names.json', 'titles/gta4/d3d_names.json']) == pd.TESTS + d3d + crt
    assert all((pd.ROOT / 'tools' / t).exists() for t in pd.TESTS + d3d + crt)


def test_a_failing_test_stops():
    with scratch() as tmp:
        name = Path(tmp).name + '/fails.py'
        (Path(tmp) / 'fails.py').write_text('import sys; sys.exit("a wrong name")')
        said = conflict(pd.run_tools, [name])
        assert 'fails.py fails' in said and 'a wrong name' in said


def test_commits_to_push():
    with scratch() as tmp:
        r = Repository(tmp)
        base = r.commit('base', {SEED: seed(fn('a'))})
        r.publish()
        first, second = r.commit('1', {'docs/a.md': '1'}), r.commit('2', {'titles/tdu/modules.json': '{}'})
        assert pd.commits_to_push(r.root) == [first, second]
        r.commit('3', {'titles/tdu/d3d_layout.json': '{}'})
        assert 'titles/tdu/d3d_layout.json' in conflict(pd.commits_to_push, r.root)
        r.git('checkout', '-q', '--detach', base)
        r.commit('side', {'docs/b.md': '1'})
        r.git('merge', '-q', '--no-edit', second)
        assert 'merge commits' in conflict(pd.commits_to_push, r.root)


def test_push():
    def tool(code):
        return [sys.executable, '-I', '-c', 'import subprocess, sys\ngit = lambda *a: subprocess.check_call(["git", *a])\n' + code]
    with scratch() as tmp:
        r = Repository(tmp)
        base = r.commit('base', {'docs/a.md': '1'})
        r.publish()
        mine = r.commit('mine', {'docs/a.md': '2'})
        said = conflict(pd.push, base, root=r.root, tool=tool('sys.exit("push: 1 file(s) went from LF to CRLF")'))
        assert 'main has not moved' in said and 'went from LF to CRLF' in said
        assert r.git('rev-parse', 'HEAD') == mine
        push = 'git("push", "-q", "origin", "HEAD:main")\n'
        assert pd.push(base, root=r.root, tool=tool(push)) == 'done'
        r.commit('next', {'docs/a.md': '3'})
        moved = 'git("push", "-q", "origin", "HEAD:main")\nsys.exit("refused")'
        assert pd.push(mine, root=r.root, tool=tool(moved)) == 'moved'
        rebased = 'git("commit", "-q", "--amend", "-m", "rebased")\n'
        assert pd.push(mine, root=r.root, tool=tool(rebased)) == 'pushed'


def test_lock():
    with scratch() as tmp:
        path = Path(tmp) / 'lock'
        with pd.Lock(path):
            held = json.loads(path.read_text())
            assert held['pid'] == os.getpid() and held['started'] == pd.process_start(os.getpid())
            os.utime(str(path), (1, 1))
            assert f'process {os.getpid()} has' in conflict(pd.Lock(path, wait=0).__enter__), 'an old lock still held'
        assert not path.exists()
        ended = subprocess.Popen([sys.executable, '-c', ''])
        ended.wait()
        assert pd.process_start(ended.pid) is None
        for left in (json.dumps({'pid': ended.pid, 'started': '1', 'token': 'x'}), '',
                     json.dumps({'pid': os.getpid(), 'started': '1', 'token': 'x'})):
            path.write_text(left)
            with pd.Lock(path, wait=0) as lock:
                assert lock.owner()['token'] == lock.token, 'left by a process that ended'
        with pd.Lock(path):
            path.write_text(json.dumps({'pid': 1, 'started': '1', 'token': 'other'}))
        assert path.exists(), "another session's lock is not removed"


def test_repository_files():
    for path in pd.ENTRIES:
        text = (pd.ROOT / path).read_text(encoding='utf-8')
        assert pd.merge_entries(text, text, text, path) == text, path
    assert all((pd.ROOT / p).exists() for p in pd.GENERATED)


def main():
    tests = [f for name, f in sorted(globals().items()) if name.startswith('test_')]
    for t in tests:
        t()
    print(f'push_data: {len(tests)} tests passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
