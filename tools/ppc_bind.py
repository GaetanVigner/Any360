#!/usr/bin/env python3
"""A title's bind list as C++: the functions of a list (one hex address a line, `#` comments) translated by
tools/ppc_translate.py on the title's context, each one bound in place of the title's recompiled function: the
generated `extern "C" sub_<address>(PPCContext&, uint8_t*)` overrides the title's weak symbol (the one its direct
calls and its function table reach), and runs the translation on the title's memory. A call from a listed function to
a function outside the list goes to the title's own `sub_<address>`, so natives and bindings already in place keep
running; a call to a listed function stays inside the translations. The runtime hooks expand to the title's runtime
(any360/cpu/rexglue_bind.h); a global lock section that holds only a reservation runs without the lock, as the
translator writes it (the console's interrupts-off excludes no other core; the title's recompiled code takes the lock).
A listed function whose own code does not translate is left out and named on the output. The title's function table
(docs/data/functions-<title>.json, made by tools/inventory.py) gives the functions' starts; without it the tool
stops.

  python -I tools/ppc_bind.py --title <title> --list <addresses.txt> --pch <title's generated pch header> --out <dir>

Writes <dir>/any360_cpu_bound.h (the translations) and <dir>/any360_cpu_bind.cpp (the overrides).
"""
import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import ppc_translate  # noqa: E402

NAMESPACE = 'any360::cpu::bound'
EXTERNAL = re.compile(r'ANY360_CPU_CALL_EXTERNAL\(ctx, base, ([0-9A-F]{8})\)')


def read_list(path):
    addresses = []
    for line in Path(path).read_text(encoding='utf-8').splitlines():
        line = line.split('#', 1)[0].strip()
        if line:
            addresses.append(int(line, 16))
    return addresses


def bind(image, sizes, libraries, listed):
    """The translations of the listed functions that translate, as (address, body), and the ones left out with
    their reason."""
    bound = set(listed)
    left_out = {}
    while True:
        done, order = set(), []
        failed = {}
        for address in sorted(bound):
            try:
                ppc_translate.translate_tree(image, sizes, address, done, order, False, libraries, bound)
            except ppc_translate.Unsupported as reason:
                failed[address] = str(reason)
        if not failed:
            return order, left_out
        left_out.update(failed)
        bound -= set(failed)


def choose_byte_count(pipeline, image):
    """XER's byte count is dropped only for a title whose pipeline.json says its module list is complete, with every
    listed image there to be read."""
    listed = pipeline.get('code_modules', {})
    images = [Path(m['image']) if m.get('image') else None for m in listed.get('modules', [])]
    complete = listed.get('complete') is True and bool(images) and all(i and i.is_file() for i in images)
    ppc_translate.choose_byte_count(argparse.Namespace(whole_title=complete, module=images if complete else []), image)


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    parser.add_argument('--title', required=True)
    parser.add_argument('--list', type=Path, required=True)
    parser.add_argument('--pch', required=True)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()

    pipeline = json.loads((ROOT / 'titles' / args.title / 'pipeline.json').read_text(encoding='utf-8'))
    image = Path(pipeline['image']).read_bytes()
    libraries = ppc_translate.import_libraries(pipeline['xex'])
    functions = ROOT / 'docs' / 'data' / f'functions-{args.title}.json'
    if not functions.exists():
        sys.exit(f'ppc_bind: {functions} is missing: run tools/inventory.py for {args.title} in this checkout '
                 '(docs/data is not kept in the repository)')
    table = json.loads(functions.read_text(encoding='utf-8'))
    sizes = {int(r[0], 16): int(r[1]) for r in table['rows']}
    choose_byte_count(pipeline, image)
    listed = [a for a in read_list(args.list)]
    unknown = [a for a in listed if a not in sizes]
    order, left_out = bind(image, sizes, libraries, [a for a in listed if a in sizes])
    bodies = [(f'sub_{a:08X}', body) for a, body in order]
    externals = sorted({e for _, body in bodies for line in body for e in EXTERNAL.findall(line)})

    args.out.mkdir(parents=True, exist_ok=True)
    text = ppc_translate.header(f'{args.list.name} ({args.title})', f'{len(bodies)} bound functions', NAMESPACE, bodies)
    declarations = ''.join(f'extern "C" void sub_{e}(PPCContext& __restrict ctx, uint8_t* base);\n' for e in externals)
    text = text.replace('namespace ' + NAMESPACE + ' {', declarations + '\nnamespace ' + NAMESPACE + ' {', 1)
    (args.out / 'any360_cpu_bound.h').write_text(text, encoding='utf-8')
    overrides = ''.join(f'extern "C" void sub_{a:08X}(PPCContext& __restrict ctx, uint8_t* base) {{\n'
                        f'  ::{NAMESPACE}::sub_{a:08X}(ctx, ::any360::cpu::TitleMemory(base));\n}}\n' for a, _ in order)
    (args.out / 'any360_cpu_bind.cpp').write_text(f'''// Generated by tools/ppc_bind.py from {args.list.name} ({args.title}): {len(order)} functions bound to their
// translations. Do not edit by hand; run the tool again.
#include "{args.pch}"

#include "any360/cpu/rexglue_bind.h"
#include "any360_cpu_bound.h"

{overrides}''', encoding='utf-8')
    print(f'ppc_bind: {args.title}: {len(order)} of {len(listed)} listed functions bound, {len(externals)} external callees')
    for a, reason in sorted(left_out.items()):
        print(f'ppc_bind: sub_{a:08X} left out: {reason}')
    for a in unknown:
        print(f'ppc_bind: {a:08X} left out: not a function of the title')


if __name__ == '__main__':
    main()
