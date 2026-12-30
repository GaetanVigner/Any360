"""Every function of an image's `.pdata`, translated by one version of the translator: a line a function, its address
and the SHA-1 of its generated text (or of its Unsupported text).

  python -I functions.py <ppc_translate.py> <image.bin> <xex> <out.txt>"""
import hashlib
import importlib.util
import sys

spec = importlib.util.spec_from_file_location('translator', sys.argv[1])
t = importlib.util.module_from_spec(spec)
spec.loader.exec_module(t)
flow = getattr(t, 'flow', t)
image = open(sys.argv[2], 'rb').read()
libraries = t.import_libraries(sys.argv[3])
sizes = flow.layout(image)[0]
sys.setrecursionlimit(20000)
good = instructions = 0
with open(sys.argv[4], 'w') as out:
    for address in sorted(sizes):
        try:
            addresses = t.discover(image, sizes, address)
            decoded = t.decode_at(image, addresses)
            helpers = {i.target: h for i in decoded if i.target is not None and (h := flow.find_helper(image, i.target))}
            imports = {i.target: m for i in decoded if i.target is not None and i.target not in sizes
                       and (m := flow.find_import(image, i.target, libraries))}
            jumps = {i.target: j for i in decoded if i.target is not None and (j := t.find_jump(image, i.target))}
            text = '\n'.join(t.function_body(f'sub_{address:08X}', decoded, sizes, helpers, imports, jumps))
            good += 1
            instructions += len(decoded)
        except t.Unsupported as e:
            text = f'unsupported: {e}'
        out.write(f'{address:08X} {hashlib.sha1(text.encode()).hexdigest()}\n')
print(f'{len(sizes)} functions, {good} translated ({instructions} instructions), {len(sizes) - good} refused')
