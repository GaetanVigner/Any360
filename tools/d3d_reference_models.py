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

The ROLE_ROW lines of the same file (`ROLE_ROW(<name>, <address>, (<case>))`) go to <out>/d3d_role_models.h and
<out>/d3d_role_rows.inc: every function theirs call is a stand-in, known by its part (ROLES, in the order the function
first calls them), but the ones that call nothing and have no part, which are the title's. The tool stops when a title's
function does not call as many. The title's globals the native is given (the device's slot, the kick's switch) are read
from the function: ANY360_D3D_ROLE_DEVICE_SLOT, ANY360_D3D_ROLE_KICK_SWITCH.
d3d_title_rows.json's "calls_unread" are rows of a title whose layout lacks a field they need: run, not to be proven.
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


ROLE_ROW = re.compile(r'^(ROLE_ROW\("[^"]*)(",\s*)([0-9A-F]{8})(,\s*\((\w+)\)\))$', re.M)
# What each case's function calls, by the names of host_d3d_limit_bench's Role.
ROLES = {'Kick': ('kPendingSegment', 'kAllocate', 'kSegmentSubmit', 'kSegmentClose', 'kBlockOnFence'),
         'UntilIdle': ('kMakeRoom', 'kBlockOnFence'), 'LockCpu': ('kBlockOnFence', 'kMakeRoom'),
         'VertexLock': ('kBlockOnFence', 'kMakeRoom'),
         'ScissorPackets': ('kMakeRoom',), 'RingSubmit': ('kRingSpace',)}
# A case whose function calls one function, the title's too: the parts are that one's.
THROUGH = {'VertexLock'}
# The global each case's native is given: the one word its function loads through lis.
ROLE_GLOBAL = {'Kick': 'ANY360_D3D_ROLE_KICK_SWITCH', 'LockCpu': 'ANY360_D3D_ROLE_DEVICE_SLOT'}


def call_rows(title, text, given, pattern=CALL_ROW):
    """The CALL_ROW lines of the title: Crackdown's as they are, another title's `given` ({its address: Crackdown's}).
    With ROLE_ROW as `pattern`, those lines."""
    lines = []
    for m in pattern.finditer(text):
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


def callees(address, known):
    """The functions the one at `address` calls, in the order of its first call of each."""
    name, asm = known[address]
    outside, out = targets(name, asm), []
    for ins in asm:
        m = re.match(r'bl? 0x([0-9a-fA-F]+)$', ins)
        if m and int(m.group(1), 16) in outside:
            callee = '%08X' % int(m.group(1), 16)
            if callee in known and callee not in out:
                out.append(callee)
    return out


def parts(case, address, known):
    """{callee: its part} of the function at `address`, one of the case's (ROLES)."""
    if case in THROUGH:
        found = callees(address, known)
        if len(found) != 1:
            sys.exit('sub_%s calls %d functions, not the lock alone' % (address, len(found)))
        address = found[0]
    roles, found = ROLES[case], callees(address, known)
    if len(found) != len(roles):
        found = [c for c in found if callees(c, known)]
    if len(found) != len(roles):
        sys.exit('sub_%s calls %s: not the %d functions of %s' % (address, ', '.join(found) or 'none', len(roles), case))
    out = dict(zip(found, roles))
    import d3d_layout_map
    for callee, role in out.items():
        if role == 'kBlockOnFence' and d3d_layout_map.reads_before_write(known[callee][1], 'r6'):
            sys.exit('sub_%s, the wait on a fence of sub_%s, reads r6: the stand-in does not note it' % (callee, address))
    return out


def global_word(address, known):
    """The address of the only global word the function loads (lis, then lwz through the same register)."""
    high, found = {}, set()
    for ins in known[address][1]:
        m = re.match(r'lis (r\d+),(-?\d+)$', ins)
        if m:
            high[m.group(1)] = int(m.group(2)) << 16
            continue
        m = re.match(r'lwz r\d+,(-?\d+)\((r\d+)\)$', ins)
        if m and m.group(2) in high:
            found.add((high[m.group(2)] + int(m.group(1))) & 0xFFFFFFFF)
        m = re.match(r'(\w+)\.? (r\d+),', ins)
        if m and not m.group(1).startswith(('st', 'cmp')):
            high.pop(m.group(2), None)
    if len(found) != 1:
        sys.exit('sub_%s loads %d global words, not one' % (address, len(found)))
    return found.pop()


def role_groups(rows):
    """The rows' addresses in two lists: a function another row's calls (`rows`: {address: {callee: part}}) in the second,
    where it is modelled and not stood in for."""
    called = {c for r in rows.values() for c in r}
    groups = [[a for a in rows if a not in called], [a for a in rows if a in called]]
    for group in groups:
        both = {c for a in group for c in rows[a]} & set(group)
        if both:
            sys.exit('sub_%s: a row and stood in for by another of its group' % ', sub_'.join(sorted(both)))
    return groups


