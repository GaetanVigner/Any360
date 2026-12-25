"""Writes the reference models of a title's D3D runtime functions (its recompiled code, through tools/ppc_model.py) for
host_d3d_limit_bench: one header, every function a row of the rows file names (`ROW(<name>, <address>, ...)`).

Usage: d3d_reference_models.py <title> <rows file> <out folder>
The rows file gives Crackdown's addresses. For another title each row is moved to the title's own function: the one
d3d_title_rows.json beside the rows file gives (the title's setters bound by its port or proposed to it), else the one
of the same name (titles/crackdown/d3d_names.json -> titles/<title>/d3d_names.json); it is named with the title after
Crackdown's name (NAME_SUFFIX). A row the title has no function for is left out. The rows so made go to
<out>/d3d_limit_rows.inc, and the title's D3D layout (titles/<title>/d3d_layout.json through tools/d3d_layout_header.py,
unread fields 0xFFFFFFFF as in the title's binding) to <out>/d3d_title_layout.h.
Nothing of the title is kept in the repository: the headers go to the build folder. It defines
ANY360_D3D_REF(<address>), the model of the function at that address, and for another title than Crackdown
ANY360_D3D_REF_ROWS (the rows file to include), ANY360_D3D_REF_LAYOUT (the layout to set),
ANY360_D3D_REF_IMAGE_BASE (pipeline.json's image_base) and ANY360_D3D_REF_PROVE (d3d_title_rows.json's addresses: the
check fails when the native takes none of their calls, but for its "title_code" ones, ANY360_D3D_REF_TITLE_CODE: those
must be left to the title's code by the binding). ANY360_D3D_REF_SCISSOR_PACKETS is the packets function ApplyScissor
calls: left to the bench in the models that call it (ppc_model.py --external), its own model in <out>/d3d_packets_model.h.
A title of several modules: the one its image is of.

The rows of d3d_call_rows.inc beside the rows file (`CALL_ROW(<name>, <address>, (<case>), <WHOLE or STOPS>)`) go the same
way to <out>/d3d_call_models.h and <out>/d3d_call_rows.inc: a title other than Crackdown has those d3d_title_rows.json's
"calls" give it only. The functions a STOPS row's function calls that themselves call another are not taken along: the
bench's stand-in runs in their place (ppc_model.py --external); one that has a row of its own is taken along, and what it
calls is stood in for. A row whose address is 0000000<n> has no function in Crackdown.
"""
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
ROW = re.compile(r'^(\s*ROW\("[^"]*)(",\s*)([0-9A-F]{8})(,.*)$')
# Another title's rows are named with this after Crackdown's name, so docs/perf/FUNCTIONS.md keeps both.
NAME_SUFFIX = {'fable2': ' (Fable II)', 'sonic06': ' (Sonic 06)', 'tdu': ' (TDU)', 'simpsons': ' (The Simpsons Game)',
               'gta4': ' (GTA IV)', 'forza2': ' (Forza 2)', 'burnoutparadise': ' (Burnout Paradise)',
               'mirrorsedge': " (Mirror's Edge)", 'codbo': ' (Black Ops)', 'svr2009': ' (SvR 2009)',
               'splitsecond': ' (Split/Second)', 'farcry3': ' (Far Cry 3)', 'nfsmw': ' (NFS Most Wanted)'}


def names(title):
    data = json.loads((ROOT / 'titles' / title / 'd3d_names.json').read_text(encoding='utf-8'))
    return {a[2:].upper(): v[0] for a, v in data.items() if a.startswith('0x')}


def module(pipeline):
    """The generated folder of the module the title's image is of (<folder>_image.bin)."""
    generated = pipeline['generated']
    if not isinstance(generated, list):
        return generated
    image = Path(pipeline.get('image', '')).name
    return next((g for g in generated if image == Path(g).name + '_image.bin'), generated[0])


def title_rows(title, text, given=None):
    """The rows moved to the title's functions, `given` ({title address: Crackdown address}) before the names
    (Crackdown's rows as they are)."""
    if title == 'crackdown':
        return text
    reference = names('crackdown')
    own = {}
    for address, name in names(title).items():
        own.setdefault(name, []).append(address)
    moved = {}
    for address, crackdown in sorted((given or {}).items()):
        moved.setdefault(crackdown, []).append(address)
    lines = []
    for line in text.splitlines():
        m = ROW.match(line)
        if not m:
            lines.append(line)
            continue
        found = moved.get(m.group(3)) or own.get(reference.get(m.group(3), ''), [])
        if len(found) == 1 or m.group(3) in moved:
            for i, address in enumerate(found):
                suffix = NAME_SUFFIX.get(title, ' (%s)' % title) + (' %s' % address if i else '')
                lines.append(m.group(1) + suffix + m.group(2) + address + m.group(4))
    return '\n'.join(lines) + '\n'


