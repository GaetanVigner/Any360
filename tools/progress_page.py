#!/usr/bin/env python3
"""Any360 progress page, in the style of AnyPS5's progress.html, for the whole Xbox 360 platform surface rather than
one title: one square per system call (xboxkrnl / xam / xbdm export), per CPU instruction id and per named XDK
library function, coloured by state; filterable tables of the database; the known titles as sources; the toolkit's
components; the history.

Reads db/*.json (tools/build_db.py), layer/status.json and docs/coverage/patches-*.json. Writes docs/progress.html,
docs/progress.svg (the overview treemaps, for the README), docs/progress.json and appends today's point to
docs/history.json. Standard library only; run tools/build_db.py then this before every commit.

  python tools/progress_page.py
"""
import json
from collections import Counter, defaultdict
from datetime import date
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DOCS = ROOT / 'docs'
DB = ROOT / 'db'
STATUS = ROOT / 'layer' / 'status.json'
LIVE = 'https://gaetanvigner.github.io/Any360/progress.html'  # where the standalone SVG's blocks link to
REPO_BLOB = 'https://github.com/GaetanVigner/Any360/tree/main/'
REPOS = {'crackdown': 'https://github.com/GaetanVigner/CrackdownRewrite',
         'simpsons': 'https://github.com/GaetanVigner/TheSimpsonsGameRewrite'}

BG, TEXT, MUTED = '#0d1117', '#c9d1d9', '#8b949e'
# Any360 states first (what this repository provides), then the reference runtime's states (what runs today).
CALL_STATES = [('native', '#2ea043'), ('ported', '#2f81f7'), ('uncertain', '#1f6f78'), ('reference', '#8957e5'), ('stub', '#d29922'), ('missing', '#f85149')]
INSTRUCTION_STATES = [('native', '#2ea043'), ('translated', '#39c5cf'),
                      ('translated_unknown', '#1f6f78'), ('reference', '#8957e5'), ('not_xenon', '#6e7681'),
                      ('missing', '#f85149')]
TITLE_CODE = '#4d6b55'
XDK_STATES = [('native', '#2ea043'), ('ported', '#2f81f7'), ('reference', '#8957e5'), ('todo', '#f85149'), ('title_code', TITLE_CODE)]
GREY = '#6e7681'
USABLE = ('native', 'family', 'state', 'proven_in', 'to_review_in', 'proven_before_change_in', 'changed', 'wrong_for', 'slower_in', 'known_in', 'arrived', 'perf')
GPU_STATES = [('native', '#2ea043'), ('reference', '#8957e5'), ('missing', '#f85149'), ('nosource', GREY)]


def esc(text):
    return str(text).replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;').replace('"', '&quot;')


def pct(part, total):
    return f'{part / total * 100:.1f}%' if total else '-'


def load_json(path, default=None):
    return json.loads(path.read_text(encoding='utf-8')) if path.exists() else default


def call_state(row):
    """The one state a system call is drawn with: Any360's when it has one, else the reference's."""
    if row['any360'] in ('native', 'ported', 'uncertain', 'stub'):
        return row['any360']
    return 'reference' if row['reference'] == 'implemented' else row['reference']


def instruction_state(row):
    """native: runs in a title, 0 different; translated: Any360's translation, unit-tested and benched, not run in a
    title yet (not counted as native); translated_unknown: the same, but the manuals leave one of its results undefined,
    so it is not counted as translated; not_xenon: another processor's, the console has no such instruction; else the
    reference's state."""
    if row['any360'] in ('native', 'translated', 'translated_unknown', 'not_xenon'):
        return row['any360']
    return 'reference' if row['reference'] == 'handled' else 'missing'


# --- squarified treemap of unit squares (AnyPS5 progress.svg style) ----------------------------------------------

def squarify(items, x, y, w, h):
    """items: [(key, weight)] sorted by weight descending -> [(key, x, y, w, h)]."""
    total = sum(weight for _, weight in items)
    if not items or total <= 0 or w <= 0 or h <= 0:
        return []
    scale = w * h / total
    areas = [(key, weight * scale) for key, weight in items]
    out = []

    def worst(row, side):
        s = sum(a for _, a in row)
        return max(max(side * side * a / (s * s), (s * s) / (side * side * a)) for _, a in row)

    while areas:
        side = min(w, h)
        row = [areas.pop(0)]
        while areas and worst(row + [areas[0]], side) <= worst(row, side):
            row.append(areas.pop(0))
        s = sum(a for _, a in row)
        if w >= h:
            cw = s / h
            cy = y
            for key, a in row:
                out.append((key, x, cy, cw, a / cw))
                cy += a / cw
            x += cw
            w -= cw
        else:
            ch = s / w
            cx = x
            for key, a in row:
                out.append((key, cx, y, a / ch, ch))
                cx += a / ch
            y += ch
            h -= ch
    return out


