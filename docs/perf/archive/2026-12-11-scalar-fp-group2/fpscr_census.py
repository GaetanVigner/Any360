"""For each title: the functions holding an mffs, their callers, and the instructions after each call (what the
caller does with r3, the FPSCR word, or what it passes in r3/r4 to the setters)."""
import re
import sys
from pathlib import Path

FUNC = re.compile(r"(?:PPC_FUNC_IMPL\(__imp__|DEFINE_REX_FUNC\()(?:sub_)?([0-9A-Fa-f]{8})\)")
COMMENT = re.compile(r'^\s*// (.+)$')

for folder in sys.argv[1:]:
    files = sorted(Path(folder).glob('*.cpp'))
    funcs = {}
    calls = []
    for f in files:
        current, lines = None, f.read_text(encoding='utf-8', errors='replace').splitlines()
        comments = []
        for line in lines:
            m = FUNC.search(line)
            if m:
                current = m.group(1).upper()
                continue
            c = COMMENT.match(line)
            if c and current:
                comments.append((current, c.group(1).strip()))
        for i, (fn, text) in enumerate(comments):
            if text.startswith('mffs'):
                funcs.setdefault(fn, [t for f2, t in comments if f2 == fn])
            b = re.match(r'bl 0x([0-9a-f]{8})', text)
            if b:
                before = [t for f2, t in comments[max(0, i - 4):i] if f2 == fn]
                after = [t for f2, t in comments[i + 1:i + 9] if f2 == fn]
                calls.append((b.group(1).upper(), fn, before, after))
    print(f'=== {Path(folder).parent.parent.name}/{Path(folder).name}: {len(funcs)} functions with mffs')
    for fn, body in funcs.items():
        users = [c for c in calls if c[0] == fn]
        print(f'-- {fn} ({len(users)} callers): ' + '; '.join(body[:14]))
        for _, caller, before, after in users:
            print(f'     from {caller}: before [{"; ".join(before)}] after [{"; ".join(after)}]')