CALL_ROW = re.compile(r'^(CALL_ROW\("[^"]*)(",\s*)([0-9A-F]{8})(,.*,\s*(WHOLE|STOPS)\))$', re.M)


def call_rows(title, text, given):
    """The CALL_ROW lines of the title: Crackdown's as they are, another title's `given` ({its address: Crackdown's})."""
    lines = []
    for m in CALL_ROW.finditer(text):
        if title == 'crackdown':
            if not m.group(3).startswith('0000000'):
                lines.append(m.group(0))
            continue
        for address in sorted(a for a, crackdown in given.items() if crackdown == m.group(3)):
            lines.append(m.group(1) + NAME_SUFFIX.get(title, ' (%s)' % title) + m.group(2) + address + m.group(4))
    return lines


def targets(name, asm):
    """The functions `asm` (the function `name`, sub_<address>) branches to outside itself."""
    start = int(name[-8:], 16)
    found = {int(m.group(1), 16) for i in asm for m in [re.match(r'bl? 0x([0-9a-fA-F]+)$', i)] if m}
    return {t for t in found if not start <= t < start + 4 * len(asm)}


def stand_ins(bodies, addresses):
    """The callees of the functions at `addresses` that call another function themselves and are not of `addresses`."""
    known = {n[-8:].upper(): (n, a) for n, a in bodies.items()}
    out = set()
    for address in addresses:
        for callee in targets(*known[address]):
            own = known.get('%08X' % callee)
            if own and targets(*own) and '%08X' % callee not in addresses:
                out.add('%08X' % callee)
    return sorted(out)


LEVEL = re.compile(r'^(\s*ROW\("[^"]*",\s*)([0-9A-F]{8})(, \(xs::)TextureLevelBytes(\),.*)$', re.M)


def level_forms(title, text, generated):
    """The D3D_TextureLevelBytes rows with the native of their function's form (tools/d3d_level_bytes.py)."""
    if title == 'crackdown' or not LEVEL.search(text):
        return text
    import d3d_level_bytes
    forms = {'%08X' % address: rows for address, _, _, rows in d3d_level_bytes.found_in(generated)}

    def native(m):
        if not forms.get(m.group(2)):
            sys.exit('%s: sub_%s is of no D3D_TextureLevelBytes form read' % (title, m.group(2)))
        return m.group(1) + m.group(2) + m.group(3) + d3d_level_bytes.NATIVE[forms[m.group(2)]] + m.group(4)
    return LEVEL.sub(native, text)


def scissor_packets(title, text):
    """The packets function the title's ApplyScissor calls, its only call; None without a row for it."""
    import d3d_layout_map
    row = re.search(r'^\s*ROW\("[^"]*",\s*([0-9A-F]{8}), \(xs::ApplyScissor\)', text, re.M)
    if not row:
        return None
    known = {n[-8:].upper(): (n, a) for n, a in d3d_layout_map.raw_bodies(title).items()}
    found = targets(*known[row.group(1)])
    if len(found) != 1:
        sys.exit('%s: %s calls %d functions, not the packets one alone' % (title, row.group(1), len(found)))
    return '%08X' % found.pop()


def check_draw_up(title, rows, generated):
    """Stops when the title's DrawVerticesUP row cannot be run: no form read (tools/d3d_draw_up.py), an end that calls a
    function the bench has no model of, or the reference's own not of the form the native takes without a header."""
    import d3d_draw_up
    row = re.search(r'^\s*CALL_ROW\("[^"]*",\s*([0-9A-F]{8}),\s*\(DrawUp\),', rows, re.M)
    if not row:
        return
    form = d3d_draw_up.read_form(generated, row.group(1))
    if form is None:
        sys.exit('%s: sub_%s is of no DrawVerticesUP form read' % (title, row.group(1)))
    if form.tail and not form.empty:
        sys.exit('%s: sub_%s calls sub_%s at its end, which does something: the bench has no model of it' %
                 (title, row.group(1), form.tail))
    if title == 'crackdown' and form.tail:
        sys.exit('crackdown: sub_%s does not end as D3dDrawUp\'s reference' % row.group(1))


def write_calls(title, rows, given, generated, out):
    import d3d_layout_map
    lines = call_rows(title, rows.read_text(encoding='utf-8'), given)
    found = [CALL_ROW.match(line) for line in lines]
    missing = set(given) - {m.group(3) for m in found}
    if title != 'crackdown' and missing:
        sys.exit('%s: no CALL_ROW for %s' % (title, ', '.join(sorted(missing))))
    (out / 'd3d_call_rows.inc').write_text('\n'.join(lines) + '\n', encoding='utf-8')
    if not found:
        (out / 'd3d_call_models.h').write_text('#pragma once\n', encoding='utf-8')
        return
    stops = {m.group(3) for m in found if m.group(5) == 'STOPS'}
    externals = stand_ins(d3d_layout_map.raw_bodies(title), stops)
    options = [o for a in externals for o in ('--external', a)]
    subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'ppc_model.py'), *options, generated, 'd3d_limit_calls',
                    str(out / 'd3d_call_models.h'), *dict.fromkeys(m.group(3) for m in found)], check=True)


