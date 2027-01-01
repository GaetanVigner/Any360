#!/usr/bin/env python3
"""XAPI's functions over one kernel or xam call (SetEvent, WaitForSingleObject, Sleep...) in a title's generated code, for
the natives of any360/xdk/xapi_kernel.h.

    python -I tools/xapi_kernel.py <title> [<title> ...]            the functions found: address, name
    python -I tools/xapi_kernel.py --learn <title> <address> [...]  the digest of a function

A function is one of these when every instruction is, with the imports it calls by their names and the title's own
functions it calls by theirs (their digests, taken the same way); a function that only branches to another is that one.
SHAPES holds the builds xdk_xapi_kernel_tests runs against the natives, nothing else. Standard library only, Python 3.8.
"""
import hashlib
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))

# The order of the test's kFunctions.
NAMES = ('SetEvent', 'ResetEvent', 'PulseEvent', 'ReleaseSemaphore', 'ReleaseMutex', 'CloseHandle', 'WaitForSingleObject',
         'WaitForSingleObjectEx', 'Sleep', 'SleepEx', 'SwitchToThread', 'GetCurrentThreadId', 'XGetOverlappedExtendedError',
         'XPhysicalFree', 'XCancelOverlapped', 'SetLastNtError', 'CreateEventA', 'XUserGetXUID', 'XUserCheckPrivilege',
         'DebugBreak')
SHAPES = {'7222d06a54563ee0': 'SetEvent',
          '6fb11df841937b4b': 'ResetEvent',
          '43405d457e3a62b2': 'PulseEvent',
          '66e0197e633df3ef': 'ReleaseSemaphore',
          'e220ccd64b2c33b1': 'ReleaseMutex',
          '8f49ec66cd89fce7': 'CloseHandle',
          'f2eeca849b3c0bfa': 'WaitForSingleObject',
          '1fb4e85f925385c0': 'WaitForSingleObjectEx',
          'c2c794075e7ec18b': 'Sleep',
          'c23e86edf5944a48': 'Sleep',
          '75a93a76a4aa1c51': 'SleepEx',
          'c81162172de25a04': 'SleepEx',
          '3aa25cd8d7a79866': 'SwitchToThread',
          'b4d6bfc2611062b0': 'SwitchToThread',
          '6e7899aa6c0d7b01': 'GetCurrentThreadId',
          '1e70546dc9486a83': 'XGetOverlappedExtendedError',
          '8a20a669754c1b34': 'XPhysicalFree',
          'b1627937103246ea': 'XCancelOverlapped',
          '537cdc671ce437fe': 'SetLastNtError',
          '4af1d57a6528e22e': 'CreateEventA',
          '42034b9583d11f37': 'CreateEventA',
          'a80d74d68e58f99d': 'XUserGetXUID',
          '8dd1f2e788f4b93c': 'XUserCheckPrivilege',
          '8b9e5b4bf20f320f': 'DebugBreak'}
LIMIT = 9000  # characters: these functions are at most 47 instructions
MARKS = ('__imp__NtSetEvent(', '__imp__NtClearEvent(', '__imp__NtPulseEvent(', '__imp__NtReleaseSemaphore(',
         '__imp__NtReleaseMutant(', '__imp__NtClose(', '__imp__NtWaitForSingleObjectEx(', '__imp__KeDelayExecutionThread(',
         '__imp__NtYieldExecution(', '__imp__MmFreePhysicalMemory(', '__imp__XMsgCancelIORequest(',
         '__imp__RtlNtStatusToDosError(', '__imp__NtCreateEvent(', '__imp__XamUserGetXUID(', '__imp__XamUserCheckPrivilege(',
         '__imp__DbgBreakPoint(',
         '// lwz r3,332(r11)', '// li r3,996')
CALL = re.compile(r'\b(__imp__\w+|sub_[0-9A-F]{8}|__(?:save|rest)\w+)\(ctx, base\)')
PLACE = re.compile(r'0x([0-9a-f]{8})$')


def instructions(text):
    """[[instruction, what the code after it calls or None]] of a function's generated text."""
    out = []
    for line in text.split('\n'):
        line = line.strip()
        if line.startswith('// '):
            out.append([line[3:].strip(), None])
        elif out and out[-1][1] is None:
            m = CALL.search(line)
            if m:
                out[-1][1] = m.group(1)
    return out


def shape(functions, name, depth=0):
    """The digest of `name` ('XXXXXXXX'), None for a function that is too long, unknown or calls more than 3 deep."""
    text = functions.get(name)
    if text is None or len(text) > LIMIT or depth > 3:
        return None
    body, address, lines = instructions(text), int(name, 16), []
    if len(body) == 1 and body[0][0].startswith('b ') and (body[0][1] or '').startswith('sub_'):
        return shape(functions, body[0][1][4:], depth + 1)
    for i, (ins, call) in enumerate(body):
        if call:
            if call.startswith('sub_'):
                call = shape(functions, call[4:], depth + 1)
                if call is None:
                    return None
            lines.append(ins.split()[0] + ' ' + call)
            continue
        m = PLACE.search(ins)
        if m:
            at = int(m.group(1), 16) - address
            if not 0 <= at < 4 * len(body):
                return None
            ins = ins[:m.start()] + '@%d' % (at // 4 - i)
        lines.append(ins)
    return hashlib.sha256('\n'.join(lines).encode('ascii')).hexdigest()[:16]


def candidates(functions):
    """The functions that can be one: those with a mark, and the short ones that set r4 or r5 to 0 and branch to one."""
    marked = {n for n, t in functions.items() if len(t) <= LIMIT and any(m in t for m in MARKS)}
    out = set(marked)
    for name, text in functions.items():
        if len(text) < 400 and ('// li r4,0' in text or '// li r5,0' in text or text.count('// ') == 1):
            if any(t in marked for t in re.findall(r'\bsub_([0-9A-F]{8})\(ctx, base\)', text)):
                out.add(name)
    return out


def find(functions):
    """[(address, name)] in `functions` ({'XXXXXXXX': generated text})."""
    return sorted((int(n, 16), SHAPES[s]) for n in candidates(functions) for s in [shape(functions, n)] if s in SHAPES)


def main():
    import ppc_model
    from d3d_texture_models import folders
    args = sys.argv[1:]
    learn = args[:1] == ['--learn']
    if not args[learn:]:
        sys.exit(__doc__)
    for title in args[1:2] if learn else args:
        for generated in folders(title):
            functions = ppc_model.functions(str(generated))
            if learn:
                for address in args[2:]:
                    print('%s %s %s' % (title, address, shape(functions, address)))
                continue
            for address, name in find(functions):
                print('%s %s %08X %s' % (title, generated.name, address, name))
    return 0


if __name__ == '__main__':
    sys.exit(main())
