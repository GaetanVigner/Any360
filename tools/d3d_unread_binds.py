#!/usr/bin/env python3
"""D3D natives a title binds although its d3d_layout.h leaves a field they need unread (0xFFFFFFFF). Such a native
declines the calls that need the field, every one for most natives, and the title's own code runs: correct, but no
native, and nothing says so in play.

What a native needs is read from Any360's own sources, never listed by hand: the fields its code hands to LayoutHas,
DeviceField, FieldRead and SetterNeeds or compares with kD3dUnread, the groups of dirty bits it marks, and those of the
functions it calls with the layout. A field needed on one of its paths only counts too. The helpers that mark dirty bits
index dirty_word and dirty_top by the group of the mask they are given: the groups are those of the masks a native names.
A field asked for only when another has some value (`l.query_pending < 2 || l.tiling_pending[0] != kD3dUnread`) counts
when the title's layout has that value, or does not say.

  python -I tools/d3d_unread_binds.py --check-binds <target> <generated> <sources.txt> <source dir> [<stamp>]
Prints a warning for each such binding of the target's sources (one path a line in <sources.txt>, relative to <source
dir>), with the function's address and the fields, then writes <stamp> (any360_check_binds, in a title's build). It never
fails: the title runs right. A target with no d3d_layout.h has the reference's layout, every field of which is read.

  python -I tools/d3d_unread_binds.py --port <source folder> [<title>]
The same on a folder of sources, against titles/<title>/d3d_layout.json when a title is given.
  python -I tools/d3d_unread_binds.py --needs <native>
Standard library only, Python 3.8.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import d3d_dirty  # noqa: E402
import d3d_draw_up  # noqa: E402  (the header a target is built with)
import xaudio_bindings  # noqa: E402

XDK = [ROOT / 'layer/xdk/include/any360/xdk' / n for n in ('d3d.h', 'd3d_state.h', 'd3d_buffer.h')]
HOST = [ROOT / 'layer/host/rexglue/include/any360/host' / n for n in ('xdk_natives.h', 'd3d_draw.h')]
UNREAD = re.compile(r'\bl\.(\w+(?:\[\d+\])?)\s*=\s*0[xX][fF]{8}[uU]?\s*;')
FUNCTION = re.compile(r'(?<![\w.>])(~?\w+)\s*\(((?:[^(){};]|\((?:[^()]|\([^()]*\))*\))*)\)\s*(?:const\s*)?(?:noexcept\s*)?\{')
STRUCT = re.compile(r'\bstruct\s+(\w+)([^;{}()]*)\{')
ALIAS = re.compile(r'\b(?:using\s+(\w+)|constexpr\s+D3dField\s+(\w+))\s*=\s*([^;]+);')
DIRTY = re.compile(r'\bconstexpr\s+D3dDirty\s+(\w+)\s*\{([^}]*)\}')
MASK = re.compile(r'\bD3dDirty\s*\{([^{}]*)\}')
CONSTANTS = re.compile(r'\bconstexpr\s+uint32_t\s+(k\w+\s*=\s*\d+\s*(?:,\s*k\w+\s*=\s*\d+\s*)*);')
MASKED = {'dirty_word[mask]', 'dirty_top[mask]'}
CHECK = re.compile(r'\b(LayoutHas|DeviceField|FieldRead)\b')
FIELD = re.compile(r'\b(?:l|layout|g_d3d_layout)\.(\w+(?:\[\w+\])?)')
COMPARED = re.compile(r'\b(?:l|layout|g_d3d_layout)\.(\w+(?:\[\w+\])?)\s*[!=]=\s*(?:\w+::)*kD3dUnread\b')
GUARDED = re.compile(r'\bl\.(\w+)\s*(<|==)\s*(\d+)\s*\|\|\s*l\.(\w+(?:\[\d+\])?)\s*!=\s*(?:\w+::)*kD3dUnread\b')
READ = re.compile(r'\bl\.(\w+(?:\[\d+\])?)\s*=\s*(\d+)[uU]?\s*;')
MEMBER = re.compile(r'&\s*(?:\w+::)*D3dLayout_?::(\w+)')
WORD = re.compile(r'(?<![\w.])(?:\w+::)*(\w+)\b')
BIND = re.compile(r'\b\w*BIND\w*\s*\(\s*(?:0[xX])?([0-9A-Fa-f]{8})\s*,')
VALUE = re.compile(r'\bkLayout\.(\w+(?:\[\d+\])?)')
KEYWORDS = {'if', 'for', 'while', 'switch', 'return', 'sizeof', 'constexpr', 'requires', 'static_assert', 'decltype',
            'alignas', 'noexcept', 'defined'}
SKIPPED = ('variant', 'device_bytes')


def balanced(text, start, pair='{}'):
    """The end of what opens at `start`."""
    depth = 0
    for i in range(start, len(text)):
        depth += (text[i] == pair[0]) - (text[i] == pair[1])
        if depth == 0:
            return i + 1
    return len(text)


def plain(text):
    return xaudio_bindings.COMMENT_OR_STRING.sub(' ', text)


class Sources:
    """The definitions of Any360's sources that take part: name -> texts, the xdk's and the host's apart (a host kind may
    carry the name of an xdk function)."""

    def __init__(self, xdk=None, host=None):
        self.dirty, self.constants = {}, {}
        self.xdk = self.read(xdk if xdk is not None else [p.read_text(encoding='utf-8') for p in XDK])
        self.host = self.read(host if host is not None else [p.read_text(encoding='utf-8') for p in HOST])
        self.known = {}

    def read(self, texts):
        out = {}
        for text in map(plain, texts):
            inside = []
            for m in STRUCT.finditer(text):
                end = balanced(text, m.end() - 1)
                body = text[m.end() - 1:end]
                native = re.search(r'\bstatic\s+bool\s+Native\s*\(', body)
                if native:
                    inside.append((m.start(), end))
                    at = body.index('{', native.end())
                    body = body[at:balanced(body, at)]
                    if re.search(r'\bkTitleCode\s*=\s*true\b', text[m.start():end]):
                        body = ''
                    out.setdefault(m.group(1), []).append(body)
                elif ':' in m.group(2):
                    out.setdefault(m.group(1), []).append(m.group(2))
            for m in FUNCTION.finditer(text):
                if m.group(1) in KEYWORDS or any(a <= m.start() < b for a, b in inside):
                    continue
                out.setdefault(m.group(1), []).append(text[m.end() - 1:balanced(text, m.end() - 1)])
            for m in ALIAS.finditer(text):
                out.setdefault(m.group(1) or m.group(2), []).append(m.group(3))
            for m in CONSTANTS.finditer(text):
                self.constants.update(re.findall(r'(k\w+)\s*=\s*(\d+)', m.group(1)))
            for m in DIRTY.finditer(text):
                self.dirty[m.group(1)] = groups_of(m.group(2))
        return out

    def needs(self, name, host):
        """The fields the definition of `name` needs, `[*]` for an index known in the call only."""
        return self.raw_needs(name, host) - MASKED

    def of_text(self, text, host):
        return self.raw(text, host) - MASKED

    def raw_needs(self, name, host):
        """`needs`, with MASKED where a helper takes its groups from a mask."""
        key = (name, host)
        if key in self.known:
            return self.known[key]
        self.known[key] = found = set()
        for text in (self.host if host else self.xdk).get(name, []):
            found |= self.raw(text, host, name)
        return found

    def raw(self, text, host, name=''):
        found = set()
        for m in CHECK.finditer(text):
            at = m.end()
            if text[at:at + 1] == '<':
                at = angles(text, at)
            at += len(text[at:]) - len(text[at:].lstrip())
            if text[at:at + 1] == '(':
                found |= {self.field(f) for f in FIELD.findall(text[at:balanced(text, at, '()')])}
        found |= {f'{f}?{by}{test}{value}' for by, test, value, f in GUARDED.findall(text)}
        found |= {self.field(f) for f in COMPARED.findall(GUARDED.sub(' ', text))}
        for mask in MASK.findall(text):
            found |= groups_of(mask)
        if 'SetterNeeds' in text or name.startswith('k') or 'RenderStateField' in text:
            found |= set(MEMBER.findall(text))
        if name.startswith('k') and name not in self.dirty:
            found |= field_descriptor(text)
        for word in set(WORD.findall(text)) - {name}:
            if word in self.dirty:
                found |= self.dirty[word]
            elif word in KEYWORDS or word in ('LayoutHas', 'DeviceField', 'FieldRead', 'SetterNeeds', 'D3dLayout'):
                continue
            elif host and word in self.host and not re.search(r'xdk::(?:detail::)?%s\b' % word, text):
                found |= self.raw_needs(word, True)
            elif word in self.xdk:
                found |= self.raw_needs(word, False)
        return found - set(SKIPPED)

    def field(self, name):
        m = re.fullmatch(r'(\w+)\[([A-Za-z_]\w*)\]', name)
        if not m:
            return name
        index = self.constants.get(m.group(2), 'mask' if m.group(1) in ('dirty_word', 'dirty_top') else '*')
        return f'{m.group(1)}[{index}]'


def angles(text, start):
    """The end of the template arguments that open at `start`."""
    depth = 0
    for i in range(start, len(text)):
        depth += (text[i] == '<') - (text[i] == '>')
        if depth == 0:
            return i + 1
    return len(text)


def number(expression):
    text = re.sub(r'(?<=[0-9A-Fa-f])[uUlL]+\b', '', expression.replace('uint64_t', ''))
    return eval(text, {'__builtins__': {}}) if re.fullmatch(r'[\s0-9A-Fa-fxX()|<]+', text) else 0


def groups_of(initializer):
    """The dirty_word and dirty_top fields of the groups a D3dDirty{.state = ..., ...} is in."""
    out = set()
    for word, expression in re.findall(r'\.(state|fetch|constant)\s*=\s*([^,]+)', initializer):
        out |= group_fields({'state': 16, 'fetch': 24, 'constant': 32}[word], number(expression))
    return out


def group_fields(word, bits):
    return {f'{f}[{i}]' for i, (_, at, top, width, _) in enumerate(d3d_dirty.GROUPS)
            if at == word and bits & (((1 << width) - 1) << (top + 1 - width)) for f in ('dirty_word', 'dirty_top')}


def field_descriptor(text):
    """The groups a D3dField (`Set(&D3dLayout::x, 3, 1, 0x100)`) marks, and the field its maker names."""
    m = re.match(r'\s*(\w+)\s*\((.*)\)\s*$', text, re.S)
    if not m:
        return set()
    if m.group(1).startswith('Stage'):
        marks = set() if 'Get' in m.group(1) or m.group(1) == 'StageByte' else group_fields(24, 0xFFFFFFFF)
        return marks | (set() if MEMBER.search(text) else {'fetch_constants'})
    if m.group(1) == 'Wrap':
        return group_fields(16, 0x2000) | {'wrapping'}
    return group_fields(16, number(m.group(2).split(',')[-1])) if m.group(1) in ('Set', 'Store', 'Byte') else set()


def missing(needs, unread, arguments='', values=None):
    """The fields of `needs` unread, `values` the layout's read ones; an index the binding's template arguments give (true: 1, false: 0) is that one's."""
    chosen = re.findall(r'<\s*(true|false)\s*>', arguments)
    out = set()
    for f in needs:
        f, _, guard = f.partition('?')
        if guard and holds(guard, values or {}):
            continue
        if f.endswith('[*]'):
            index = {'true': '1', 'false': '0'}.get(chosen[0]) if chosen else r'\d+'
            out |= {u for u in unread if re.fullmatch(re.escape(f[:-3]) + r'\[%s\]' % index, u)}
        elif f in unread or f + '[0]' in unread:
            out.add(f)
    return out


