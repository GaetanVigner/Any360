#!/usr/bin/env python3
"""XAPI's fiber functions in a title's generated code, and their Any360 bindings (any360/host/guest_fibers.h).

Finds, by the instructions every XDK build of them has (not by address), the title's SwitchToFiber (and its variant:
which VMX registers it saves), DeleteFiber, ConvertFiberToThread, CreateFiber (with its start thunk) and
ConvertThreadToFiber. The imports they call (KeSetCurrentStackPointers, MmCreateKernelStack, MmDeleteKernelStack) and
the register save helpers (__savegprlr_27, __restgprlr_27) come from the title's function table
(<generated>/*_init.cpp). CreateFiber and ConvertThreadToFiber must be one of the shapes read so far, instruction for
instruction (CREATE_FIBER, CONVERT_THREAD: branch targets as instruction indexes, calls and the constants of the tag
and the start thunk left out); what they call is read from them (the allocator, its free, the last error's setter,
the memset of the 80 bytes, which must be the C runtime's, MEMSET). Writes a C++ file of bindings:

  ANY360_XDK_BIND_WITH(<SwitchToFiber>, XapiSwitchToFiber, &::any360::sys::kXapiFiberVmx64)
  ANY360_XDK_BIND(<DeleteFiber>, XapiDeleteFiber)
  ANY360_XDK_BIND(<ConvertFiberToThread>, XapiConvertFiberToThread)
  ANY360_XDK_BIND_WITH(<CreateFiber>, XapiCreateFiber, &kXapiFiberBuild)
  ANY360_XDK_BIND_WITH(<ConvertThreadToFiber>, XapiConvertThreadToFiber, &kXapiFiberBuild)

with kXapiFiberBuild (any360/host/xdk_natives.h's XapiFiberBuild) naming the title's functions they call.

A title with no SwitchToFiber gets a file with no binding. A title whose SwitchToFiber is found but not its
DeleteFiber or ConvertFiberToThread, or with two candidates for one, stops the tool: a binding is never guessed. The
same for CreateFiber and ConvertThreadToFiber when one is found without the other, either has two candidates, a shape
not read yet, or the two disagree on what they call; a title with neither binds the other three.

  python -I tools/xapi_fibers.py --generated <title's generated folder> --out <file.cpp> [--json <file.json>]
      [--sources <list file> --source-dir <dir>]   the title's own sources (tools/xdk_crt.py, bound_in): a function they
                                 bind is left to them, said on a line of the output and in the file

CMake: any360_bind_xapi_fibers(<target> <generated folder>) (layer/host/rexglue/CMakeLists.txt) runs it at build time.
Standard library only, Python 3.8.
"""
import argparse
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import xdk_crt  # noqa: E402

DEFINE = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\((?:__imp__)?sub_([0-9A-F]{8})\)')
# Any function's definition, a guest function's or a register save helper's (__savevmx_98...): it ends the one before.
ANY_DEFINE = re.compile(r'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\(')
ASM = re.compile(r'^\s*// ([a-z].*?)\s*$')
IMPORT = re.compile(r'\{\s*0x([0-9A-Fa-f]{8}),\s*__imp__(\w+)\s*\}')
HELPER = re.compile(r'\{\s*0x([0-9A-Fa-f]{8}),\s*(__(?:save|rest)gprlr_\d+)\s*\}')
HEX = re.compile(r'0x([0-9a-f]{8})')
BRANCH = re.compile(r'^b 0x([0-9a-f]{8})$')
CALL = re.compile(r'^bl 0x([0-9a-f]{8})$')
LIS = re.compile(r'^lis (r\d+),(-?\d+)$')
ADDI = re.compile(r'^addi (r\d+),(r\d+),(-?\d+)$')

SWITCH_PROLOGUE = ['lwz r4,256(r13)', 'lwz r5,356(r4)', 'mfcr r6', 'mflr r7', 'std r1,48(r5)']
SWITCH_EPILOGUE = ['stw r3,356(r4)', 'lwz r5,4(r3)', 'lwz r6,8(r3)', 'lwz r7,12(r3)', 'ld r3,48(r3)']
VARIANTS = {'none': 'kXapiFiber', 'vmx14': 'kXapiFiberVmx14', 'vmx64': 'kXapiFiberVmx64'}
# Words of a function's text that make it worth parsing (the last one: the C runtime's memset).
KEYS = ('356(r', '2640', 'rlwimi r4,r4,16,0,15')

