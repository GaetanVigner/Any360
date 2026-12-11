import re, subprocess, sys

repo = sys.argv[1]
out = sys.argv[2]


def git(*a):
    return subprocess.run(['git', '-C', repo, *a], capture_output=True, text=True, encoding='utf-8',
                          errors='replace').stdout


commits = git('log', '--reverse', '--format=%h|%ad|%s', '--date=short', '--', 'simpsons/generated/default').splitlines()
define = re.compile(r'^\+\s*(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|PPC_FUNC)\((?:__imp__)?(sub_[0-9A-F]{8}|[A-Za-z_]\w*)\)')
hunk = re.compile(r'^@@ .*? @@.*?(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|PPC_FUNC)\((?:__imp__)?(sub_[0-9A-F]{8}|[A-Za-z_]\w*)\)')
toml_fn = re.compile(r'^\+\s*\[?\s*(?:address|addr)?\s*=?\s*.*?(0x[0-9A-Fa-f]{8})')
lines = ['# Simpsons fork: hand-made changes in generated code that a regeneration loses', '',
         'From the git history of the fork\'s `simpsons/generated/default` (fork commit 3aba5004). The first commit',
         '(d353791f) is the baseline generation and is not listed. For each later commit: functions it adds',
         '(definitions added to generated code) and functions whose existing bodies it edits (diff hunks inside them).',
         '']
total_added = set()
total_edited = set()
for c in commits:
    h, date, subj = c.split('|', 2)
    if h.startswith('d353791'):
        continue
    diff = git('show', '--format=', '-U0', h, '--', 'simpsons/generated/default')
    added, edited = [], set()
    for line in diff.splitlines():
        m = define.match(line)
        if m:
            added.append(m.group(1))
            continue
        m = hunk.match(line)
        if m:
            edited.add(m.group(1))
    edited -= set(added)
    toml = git('show', '--format=', '-U0', h, '--', 'simpsons/functions_patch.toml')
    toml_n = sum(1 for l in toml.splitlines() if l.startswith('+') and not l.startswith('+++') and '0x' in l)
    total_added.update(added)
    total_edited.update(edited)
    lines.append(f'## {h} ({date}) {subj}')
    lines.append('')
    lines.append(f'- added to generated code: {len(added)} functions' + (f'; functions_patch.toml lines added: {toml_n}' if toml_n else ''))
    lines.append(f'- existing bodies edited: {len(edited)} functions')
    if added:
        lines.append('')
        lines.append('Added: ' + ', '.join(added))
    if edited:
        lines.append('')
        lines.append('Edited: ' + ', '.join(sorted(edited)))
    lines.append('')
lines.insert(6, f'Total: {len(total_added)} functions added by hand, {len(total_edited)} existing bodies edited.')
lines.insert(7, '')
open(out, 'w', encoding='utf-8', newline='\n').write('\n'.join(lines) + '\n')
print(f'{len(total_added)} added, {len(total_edited)} edited')
