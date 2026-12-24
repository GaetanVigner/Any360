#!/usr/bin/env python3
"""A title's Windows icon (.ico) from its Xbox 360 title image, for the executable a title build links.

    python -I tools/title_icon.py --out <folder> [--png <title.png>] [--xex <default.xex>] [--source-dir <dir>]
                                  [--name <target>]

The title image is the 64x64 PNG the XEX's SPA carries (tools/title_metadata.py reads it; the dashboard showed it).
cmake/any360_title_icon.cmake runs this at configure time for every title executable linking any360_host_rexglue
and links the .res it writes into it, so a title gets its icon with nothing in its own CMakeLists.

Where the image comes from, first found:
    --png                       a PNG given by hand (the CMake cache variable ANY360_TITLE_ICON_PNG)
    --xex                       a XEX given by hand (ANY360_TITLE_XEX)
    <source-dir>/<name>_manifest.toml, then any *_manifest.toml there: the ReXGlue manifest's [entrypoint] file_path,
                                when that XEX exists
    <source-dir>/docs/icon.png, <source-dir>/../docs/icon.png: the icon the title repository commits for its README
                                (titles/<title>/readme.json "icon")

Writes <out>/title.png (the image as found), <out>/title.ico (16, 24, 32, 48, 64, 128 and 256 pixels: 32-bit BMP
entries up to 128, a PNG entry at 256, as Windows' own icons are), <out>/title_icon.rc (`1 ICON "title.ico"`),
<out>/title.res (what a resource compiler makes of that .rc, written here: CMake cannot enable the RC language in
the deferred call that finds the title's executable, and a .res links as it is) and <out>/source.txt. Nothing
is redone while the source and this tool are unchanged. Exit 0: icon written; 3: no image found (stdout says why,
the build goes on without an icon). Standard library only: the PNG is decoded, resampled and encoded here.
"""
from __future__ import annotations

import argparse
import hashlib
import re
import struct
import sys
import zlib
from pathlib import Path

SIZES = (16, 24, 32, 48, 64, 128, 256)
NO_IMAGE = 3
PNG_SIGNATURE = b'\x89PNG\r\n\x1a\n'


# ---- PNG decoding -----------------------------------------------------------------------------------------------

def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    return b if pb <= pc else c


