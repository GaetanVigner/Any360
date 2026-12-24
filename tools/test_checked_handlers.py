#!/usr/bin/env python3
"""Every CRT handler that runs without any360_xdk_unchecked names its in-game verify.

A handler of layer/host/rexglue/include/any360/host/xdk_natives.h written ANY360_XDK_CRT_HANDLER(Name, ..., true)
or ANY360_XDK_CRT_BUILD_HANDLER(Name, ..., true)
runs natively by default; docs/coverage/verified_handlers.json must hold at least one run of it: title, version,
commit, its calls (more than 0), 0 different and the run's log.

    python -I tools/test_checked_handlers.py
"""
import json
import pathlib
import re
import sys
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
NATIVES_H = ROOT / 'layer' / 'host' / 'rexglue' / 'include' / 'any360' / 'host' / 'xdk_natives.h'
RECORDS = ROOT / 'docs' / 'coverage' / 'verified_handlers.json'
FIELDS = ('handler', 'function', 'title', 'version', 'commit', 'calls', 'different', 'log')


sys.path.insert(0, str(ROOT / 'tools'))
from library_progress import crt_handler_flags as crt_handlers  # noqa: E402


def problems(handlers, records):
    out = []
    runs = {}
    for r in records:
        missing = [f for f in FIELDS if f not in r]
        if missing:
            out.append(f'{r.get("handler", "?")}: a record without {", ".join(missing)}')
            continue
        if r['handler'] not in handlers:
            out.append(f'{r["handler"]}: a record for a handler xdk_natives.h does not have')
        if not isinstance(r['calls'], int) or r['calls'] <= 0:
            out.append(f'{r["handler"]} ({r["title"]}): no calls')
        if r['different'] != 0:
            out.append(f'{r["handler"]} ({r["title"]}): {r["different"]} different')
        if not re.fullmatch(r'\d+\.\d+\.\d+', str(r['version'])):
            out.append(f'{r["handler"]} ({r["title"]}): version {r["version"]!r}')
        if not r['calls'] or r['different']:
            continue
        runs.setdefault(r['handler'], []).append(r)
    for name, checked in sorted(handlers.items()):
        if checked and name not in runs:
            out.append(f'{name}: checked without a verify in {RECORDS.relative_to(ROOT).as_posix()}')
    return out


class CheckedHandlers(unittest.TestCase):
    def test_forms(self):
        text = ('ANY360_XDK_CRT_HANDLER(CrtA, kA, crt::A, true)\n'
                'ANY360_XDK_CRT_HANDLER(CrtB, kB, crt::B, false)\n'
                'ANY360_XDK_CRT_HANDLER(CrtC, kC, crt::C, true)\n'
                'ANY360_XDK_CRT_BUILD_HANDLER(CrtD, kD, x::DBuild, crt::D(ctx, *build), true)\n'
                'ANY360_XDK_CRT_BUILD_HANDLER(CrtE, kE, x::EBuild, crt::E(ctx, *build),\n'
                '                             false)\n')
        handlers = crt_handlers(text)
        self.assertEqual(handlers, {'CrtA': True, 'CrtB': False, 'CrtC': True, 'CrtD': True, 'CrtE': False})
        handlers.pop('CrtD')
        good = {'handler': 'CrtA', 'function': 'a', 'title': 't', 'version': '0.1.1', 'commit': 'abc', 'calls': 5,
                'different': 0, 'log': 'x.log'}
        self.assertEqual(problems(handlers, [good, dict(good, handler='CrtC')]), [])
        self.assertEqual(problems(handlers, [good]), ['CrtC: checked without a verify in docs/coverage/verified_handlers.json'])
        found = problems(handlers, [good, dict(good, handler='CrtC', different=2)])
        self.assertIn('CrtC (t): 2 different', found)
        self.assertIn('CrtC: checked without a verify in docs/coverage/verified_handlers.json', found)
        self.assertTrue(problems(handlers, [good, dict(good, handler='CrtC', calls=0)]))
        self.assertTrue(problems(handlers, [good, {k: v for k, v in dict(good, handler='CrtC').items() if k != 'log'}]))
        self.assertEqual(problems(handlers, [good, dict(good, handler='CrtC'), dict(good, handler='CrtB')]), [])
        self.assertTrue(problems(handlers, [good, dict(good, handler='CrtC'), dict(good, handler='CrtZ')]))

    def test_repository(self):
        handlers = crt_handlers(NATIVES_H.read_text(encoding='utf-8'))
        self.assertTrue(any(handlers.values()))
        records = json.loads(RECORDS.read_text(encoding='utf-8'))['handlers']
        self.assertEqual(problems(handlers, records), [])


if __name__ == '__main__':
    sys.exit(0 if unittest.main(exit=False).result.wasSuccessful() else 1)
