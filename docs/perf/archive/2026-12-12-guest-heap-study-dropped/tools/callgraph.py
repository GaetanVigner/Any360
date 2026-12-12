# Call graph of a ReXGlue title from its generated C++ (streamed line by line).
# Usage: python -I callgraph.py <generated dir> <out.tsv>
# out: function \t lines \t callees (sub_ and __imp__ names, comma-separated, in order of first call)
import os
import re
import sys

gen, out = sys.argv[1], sys.argv[2]
DEF = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|PPC_FUNC)\((?:__imp__)?(sub_[0-9A-F]{8}|[A-Za-z_][A-Za-z0-9_]*)\)')
CALL = re.compile(r'\b((?:__imp__)?(?:sub_[0-9A-F]{8}|[A-Z][A-Za-z0-9_]+))\(ctx, base\)')
funcs = 0
with open(out, 'w', encoding='utf-8') as o:
    for name in sorted(os.listdir(gen)):
        if not name.endswith('.cpp'):
            continue
        cur, lines, callees, seen = None, 0, [], set()

        def flush():
            if cur:
                o.write('%s\t%d\t%s\n' % (cur, lines, ','.join(callees)))

        with open(os.path.join(gen, name), encoding='utf-8', errors='replace') as f:
            for line in f:
                m = DEF.match(line)
                if m:
                    flush()
                    funcs += 1
                    cur, lines, callees, seen = m.group(1), 0, [], set()
                    continue
                if cur is None:
                    continue
                lines += 1
                for c in CALL.findall(line):
                    if c not in seen:
                        seen.add(c)
                        callees.append(c)
        flush()
print('functions', funcs)