def _unfilter(raw: bytes, width_bytes: int, bpp: int, height: int) -> bytearray:
    out = bytearray(width_bytes * height)
    prev = bytearray(width_bytes)
    pos = 0
    for y in range(height):
        kind = raw[pos]
        line = bytearray(raw[pos + 1:pos + 1 + width_bytes])
        pos += 1 + width_bytes
        if kind == 1:
            for i in range(bpp, width_bytes):
                line[i] = (line[i] + line[i - bpp]) & 0xFF
        elif kind == 2:
            for i in range(width_bytes):
                line[i] = (line[i] + prev[i]) & 0xFF
        elif kind == 3:
            for i in range(width_bytes):
                left = line[i - bpp] if i >= bpp else 0
                line[i] = (line[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif kind == 4:
            for i in range(width_bytes):
                left = line[i - bpp] if i >= bpp else 0
                upleft = prev[i - bpp] if i >= bpp else 0
                line[i] = (line[i] + _paeth(left, prev[i], upleft)) & 0xFF
        elif kind != 0:
            raise ValueError(f'PNG filter type {kind}')
        out[y * width_bytes:(y + 1) * width_bytes] = line
        prev = line
    return out


def decode_png(data: bytes) -> tuple[int, int, bytes]:
    """(width, height, RGBA bytes) of a non-interlaced PNG of any colour type and bit depth."""
    if data[:8] != PNG_SIGNATURE:
        raise ValueError('not a PNG')
    pos, idat, palette, trns = 8, [], None, None
    width = height = depth = ctype = interlace = None
    while pos + 8 <= len(data):
        length, kind = struct.unpack_from('>I4s', data, pos)
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b'IHDR':
            width, height, depth, ctype, _, _, interlace = struct.unpack('>IIBBBBB', body)
        elif kind == b'PLTE':
            palette = body
        elif kind == b'tRNS':
            trns = body
        elif kind == b'IDAT':
            idat.append(body)
        elif kind == b'IEND':
            break
    if width is None or not idat:
        raise ValueError('PNG without IHDR or IDAT')
    if interlace:
        raise ValueError('interlaced PNG')
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}.get(ctype)
    if channels is None or depth not in (1, 2, 4, 8, 16) or (ctype == 3 and depth == 16) or (ctype in (2, 4, 6) and depth < 8):
        raise ValueError(f'PNG colour type {ctype} at {depth} bits')
    bits = channels * depth
    width_bytes = (width * bits + 7) // 8
    rows = _unfilter(zlib.decompress(b''.join(idat)), width_bytes, max(1, bits // 8), height)

    def samples(row: bytes) -> list[int]:
        """One row's samples, 8 bits each (16-bit samples keep their high byte; 1/2/4-bit ones are unpacked)."""
        if depth == 8:
            return list(row)
        if depth == 16:
            return list(row[0::2])
        per = 8 // depth
        mask = (1 << depth) - 1
        return [(row[i // per] >> (8 - depth * (i % per + 1))) & mask for i in range(width * channels)]

    scale = 255 // ((1 << depth) - 1) if depth < 8 and ctype != 3 else 1
    key = None
    if trns is not None and ctype in (0, 2):
        key = tuple(struct.unpack(f'>{len(trns) // 2}H', trns))
        if depth == 16:
            key = tuple(v >> 8 for v in key)
        else:
            key = tuple(v * scale for v in key)
    out = bytearray(width * height * 4)
    o = 0
    for y in range(height):
        s = samples(rows[y * width_bytes:(y + 1) * width_bytes])
        for x in range(width):
            if ctype == 3:
                i = s[x]
                r, g, b = palette[3 * i:3 * i + 3] if palette and 3 * i + 2 < len(palette) else (0, 0, 0)
                a = trns[i] if trns is not None and i < len(trns) else 255
            elif ctype == 0:
                r = g = b = s[x] * scale
                a = 0 if key == (r,) else 255
            elif ctype == 4:
                r = g = b = s[2 * x]
                a = s[2 * x + 1]
            elif ctype == 2:
                r, g, b = s[3 * x:3 * x + 3]
                a = 0 if key == (r, g, b) else 255
            else:
                r, g, b, a = s[4 * x:4 * x + 4]
            out[o:o + 4] = bytes((r, g, b, a))
            o += 4
    return width, height, bytes(out)


# ---- PNG encoding -----------------------------------------------------------------------------------------------

def _chunk(kind: bytes, body: bytes) -> bytes:
    return struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body) & 0xFFFFFFFF)


def encode_png(width: int, height: int, rgba: bytes) -> bytes:
    """An 8-bit RGBA PNG (filter 0 on every row)."""
    stride = width * 4
    raw = b''.join(b'\x00' + rgba[y * stride:(y + 1) * stride] for y in range(height))
    return (PNG_SIGNATURE + _chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0))
            + _chunk(b'IDAT', zlib.compress(raw, 9)) + _chunk(b'IEND', b''))


# ---- resampling -------------------------------------------------------------------------------------------------

def _weights(src: int, dst: int, offset: float, scale: float) -> list[list[tuple[int, float]]]:
    """For each destination pixel along one axis, the source pixels and weights of a triangle filter as wide as the
    scale needs (bilinear when enlarging, an area-like average when shrinking)."""
    support = max(1.0, 1.0 / scale)
    out = []
    for d in range(dst):
        centre = (d + 0.5 - offset) / scale
        taps = []
        lo, hi = int(centre - support - 1), int(centre + support + 1)
        for s in range(max(lo, 0), min(hi, src - 1) + 1):
            w = 1.0 - abs((s + 0.5 - centre) / support)
            if w > 0:
                taps.append((s, w))
        total = sum(w for _, w in taps)
        if not taps or centre < 0 or centre > src:
            out.append([])  # outside the image: transparent padding
        else:
            out.append([(s, w / total) for s, w in taps])
    return out


def resize(width: int, height: int, rgba: bytes, size: int) -> bytes:
    """The image fitted into a size x size square (aspect kept, centred, transparent around), as RGBA bytes.
    Filtered on premultiplied alpha, so transparent pixels do not bleed their colour into the edges."""
    scale = size / max(width, height)
    xw = _weights(width, size, (size - width * scale) / 2, scale)
    yw = _weights(height, size, (size - height * scale) / 2, scale)
    pre = []
    for i in range(0, len(rgba), 4):
        a = rgba[i + 3] / 255.0
        pre.append((rgba[i] * a, rgba[i + 1] * a, rgba[i + 2] * a, float(rgba[i + 3])))
    rows = []  # horizontal pass: height rows of `size` premultiplied pixels
    for y in range(height):
        base = y * width
        row = []
        for taps in xw:
            r = g = b = a = 0.0
            for s, w in taps:
                p = pre[base + s]
                r += p[0] * w
                g += p[1] * w
                b += p[2] * w
                a += p[3] * w
            row.append((r, g, b, a))
        rows.append(row)
    out = bytearray(size * size * 4)
    for y, taps in enumerate(yw):
        for x in range(size):
            r = g = b = a = 0.0
            for s, w in taps:
                p = rows[s][x]
                r += p[0] * w
                g += p[1] * w
                b += p[2] * w
                a += p[3] * w
            o = (y * size + x) * 4
            if a >= 0.5:
                k = 255.0 / a
                out[o:o + 4] = bytes((min(255, int(r * k + 0.5)), min(255, int(g * k + 0.5)),
                                      min(255, int(b * k + 0.5)), min(255, int(a + 0.5))))
    return bytes(out)


# ---- ICO --------------------------------------------------------------------------------------------------------

def bmp_entry(size: int, rgba: bytes) -> bytes:
    """An icon image as Windows stores small ones: BITMAPINFOHEADER (height doubled for the mask), 32-bit BGRA rows
    bottom-up, then the 1-bit AND mask (set where the pixel is fully transparent)."""
    header = struct.pack('<IiiHHIIiiII', 40, size, size * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    pixels = bytearray()
    mask_stride = ((size + 31) // 32) * 4
    mask = bytearray()
    for y in range(size - 1, -1, -1):
        row = rgba[y * size * 4:(y + 1) * size * 4]
        for x in range(size):
            r, g, b, a = row[4 * x:4 * x + 4]
            pixels += bytes((b, g, r, a))
        bits = bytearray(mask_stride)
        for x in range(size):
            if row[4 * x + 3] == 0:
                bits[x // 8] |= 0x80 >> (x % 8)
        mask += bits
    return header + bytes(pixels) + bytes(mask)


def make_ico(png: bytes, sizes: tuple[int, ...] = SIZES) -> bytes:
    """A multi-size .ico from a PNG: BMP entries below 256 pixels, a PNG entry at 256."""
    width, height, rgba = decode_png(png)
    images = []
    for size in sizes:
        pixels = resize(width, height, rgba, size)
        images.append((size, encode_png(size, size, pixels) if size >= 256 else bmp_entry(size, pixels)))
    out = struct.pack('<HHH', 0, 1, len(images))
    offset = 6 + 16 * len(images)
    blobs = b''
    for size, blob in images:
        dim = 0 if size >= 256 else size
        out += struct.pack('<BBBBHHII', dim, dim, 0, 0, 1, 32, len(blob), offset + len(blobs))
        blobs += blob
    return out + blobs


RT_ICON, RT_GROUP_ICON = 3, 14
LANG_EN_US = 0x0409


def _res_entry(kind: int, name: int, flags: int, data: bytes) -> bytes:
    """One resource of a compiled .res file (RESOURCEHEADER with numeric type and name, then the data, DWORD-aligned)."""
    header = struct.pack('<IIHHHHIHHII', len(data), 32, 0xFFFF, kind, 0xFFFF, name, 0, flags, LANG_EN_US, 0, 0)
    return header + data + b'\0' * (-len(data) % 4)


def make_res(ico: bytes, group: int = 1) -> bytes:
    """The compiled resources `<group> ICON "<ico>"` gives, written directly: an RT_ICON per image (ids 1..n) and the
    RT_GROUP_ICON naming them. A .res links into the executable as it is (no resource compiler needed, so the title
    need not enable the RC language)."""
    _, _, count = struct.unpack_from('<HHH', ico)
    out = b'\0\0\0\0\x20\0\0\0\xff\xff\0\0\xff\xff\0\0' + b'\0' * 16  # the empty entry every .res starts with
    directory = struct.pack('<HHH', 0, 1, count)
    for i in range(count):
        w, h, colors, _, planes, bitcount, length, offset = struct.unpack_from('<BBBBHHII', ico, 6 + 16 * i)
        out += _res_entry(RT_ICON, i + 1, 0x1010, ico[offset:offset + length])
        directory += struct.pack('<BBBBHHIH', w, h, colors, 0, planes, bitcount, length, i + 1)
    return out + _res_entry(RT_GROUP_ICON, group, 0x1030, directory)


def read_ico(data: bytes) -> list[dict]:
    """The entries of an .ico: size, bit count, format ('png' or 'bmp') and the image's own size, checked."""
    reserved, kind, count = struct.unpack_from('<HHH', data)
    if reserved != 0 or kind != 1:
        raise ValueError('not an icon file')
    entries = []
    for i in range(count):
        w, h, _, _, planes, bitcount, length, offset = struct.unpack_from('<BBBBHHII', data, 6 + 16 * i)
        blob = data[offset:offset + length]
        if len(blob) != length:
            raise ValueError(f'entry {i} runs past the end of the file')
        size = w or 256
        if blob[:8] == PNG_SIGNATURE:
            iw, ih, _ = decode_png(blob)
            fmt = 'png'
        else:
            _, iw, ih2, _, bits = struct.unpack_from('<IiiHH', blob)
            ih = ih2 // 2
            if bits != bitcount or length != 40 + iw * ih * 4 + ((iw + 31) // 32) * 4 * ih:
                raise ValueError(f'entry {i}: BMP size or depth does not match its header')
            fmt = 'bmp'
        if (iw, ih) != (size, h or 256):
            raise ValueError(f'entry {i}: {iw}x{ih} image under a {size} entry')
        entries.append({'size': size, 'bitcount': bitcount, 'format': fmt, 'planes': planes})
    return entries


# ---- where the image comes from ---------------------------------------------------------------------------------

def manifest_xex(manifest: Path) -> Path | None:
    """The [entrypoint] file_path of a ReXGlue manifest, relative to the manifest's folder."""
    try:
        text = manifest.read_text(encoding='utf-8')
    except OSError:
        return None
    section = None
    for line in text.splitlines():
        line = line.strip()
        m = re.fullmatch(r'\[\s*([\w.]+)\s*\]', line)
        if m:
            section = m.group(1)
            continue
        m = re.match(r'file_path\s*=\s*"([^"]+)"', line)
        if m and section == 'entrypoint':
            return manifest.parent / m.group(1)
    return None


def find_source(source_dir: Path | None, name: str | None, png: Path | None, xex: Path | None) -> tuple[str, Path] | None:
    """('png' or 'xex', path) of the first image source found, None when there is none."""
    if png:
        return ('png', png) if png.is_file() else None
    if xex:
        return ('xex', xex) if xex.is_file() else None
    if source_dir is None:
        return None
    manifests = sorted(source_dir.glob('*_manifest.toml'))
    if name:
        manifests.sort(key=lambda m: m.name != f'{name}_manifest.toml')
    for manifest in manifests:
        found = manifest_xex(manifest)
        if found and found.is_file():
            return 'xex', found
    for candidate in (source_dir / 'docs' / 'icon.png', source_dir.parent / 'docs' / 'icon.png'):
        if candidate.is_file():
            return 'png', candidate
    return None


def title_png(kind: str, path: Path) -> bytes | None:
    if kind == 'png':
        return path.read_bytes()
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import title_metadata as tm  # noqa: E402
    return tm.Xdbf(tm.Xex(path.read_bytes()).spa()).image(tm.TITLE_IMAGE_ID)


def stamp(kind: str, path: Path) -> str:
    st = path.stat()
    tools = Path(__file__).resolve().parent
    digest = hashlib.sha1()
    for tool in ('title_icon.py', 'title_metadata.py'):
        digest.update((tools / tool).read_bytes())
    return f'{kind}\n{path}\n{st.st_size} {st.st_mtime_ns}\n{digest.hexdigest()}\n'


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    parser.add_argument('--out', type=Path, required=True, help='folder for title.png, title.ico and source.txt')
    parser.add_argument('--png', type=Path, help='the title image, given by hand')
    parser.add_argument('--xex', type=Path, help='the XEX to read the title image from, given by hand')
    parser.add_argument('--source-dir', type=Path, help="the title's source folder (its *_manifest.toml)")
    parser.add_argument('--name', help='the executable target: <name>_manifest.toml is read first')
    args = parser.parse_args(argv)

    args.out.mkdir(parents=True, exist_ok=True)
    ico, png_out, source_txt = args.out / 'title.ico', args.out / 'title.png', args.out / 'source.txt'
    res, rc = args.out / 'title.res', args.out / 'title_icon.rc'
    found = find_source(args.source_dir, args.name, args.png, args.xex)
    if found is None:
        for stale in (ico, png_out, source_txt, res, rc):
            if stale.exists():
                stale.unlink()
        print(f'no title image: no --png/--xex, no *_manifest.toml with an existing XEX and no docs/icon.png in '
              f'{args.source_dir} (set ANY360_TITLE_XEX or ANY360_TITLE_ICON_PNG)')
        return NO_IMAGE
    kind, path = found
    mark = stamp(kind, path)
    if ico.exists() and res.exists() and source_txt.exists() and source_txt.read_text(encoding='utf-8') == mark:
        print(f'title icon up to date ({path})')
        return 0
    try:
        png = title_png(kind, path)
        if png is None:
            raise ValueError('the XEX has no title image')
        data = make_ico(png)
    except (ValueError, OSError, struct.error, zlib.error, NotImplementedError) as error:
        for stale in (ico, png_out, source_txt, res, rc):
            if stale.exists():
                stale.unlink()
        print(f'no title image: {path}: {error}')
        return NO_IMAGE
    png_out.write_bytes(png)
    ico.write_bytes(data)
    res.write_bytes(make_res(data))
    rc.write_text('1 ICON "' + str(ico.resolve()).replace('\\', '/') + '"\n', encoding='utf-8')
    source_txt.write_text(mark, encoding='utf-8')
    w, h, _ = decode_png(png)
    print(f'title icon from {path} ({w}x{h}): {ico} ({len(data)} bytes, {", ".join(map(str, SIZES))})')
    return 0


if __name__ == '__main__':
    sys.exit(main())
