"""Tests for tools/title_icon.py and cmake/any360_title_icon.cmake.

    python -I tools/test_title_icon.py
    ANY360_TITLE_ICON_EXE=... ANY360_TITLE_ICON_RC_EXE=... ANY360_TITLE_ICON_OWN_EXE=... python -I tools/test_title_icon.py
                                                                                      (ctest sets the three)

The executables are layer/gfx's title_icon_probe (the helper's .res linked in), title_icon_rc_probe (the helper's .rc
compiled by the resource compiler) and title_icon_own_probe (a target with its own icon .rc: the helper leaves it
alone, so it links with one icon group); their resources are read here with a small PE reader.
"""
import os
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import title_icon as ti  # noqa: E402

FIXTURE = Path(__file__).resolve().parent.parent / 'layer' / 'gfx' / 'tests' / 'data' / 'title_icon_fixture.png'
RT_ICON, RT_GROUP_ICON = 3, 14


def png(width, height, ctype, rows, depth=8, palette=None, trns=None, filters=None):
    """A PNG written by hand (independent of title_icon.encode_png): rows of raw sample bytes."""
    raw = b''.join(bytes([(filters or [0] * height)[y]]) + rows[y] for y in range(height))
    chunks = [(b'IHDR', struct.pack('>IIBBBBB', width, height, depth, ctype, 0, 0, 0))]
    if palette:
        chunks.append((b'PLTE', palette))
    if trns:
        chunks.append((b'tRNS', trns))
    chunks += [(b'IDAT', zlib.compress(raw)), (b'IEND', b'')]
    return ti.PNG_SIGNATURE + b''.join(struct.pack('>I', len(b)) + k + b + struct.pack('>I', zlib.crc32(k + b))
                                       for k, b in chunks)


def rgba_png(width=64, height=64):
    rows = [bytes(v for x in range(width) for v in (x * 4, y * 4, 128, 0 if x < 8 else 255)) for y in range(height)]
    return png(width, height, 6, rows)


def pe_resources(path):
    """{type: {name: [(lang, bytes)]}} of a PE file's resource section (numeric types and names only)."""
    data = Path(path).read_bytes()
    pe = struct.unpack_from('<I', data, 0x3C)[0]
    assert data[pe:pe + 4] == b'PE\0\0', 'not a PE file'
    sections, opt_size = struct.unpack_from('<HxxxxxxxxxxxxH', data, pe + 6)
    opt = pe + 24
    magic = struct.unpack_from('<H', data, opt)[0]
    dirs = opt + (112 if magic == 0x20B else 96)
    rva, size = struct.unpack_from('<II', data, dirs + 8 * 2)
    assert rva, 'no resource directory'
    table = opt + opt_size
    spans = [struct.unpack_from('<IIII', data, table + 40 * i + 8) for i in range(sections)]

    def at(addr):
        for vsize, vaddr, rsize, raddr in spans:
            if vaddr <= addr < vaddr + max(vsize, rsize):
                return raddr + addr - vaddr
        raise ValueError(f'RVA {addr:#x} in no section')

    base = at(rva)

    def entries(offset):
        named, ids = struct.unpack_from('<HH', data, base + offset + 12)
        for i in range(named + ids):
            name, target = struct.unpack_from('<II', data, base + offset + 16 + 8 * i)
            yield name, target

    out = {}
    for kind, t in entries(0):
        for name, n in entries(t & 0x7FFFFFFF):
            for lang, leaf in entries(n & 0x7FFFFFFF):
                drva, dsize = struct.unpack_from('<II', data, base + leaf)
                out.setdefault(kind, {}).setdefault(name, []).append((lang, data[at(drva):at(drva) + dsize]))
    return out


def icon_groups(path):
    """The icon groups of an executable: {group name: [(size, bitcount, icon id, image)]}."""
    res = pe_resources(path)
    icons = {name: blobs[0][1] for name, blobs in res.get(RT_ICON, {}).items()}
    groups = {}
    for name, blobs in res.get(RT_GROUP_ICON, {}).items():
        blob = blobs[0][1]
        _, kind, count = struct.unpack_from('<HHH', blob)
        assert kind == 1
        rows = []
        for i in range(count):
            w, h, _, _, _, bits, length, icon_id = struct.unpack_from('<BBBBHHIH', blob, 6 + 14 * i)
            assert icon_id in icons and len(icons[icon_id]) == length, f'group entry {i}: RT_ICON {icon_id} missing'
            rows.append((w or 256, bits, icon_id, icons[icon_id]))
        groups[name] = rows
    return groups