def main():
    title, rows, out = sys.argv[1], Path(sys.argv[2]), Path(sys.argv[3])
    config = next(p for p in (ROOT / 'titles' / title / f for f in ('pipeline.json', 'progress.json')) if p.exists())
    pipeline = json.loads(config.read_text(encoding='utf-8'))
    beside = rows.with_name('d3d_title_rows.json')
    known = json.loads(beside.read_text(encoding='utf-8')) if beside.exists() else {'titles': {}}
    given, calls = known['titles'].get(title, {}), known.get('calls', {}).get(title, {})
    text = title_rows(title, rows.read_text(encoding='utf-8'), given)
    text = level_forms(title, text, module(pipeline))
    left_out = [a for a in given if not re.search(r'^\s*ROW\("[^"]*",\s*%s,' % a, text, re.M)]
    if left_out:
        sys.exit('%s: no ROW for %s' % (title, ', '.join(sorted(left_out))))
    addresses = re.findall(r'^\s*ROW\("[^"]*",\s*([0-9A-F]{8}),', text, re.M)
    if not addresses:
        sys.exit('%s: no ROW lines for %s' % (rows, title))
    out.mkdir(parents=True, exist_ok=True)
    packets = scissor_packets(title, text)
    if packets in addresses:
        sys.exit('%s: the packets function %s has a row of its own' % (title, packets))
    ppc_model = [sys.executable, '-I', str(ROOT / 'tools' / 'ppc_model.py')]
    subprocess.run([*ppc_model, *(['--external', packets] if packets else []), module(pipeline), 'd3d_limit',
                    str(out / 'd3d_ref_models.h'), *addresses], check=True)
    if packets:
        subprocess.run([*ppc_model, module(pipeline), 'd3d_packets', str(out / 'd3d_packets_model.h'), packets], check=True)
    else:
        (out / 'd3d_packets_model.h').write_text('#pragma once\n', encoding='utf-8')
    write_calls(title, rows.with_name('d3d_call_rows.inc'), calls, module(pipeline), out)
    lines = ['// Generated by tools/d3d_reference_models.py for %s: the recompiled functions of %s.' % (title, rows.name),
             '#pragma once', '', '#include "d3d_ref_models.h"', '',
             '#define ANY360_D3D_REF_TITLE "%s"' % title,
             '#define ANY360_D3D_REF(address) any360::xdk::reference::d3d_limit::sub_##address',
             '#define ANY360_D3D_CALL_REF(address) any360::xdk::reference::d3d_limit_calls::sub_##address',
             '#define ANY360_D3D_CALL_ROWS "%s"' % (out / 'd3d_call_rows.inc').as_posix(), '']
    check_draw_up(title, (out / 'd3d_call_rows.inc').read_text(encoding='utf-8'), module(pipeline))
    if packets:
        lines += ['#include "d3d_packets_model.h"',
                  '#define ANY360_D3D_REF_SCISSOR_PACKETS any360::xdk::reference::d3d_packets::sub_%s' % packets, '']
    if title != 'crackdown':
        import d3d_layout_header
        with open(out / 'd3d_limit_rows.inc', 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        with open(out / 'd3d_title_layout.h', 'w', encoding='utf-8', newline='\n') as f:
            f.write(d3d_layout_header.title_header(title, generated=module(pipeline)))
        lines += ['#include "d3d_title_layout.h"', '#define ANY360_D3D_REF_ROWS "%s"' % (out / 'd3d_limit_rows.inc').as_posix(),
                  '#define ANY360_D3D_REF_LAYOUT %s_d3d::kLayout' % title,
                  '#define ANY360_D3D_REF_IMAGE_BASE %su' % pipeline.get('image_base', '0x82000000')]
        if given or calls:
            left = set(known.get('title_code', {}).get(title, []))
            if left - set(given):
                sys.exit('%s: title_code names functions titles does not: %s' % (title, ', '.join(sorted(left - set(given)))))
            lines.append('#define ANY360_D3D_REF_PROVE %s' % ', '.join('0x%su' % a for a in sorted({**given, **calls}.keys() - left)))
            if left:
                lines.append('#define ANY360_D3D_REF_TITLE_CODE %s' % ', '.join('0x%su' % a for a in sorted(left)))
        lines.append('')
    with open(out / 'd3d_reference_models.h', 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines))


if __name__ == '__main__':
    main()