def holds(guard, values):
    """Whether `<field><test><number>` is true of a layout; False when it does not have the field."""
    by, test, limit = re.fullmatch(r'(\w+)(<|==)(\d+)', guard).groups()
    return by in values and (values[by] < int(limit) if test == '<' else values[by] == int(limit))


def natives_bound(code):
    """[(line, address, the binding's text after the address)] of a C++ source; a definition of a macro is not one."""
    def blank(m):
        return re.sub(r'[^\n]', ' ', m.group(0))
    code = xaudio_bindings.DEFINE.sub(blank, xaudio_bindings.COMMENT_OR_STRING.sub(blank, code))
    out = []
    for m in BIND.finditer(code):
        start = code.index('(', m.start())
        out.append((code.count('\n', 0, m.start()) + 1, m.group(1).upper(), code[m.end():balanced(code, start, '()') - 1]))
    return out


def unread_of(header):
    return set(UNREAD.findall(plain(header)))


def values_of(header):
    return {f: int(v) for f, v in READ.findall(plain(header))}


def check(sources, texts, unread, values=None):
    """[(path, line, address, native, fields)] of the bindings that need an unread field."""
    out = []
    for path, text in texts:
        for line, address, bound in natives_bound(text):
            fields = missing(set(VALUE.findall(bound)), unread)
            names = [w for w in WORD.findall(bound) if w in sources.host]
            for name in names:
                fields |= missing(sources.needs(name, True), unread, bound, values)
            for name in WORD.findall(bound):
                if name.startswith('k') and name in sources.xdk and name not in sources.host:
                    fields |= missing(sources.needs(name, False), unread, bound, values)
            if fields:
                out.append((path, line, address, bound.strip(), sorted(fields)))
    return out