# CreateFiber and ConvertThreadToFiber as normalize() writes them. CreateFiber's calls, in order: __savegprlr_27, the
# allocator, the last error's setter, MmCreateKernelStack, the allocator's free, memset, and its tail __restgprlr_27.
CREATE_HEAD = ['mflr r12', 'bl X', 'stwu r1,-128(r1)', 'mr r30,r3', 'mr r28,r4', 'lis r4,K', 'li r3,2640', 'mr r27,r5',
               'bl X', 'mr. r31,r3', 'bne @15', 'li r3,8', 'bl X', 'li r3,0', 'b @53', 'cmplwi cr6,r30,0',
               'bne cr6,@21', 'lwz r11,256(r13)', 'lwz r11,132(r11)', 'lwz r29,28(r11)', 'b @23', 'addi r11,r30,4095',
               'rlwinm r29,r11,0,0,19', 'cmplwi cr6,r29,16384', 'bge cr6,@26', 'li r29,16384', 'li r4,0', 'mr r3,r29',
               'bl X', 'cmplwi r3,0', 'bne @35', 'lis r4,K', 'mr r3,r31', 'bl X', 'b @11']
CREATE_FIBER = [
    CREATE_HEAD + ['subf r11,r29,r3', 'stw r3,4(r31)', 'addi r30,r3,-80', 'stw r3,8(r31)', 'li r5,80',
                   'stw r27,0(r31)', 'li r4,0', 'mr r3,r30', 'stw r11,12(r31)', 'bl X', 'lis r11,K',
                   'clrldi r10,r30,32', 'clrldi r9,r28,32', 'addi r11,r11,K', 'mr r3,r31', 'std r10,48(r31)',
                   'std r9,288(r31)', 'stw r11,28(r31)', 'addi r1,r1,128', 'b X'],
    CREATE_HEAD + ['addi r30,r3,-80', 'stw r3,4(r31)', 'subf r11,r29,r3', 'stw r3,8(r31)', 'li r5,80',
                   'stw r27,0(r31)', 'li r4,0', 'stw r11,12(r31)', 'mr r3,r30', 'bl X', 'lis r11,K',
                   'clrldi r10,r30,32', 'clrldi r9,r28,32', 'addi r11,r11,K', 'std r10,48(r31)', 'std r9,288(r31)',
                   'mr r3,r31', 'stw r11,28(r31)', 'addi r1,r1,128', 'b X'],
]
# ConvertThreadToFiber's calls: the last error's setter, the allocator.
CONVERT_THREAD = ['mflr r12', 'stw r12,-8(r1)', 'std r30,-24(r1)', 'std r31,-16(r1)', 'stwu r1,-112(r1)',
                  'lwz r31,256(r13)', 'mr r30,r3', 'lwz r11,356(r31)', 'cmplwi cr6,r11,0', 'beq cr6,@14',
                  'li r3,1280', 'bl X', 'li r3,0', 'b @29', 'lis r4,K', 'li r3,2640', 'bl X', 'cmplwi r3,0',
                  'bne @21', 'li r3,8', 'b @11', 'stw r30,0(r3)', 'lwz r11,208(r31)', 'stw r11,4(r3)',
                  'lwz r11,92(r31)', 'stw r11,8(r3)', 'lwz r11,96(r31)', 'stw r11,12(r3)', 'stw r3,356(r31)',
                  'addi r1,r1,112', 'lwz r12,-8(r1)', 'mtlr r12', 'ld r30,-24(r1)', 'ld r31,-16(r1)', 'blr']
# The C runtime's memset up to its first return (a leaf: it writes nothing but the destination).
MEMSET = ['addi r0,r5,1', 'mtctr r0', 'ori r6,r3,0', 'b @7', 'addi r5,r5,-1', 'stb r4,0(r6)', 'addi r6,r6,1',
          'andi. r0,r6,3', 'bdnzf eq,@4', 'rlwimi r4,r4,8,16,23', 'rlwinm. r0,r5,28,4,31', 'rlwimi r4,r4,16,0,15',
          'beq+ @20', 'mtctr r0', 'stw r4,0(r6)', 'stw r4,4(r6)', 'stw r4,8(r6)', 'stw r4,12(r6)', 'addi r6,r6,16',
          'bdnz+ @14', 'rlwinm. r0,r5,30,30,31', 'beq- @31', 'mtctr r0', 'stw r4,0(r6)', 'addi r6,r6,4', 'bdz- @31',
          'stw r4,0(r6)', 'addi r6,r6,4', 'bdz- @31', 'stw r4,0(r6)', 'addi r6,r6,4', 'andi. r0,r5,3', 'mtctr r0',
          'beqlr+', 'stb r4,0(r6)', 'bdzlr-', 'stb r4,1(r6)', 'bdzlr-', 'stb r4,2(r6)', 'blr']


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
                if ANY_DEFINE.match(line):
                    if address is not None and any(k in ''.join(body) for k in KEYS):
                        yield address, body
                    m = DEFINE.match(line)
                    address, body = int(m.group(1), 16) if m else None, []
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