# A wait that calls nothing: its label, a load, the test and the branch back.
SPIN = re.compile(r'^((loc_\w+):\n)(?=(?:(?!loc_|\tsub_).*\n){1,8}?\tif \(.*\) goto \2;\n)', re.M)


def read_again(model, address):
    """The model with the wait of the function at `address` reading its word at every turn, as the title's code does."""
    at = model.index('inline void sub_%s(Ctx& ctx, const Memory& base) {' % address)
    text, waits = SPIN.subn(r'\1\tasm volatile("" ::: "memory");\n', model[at:], count=1)
    if not waits:
        sys.exit('sub_%s has no wait' % address)
    return model[:at] + text


def write_roles(title, text, given, generated, out):
    """The ROLE_ROW lines' rows and models; what d3d_reference_models.h says of them."""
    import d3d_layout_map
    found = [ROLE_ROW.match(line) for line in call_rows(title, text, given, ROLE_ROW)]
    known = {n[-8:].upper(): (n, a) for n, a in d3d_layout_map.raw_bodies(title).items()} if found else {}
    rows = {m.group(3): parts(m.group(5), m.group(3), known) for m in found}
    merged, defines = {}, []
    for address, callee_parts in rows.items():
        for callee, role in callee_parts.items():
            if merged.setdefault(callee, role) != role:
                sys.exit('sub_%s is %s and %s' % (callee, merged[callee], role))
    space, models = {}, []
    for name, group in zip(('d3d_limit_roles', 'd3d_limit_roles_called'), role_groups(rows)):
        if not group:
            continue
        header = '%s.h' % name
        options = [o for a in sorted({c for r in group for c in rows[r]}) for o in ('--external', a)]
        subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'ppc_model.py'), *options, generated, name,
                        str(out / header), *group], check=True)
        for m in found:
            if m.group(5) == 'UntilIdle' and m.group(3) in group:
                (out / header).write_text(read_again((out / header).read_text(encoding='utf-8'), m.group(3)), encoding='utf-8')
        models.append('#include "%s"' % header)
        space.update({a: name for a in group})
    (out / 'd3d_role_models.h').write_text('\n'.join(['#pragma once', *models]) + '\n', encoding='utf-8')
    (out / 'd3d_role_rows.inc').write_text(''.join('%s, %s)\n' % (m.group(0)[:-1], space[m.group(3)]) for m in found),
                                           encoding='utf-8')
    for m in found:
        if m.group(5) in ROLE_GLOBAL:
            defines.append('#define %s 0x%08Xu' % (ROLE_GLOBAL[m.group(5)], global_word(m.group(3), known)))
        if m.group(5) == 'Kick' and any(re.match(r'addic\. r4,r\d+,-2$', i) for i in known[m.group(3)][1]):
            defines.append('#define ANY360_D3D_ROLE_KICK_SKIPS_FENCE_0 1')
    return ['#define ANY360_D3D_ROLE_ROWS "%s"' % (out / 'd3d_role_rows.inc').as_posix(),
            '#define ANY360_D3D_ROLE_CALLEES(X) %s' % ' '.join('X(0x%su, %s)' % r for r in sorted(merged.items())),
            *defines, '']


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
    roles = {m.group(3) for m in map(ROLE_ROW.match, call_rows(title, rows.read_text(encoding='utf-8'), given, ROLE_ROW))}
    missing = set(given) - {m.group(3) for m in found} - roles
    if title != 'crackdown' and missing:
        sys.exit('%s: no CALL_ROW or ROLE_ROW for %s' % (title, ', '.join(sorted(missing))))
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
    unread = known.get('calls_unread', {}).get(title, {})
    if set(unread) & set(calls):
        sys.exit('%s: in calls and in calls_unread: %s' % (title, ', '.join(sorted(set(unread) & set(calls)))))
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
    call_text = rows.with_name('d3d_call_rows.inc')
    write_calls(title, call_text, {**calls, **unread}, module(pipeline), out)
    roles = write_roles(title, call_text.read_text(encoding='utf-8'), {**calls, **unread}, module(pipeline), out)
    lines = ['// Generated by tools/d3d_reference_models.py for %s: the recompiled functions of %s.' % (title, rows.name),
             '#pragma once', '', '#include "d3d_ref_models.h"', '',
             '#define ANY360_D3D_REF_TITLE "%s"' % title,
             '#define ANY360_D3D_REF(address) any360::xdk::reference::d3d_limit::sub_##address',
             '#define ANY360_D3D_CALL_REF(address) any360::xdk::reference::d3d_limit_calls::sub_##address',
             '#define ANY360_D3D_CALL_ROWS "%s"' % (out / 'd3d_call_rows.inc').as_posix(), *roles]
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