def report(target, found):
    return ['%s:%d: warning: %s: sub_%s is bound to %s, but the title\'s layout does not have %s: the calls that need %s are '
            'left to the title\'s code (titles/<title>/d3d_layout_read.json in Any360)' % (
                path, line, target, address, re.sub(r'\s+', ' ', bound), ', '.join(fields),
                'it' if len(fields) == 1 else 'them') for path, line, address, bound, fields in found]


def write_check(args):
    if len(args) not in (4, 5):
        sys.exit(__doc__)
    target, generated, listed, source_dir = args[:4]
    paths = [Path(source_dir) / s for s in Path(listed).read_text(encoding='utf-8').split('\n') if s]
    skip = Path(generated).resolve()
    paths = [p for p in paths if skip not in p.resolve().parents and p.is_file()]
    header = d3d_draw_up.header_of(paths)
    layout = header.read_text(encoding='utf-8', errors='replace') if header else ''
    unread = unread_of(layout)
    texts = [(p, p.read_text(encoding='utf-8', errors='replace')) for p in paths if p.name != d3d_draw_up.LAYOUT]
    found = check(Sources(), texts, unread, values_of(layout)) if unread else []
    for line in report(target, found):
        print(line)
    print('%s: %d D3D bindings on a field its layout leaves unread' % (target, len(found)))
    if len(args) == 5:
        Path(args[4]).write_text('', encoding='utf-8')
    return 0