def treemap(x0, y0, w, h, title, groups, states, done_states, href='#', subtitle='', excluded=(), units_of=None):
    """groups: [(name, {state: count})]. One unit square per item (merged when a block holds more than ~400); the
    `excluded` states are drawn but left out of the share. units_of: {(name, state): [(tip, link)]}, a square of its
    own each (its tip and link) for the first squares of that state in that block."""
    total = sum(n for _, c in groups for state, n in c.items() if state not in excluded)
    done = sum(c.get(s, 0) for _, c in groups for s in done_states)
    out = [f'<text x="{x0}" y="{y0 - 9}" font-size="16" fill="{TEXT}" font-weight="600">{esc(title)}: '
           f'{pct(done, total)} ({done:,}/{total:,})'
           + (f' <tspan font-size="12" font-weight="400" fill="{MUTED}">{esc(subtitle)}</tspan>' if subtitle else '') + '</text>',
           f'<rect x="{x0}" y="{y0}" width="{w}" height="{h}" fill="{BG}"/>']
    color = dict(states)
    blocks = squarify(sorted(((n, sum(c.values())) for n, c in groups if sum(c.values())), key=lambda i: -i[1]), x0, y0, w, h)
    counts = dict(groups)
    for name, bx, by, bw, bh in blocks:
        cells = counts[name]
        count = sum(cells.values())
        per = max(1, count // 400)
        units = []
        for state, _ in states:
            units += [state] * max(0, round(cells.get(state, 0) / per))
        if not units:
            continue
        cols = max(1, round((len(units) * bw / max(bh, 1)) ** 0.5))
        rows = max(1, -(-len(units) // cols))
        cw, ch = bw / cols, bh / rows
        share = sum(cells.get(s, 0) for s in done_states) / count * 100
        detail = ', '.join(f'{cells[s]} {s}' for s, _ in states if cells.get(s))
        tip = f'{name}: {count:,} ({share:.0f}% ' + '/'.join(done_states) + f'; {detail})' + (f' [{per} per square]' if per > 1 else '')
        out.append(f'<a href="{href}"><g class="blk"><title>{esc(tip)}</title>')
        own = {s: list((units_of or {}).get((name, s), [])) for s, _ in states} if per == 1 else {}
        for i, state in enumerate(units):
            cx, cy = bx + (i % cols) * cw, by + (i // cols) * ch
            rect = f'<rect x="{cx:.2f}" y="{cy:.2f}" width="{max(cw - .5, .3):.2f}" height="{max(ch - .5, .3):.2f}" fill="{color[state]}"/>'
            if own.get(state):
                tip_of, link = own[state].pop(0)
                rect = f'<a href="{esc(link)}"><g><title>{esc(tip_of)}</title>{rect}</g></a>'
            out.append(rect)
        out.append(f'<rect x="{bx:.1f}" y="{by:.1f}" width="{bw:.1f}" height="{bh:.1f}" fill="none" stroke="{BG}" stroke-width="1.5"/>')
        if bw > 40 and bh > 14:
            label = name if bw > 7 * len(name) else name[:max(2, int(bw / 7))]
            out.append(f'<text x="{bx + 4:.1f}" y="{by + 13:.1f}" font-size="12" fill="#ffffff" stroke="{BG}" '
                       f'stroke-width="3" paint-order="stroke">{esc(label)}</text>')
        out.append('</g></a>')
    return out


def legend(x, y, entries):
    # Each entry as wide as its label (about 6 px a character at 11 px), so long labels do not overlap.
    out, lx = [], x
    for label, color in entries:
        out.append(f'<rect x="{lx}" y="{y}" width="10" height="10" rx="2" fill="{color}"/>')
        out.append(f'<text x="{lx + 14}" y="{y + 9}" font-size="11" fill="{MUTED}">{esc(label)}</text>')
        lx += max(118, 14 + 6 * len(label) + 16)
    return out


def overview_svg(calls, instructions, xdk, gpu, href_base):
    """The four global treemaps stacked: system calls by library / group, instructions by family, XDK by library,
    GPU units by family."""
    width, map_h, header, gap = 1000, 300, 34, 46
    by_group = defaultdict(Counter)
    for r in calls:
        by_group[f"{r['library']} {r['group']}"][call_state(r)] += 1
    by_family = defaultdict(Counter)
    for r in instructions:
        by_family[r['family']][instruction_state(r)] += 1
    by_library = defaultdict(Counter)
    xdk_units = defaultdict(list)
    for r in xdk:
        by_library[r['library']][r['any360']] += 1
        if r['any360'] == 'title_code':
            m = r['measured']
            xdk_units[(r['library'], 'title_code')].append((
                f"{r['name']}: native written, the title's code kept (measured faster): ours {m['ns']:.2f} ns a call, "
                f"the title's {m['title_ns']:.2f} ns ({m['archive']})", f"{REPO_BLOB}docs/perf/archive/{m['archive']}"))
    title_code = sum(1 for r in xdk if r['any360'] == 'title_code')
    runnable = sum(1 for r in calls if call_state(r) in ('native', 'ported', 'reference'))
    handled = sum(1 for r in instructions if r['reference'] == 'handled')
    translated = sum(1 for r in instructions if instruction_state(r) == 'translated')
    unknown = sum(1 for r in instructions if instruction_state(r) == 'translated_unknown')
    y = header
    out = []
    out += treemap(0, y, width, map_h, 'System calls native', sorted(by_group.items()), CALL_STATES, ['native', 'ported'],
                   f'{href_base}#calls', f'· {pct(runnable, len(calls))} run on the reference runtime · one square per export')
    out += legend(0, y + map_h + 6, [('native (Any360)', '#2ea043'), ('ported (in a title)', '#2f81f7'),
                                     ('written, contract uncertain (not counted)', '#1f6f78'),
                                     ('reference (ReXGlue)', '#8957e5'), ('stub', '#d29922'), ('missing', '#f85149')])
    y += map_h + gap
    out += treemap(0, y, width, 160, 'CPU instructions native', sorted(by_family.items()), INSTRUCTION_STATES, ['native'],
                   f'{href_base}#instructions', f'· {translated} translated, tested and benched, {unknown} more with an undefined case (not counted) · {pct(handled, len(instructions))} '
                   'handled by the reference · one square per id')
    out += legend(0, y + 160 + 6, [('native (runs in a title)', '#2ea043'), ('translated (tested, benched, not in a title)', '#39c5cf'),
                                       ('translated, an undefined case unknown', '#1f6f78'),
                                       ('reference (recompiler)', '#8957e5'), ('not on the Xenon', '#6e7681'), ('missing', '#f85149')])
    y += 160 + gap
    xdk_h = 140
    out += treemap(0, y, width, xdk_h, 'XDK library functions native', sorted(by_library.items()), XDK_STATES, ['native', 'ported'],
                   f'{href_base}#xdk', f'· {title_code} title\'s code kept on purpose (not counted) · one square per function',
                   excluded=('title_code',), units_of=xdk_units)
    out += legend(0, y + xdk_h + 6, [('native (Any360)', '#2ea043'), ('ported (in a title)', '#2f81f7'), ('reference (hooked by name)', '#8957e5'), ('to do', '#f85149'),
                                     ("title's code kept, measured faster (not counted)", TITLE_CODE)])
    y += xdk_h + gap
    by_gpu_family = defaultdict(Counter)
    for r in gpu:
        by_gpu_family[r['family']][r['state']] += 1
    gpu_h = 150
    gpu_nosource = sum(1 for r in gpu if r['state'] == 'nosource')
    out += treemap(0, y, width, gpu_h, 'GPU (Xenos) native', sorted(by_gpu_family.items()), GPU_STATES, ['native'],
                   f'{href_base}#gpu', f'· {gpu_nosource} without a source (grey, not counted) · one square per opcode, format or feature',
                   excluded=('nosource',))
    out += legend(0, y + gpu_h + 6, [('native (any360::gfx, tested)', '#2ea043'), ('reference (ReXGlue / vendored translator)', '#8957e5'),
                                     ('missing', '#f85149'), ('no source (not counted)', GREY)])
    height = y + gpu_h + 24
    svg = (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" height="{height}" '
           f'font-family="sans-serif">\n<style>.blk:hover rect{{opacity:.8}}</style>\n<rect width="{width}" height="{height}" fill="{BG}"/>\n'
           + '\n'.join(out) + '\n</svg>')
    return svg, height


# --- history ---------------------------------------------------------------------------------------------------

def history_svg(history):
    width, height, left, bottom = 1000, 180, 50, 24
    if not history:
        return ''
    series = [(p['system_calls']['native'] + p['system_calls']['ported'], p['system_calls']['runnable'], p['system_calls']['total'],
               p['xdk']['native'] + p['xdk']['ported'], p['xdk']['total']) for p in history]
    top = max(max(s[1], 1) for s in series)
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" width="{width}" height="{height}" font-family="sans-serif">',
           f'<rect width="{width}" height="{height}" fill="{BG}"/>']
    n = len(series)
    step = (width - left - 10) / max(n, 1)
    for i, ((done, runnable, total, xdone, xtotal), p) in enumerate(zip(series, history)):
        x = left + i * step
        hr = (height - bottom - 10) * runnable / top
        hd = (height - bottom - 10) * done / top
        tip = f"{p['date']}: {done} native or ported, {runnable} runnable of {total} system calls; XDK {xdone}/{xtotal}"
        out.append(f'<g><title>{esc(tip)}</title><rect x="{x:.1f}" y="{height - bottom - hr:.1f}" width="{max(step - 2, 1):.1f}" height="{hr:.1f}" fill="#8957e5"/>'
                   f'<rect x="{x:.1f}" y="{height - bottom - hd:.1f}" width="{max(step - 2, 1):.1f}" height="{hd:.1f}" fill="#2ea043"/></g>')
        if i in (0, n - 1):
            out.append(f'<text x="{x:.1f}" y="{height - 8}" font-size="11" fill="{MUTED}">{esc(p["date"])}</text>')
    out.append(f'<text x="0" y="14" font-size="11" fill="{MUTED}">{top:,}</text>')
    out.append('</svg>')
    return '\n'.join(out)


# --- the page ----------------------------------------------------------------------------------------------------

def library_summary():
    """The titles' statically linked library functions: in the title, ported, and the ported ones' proofs
    (db/platform_functions.json, written by tools/library_progress.py), by title and category, and over all titles."""
    data = load_json(DB / 'platform_functions.json', {'titles': {}})
    by_title, total = {}, Counter()
    for title, t in data['titles'].items():
        cats = {}
        for cat, (in_title, ported) in t['counts'].items():
            if cat == 'system calls':
                continue
            proofs = t.get('proofs', {}).get(cat, {})
            cats[cat] = {'total': in_title, 'ported': ported, '100x': proofs.get('100x', 0), 'limit': proofs.get('limit', 0),
                         'waiting': t.get('waiting_for_check', {}).get(cat, 0), 'optional': t.get('optional_build', '')}
            total.update({k: v for k, v in cats[cat].items() if k != 'optional'})
        by_title[title] = cats
    return {'by_title': by_title, 'all': {k: total[k] for k in ('total', 'ported', '100x', 'limit', 'waiting')}}


def main():
    calls = load_json(DB / 'system_calls.json', [])
    instructions = load_json(DB / 'instructions.json', [])
    xdk = load_json(DB / 'xdk.json', [])
    gpu = load_json(DB / 'gpu.json', [])
    db_summary = load_json(DB / 'summary.json', {})
    status = load_json(STATUS, {'components': []})
    patches = {p.stem[len('patches-'):]: load_json(p) for p in (DOCS / 'coverage').glob('patches-*.json')}
    today = date.today().isoformat()

    for r in calls:
        r['state'] = call_state(r)
    for r in instructions:
        r['state'] = instruction_state(r)
        r['used'] = sum(r['titles'].values())
    comps = status['components']
    summary = {
        'date': today,
        'reference': db_summary.get('reference', {}),
        'system_calls': {'total': len(calls), 'used_by_titles': sum(1 for r in calls if r['titles']),
                         'native': sum(1 for r in calls if r['state'] == 'native'), 'ported': sum(1 for r in calls if r['state'] == 'ported'),
                         'runnable': sum(1 for r in calls if r['state'] in ('native', 'ported', 'reference')),
                         'uncertain': sum(1 for r in calls if r['state'] == 'uncertain'),
                         'proof': dict(Counter(r['proof'] for r in calls if 'proof' in r)),
                         'by_state': dict(Counter(r['state'] for r in calls)), 'by_library': dict(Counter(r['library'] for r in calls))},
        'instructions': {'total': len(instructions), 'used_by_titles': sum(1 for r in instructions if r['titles']),
                         'native': sum(1 for r in instructions if r['state'] == 'native'),
                         'translated': sum(1 for r in instructions if r['state'] == 'translated'),
                         'translated_unknown': sum(1 for r in instructions if r['state'] == 'translated_unknown'),
                         'reference': sum(1 for r in instructions if r['state'] == 'reference'),
                         'not_xenon': sum(1 for r in instructions if r['state'] == 'not_xenon'),
                         'by_family': {f: dict(c) for f, c in sorted(
                             ((f, Counter(r['state'] for r in instructions if r['family'] == f)) for f in {r['family'] for r in instructions}))}},
        'xdk': {'total': sum(1 for r in xdk if r['any360'] != 'title_code'), 'native': sum(1 for r in xdk if r['any360'] == 'native'),
                'title_code': sum(1 for r in xdk if r['any360'] == 'title_code'),
                'ported': sum(1 for r in xdk if r['any360'] == 'ported'), 'unnamed_by_title': db_summary.get('xdk', {}).get('unnamed_by_title', {})},
        'gpu': {'total': len(gpu), 'native': sum(1 for r in gpu if r['state'] == 'native'),
                'reference': sum(1 for r in gpu if r['state'] == 'reference'),
                'nosource': sum(1 for r in gpu if r['state'] == 'nosource'),
                'counted': sum(1 for r in gpu if r['state'] != 'nosource'),
                'by_family': {f: dict(Counter(r['state'] for r in gpu if r['family'] == f)) for f in sorted({r['family'] for r in gpu})}},
        'libraries': library_summary(),
        'titles': db_summary.get('titles', {}),
        'toolkit': {'components': len(comps), 'done': sum(1 for x in comps if x['state'] == 'done'),
                    'in_progress': sum(1 for x in comps if x['state'] == 'in progress'), 'patches': {k: v['count'] for k, v in patches.items()}},
    }

    history_path = DOCS / 'history.json'
    history = [p for p in load_json(history_path, []) if p.get('date') != today and 'system_calls' in p]
    history.append({'date': today,
                    'system_calls': {k: summary['system_calls'][k] for k in ('native', 'ported', 'runnable', 'total')},
                    'instructions': {k: summary['instructions'][k] for k in ('native', 'translated', 'translated_unknown', 'reference', 'total')},
                    'xdk': {k: summary['xdk'][k] for k in ('native', 'ported', 'total')},
                    'gpu': {k: summary['gpu'][k] for k in ('native', 'reference', 'nosource', 'counted', 'total')},
                    'libraries': summary['libraries']['all'], 'toolkit_done': summary['toolkit']['done']})
    history_path.write_text(json.dumps(history, indent=1) + '\n', encoding='utf-8')
    (DOCS / 'progress.json').write_text(json.dumps(summary, indent=1) + '\n', encoding='utf-8')

    svg, _ = overview_svg(calls, instructions, xdk, gpu, '')
    svg_live, _ = overview_svg(calls, instructions, xdk, gpu, LIVE)
    (DOCS / 'progress.svg').write_text(svg_live + '\n', encoding='utf-8')

    page_data = {
        'date': today, 'summary': summary, 'components': comps, 'patches': {k: v['areas'] for k, v in patches.items()},
        'calls': [{**{k: r[k] for k in ('name', 'library', 'ordinal', 'group', 'reference', 'any360', 'state', 'titles')},
                   'sites': sum(r.get('sites', {}).values()), 'gfx': r.get('gfx_audio', False), 'proof': r.get('proof', ''), 'note': r.get('note', '')} for r in calls],
        'instructions': [{k: r[k] for k in ('id', 'mnemonic', 'family', 'reference', 'any360', 'state', 'used', 'titles')} for r in instructions],
        'xdk': xdk, 'gpu': gpu, 'repos': REPOS,
        'usable': [{k: n[k] for k in USABLE} for n in load_json(DB / 'natives.json', {'natives': []})['natives']],
    }
    html = TEMPLATE.replace('__DATA__', json.dumps(page_data, separators=(',', ':')).replace('</', '<\\/'))
    html = html.replace('__DATE__', today).replace('__OVERVIEW__', svg).replace('__HISTORY__', history_svg(history))
    (DOCS / 'progress.html').write_text(html, encoding='utf-8')
    s = summary['system_calls']
    print(f"progress page: system calls {s['native'] + s['ported']}/{s['total']} native or ported ({s['runnable']} runnable, "
          f"{s['used_by_titles']} used by the known titles); instructions {summary['instructions']['native']}/{summary['instructions']['total']} native "
          f"({summary['instructions']['translated']} translated, {summary['instructions']['translated_unknown']} with an undefined case, {summary['instructions']['reference']} on the reference); XDK {summary['xdk']['native'] + summary['xdk']['ported']}/{summary['xdk']['total']}; "
          f"GPU {summary['gpu']['native']}/{summary['gpu']['counted']} native ({summary['gpu']['reference']} reference, {summary['gpu']['nosource']} without a source); "
          f"toolkit {summary['toolkit']['done']}/{summary['toolkit']['components']}; wrote {DOCS / 'progress.html'}")


TEMPLATE = '''<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Any360 progress</title>
<style>
:root{--bg:#0d1117;--panel:#161b22;--line:#30363d;--fg:#c9d1d9;--muted:#8b949e;--link:#58a6ff;--ok:#2ea043}
*{box-sizing:border-box}body{margin:0;padding:16px;background:var(--bg);color:var(--fg);font:14px/1.5 -apple-system,"Segoe UI",Helvetica,Arial,sans-serif}
main{max-width:1000px;margin:auto}h1{font-size:22px;margin:0 0 6px}h2{font-size:17px;margin:28px 0 8px;padding-bottom:4px;border-bottom:1px solid var(--line)}
h3{font-size:14px;margin:18px 0 6px;color:var(--muted)}p{color:var(--muted)}a{color:var(--link);text-decoration:none}a:hover{text-decoration:underline}
code{background:var(--panel);padding:1px 4px;border-radius:3px;font-size:12.5px}svg{max-width:100%;height:auto;display:block}.map{margin:12px 0}
nav{display:flex;gap:6px;flex-wrap:wrap;margin:14px 0}.tab{background:var(--panel);color:var(--fg);border:1px solid var(--line);border-radius:6px;padding:5px 12px;cursor:pointer;font:inherit}
.tab.active{border-color:var(--link);color:var(--link)}.panel{display:none}.panel.active{display:block}
.cards{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:8px;margin:10px 0}.card{background:var(--panel);border:1px solid var(--line);border-radius:6px;padding:8px 10px}
.card b{display:block;font-size:20px;font-weight:600}.card span{color:var(--muted);font-size:12px}
table{border-collapse:collapse;width:100%;background:var(--panel);font-size:13px;margin:6px 0 10px}th,td{border-bottom:1px solid var(--line);padding:4px 8px;text-align:left;vertical-align:top}
th{color:var(--muted);font-weight:600;cursor:pointer;user-select:none;white-space:nowrap}th.sorted::after{content:" \\25BE"}th.sorted.asc::after{content:" \\25B4"}
td.n,th.n{text-align:right;font-variant-numeric:tabular-nums;white-space:nowrap}tr:last-child td{border-bottom:none}tbody tr:hover td{background:#1c2129}
.bar{display:inline-block;width:80px;height:7px;background:var(--line);border-radius:4px;vertical-align:middle;overflow:hidden;margin-right:6px}.bar i{display:block;height:100%;background:var(--ok)}
.chip{display:inline-block;padding:0 7px;border-radius:10px;font-size:11.5px;line-height:18px;border:1px solid var(--line);color:var(--muted);cursor:pointer;margin:0 4px 4px 0}.chip.on{color:var(--fg)}
.dot{display:inline-block;width:8px;height:8px;border-radius:50%;margin-right:5px}
.tools{display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin:6px 0}input[type=search]{background:var(--panel);border:1px solid var(--line);color:var(--fg);border-radius:6px;padding:4px 8px;font:inherit;min-width:220px}
button.small{background:var(--panel);color:var(--fg);border:1px solid var(--line);border-radius:6px;padding:3px 10px;cursor:pointer;font:inherit}
label.t{color:var(--muted);font-size:12.5px;cursor:pointer}.muted{color:var(--muted)}footer{margin-top:36px;color:var(--muted);font-size:12px}
</style></head><body><main>
<h1>Any360 progress</h1>
<p>How much of the Xbox 360 platform surface Any360 provides natively, whatever the title: every system call a game can import (the exports of <code>xboxkrnl.exe</code>, <code>xam.xex</code>, <code>xbdm.dll</code>), every CPU instruction a recompiled or decompiled game can execute, and the XDK library functions games link statically (Direct3D, CRT, XAudio...). The reference runtime (<a href="https://github.com/rexglue/rexglue-sdk">ReXGlue</a>, stage 0) is the oracle each native function is verified against, not the goal. Known titles are sources: they say which entries matter first, and their own repositories track their own progress. Generated by <a href="https://github.com/GaetanVigner/Any360/blob/main/tools/progress_page.py">tools/progress_page.py</a> from <a href="https://github.com/GaetanVigner/Any360/tree/main/db">db/</a> on __DATE__; raw numbers in <a href="progress.json">progress.json</a>. Public API names, ordinals and counts only: no game code or data.</p>
<nav><button class="tab active" data-tab="overview">Overview</button><button class="tab" data-tab="calls">System calls</button><button class="tab" data-tab="instructions">Instructions</button><button class="tab" data-tab="usable">Usable in a game</button><button class="tab" data-tab="xdk">XDK libraries</button><button class="tab" data-tab="gpu">GPU</button><button class="tab" data-tab="sources">Sources (titles)</button><button class="tab" data-tab="toolkit">Toolkit</button><button class="tab" data-tab="history">History</button></nav>

<section class="panel active" id="panel-overview">
<div class="cards" id="overview-cards"></div>
<div class="map">__OVERVIEW__</div>
<p>One square per entry of the database, grouped by library and area; hover a block for its numbers, click it for the table. <b>Native</b> is implemented in this repository (<code>any360::sys</code>, <code>any360::gfx</code>, the decompilation rules) and verified against the reference; <b>ported</b> exists as native code in a known title's repository and is to be moved here; <b>reference</b> runs today only through ReXGlue's implementation; <b>stub</b> and <b>missing</b> do not run anywhere yet; <b>uncertain</b> is written here but part of its contract is a guess. The percentages count native and ported.</p>
</section>

<section class="panel" id="panel-calls">
<h2>System calls</h2>
<p>Every export the reference runtime's tables know, plus the imports of known titles it does not. Sorted by the number of known titles importing it, so what matters first comes first.</p>
<div class="tools"><input type="search" id="calls-q" placeholder="name, group, library"><span id="calls-chips"></span><label class="t"><input type="checkbox" id="calls-used"> used by a known title only</label><span class="muted" id="calls-info"></span></div>
<div id="calls"></div>
</section>

<section class="panel" id="panel-instructions">
<h2>CPU instructions</h2>
<p>Every instruction id of the reference recompiler's table (PowerPC, VMX and VMX128). <b>reference</b>: the recompiler emits C++ for it; <b>translated</b>: Any360's translation covers it, unit-tested and benched, but no title has run it yet (not counted as native); <b>translated_unknown</b>: translated, tested and benched, but the manuals leave one of its results undefined, so it is not counted as translated; <b>native</b>: Any360's translation runs in a title, 0 different; <b>not_xenon</b>: another processor\'s instruction, which the console does not have (its word is another instruction there, or illegal: the translation traps); <b>missing</b>: neither Any360 nor the recompiler. "used" is the number of occurrences in the known titles' code.</p>
<div class="tools"><input type="search" id="ins-q" placeholder="mnemonic, id, family"><span id="ins-chips"></span><label class="t"><input type="checkbox" id="ins-used"> used by a known title only</label><span class="muted" id="ins-info"></span></div>
<div id="instructions"></div>
</section>

<section class="panel" id="panel-xdk">
<h2>XDK library functions</h2>
<p>Statically linked library functions known by name, with the address each title has them at (<code>db/xdk_seed.json</code>). The unnamed library ranges of each title (below) are the pool signature matching will name. <b>title_code</b> (dark green, not counted in the share): a native is written and tested, but every title's binding runs the title's own code (<code>kTitleCode</code> in <code>any360/host/xdk_natives.h</code>), which measured faster; the note gives both times and the archive. <code>tools/build_db.py</code> reads the state from the code.</p>
<div id="xdk"></div>
<h3>Library functions per title</h3><p>Each title's functions in its library ranges, how many its published port binds to a native of Any360 that runs in its default Any360 build (ported; a bind whose native waits for its in-game check behind a switch off by default is counted apart, waiting), and how many of those are 100x their original or proved at their theoretical limit (<code>db/platform_functions.json</code>, <code>tools/library_progress.py</code>). Since 2027-01-01 a limit that counts the console's own form (byte order, registers, calling convention) is no longer accepted: those functions are open again, so the limit counts went down; nothing became slower.</p><div id="xdk-titles"></div>
<h3>Unnamed library functions per title</h3><div id="xdk-unnamed"></div>
</section>

<section class="panel" id="panel-usable">
<h2>Usable in a game</h2>
<p>The native library and engine functions a port can bind today, by family. <b>proven</b>: a run on at least one title's own code gave 0 different results; <b>to review</b>: proven, but its file changed since or a version is not known; <b>proven before change</b>: its code changed after the proof; <b>to prove</b>: no such run is recorded yet; <b>title_code</b>: written, but every title keeps its own code, measured faster. A native can be wrong or slower for one title and right in the others. A proof in one title proves nothing in another: each new port proves what it binds on its own code. The bind lines, settings and known traps are in <a href="https://github.com/GaetanVigner/Any360/blob/main/docs/NATIVES.md">NATIVES.md</a>. The system calls and the GPU have their own pages: <a href="#calls">system calls</a>, <a href="#gpu">GPU</a>.</p>
<div id="usable-families"></div>
<div class="tools"><input type="search" id="usable-q" placeholder="name, family, title"><span id="usable-chips"></span><label class="t"><input type="checkbox" id="usable-against"> wrong or slower for a title only</label><span class="muted" id="usable-info"></span></div>
<div id="usable"></div>
</section>

<section class="panel" id="panel-gpu">
<h2>GPU (Xenos)</h2>
<p>What a native port needs from the Xbox 360 GPU, unit by unit: the command processor's PM4 opcodes, the shader microcode opcodes, primitive types, vertex, texture and render target formats, and the render features a renderer implements (enumerated from the hardware's own lists in <code>layer/gfx/third_party/xenos_shader</code>, <code>tools/gpu_units.py</code>). <b>native</b>: <code>any360::gfx</code> handles it and a test checks it (<code>gfx_cp_tests</code>, <code>gfx_shader_tests</code>, <code>gfx_render_tests</code>; the list is <code>layer/gfx/native.json</code>); <b>reference</b>: the reference GPU (ReXGlue's, Xenia's translator vendored here) handles it, no Any360 test runs it yet; <b>missing</b>: neither; <b>nosource</b> (grey, not counted in the share): no source says what it does (the reference refuses it, no layout is documented, or it is not a unit), the reason in the table. See <a href="https://github.com/GaetanVigner/Any360/blob/main/docs/GFX.md">docs/GFX.md</a>.</p>
<div class="tools"><input type="search" id="gpu-q" placeholder="name, family"><span id="gpu-chips"></span><span class="muted" id="gpu-info"></span></div>
<div id="gpu"></div>
</section>

<section class="panel" id="panel-sources">
<h2>Sources: the known titles</h2>
<p>Titles that feed the database: recompilations whose generated code is at hand (imports, call sites, instruction mix) and ports whose own minimal kernel lists the imports a game needs. They say what matters first; each title's own repository tracks how native that game is. <b>MVP</b>: every system call of a title except the graphics and audio ones native, so the title can run on any360::sys with only those left to the reference.</p>
<div id="sources"></div>
</section>

<section class="panel" id="panel-toolkit">
<h2>Toolkit components by stage</h2>
<p>Where each component exists today and its state; kept by hand in <code>layer/status.json</code>. Stages: 0 scaffold (ReXGlue), 1 native system and graphics, 2 decompilation, 3 portable codebase.</p>
<div id="toolkit"></div>
<h2>SDK patch sets by area</h2><div id="patches"></div>
</section>

<section class="panel" id="panel-history">
<h2>History</h2>
<p>One point per day the page was generated (<a href="history.json">history.json</a>): native or ported system calls (green) over the ones that run on the reference (purple). Hover a column for the day's numbers.</p>
__HISTORY__
</section>

<footer>Database: <a href="https://github.com/GaetanVigner/Any360/tree/main/db">db/</a> · title reports: <a href="coverage/">docs/coverage/</a> · design and counting rules: <a href="DESIGN.md">DESIGN.md</a> · <a href="https://github.com/GaetanVigner/Any360">GitHub</a></footer>
</main>
<script type="application/json" id="data">__DATA__</script>
<script>
const D = JSON.parse(document.getElementById('data').textContent);
const CS = {native:'#2ea043',uncertain:'#1f6f78',translated:'#39c5cf',translated_unknown:'#1f6f78',not_xenon:'#6e7681',ported:'#2f81f7',reference:'#8957e5',stub:'#d29922',missing:'#f85149',todo:'#f85149',nosource:'#6e7681',title_code:'#4d6b55',proven:'#2ea043',to_review:'#7a9a3a',proven_before_change:'#b0803a',to_prove:'#d29922'};
const SC = {done:'#2ea043','in progress':'#d29922',planned:'#6e7681','game-specific':'#8957e5'};
const $ = (s, r=document) => r.querySelector(s);
const h = s => String(s).replace(/[&<>"]/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c]));
const pct = (a, b) => b ? (a / b * 100).toFixed(1) + '%' : '-';
const bar = (a, b) => `<span class="bar"><i style="width:${b ? a / b * 100 : 0}%"></i></span>${pct(a, b)}`;
const num = n => Number(n).toLocaleString('en-US');
const dot = (c, t) => `<span class="dot" style="background:${c}"></span>${h(t)}`;

function table(sel, cols, rows, opts = {}) {
  // cols: [{k, t, n (numeric), f (formatter)}]; rows: objects. Click a header to sort; opts.page rows per page.
  const el = $(sel); let sort = opts.sort || null, asc = opts.asc ?? false, page = 0;
  const per = opts.page || Infinity;
  function render() {
    let rs = rows.slice();
    if (sort) { const c = cols.find(c => c.k === sort); rs.sort((a, b) => { const x = a[sort], y = b[sort]; const r = c.n ? (x - y) : String(x).localeCompare(String(y)); return asc ? r : -r; }); }
    const total = rs.length; rs = rs.slice(page * per, (page + 1) * per);
    el.innerHTML = `<table><thead><tr>${cols.map(c => `<th class="${c.n ? 'n' : ''} ${sort === c.k ? 'sorted' + (asc ? ' asc' : '') : ''}" data-k="${c.k}">${h(c.t)}</th>`).join('')}</tr></thead><tbody>` +
      rs.map(r => `<tr>${cols.map(c => `<td class="${c.n ? 'n' : ''}">${c.f ? c.f(r[c.k], r) : h(r[c.k] ?? '')}</td>`).join('')}</tr>`).join('') + '</tbody></table>' +
      (total > per ? `<div class="tools"><button class="small" data-p="-1">previous</button><span class="muted">${page * per + 1}-${Math.min((page + 1) * per, total)} of ${num(total)}</span><button class="small" data-p="1">next</button></div>` : '');
    el.querySelectorAll('th').forEach(th => th.onclick = () => { const k = th.dataset.k; if (sort === k) asc = !asc; else { sort = k; asc = false; } page = 0; render(); });
    el.querySelectorAll('button[data-p]').forEach(b => b.onclick = () => { page = Math.max(0, Math.min(Math.ceil(total / per) - 1, page + Number(b.dataset.p))); render(); });
  }
  render(); return { update(newRows) { rows = newRows; page = 0; render(); } };
}
function chips(sel, items, onChange) {
  const on = new Set(items);
  $(sel).innerHTML = items.map(i => `<span class="chip on" data-s="${i}" style="border-color:${CS[i]}">${dot(CS[i], i)}</span>`).join('');
  $(sel).querySelectorAll('.chip').forEach(c => c.onclick = () => { c.classList.toggle('on'); on.has(c.dataset.s) ? on.delete(c.dataset.s) : on.add(c.dataset.s); onChange(); });
  return on;
}

// Overview cards.
const S = D.summary, sc = S.system_calls, si = S.instructions, sx = S.xdk, sg = S.gpu;
$('#overview-cards').innerHTML = `
  <div class="card"><b>${num(sc.native + sc.ported)} / ${num(sc.total)}</b><span>system calls native or ported (${pct(sc.native + sc.ported, sc.total)}); ${num(sc.runnable)} run on the reference. Checked in a game: ${num(sc.proof.game || 0)}; by unit tests only: ${num(sc.proof.unit || 0)}; no record yet: ${num(sc.proof.unrecorded || 0)}. ${num(sc.uncertain)} more written with an uncertain contract (not counted)</span></div>
  <div class="card"><b>${num(sc.used_by_titles)}</b><span>system calls the ${Object.keys(S.titles).length} known titles import</span></div>
  ${(() => { const [n, t] = Object.entries(S.titles).sort((a, b) => (b[1].mvp_native / b[1].mvp_total) - (a[1].mvp_native / a[1].mvp_total))[0];
             return `<div class="card"><b>${t.mvp_native} / ${t.mvp_total}</b><span>MVP: system calls (graphics and audio aside) native for ${h(n)}, the closest title (${pct(t.mvp_native, t.mvp_total)})</span></div>`; })()}
  <div class="card"><b>${num(si.native)} / ${num(si.total)}</b><span>instruction ids native (run in a title); ${num(si.translated)} more translated, tested and benched, not run in a title yet; ${num(si.translated_unknown)} translated with a case the manuals leave undefined; ${num(si.reference)} on the reference recompiler</span></div>
  <div class="card"><b>${num(sx.native + sx.ported)} / ${num(sx.total)}</b><span>named XDK library functions native; ${num(sx.title_code || 0)} more written but kept as the title's code, measured faster (not counted)</span></div>
  <div class="card"><b>${num(sg.native)} / ${num(sg.counted)}</b><span>GPU units native and tested (of ${num(sg.counted)} with a source); ${num(sg.nosource)} without a source, not counted</span></div>
  <div class="card"><b>${S.toolkit.done} / ${S.toolkit.components}</b><span>toolkit components done (${S.toolkit.in_progress} in progress)</span></div>`;

// System calls.
{
  const cols = [{k:'library',t:'Library'},{k:'name',t:'Export',f:v=>`<code>${h(v)}</code>`},{k:'ordinal',t:'Ordinal',n:1,f:v=>v==null?'':'0x'+v.toString(16).toUpperCase()},{k:'group',t:'Area'},
                {k:'state',t:'State',f:v=>dot(CS[v], v)},{k:'proof',t:'Checked by'},{k:'reference',t:'Reference'},{k:'n',t:'Titles',n:1,f:(v,r)=>v ? `${v} <span class="muted">(${r.titles.join(', ')})</span>` : '<span class="muted">0</span>'},
                {k:'sites',t:'Call sites',n:1,f:v=>v ? num(v) : ''},{k:'priority',t:'Priority',n:1,f:v=>`<span class="muted">${num(v)}</span>`},{k:'mvp',t:'MVP',f:(v,r)=>r.gfx ? '<span class="muted">gfx / audio</span>' : (r.n ? 'yes' : '')},{k:'note',t:'Note',f:v=>v ? `<span class="muted">${h(v)}</span>` : ''}];
  const rows = D.calls.map(r => ({...r, n: r.titles.length, priority: r.titles.length * 100000 + r.sites}));
  let t = null;
  const on = chips('#calls-chips', ['native','ported','uncertain','reference','stub','missing'], apply);
  function apply() {
    const q = $('#calls-q').value.trim().toLowerCase(), used = $('#calls-used').checked;
    const rs = rows.filter(r => on.has(r.state) && (!used || r.n) && (!q || (r.name + ' ' + r.group + ' ' + r.library).toLowerCase().includes(q)));
    t ? t.update(rs) : t = table('#calls', cols, rs, {sort:'priority', page:200}); $('#calls-info').textContent = `${num(rs.length)} of ${num(rows.length)}`;
  }
  $('#calls-q').oninput = apply; $('#calls-used').onchange = apply; apply();
}
// Instructions.
{
  const cols = [{k:'family',t:'Family'},{k:'mnemonic',t:'Mnemonic',f:v=>`<code>${h(v)}</code>`},{k:'id',t:'Id',f:v=>`<span class="muted">${h(v)}</span>`},{k:'state',t:'State',f:v=>dot(CS[v], v)},
                {k:'used',t:'Used (occurrences)',n:1,f:(v,r)=>v ? `${num(v)} <span class="muted">(${Object.entries(r.titles).map(([t,c])=>t+' '+num(c)).join(', ')})</span>` : '<span class="muted">0</span>'}];
  let t = null;
  const on = chips('#ins-chips', ['native','translated','translated_unknown','reference','not_xenon','missing'], apply);
  function apply() {
    const q = $('#ins-q').value.trim().toLowerCase(), used = $('#ins-used').checked;
    const rs = D.instructions.filter(r => on.has(r.state) && (!used || r.used) && (!q || (r.mnemonic + ' ' + r.id + ' ' + r.family).toLowerCase().includes(q)));
    t ? t.update(rs) : t = table('#instructions', cols, rs, {sort:'used', page:200}); $('#ins-info').textContent = `${num(rs.length)} of ${num(D.instructions.length)}`;
  }
  $('#ins-q').oninput = apply; $('#ins-used').onchange = apply; apply();
}
// GPU.
{
  const cols = [{k:'family',t:'Family'},{k:'name',t:'Unit',f:v=>`<code>${h(v)}</code>`},{k:'value',t:'Value',n:1,f:v=>v==null?'':'0x'+v.toString(16).toUpperCase()},
                {k:'state',t:'State',f:v=>dot(CS[v], v)},{k:'note',t:'Why',f:v=>v?h(v):''}];
  let t = null;
  const on = chips('#gpu-chips', ['native','reference','missing','nosource'], apply);
  function apply() {
    const q = $('#gpu-q').value.trim().toLowerCase();
    const rs = D.gpu.filter(r => on.has(r.state) && (!q || (r.name + ' ' + r.family).toLowerCase().includes(q)));
    t ? t.update(rs) : t = table('#gpu', cols, rs, {sort:'family', asc:true, page:400}); $('#gpu-info').textContent = `${num(rs.length)} of ${num(D.gpu.length)}`;
  }
  $('#gpu-q').oninput = apply; apply();
}
// Usable in a game.
{
  const against = r => [...r.wrong_for.map(t => t + ' (wrong)'), ...r.slower_in.map(t => t + ' (slower)')];
  const rows = D.usable.map(r => ({...r, proofs: r.proven_in.length, against: against(r).join(', '), speed: r.perf.speed ? r.perf.speed[0] : 0}));
  const families = [...new Set(rows.map(r => r.family))].map(family => {
    const rs = rows.filter(r => r.family === family), n = s => rs.filter(r => r.state === s).length;
    return {family, total: rs.length, proven: n('proven'), to_review: n('to_review'), proven_before_change: n('proven_before_change'), to_prove: n('to_prove'), title_code: n('title_code'), against: rs.filter(r => r.against).length};
  });
  table('#usable-families', [{k:'family',t:'Family'},{k:'total',t:'Natives',n:1},{k:'proven',t:'Proven',n:1,f:(v,r)=>`${bar(v, r.total - r.title_code)} <span class="muted">${v}</span>`},{k:'to_review',t:'To review',n:1},{k:'proven_before_change',t:'Proven before change',n:1},{k:'to_prove',t:'To prove',n:1},
                             {k:'title_code',t:"Title's code kept",n:1},{k:'against',t:'Wrong or slower for a title',n:1}], families);
  const cols = [{k:'family',t:'Family'},{k:'native',t:'Native',f:v=>`<code>${h(v)}</code>`},{k:'state',t:'State',f:v=>dot(CS[v], v.replaceAll('_', ' '))},{k:'proofs',t:'Proven in',n:1,f:(v,r)=>{ const all = [...r.proven_in, ...r.to_review_in.map(t => t + ' to review'), ...r.proven_before_change_in.map(t => t + ' before ' + r.changed)]; return `${v} <span class="muted" style="white-space:normal;display:inline-block;max-width:360px;vertical-align:top">${all.length ? '(' + h(all.join(', ')) + ')' : ''}</span>`; }},
                {k:'against',t:'Wrong or slower for',f:v=>h(v)},{k:'speed',t:"Against the title's code",n:1,f:(v,r)=>r.perf.speed ? (r.perf.speed[0] === r.perf.speed[1] ? v : r.perf.speed.join('-')) + 'x' : '<span class="muted">unknown</span>'},{k:'arrived',t:'Since',f:v=>h(v)}];
  let t = null;
  const on = chips('#usable-chips', ['proven','to_review','proven_before_change','to_prove','title_code'], apply);
  function apply() {
    const q = $('#usable-q').value.trim().toLowerCase(), only = $('#usable-against').checked;
    const rs = rows.filter(r => on.has(r.state) && (!only || r.against) && (!q || (r.native + ' ' + r.family + ' ' + Object.keys(r.known_in).join(' ')).toLowerCase().includes(q)));
    t ? t.update(rs) : t = table('#usable', cols, rs, {sort:'proofs', page:100}); $('#usable-info').textContent = `${num(rs.length)} of ${num(rows.length)}`;
  }
  $('#usable-q').oninput = apply; $('#usable-against').onchange = apply; apply();
}
// XDK.
table('#xdk', [{k:'library',t:'Library'},{k:'name',t:'Function',f:v=>`<code>${h(v)}</code>`},{k:'any360',t:'State',f:v=>dot(CS[v], v)},
               {k:'titles',t:'Known at',f:v=>Object.entries(v).map(([t,a])=>`${h(t)} <code>${h(a)}</code>`).join(', ')},{k:'note',t:'Note',f:v=>`<span class="muted">${h(v||'')}</span>`}], D.xdk, {sort:'library', asc:true});
table('#xdk-titles', [{k:'title',t:'Title',f:(v,r)=>h(v)+(r.optional?` <span class="muted" title="${h(r.optional)}">(Any360 build is optional: ${h(r.optional)})</span>`:'')},{k:'category',t:'Category'},{k:'total',t:'In the title',n:1,f:num},{k:'ported',t:'Ported',n:1,f:num},{k:'x100',t:'100x',n:1,f:num},{k:'limit',t:'At limit',n:1,f:num},{k:'waiting',t:'Waiting for the in-game check',n:1,f:num}],
      Object.entries(S.libraries.by_title).flatMap(([t,cs])=>Object.entries(cs).map(([c,v])=>({title:t,category:c,total:v.total,ported:v.ported,x100:v['100x'],limit:v.limit,waiting:v.waiting||0,optional:v.optional||''}))), {sort:'ported'});
table('#xdk-unnamed', [{k:'title',t:'Title'},{k:'range',t:'Library range'},{k:'functions',t:'Functions',n:1,f:num}],
      Object.entries(sx.unnamed_by_title).flatMap(([title, ranges]) => Object.entries(ranges).map(([range, functions]) => ({title, range, functions}))), {sort:'functions'});
// Sources.
table('#sources', [{k:'title',t:'Title',f:(v,r)=>(D.repos[v] || r.source) ? `<a href="${D.repos[v] || r.source}">${h(v)}</a>` : h(v)},
                   {k:'mvp',t:'MVP (sys calls native)',n:1,f:(v,r)=>`${bar(r.mvp_native, r.mvp_total)} <span class="muted">${r.mvp_native}/${r.mvp_total}</span>`},
                   {k:'imports',t:'System calls imported',n:1,f:(v,r)=>`${num(v)} <span class="muted">(${r.imports_native} native)</span>`},
                   {k:'sites',t:'Call sites native',n:1,f:(v,r)=>v ? `${pct(r.sites_native, v)} <span class="muted">of ${num(v)}</span>` : '<span class="muted">import list only</span>'},
                   {k:'mnemonics',t:'Mnemonics used',n:1,f:num},{k:'instructions',t:'Instructions in code',n:1,f:num},{k:'unnamed_library_functions',t:'Unnamed library functions',n:1,f:num}],
      Object.entries(S.titles).map(([title, t]) => ({title, mvp: t.mvp_native / t.mvp_total, ...t})), {sort:'mvp'});
// Toolkit.
table('#toolkit', [{k:'area',t:'Stage / area'},{k:'name',t:'Component'},{k:'state',t:'State',f:v=>dot(SC[v]||'#6e7681', v)},{k:'source',t:'Comes from',f:v=>`<span class="muted">${h(v)}</span>`},{k:'note',t:'Note',f:v=>`<span class="muted">${h(v)}</span>`}], D.components, {sort:'area', asc:true});
table('#patches', [{k:'set',t:'Patch set'},{k:'area',t:'SDK area'},{k:'count',t:'Patches',n:1}], Object.entries(D.patches).flatMap(([set, areas]) => Object.entries(areas).map(([area, count]) => ({set, area, count}))), {sort:'count'});
// Tabs.
document.querySelectorAll('.tab').forEach(b => b.onclick = () => { document.querySelectorAll('.tab').forEach(x => x.classList.toggle('active', x === b)); document.querySelectorAll('.panel').forEach(p => p.classList.toggle('active', p.id === 'panel-' + b.dataset.tab)); if (location.hash !== '#' + b.dataset.tab) history.replaceState(null, '', '#' + b.dataset.tab); });
const goHash = () => { const b = document.querySelector(`.tab[data-tab="${location.hash.slice(1)}"]`); if (b && !b.classList.contains('active')) { b.click(); window.scrollTo(0, 0); } };
window.addEventListener('hashchange', goHash); goHash();
document.querySelectorAll('.map a').forEach(a => a.onclick = e => { e.preventDefault(); location.hash = a.getAttribute('href').split('#')[1] || 'overview'; });
</script>
</body></html>
'''

if __name__ == '__main__':
    main()
