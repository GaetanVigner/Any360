#!/usr/bin/env python3
"""XAPI's fiber functions in a title's generated code, and their Any360 bindings (any360/host/guest_fibers.h).

Finds, by the instructions every XDK build of them has (not by address), the title's SwitchToFiber (and its variant:
which VMX registers it saves), DeleteFiber, ConvertFiberToThread, and for the report CreateFiber (with its start
thunk) and ConvertThreadToFiber. The imports they call (KeSetCurrentStackPointers, MmCreateKernelStack,
MmDeleteKernelStack) come from the title's function table (<generated>/*_init.cpp). Writes a C++ file of bindings:

  ANY360_XDK_BIND_WITH(<SwitchToFiber>, XapiSwitchToFiber, &::any360::sys::kXapiFiberVmx64)
  ANY360_XDK_BIND(<DeleteFiber>, XapiDeleteFiber)
  ANY360_XDK_BIND(<ConvertFiberToThread>, XapiConvertFiberToThread)

A title with no SwitchToFiber gets a file with no binding. A title whose SwitchToFiber is found but not its
DeleteFiber or ConvertFiberToThread, or with two candidates for one, stops the tool: a binding is never guessed.

  python -I tools/xapi_fibers.py --generated <title's generated folder> --out <file.cpp> [--json <file.json>]

CMake: any360_bind_xapi_fibers(<target> <generated folder>) (layer/host/rexglue/CMakeLists.txt) runs it at build time.
Standard library only, Python 3.8.
"""
import argparse
import json
import re
import sys
from pathlib import Path

DEFINE = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\((?:__imp__)?sub_([0-9A-F]{8})\)')
ASM = re.compile(r'^\s*// ([a-z].*?)\s*$')
IMPORT = re.compile(r'\{\s*0x([0-9A-Fa-f]{8}),\s*__imp__(\w+)\s*\}')
BRANCH = re.compile(r'^b 0x([0-9a-f]{8})$')
CALL = re.compile(r'^bl 0x([0-9a-f]{8})$')
LIS = re.compile(r'^lis (r\d+),(-?\d+)$')
ADDI = re.compile(r'^addi (r\d+),(r\d+),(-?\d+)$')

SWITCH_PROLOGUE = ['lwz r4,256(r13)', 'lwz r5,356(r4)', 'mfcr r6', 'mflr r7', 'std r1,48(r5)']
SWITCH_EPILOGUE = ['stw r3,356(r4)', 'lwz r5,4(r3)', 'lwz r6,8(r3)', 'lwz r7,12(r3)', 'ld r3,48(r3)']
VARIANTS = {'none': 'kXapiFiber', 'vmx14': 'kXapiFiberVmx14', 'vmx64': 'kXapiFiberVmx64'}
# Words of a function's text that make it worth parsing.
KEYS = ('356(r', '2640')


class Unrecognised(Exception):
    pass


def functions(generated):
    """(address, [instruction text]) of each function of the generated sources that mentions a key word."""
    for path in sorted(Path(generated).glob('*.cpp')):
        if path.name.endswith(('_init.cpp', '_register.cpp')):
            continue
        address, body = None, []
        with open(path, encoding='utf-8', errors='replace') as f:
            for line in f:
                m = DEFINE.match(line)
                if m:
                    if address is not None and any(k in ''.join(body) for k in KEYS):
                        yield address, body
                    address, body = int(m.group(1), 16), []
                    continue
                if address is None:
                    continue
                a = ASM.match(line)
                if a:
                    body.append(a.group(1))
        if address is not None and any(k in ''.join(body) for k in KEYS):
            yield address, body


def imports(generated):
    names = {}
    for path in Path(generated).glob('*_init.cpp'):
        for m in IMPORT.finditer(path.read_text(encoding='utf-8', errors='replace')):
            names[m.group(2)] = int(m.group(1), 16)
    return names


def calls(body, address):
    target = '0x%08x' % address
    return any(i == 'bl ' + target or i == 'b ' + target for i in body)


def switch_variant(body, set_stack_pointers):
    if body[:len(SWITCH_PROLOGUE)] != SWITCH_PROLOGUE:
        return None
    if body[-1 - len(SWITCH_EPILOGUE):-1] != SWITCH_EPILOGUE:
        return None
    m = BRANCH.match(body[-1])
    if not m or int(m.group(1), 16) != set_stack_pointers:
        return None
    vmx = [i for i in body if i.startswith(('stvx', 'stvlx', 'stvrx'))]
    if not vmx:
        return 'none'
    regs = sorted({int(re.search(r' v(\d+),', i).group(1)) for i in vmx})
    if regs == list(range(14, 32)):
        return 'vmx14'
    if regs == list(range(64, 128)):
        return 'vmx64'
    raise Unrecognised('SwitchToFiber saves VMX registers %s: no layout for them' % regs)