def port(args):
    folder = Path(args[0])
    paths = [p for p in sorted(folder.rglob('*')) if p.suffix in ('.cpp', '.h', '.inc')]
    if len(args) == 2:
        import d3d_layout_header
        layout = d3d_layout_header.title_header(args[1])
    else:
        header = next((p for p in paths if p.name == d3d_draw_up.LAYOUT), None)
        layout = header.read_text(encoding='utf-8', errors='replace') if header else ''
    unread = unread_of(layout)
    texts = [(p, p.read_text(encoding='utf-8', errors='replace')) for p in paths if p.name != d3d_draw_up.LAYOUT]
    found = check(Sources(), texts, unread, values_of(layout))
    print('\n'.join(report(args[1] if len(args) == 2 else folder.name, found)))
    print('%d bindings, %d fields unread' % (len(found), len(unread)))
    return 0


def main():
    args = sys.argv[1:]
    if args[:1] == ['--check-binds']:
        return write_check(args[1:])
    if args[:1] == ['--port'] and len(args) in (2, 3):
        return port(args[1:])
    if args[:1] == ['--needs'] and len(args) == 2:
        print(', '.join(sorted(Sources().needs(args[1], True))) or 'none')
        return 0
    sys.exit(__doc__)


if __name__ == '__main__':
    sys.exit(main())