class PngTest(unittest.TestCase):
    def test_colour_types(self):
        rgb = png(2, 1, 2, [bytes((10, 20, 30, 40, 50, 60))], trns=struct.pack('>HHH', 40, 50, 60))
        self.assertEqual(ti.decode_png(rgb), (2, 1, bytes((10, 20, 30, 255, 40, 50, 60, 0))))
        pal = png(3, 1, 3, [bytes((0, 1, 2))], palette=bytes((255, 0, 0, 0, 255, 0, 0, 0, 255)), trns=bytes((0, 128)))
        self.assertEqual(ti.decode_png(pal)[2], bytes((255, 0, 0, 0, 0, 255, 0, 128, 0, 0, 255, 255)))
        pal4 = png(3, 1, 3, [bytes((0x12, 0x00))], depth=4, palette=bytes(range(9)))
        self.assertEqual(ti.decode_png(pal4)[2], bytes((3, 4, 5, 255, 6, 7, 8, 255, 0, 1, 2, 255)))
        grey_alpha = png(1, 1, 4, [bytes((77, 99))])
        self.assertEqual(ti.decode_png(grey_alpha)[2], bytes((77, 77, 77, 99)))
        rgba16 = png(1, 1, 6, [bytes((1, 0, 2, 0, 3, 0, 4, 0))], depth=16)
        self.assertEqual(ti.decode_png(rgba16)[2], bytes((1, 2, 3, 4)))

    def test_filters(self):
        rows = [bytes((10, 20, 30, 10, 20, 30)), bytes((1, 1, 1, 1, 1, 1)), bytes((1, 1, 1, 1, 1, 1)),
                bytes((5, 5, 5, 5, 5, 5)), bytes((0, 0, 0, 0, 0, 0))]
        image = png(2, 5, 2, rows, filters=[1, 2, 3, 4, 0])
        _, _, pixels = ti.decode_png(image)
        self.assertEqual(pixels[:8], bytes((10, 20, 30, 255, 20, 40, 60, 255)))  # Sub
        self.assertEqual(pixels[8:16], bytes((11, 21, 31, 255, 21, 41, 61, 255)))  # Up

    def test_round_trip_and_interlace_refused(self):
        source = rgba_png()
        w, h, pixels = ti.decode_png(source)
        self.assertEqual(ti.decode_png(ti.encode_png(w, h, pixels)), (w, h, pixels))
        interlaced = bytearray(source)
        interlaced[28] = 1
        interlaced[29:33] = struct.pack('>I', zlib.crc32(bytes(interlaced[12:29])))
        with self.assertRaises(ValueError):
            ti.decode_png(bytes(interlaced))


class ResizeTest(unittest.TestCase):
    def test_flat_colour_stays_flat_and_transparency_kept(self):
        rows = [bytes((200, 100, 50, 255) * 4 + (0, 0, 0, 0) * 4) for _ in range(8)]
        w, h, pixels = ti.decode_png(png(8, 8, 6, rows))
        for size in (4, 16, 256):
            out = ti.resize(w, h, pixels, size)
            self.assertEqual(out[:4], bytes((200, 100, 50, 255)), size)  # no dark fringe from the transparent half
            self.assertEqual(out[-4:], bytes(4), size)

    def test_non_square_is_centred(self):
        w, h, pixels = ti.decode_png(png(4, 2, 6, [bytes((9, 9, 9, 255) * 4)] * 2))
        out = ti.resize(w, h, pixels, 4)
        self.assertEqual(out[:16], bytes(16))  # the top row is padding
        self.assertEqual(out[16:20], bytes((9, 9, 9, 255)))


class IcoTest(unittest.TestCase):
    def check_ico(self, source):
        entries = ti.read_ico(ti.make_ico(source))
        self.assertEqual([e['size'] for e in entries], list(ti.SIZES))
        self.assertTrue(all(e['bitcount'] == 32 and e['planes'] == 1 for e in entries))
        self.assertEqual([e['format'] for e in entries], ['bmp'] * 6 + ['png'])

    def test_fixture_has_every_size(self):
        self.check_ico(FIXTURE.read_bytes())

    def test_every_colour_type_the_titles_use(self):
        self.check_ico(rgba_png())
        self.check_ico(png(64, 64, 2, [bytes(range(192))] * 64))
        self.check_ico(png(64, 64, 3, [bytes(range(64))] * 64, palette=bytes(range(192))))

    def test_bmp_mask_marks_transparent_pixels(self):
        ico = ti.make_ico(rgba_png(), sizes=(16,))
        blob = ico[22:]
        mask = blob[40 + 16 * 16 * 4:]
        self.assertEqual(len(mask), 16 * 4)
        self.assertTrue(mask[0] & 0x80)  # the first pixel of a row (inside the transparent strip) is masked
        self.assertEqual(mask[0] & 0x1F, 0)  # opaque from the fourth on (the strip's edge is filtered, not masked)
        self.assertEqual(mask[1], 0x00)

    def test_corrupt_ico_refused(self):
        ico = bytearray(ti.make_ico(rgba_png(), sizes=(16,)))
        ico[22 + 4] = 17  # the BMP header says 17 wide under a 16 entry
        with self.assertRaises(ValueError):
            ti.read_ico(bytes(ico))


class SourceTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dir = Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def test_manifest_entrypoint_and_fallbacks(self):
        src = self.dir / 'title'
        (src / 'game').mkdir(parents=True)
        (src / 'other_manifest.toml').write_text('[project]\nfile_path = "nope"\n', encoding='utf-8')
        (src / 'game_manifest.toml').write_text(
            '[project]\nname = "game"\n\n[entrypoint]\nfile_path = "game/default.xex"\n', encoding='utf-8')
        self.assertIsNone(ti.find_source(src, 'game', None, None))  # the XEX is not there
        (self.dir / 'docs').mkdir()
        (self.dir / 'docs' / 'icon.png').write_bytes(rgba_png())  # the repository's README icon, one folder up
        self.assertEqual(ti.find_source(src, 'game', None, None), ('png', self.dir / 'docs' / 'icon.png'))
        (src / 'game' / 'default.xex').write_bytes(b'XEX2')
        self.assertEqual(ti.find_source(src, 'game', None, None), ('xex', src / 'game' / 'default.xex'))
        self.assertEqual(ti.find_source(src, 'game', FIXTURE, None), ('png', FIXTURE))

    def test_cli_writes_once_and_says_when_there_is_no_image(self):
        out = self.dir / 'out'
        self.assertEqual(ti.main(['--out', str(out), '--png', str(FIXTURE)]), 0)
        ti.read_ico((out / 'title.ico').read_bytes())
        before = (out / 'title.ico').stat().st_mtime_ns
        self.assertEqual(ti.main(['--out', str(out), '--png', str(FIXTURE)]), 0)
        self.assertEqual((out / 'title.ico').stat().st_mtime_ns, before)  # up to date: not rewritten
        self.assertEqual(ti.main(['--out', str(out), '--source-dir', str(self.dir)]), ti.NO_IMAGE)
        self.assertFalse((out / 'title.ico').exists())  # no stale icon left for the .rc
        (self.dir / 'bad.png').write_bytes(b'not a png')
        self.assertEqual(ti.main(['--out', str(out), '--png', str(self.dir / 'bad.png')]), ti.NO_IMAGE)


@unittest.skipUnless(os.environ.get('ANY360_TITLE_ICON_EXE'), 'set by ctest (layer/gfx title_icon_probe)')
class ExecutableTest(unittest.TestCase):
    def test_probe_carries_the_title_icon(self):
        groups = icon_groups(os.environ['ANY360_TITLE_ICON_EXE'])
        self.assertEqual(list(groups), [1])
        rows = groups[1]
        self.assertEqual(sorted(r[0] for r in rows), list(ti.SIZES))
        expected = ti.make_ico(FIXTURE.read_bytes())
        for size, _, _, image in rows:  # the images are the ones the tool wrote, byte for byte
            i = ti.SIZES.index(size)
            length, offset = struct.unpack_from('<II', expected, 6 + 16 * i + 8)
            self.assertEqual(image, expected[offset:offset + length], size)

    def test_rc_compiles_to_the_same_icon(self):
        res_groups = icon_groups(os.environ['ANY360_TITLE_ICON_EXE'])
        rc_groups = icon_groups(os.environ['ANY360_TITLE_ICON_RC_EXE'])
        self.assertEqual(rc_groups, res_groups)  # the .res written by hand is what rc makes of the .rc

    def test_target_with_its_own_icon_keeps_it(self):
        groups = icon_groups(os.environ['ANY360_TITLE_ICON_OWN_EXE'])
        self.assertEqual(list(groups), [1])
        self.assertEqual([r[0] for r in groups[1]], [16])  # its own one-size icon, not the helper's seven


if __name__ == '__main__':
    unittest.main()