def helpers(generated):
    names = {}
    for path in Path(generated).glob('*_init.cpp'):
        for m in HELPER.finditer(path.read_text(encoding='utf-8', errors='replace')):
            names[m.group(2)] = int(m.group(1), 16)
    return names


def normalize(address, body):
    """The instructions with branch targets inside the function as @<index>, others as X, and the constants of
    `lis r4`, `lis r11` and `addi r11,r11` as K."""
    end = address + 4 * len(body)

    def target(m):
        t = int(m.group(1), 16)
        return '@%d' % ((t - address) // 4) if address <= t < end else 'X'
    out = []
    for i in body:
        i = HEX.sub(target, i)
        i = re.sub(r'^lis (r4|r11),-?\d+$', r'lis \1,K', i)
        out.append(re.sub(r'^addi r11,r11,-?\d+$', 'addi r11,r11,K', i))
    return out


def targets(body, mnemonic):
    """The absolute targets of `<mnemonic> 0x...` in order."""
    return [int(m.group(1), 16) for m in (re.match(r'^%s 0x([0-9a-f]{8})$' % mnemonic, i) for i in body) if m]


def constant(body, instruction):
    """The 32-bit values `lis <register>,N` loads, in order."""
    return [(int(i.split(',')[1]) << 16) & 0xFFFFFFFF for i in body if i.startswith(instruction + ',')]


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
    bodies, memsets = {}, set()
    for address, body in functions(generated):
        if not body:
            continue
        if normalize(address, body[:len(MEMSET)]) == MEMSET:
            memsets.add(address)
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
            bodies[address] = body
            thunk = start_thunk(body)
        elif {'li r3,2640', 'li r3,1280'} <= text and any(i.startswith('stw r3,356(') for i in body):
            found['ConvertThreadToFiber'].append(address)
            bodies[address] = body
    return found, variant, thunk, creation(found, bodies, memsets, names, helpers(generated), thunk)


def creation(found, bodies, memsets, names, helper_names, thunk):
    """What CreateFiber and ConvertThreadToFiber call (XapiFiberBuild's fields), None for a title with neither."""
    create, convert = found['CreateFiber'], found['ConvertThreadToFiber']
    if not create and not convert:
        return None
    if len(create) != 1 or len(convert) != 1:
        raise Unrecognised('CreateFiber %s, ConvertThreadToFiber %s: one of each expected' % (
            ', '.join('0x%08X' % a for a in create) or 'none', ', '.join('0x%08X' % a for a in convert) or 'none'))
    c, t = create[0], convert[0]
    if normalize(c, bodies[c]) not in CREATE_FIBER:
        raise Unrecognised('CreateFiber 0x%08X: a shape not read yet' % c)
    if normalize(t, bodies[t]) != CONVERT_THREAD:
        raise Unrecognised('ConvertThreadToFiber 0x%08X: a shape not read yet' % t)
    save, alloc, set_last_error, create_stack, free, memset = targets(bodies[c], 'bl')
    rest = targets(bodies[c], 'b')[-1]
    convert_error, convert_alloc = targets(bodies[t], 'bl')
    tags = constant(bodies[c], 'lis r4') + constant(bodies[t], 'lis r4')
    checks = [(save == helper_names.get('__savegprlr_27'), 'its register save is not __savegprlr_27'),
              (rest == helper_names.get('__restgprlr_27'), 'its register restore is not __restgprlr_27'),
              (create_stack == names.get('MmCreateKernelStack'), 'its kernel stack call is not MmCreateKernelStack'),
              (names.get('MmDeleteKernelStack') is not None, 'the title does not import MmDeleteKernelStack'),
              (memset in memsets, 'its 80-byte fill 0x%08X is not the C runtime\'s memset' % memset),
              (alloc == convert_alloc, 'the two call different allocators'),
              (set_last_error == convert_error, 'the two call different last error setters'),
              (len(set(tags)) == 1, 'the allocator tags differ'),
              (thunk is not None, 'no start thunk')]
    for ok, what in checks:
        if not ok:
            raise Unrecognised('CreateFiber 0x%08X: %s' % (c, what))
    return {'create_fiber': c, 'convert_thread': t, 'alloc': alloc, 'free': free, 'set_last_error': set_last_error,
            'create_stack': 'MmCreateKernelStack', 'delete_stack': 'MmDeleteKernelStack', 'tag': tags[0],
            'start_thunk': thunk, 'memset': memset}


def check(found):
    if not found['SwitchToFiber']:
        return False
    for name in ('SwitchToFiber', 'DeleteFiber', 'ConvertFiberToThread'):
        if len(found[name]) != 1:
            raise Unrecognised('%s: %d candidates (%s)' % (name, len(found[name]),
                                                          ', '.join('0x%08X' % a for a in found[name]) or 'none'))
    return True


def render(found, variant, thunk, bound, build=None, left=()):
    """The file of bindings; the functions at `left` are the title's own."""
    def bind(name, handler, value=None):
        address = found[name][0]
        if address in left:
            return '// %s 0x%08X: left to the title, whose own sources bind it.' % (name, address)
        if value is None:
            return 'ANY360_XDK_BIND(%08X, %s)' % (address, handler)
        return 'ANY360_XDK_BIND_WITH(%08X, %s, &%s)' % (address, handler, value)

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
              bind('SwitchToFiber', 'XapiSwitchToFiber', '::any360::sys::' + VARIANTS[variant]),
              bind('DeleteFiber', 'XapiDeleteFiber'), bind('ConvertFiberToThread', 'XapiConvertFiberToThread')]
    creation = [bind('CreateFiber', 'XapiCreateFiber', 'kXapiFiberBuild'),
                bind('ConvertThreadToFiber', 'XapiConvertThreadToFiber', 'kXapiFiberBuild')] if build else []
    if build and {build['create_fiber'], build['convert_thread']} <= set(left):
        lines += creation
    elif build:
        b = build
        signature = '(PPCContext& __restrict ctx, uint8_t* base);'
        lines += ['', '// CreateFiber and ConvertThreadToFiber call: the allocator 0x%08X, its free 0x%08X, the last error\'s'
                  % (b['alloc'], b['free']),
                  '// setter 0x%08X, MmCreateKernelStack; memset 0x%08X fills the new stack\'s 80 bytes.'
                  % (b['set_last_error'], b['memset'])]
        lines += ['extern "C" void sub_%08X%s' % (b[k], signature) for k in ('alloc', 'free', 'set_last_error')]
        lines += ['extern "C" void __imp__%s%s' % (b[k], signature) for k in ('create_stack', 'delete_stack')]
        lines += ['namespace {',
                  'const ::any360::host::rexglue::xdk::XapiFiberBuild kXapiFiberBuild{',
                  '    &sub_%08X, &sub_%08X, &sub_%08X, &__imp__%s, &__imp__%s,' % (
                      b['alloc'], b['free'], b['set_last_error'], b['create_stack'], b['delete_stack']),
                  '    0x%08Xu, 0x%08Xu, 0x%08Xu, 0x%08Xu};' % (b['tag'], b['start_thunk'], b['create_fiber'],
                                                               b['convert_thread']),
                  '}  // namespace'] + creation
    return '\n'.join(lines) + '\n'


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    p.add_argument('--generated', required=True)
    p.add_argument('--out', required=True)
    p.add_argument('--json')
    xdk_crt.source_options(p)
    args = p.parse_args(argv)
    try:
        found, variant, thunk, build = recognise(args.generated)
        bound = check(found)
    except Unrecognised as e:
        print('xapi_fibers: ' + str(e), file=sys.stderr)
        return 1
    left = xdk_crt.left_to_title('xapi_fibers', [(k, a) for k, v in found.items() for a in v] if bound else [], args)
    text = render(found, variant, thunk, bound, build, left)
    out = Path(args.out)
    if not out.exists() or out.read_text(encoding='utf-8') != text:
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_text(text, encoding='utf-8')
    if args.json:
        Path(args.json).write_text(json.dumps({'functions': {k: ['0x%08X' % a for a in v] for k, v in found.items()},
                                               'variant': variant,
                                               'start_thunk': None if thunk is None else '0x%08X' % thunk,
                                               'build': None if not build else {
                                                   k: v if isinstance(v, str) else '0x%08X' % v
                                                   for k, v in build.items()}},
                                              indent=1) + '\n', encoding='utf-8')
    print('xapi_fibers: ' + ('; '.join('%s %s' % (k, ','.join('0x%08X' % a for a in v)) for k, v in found.items() if v)
                             or 'no fiber functions') + ('; variant %s' % variant if variant else ''))
    return 0


if __name__ == '__main__':
    sys.exit(main())
