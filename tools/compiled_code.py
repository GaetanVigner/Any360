"""What the preprocessor leaves of a port's sources: the text without the #if branches that no build of the port compiles
(a macro its repository defines nowhere, `#if 0`). A condition that cannot be decided keeps all its branches."""
import re
import subprocess

CONDITION = re.compile(r'^[ \t]*#[ \t]*(if|ifdef|ifndef|elif|else|endif)\b[ \t]*(.*?)[ \t]*(?://.*|/\*.*)?$')
ANY_IF = re.compile(r'^[ \t]*#[ \t]*if', re.M)
# Never "defined nowhere": what the compiler, the platform, Any360 or the runtime may define.
ELSEWHERE = re.compile(r'_|ANY360_|REX|NDEBUG$|WIN32$|WINVER$')
BUILD_FILES = ('CMakeLists.txt', '*/CMakeLists.txt', '*.cmake', '*.json', '*.ps1', '*.bat', '*.cmd', '*.sh', '*.py',
               '*.yml', '*.yaml', '*.toml', '*.in')


def undefined_macros(texts, top, ref=None):
    """The macros the conditions of `texts` test and the repository `top` defines nowhere (at the commit `ref`, else in
    its files on disk): no #define in a file, no mention in a build file (BUILD_FILES)."""
    tested = set()
    for text in texts:
        if ANY_IF.search(text):
            for line in text.splitlines():
                m = CONDITION.match(line)
                if m:
                    tested |= set(re.findall(r'\b[A-Za-z_]\w*', m.group(2))) - {'defined'}

    def absent(pattern, *files):
        cmd = ['git', '-C', str(top), 'grep', '-qE', *([] if ref else ['--untracked']), '-e', pattern,
               *([ref] if ref else []), '--', *files]
        return subprocess.run(cmd, capture_output=True).returncode == 1
    return {m for m in tested if not ELSEWHERE.match(m)
            and absent(rf'#[[:space:]]*define[[:space:]]+{m}([^A-Za-z0-9_]|$)', ':/')
            and absent(rf'(^|[^A-Za-z0-9_])D?{m}([^A-Za-z0-9_]|$)', *(f':/{f}' for f in BUILD_FILES))}


def value(condition, undefined):
    """True, False or None (not known): an #if's condition, the macros of `undefined` being defined nowhere."""
    condition = condition.strip()
    if '||' in condition or '&&' in condition:
        if condition.count('(') != len(re.findall(r'\bdefined\s*\(\s*\w+\s*\)', condition)):
            return None  # it has groups of its own
        operator, settles = ('||', True) if '||' in condition else ('&&', False)
        values = [value(part, undefined) for part in condition.split(operator)]
        return settles if settles in values else None if None in values else not settles
    m = re.fullmatch(r'(!?)\s*(?:defined\s*(?:\(\s*(\w+)\s*\)|(\w+))|(\w+))', condition)
    if not m:
        return None
    name = m.group(2) or m.group(3) or m.group(4)
    known = False if name in undefined else name != '0' if name in ('0', '1') else None
    return known if known is None or not m.group(1) else not known


def compiled(text, undefined):
    """`text` with the lines of the branches no build compiles left empty (its lines keep their numbers)."""
    if not ANY_IF.search(text):
        return text
    out, stack = [], []  # a frame: whether this branch may be compiled, whether one before it certainly was
    for line in text.splitlines(True):
        bare = line.rstrip('\r\n')
        m = CONDITION.match(bare)
        word, rest = m.groups() if m else ('', '')
        if word in ('if', 'ifdef', 'ifndef'):
            v = value({'if': rest, 'ifdef': f'defined({rest})', 'ifndef': f'!defined({rest})'}[word], undefined)
            stack.append((v is not False, v is True))
        elif word in ('elif', 'else') and stack:
            v = True if word == 'else' else value(rest, undefined)
            taken = stack[-1][1]
            stack[-1] = (not taken and v is not False, taken or v is True)
        elif word == 'endif' and stack:
            stack.pop()
        out.append(line if m or all(may for may, _ in stack) else line[len(bare):])
    return ''.join(out)
