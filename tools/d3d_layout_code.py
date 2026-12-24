"""The functions a title's D3D layout was read from, as they are in a generated folder: one digest a function, of its
instructions (operands and branch targets kept). tools/d3d_layout_map.py keeps them in titles/<title>/d3d_layout.json
("code"); a title's build compares them with its own code (tools/d3d_layout_header.py --generated).
Standard library only, Python 3.8.
"""
import hashlib
import re
from pathlib import Path

DEFINE = re.compile(rb'^(?:DEFINE_REX_FUNC|PPC_FUNC_IMPL|REX_FUNC)\((?:__imp__)?(sub_[0-9A-F]{8})\)', re.M)


def digest(text):
    lines = (line.strip() for line in text.splitlines())
    asm = [line[3:] for line in lines if line.startswith(b'// ') and not line.startswith(b'// ---')]
    return hashlib.sha256(b'\n'.join(asm)).hexdigest()[:16]


def digests(folders, names):
    """name -> digest of each function of `names` the folders have."""
    names = {n.encode() for n in names}
    out = {}
    for folder in folders:
        for path in sorted(Path(folder).glob('*recomp*.cpp')):
            text = path.read_bytes()
            starts = list(DEFINE.finditer(text))
            for i, m in enumerate(starts):
                if m.group(1) in names:
                    end = starts[i + 1].start() if i + 1 < len(starts) else len(text)
                    out[m.group(1).decode()] = digest(text[m.end():end])
    return out