def start_thunk(body):
    """The constant CreateFiber stores in the lr slot (lis/addi into the register of `stw rX,28(r31)`)."""
    regs = {}
    for i in body:
        m = LIS.match(i)
        if m:
            regs[m.group(1)] = (int(m.group(2)) << 16) & 0xFFFFFFFF
            continue
        m = ADDI.match(i)
        if m and m.group(2) in regs:
            regs[m.group(1)] = (regs[m.group(2)] + int(m.group(3))) & 0xFFFFFFFF
            continue
        m = re.match(r'^stw (r\d+),28\(r31\)$', i)
        if m and m.group(1) in regs:
            return regs[m.group(1)]
    return None


def recognise(generated):
    names = imports(generated)
    ksp = names.get('KeSetCurrentStackPointers')
    create_stack, delete_stack = names.get('MmCreateKernelStack'), names.get('MmDeleteKernelStack')
    found = {'SwitchToFiber': [], 'DeleteFiber': [], 'ConvertFiberToThread': [], 'CreateFiber': [],
             'ConvertThreadToFiber': []}
    variant = None
    thunk = None
    for address, body in functions(generated):
        if not body:
            continue
        text = set(body)
        if ksp is not None:
            v = switch_variant(body, ksp)
            if v:
                found['SwitchToFiber'].append(address)
                variant = v
                continue
        if (delete_stack is not None and calls(body, delete_stack) and {'lwz r4,12(r31)', 'lwz r3,4(r31)'} <= text
                and any(i.endswith(',356(r11)') and i.startswith('lwz ') for i in body)):
            found['DeleteFiber'].append(address)
        elif {'li r3,1281'} <= text and any(i.startswith('lwz r3,356(') for i in body) and \
                any(i.startswith('stw ') and ',356(' in i for i in body) and len(body) < 40:
            found['ConvertFiberToThread'].append(address)
        elif 'li r3,2640' in text and create_stack is not None and calls(body, create_stack) and \
                any(i.endswith(',288(r31)') and i.startswith('std ') for i in body):
            found['CreateFiber'].append(address)
            thunk = start_thunk(body)
        elif {'li r3,2640', 'li r3,1280'} <= text and any(i.startswith('stw r3,356(') for i in body):
            found['ConvertThreadToFiber'].append(address)
    return found, variant, thunk


def check(found):
    if not found['SwitchToFiber']:
        return False
    for name in ('SwitchToFiber', 'DeleteFiber', 'ConvertFiberToThread'):
        if len(found[name]) != 1:
            raise Unrecognised('%s: %d candidates (%s)' % (name, len(found[name]),
                                                          ', '.join('0x%08X' % a for a in found[name]) or 'none'))
    return True


def render(found, variant, thunk, bound):
    lines = ['// Generated by tools/xapi_fibers.py from the title\'s generated code: XAPI\'s fiber functions bound on',
             '// Any360\'s guest fibers (any360/host/guest_fibers.h). Do not edit.']
    for name in ('CreateFiber', 'ConvertThreadToFiber'):
        if found[name]:
            lines.append('// %s: %s' % (name, ', '.join('0x%08X' % a for a in found[name])))
    if thunk is not None:
        lines.append('// fiber start thunk (CreateFiber\'s lr slot): 0x%08X' % thunk)
    if not bound:
        lines.append('// No SwitchToFiber in this title: nothing bound.')
        return '\n'.join(lines) + '\n'
    lines += ['#include "any360/host/guest_fibers.h"', '#include "any360/host/xdk_natives.h"', '',
              'ANY360_XDK_BIND_WITH(%08X, XapiSwitchToFiber, &::any360::sys::%s)' % (found['SwitchToFiber'][0],
                                                                                 VARIANTS[variant]),
              'ANY360_XDK_BIND(%08X, XapiDeleteFiber)' % found['DeleteFiber'][0],
              'ANY360_XDK_BIND(%08X, XapiConvertFiberToThread)' % found['ConvertFiberToThread'][0]]
    return '\n'.join(lines) + '\n'


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    p.add_argument('--generated', required=True)
    p.add_argument('--out', required=True)
    p.add_argument('--json')
    args = p.parse_args(argv)
    try:
        found, variant, thunk = recognise(args.generated)
        bound = check(found)
    except Unrecognised as e:
        print('xapi_fibers: ' + str(e), file=sys.stderr)
        return 1
    text = render(found, variant, thunk, bound)
    out = Path(args.out)
    if not out.exists() or out.read_text(encoding='utf-8') != text:
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(text, encoding='utf-8')
    if args.json:
        Path(args.json).write_text(json.dumps({'functions': {k: ['0x%08X' % a for a in v] for k, v in found.items()},
                                               'variant': variant,
                                               'start_thunk': None if thunk is None else '0x%08X' % thunk},
                                              indent=1) + '\n', encoding='utf-8')
    print('xapi_fibers: ' + ('; '.join('%s %s' % (k, ','.join('0x%08X' % a for a in v)) for k, v in found.items() if v)
                             or 'no fiber functions') + ('; variant %s' % variant if variant else ''))
    return 0


if __name__ == '__main__':
    sys.exit(main())
