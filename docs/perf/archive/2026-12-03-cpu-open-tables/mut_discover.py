import shutil, subprocess, sys, tempfile
from pathlib import Path
src = Path('tools/ppc_translate.py').read_text(encoding='utf-8')
mutants = [
    ('a last call does not end the function', '        if following is None and (i.call or i.indirect):\n            continue\n', ''),
    ('any call before a gap ends a block', '        if following is None and (i.call or i.indirect):', '        if i.call or i.indirect:'),
    ('a null word is part of the block', '            if w in (0, 0xFFFFFFFF):\n                break\n            visited.add(address)', '            visited.add(address)'),

    ('table targets do not extend the end', '                        if end <= x < region_end:\n                            end = x + 4\n', ''),
    ('another function start counts as internal', "        return entry <= x < end and (x == entry or x not in starts)", "        return entry <= x < end"),
    ('conditional target not followed', '                    if internal(target):\n                        queue(target)\n', '                    pass\n'),
    ('no .pdata end (region end always)', "    end = entry + lengths[entry] if entry in lengths else region_end", "    end = region_end"),
    ('an open table reads past the function end', "or (count is None and target >= function_end)", ""),
    ('a word 0 entry ends the table', "        targets.append(0 if word_at(image, image_base, target) in (0, 0xFFFFFFFF) else target)", "        if word_at(image, image_base, target) in (0, 0xFFFFFFFF):\n            break\n        targets.append(target)"),
    ('an open table is refused', "    if not targets:\n        return None\n", "    if not targets:\n        return None\n    if count is None:\n        raise Unsupported('open')\n"),
    ('short tables kept', "    if count is not None and len(targets) < count:\n", "    if False:\n"),
    ('unconditional branch does not end a block', "                    if target is not None and internal(target):\n                        queue(target)\n                    break", "                    if target is not None and internal(target):\n                        queue(target)"),
]
caught = 0
for name, old, new in mutants:
    assert old in src, name
    d = Path(tempfile.mkdtemp())
    (d / 'ppc_translate.py').write_text(src.replace(old, new, 1), encoding='utf-8')
    shutil.copy('tools/test_ppc_discover.py', d)
    r = subprocess.run([sys.executable, '-I', str(d / 'test_ppc_discover.py')], capture_output=True, text=True)
    hit = r.returncode != 0
    caught += hit
    print(f'{"caught" if hit else "MISSED"}: {name} | {r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.stderr.strip()[-120:]}')
    shutil.rmtree(d)
print(f'discovery mutants: {caught} of {len(mutants)} caught')
