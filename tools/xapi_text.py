#!/usr/bin/env python3
"""XAPI's MultiByteToWideChar in a title's generated code, for the native of any360/xdk/xapi_text.h.

    python -I tools/xapi_text.py <title> [<title> ...]    the bind line of each build found

The function and the UTF-8 converter it calls are each matched by every instruction; the address the converter reads its
data from is the table of trailing bytes the handler takes, and each of its other reads must lie where the native expects
it from there. Standard library only, Python 3.8.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import xdk_crt  # noqa: E402

# The digest of each function with its addresses and data offsets left out.
FUNCTION = 'd254abb995c0f34b704c0306c33a97c89ee279c9a80febcd23034f021061ef40'
CONVERTER = 'caa45bdb33bfb8e3b5a8a90a408b7a7e5bd3085c5078f4a1a2899e2e59607fb5'
# In every build of the function: only the files that hold it are read for one.
MARK = b'// cmplwi cr6,r3,65001'
# The converter's loads from its data, as offsets from the table of trailing bytes (detail::kUtf8... of xapi_text.h).
READS = (-56, -52, -48, -44, -40, -36, -32, -28)
OFFSETS = -24

LIS = re.compile(r'^lis (r\d+),(-?\d+)$')
ADDI = re.compile(r'^addi (r\d+),(r\d+),(-?\d+)$')
LOAD = re.compile(r'^lwz (r\d+),(-?\d+)\((r\d+)\)$')


def shape(address, body):
    """The digest of a function's instructions, its data's offsets left out, and what it reads: (digest, the addresses
    its addi make from a lis, the addresses its lwz read from a lis)."""
    high, made, read, lines = {}, [], [], []
    for i, line in enumerate(xdk_crt.normalize(address, body)):
        ins = body[i][0]
        m = LIS.match(ins)
        if m:
            high[m.group(1)] = (int(m.group(2)) << 16) & 0xFFFFFFFF
        m = ADDI.match(ins)
        if m and m.group(2) in high:
            made.append((high[m.group(2)] + int(m.group(3))) & 0xFFFFFFFF)
        m = LOAD.match(ins)
        if m and m.group(3) in high:
            read.append((high[m.group(3)] + int(m.group(2))) & 0xFFFFFFFF)
            line = 'lwz %s,#(%s)' % (m.group(1), m.group(3))
        lines.append(line)
    return xdk_crt.digest(lines), made, read


def table_of(made, read):
    """The table of trailing bytes of a converter that reads what the native reads, else None."""
    if len(made) != 2:
        return None
    offsets, table = sorted(made)
    if offsets != table + OFFSETS or sorted(read) != [table + r for r in READS]:
        return None
    return table


def find(generated):
    """[(function's address, converter's address, table)] of a generated folder."""
    found = [(a, body) for a, body in xdk_crt.functions(generated, MARK) if shape(a, body)[0] == FUNCTION]
    functions = dict(xdk_crt.functions(generated)) if found else {}
    out = []
    for address, body in sorted(found):
        for ins, _ in body:
            call = re.match(r'^bl 0x([0-9a-f]{8})$', ins)
            if not call or int(call.group(1), 16) not in functions:
                continue
            target = int(call.group(1), 16)
            digest, made, read = shape(target, functions[target])
            table = table_of(made, read) if digest == CONVERTER else None
            if table is not None:
                out.append((address, target, table))
    return out


def main():
    from d3d_texture_models import folders
    args = sys.argv[1:]
    if not args:
        sys.exit(__doc__)
    for title in args:
        for generated in folders(title):
            for address, _, table in find(generated):
                print('%s %s ANY360_XDK_BIND_WITH(0x%08X, XapiMultiByteToWideChar, 0x%08X)'
                      % (title, generated.name, address, table))
    return 0


if __name__ == '__main__':
    sys.exit(main())
