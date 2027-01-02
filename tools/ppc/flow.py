"""The control flow around the instructions: a function's extent and blocks, its jump tables, the ABI's register save
and restore helpers, imports, setjmp / longjmp, reservation sections, and a function's body with its callees."""
import bisect
import re
import struct
from pathlib import Path

from ppc.common import BCTR, IMAGE_BASE, Unsupported, is_bctr, s14, s16, s26
from ppc.instruction import Instruction
from ppc.memory import mark_mmio


def decode_function(image, address, count, image_base=IMAGE_BASE):
    return decode_at(image, [address + 4 * i for i in range(count)], image_base)


def decode_at(image, addresses, image_base=IMAGE_BASE):
    """The instructions at addresses (the function's start first), bctr resolved to its jump table. A function that
    stores r1 to, or loads it from, memory other than the stack (setjmp, longjmp: a return that is not structured) raises
    Unsupported."""
    words = [word_at(image, image_base, a) for a in addresses]
    for a, w in zip(addresses, words):
        if w >> 26 in (32, 36, 58, 62) and (w >> 21) & 31 == 1 and (w >> 16) & 31 != 1:
            raise Unsupported(f'r1 saved to or loaded from memory off the stack at {a:08X} (setjmp / longjmp)')
    instructions = [Instruction(a, w) for a, w in zip(addresses, words)]
    for i in instructions:
        if is_bctr(i.word):
            table = jump_table(image, image_base, i.address, addresses[0])
            if table:
                i.set_table(*table)
    mark_mmio(instructions)
    return instructions


_layouts = {}


def layout(image, image_base=IMAGE_BASE):
    """The image's `.pdata` function lengths in bytes ({start: bytes}) and its code regions (sorted (start, end) runs of
    its executable sections between two or more words 0 or 0xFFFFFFFF), from its PE headers; an image without them is
    one executable section without `.pdata`. Read once an image."""
    cached = _layouts.get(id(image))
    if cached and cached[0] is image and cached[4] == image_base:
        return cached[1:4]
    lengths, sections = {}, []
    if image[:2] == b'MZ':
        pe = struct.unpack_from('<I', image, 0x3C)[0]
        count, optional = struct.unpack_from('<H', image, pe + 6)[0], struct.unpack_from('<H', image, pe + 20)[0]
        for n in range(count):
            header = pe + 24 + optional + 40 * n
            name = image[header:header + 8].rstrip(b'\0')
            size, va = struct.unpack_from('<II', image, header + 8)
            flags = struct.unpack_from('<I', image, header + 36)[0]
            if name == b'.pdata':
                for k in range(size // 8):
                    begin, data = struct.unpack_from('>II', image, va + 8 * k)
                    if begin:
                        lengths[begin] = 4 * max(1, (data >> 8) & 0x3FFFFF)
            if flags & 0x20000000:
                sections.append((va, size))
    else:
        sections.append((0, len(image) & ~3))
    regions = []
    for va, size in sections:
        words = struct.unpack_from(f'>{size // 4}I', image, va)
        first, nulls = None, 0
        for k, w in enumerate(words):
            if w in (0, 0xFFFFFFFF):
                nulls += 1
                if first is not None and nulls == 2:
                    regions.append((image_base + va + 4 * first, image_base + va + 4 * (k - 1)))
                    first = None
            else:
                if first is None:
                    first = k
                nulls = 0
        if first is not None:
            regions.append((image_base + va + 4 * first, image_base + va + size))
    regions.sort()
    _layouts[id(image)] = (image, lengths, regions, [r[0] for r in regions], image_base)
    return lengths, regions, [r[0] for r in regions]


def branch_target(w, address):
    op = w >> 26
    if op == 18:
        return (s26(w) + (0 if w & 2 else address)) & 0xFFFFFFFF
    if op == 16:
        return (s14(w) + (0 if w & 2 else address)) & 0xFFFFFFFF
    return None


def discover(image, starts, entry):
    """The addresses of a function's instructions, in order, as its blocks reach them from its entry: a block runs from
    its start to a return, an unconditional branch, a bctr, or stops before a word 0 or 0xFFFFFFFF, and every
    internal branch or jump table target starts one. A target is internal when it lies in the function (its `.pdata`
    length, else its code region) and is no other function's start; a jump table target past that end extends it. A
    conditional branch's fall-through continues its block. Raises Unsupported outside the image's code regions."""
    lengths, regions, region_starts = layout(image)
    k = bisect.bisect_right(region_starts, entry) - 1
    if k < 0 or not regions[k][0] <= entry < regions[k][1]:
        raise Unsupported(f'function {entry:08X} outside the code regions')
    region_end = regions[k][1]
    end = entry + lengths[entry] if entry in lengths else region_end
    visited, queued, work = set(), {entry}, [entry]

    def internal(x):
        return entry <= x < end and (x == entry or x not in starts)

    def queue(x):
        if x not in visited and x not in queued:
            queued.add(x)
            work.append(x)

    while work:
        address = work.pop()
        while entry <= address < end and address not in visited:
            w = word_at(image, IMAGE_BASE, address)
            if w in (0, 0xFFFFFFFF):
                break
            visited.add(address)
            op, xo = w >> 26, (w >> 1) & 0x3FF
            if op in (16, 18) or (op == 19 and xo in (16, 528)):
                conditional = op in (16, 19) and (w >> 21) & 0x14 != 0x14
                target = branch_target(w, address)
                if w & 1 or (op == 19 and conditional):
                    pass
                elif w == 0x4E800020:
                    break
                elif op == 19 and xo == 528:
                    table = jump_table(image, IMAGE_BASE, address, entry)
                    for x in filter(None, table[1] if table else ()):
                        if x != entry and x in starts:
                            continue
                        if end <= x < region_end:
                            end = x + 4
                        queue(x)
                    break
                elif conditional:
                    if internal(target):
                        queue(target)
                else:
                    if target is not None and internal(target) and not import_thunk(image, target):
                        queue(target)
                    break
            address += 4
    return sorted(visited)


def import_thunk(image, address):
    """Whether address holds an import thunk as the XEX loader leaves it (find_import's words, any library)."""
    start = address - IMAGE_BASE
    if start < 0 or start + 16 > len(image):
        return False
    first, second, mtctr, bctr = struct.unpack('>4I', image[start:start + 16])
    return (mtctr, bctr) == (0x7D6903A6, 0x4E800420) and first >> 24 == 1 and second == first + 0x01000000


def word_at(image, image_base, address):
    start = address - image_base
    if start < 0 or start + 4 > len(image):
        return None
    return struct.unpack('>I', image[start:start + 4])[0]


def unconditional_end(w):
    """b, bl, blr, bctr (and their link forms), sc, tw, twi: where a scan back from a bctr stops."""
    op = w >> 26
    if op in (3, 17, 18):
        return True
    if op == 19 and (w >> 1) & 0x3FF in (16, 528):
        return (w >> 21) & 0x14 == 0x14
    return op == 31 and (w >> 1) & 0x3FF == 4


def written_register(w):
    """The register written by an instruction the index can come through, else None."""
    op, xo = w >> 26, (w >> 1) & 0x3FF
    if op == 21:
        return (w >> 16) & 31
    if op in (14, 15, 32, 34, 40):
        return (w >> 21) & 31
    if op == 31 and xo in (24, 28, 316, 444, 536, 792, 824):
        return (w >> 16) & 31
    if op == 31 and (xo in (23, 87, 279) or xo & 0x1FF in (40, 266)):
        return (w >> 21) & 31
    return None


def table_bound(image, image_base, bctr, index):
    """The entry count the bound check of the index register before bctr allows: `cmplwi` / `cmpwi` index,n gives
    n + 1, `clrlwi` index,n gives 2^(32 - n); None when the scan back meets an unconditional branch first."""
    address = bctr
    for _ in range(64):
        address -= 4
        w = word_at(image, image_base, address)
        if w is None or unconditional_end(w):
            return None
        op = w >> 26
        if op in (10, 11) and (w >> 16) & 31 == index:
            return (s16(w & 0xFFFF) + 1) & 0xFFFFFFFF
        if (op == 21 and (w >> 16) & 31 == index and (w >> 11) & 31 == 0 and (w >> 1) & 31 == 31
                and (w >> 6) & 31 > 0):
            return 1 << (32 - ((w >> 6) & 31))
    return None


def jump_table(image, image_base, bctr, function_start):
    """The jump table bctr dispatches through, as (index register, targets), else None (a tail call through ctr).

    The words before bctr, back to the first unconditional branch: the `mtctr` of the target, the `add` of a base and
    an offset and the `rlwinm` that scales the offset (followed to the loaded register), the indexed load (`lwzx`: the
    targets; `lhzx`, `lbzx`: offsets from the base), the `slwi` that scales the index (followed to the index register),
    and the `lis` / `addi` (or `ori`) pairs of the base (between the load and `mtctr`) and of the table (before the
    load); an offset table without a base takes its code region's start. The entries are read up to the bound check's
    count (table_bound), else up to 512 and stopping at the first entry at or past the function's end (its `.pdata`
    length, else its code region), and in both cases at the first that is not a word-aligned address in the function's
    code region at or after its start; an entry on a word 0 or 0xFFFFFFFF reads as 0 (a case that traps). With no
    entry it is a tail call. A table shorter than its bound check raises Unsupported."""
    ctr = index = final = None
    table = base = 0
    pending = {}
    kind, shift, loaded = 'words', 0, False
    address = bctr
    for _ in range(64):
        address -= 4
        w = word_at(image, image_base, address)
        if w is None or unconditional_end(w):
            break
        op, xo = w >> 26, (w >> 1) & 0x3FF
        rt, ra, rb = (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31
        if ctr is None:
            if op == 31 and xo == 467 and (ra | (rb << 5)) != 8:
                ctr = rt
            continue
        if not loaded:
            if op == 31 and xo in (23, 87, 279) and rt == ctr:
                if xo == 23:
                    kind = 'words'
                elif kind != 'shifted bytes':
                    kind = 'bytes' if xo == 87 else 'halfwords'
                index = final = rb
                loaded = True
                continue
            if op == 31 and xo & 0x1FF == 266 and rt == ctr:
                ctr = rb if ra == ctr else ra
                continue
            if op == 21 and ra == ctr:
                shift = rb
                if shift:
                    kind = 'shifted bytes'
                ctr = rt
                continue
        if loaded and index is not None and written_register(w) == index:
            if op == 21 and rb > 0 and (w >> 6) & 31 == 0 and (w >> 1) & 31 == 31 - rb:
                index = final = rt
            else:
                index = None
        part = 'table' if loaded else 'base'
        current = table if loaded else base
        value = None
        if op == 15 and ra == 0:
            if current == 0:
                high = (w & 0xFFFF) << 16
                low = pending.pop(part + ' low', None)
                value = high if low is None else join(high, *low)
        elif (op == 14 and ra != 0) or (op == 24 and w != 0x60000000):
            low = (w & 0xFFFF, op == 14)
            if current == 0 and part + ' high' in pending:
                value = join(pending.pop(part + ' high'), *low)
            elif current == 0 and part + ' low' not in pending:
                pending[part + ' low'] = low
            elif current and current & 0xFFFF == 0:
                value = join(current, *low)
        if value is not None:
            if loaded:
                table = value
            else:
                base = value
    if ctr is None or not loaded or table == 0:
        return None
    count = table_bound(image, image_base, bctr, final)
    lengths, regions, region_starts = layout(image, image_base)
    k = bisect.bisect_right(region_starts, function_start) - 1
    region = regions[k] if k >= 0 and regions[k][0] <= function_start < regions[k][1] else (0, 0)
    function_end = function_start + lengths[function_start] if function_start in lengths else region[1]
    if kind != 'words' and base == 0:
        base = region[0]
    size = {'words': 4, 'halfwords': 2}.get(kind, 1)
    targets = []
    for n in range(512 if count is None else count):
        start = table - image_base + size * n
        if start < 0 or start + size > len(image):
            break
        entry = int.from_bytes(image[start:start + size], 'big')
        target = entry if kind == 'words' else (base + (entry << shift if kind == 'shifted bytes' else entry)) & 0xFFFFFFFF
        if target & 3:
            break
        if target == 0 or not region[0] <= target < region[1]:
            if target and word_at(image, image_base, target) in (0, 0xFFFFFFFF):
                targets.append(0)
                continue
            break
        if target < function_start or (count is None and target >= function_end):
            break
        targets.append(0 if word_at(image, image_base, target) in (0, 0xFFFFFFFF) else target)
    if not targets:
        return None
    if count is not None and len(targets) < count:
        raise Unsupported(f'jump table at {bctr:08X} shorter than its bound check')
    return final, targets


def join(high, low, added):
    return (high + s16(low)) & 0xFFFFFFFF if added else high | low


HELPERS = (
    # name, opcode of each word, base register, offset of register n, the words after r31 / f31
    ('SaveGprLr', 62, 1, lambda n: -(8 * (32 - n) + 8), (0x9181FFF8, 0x4E800020)),
    ('RestGprLr', 58, 1, lambda n: -(8 * (32 - n) + 8), (0x8181FFF8, 0x7D8803A6, 0x4E800020)),
    ('SaveFpr', 54, 12, lambda n: -8 * (32 - n), (0x4E800020,)),
    ('RestFpr', 50, 12, lambda n: -8 * (32 - n), (0x4E800020,)),
)


def find_helper(image, address):
    """The PowerPC ABI's register save or restore helper entered at address, as (name, first register), else None:
    __savegprlr_n / __restgprlr_n store or load r_n..r31 below r1 and lr (through r12) at r1 - 8, __savefpr_n /
    __restfpr_n f_n..f31 below r12."""
    start = address - IMAGE_BASE
    if start < 0 or start + 4 > len(image):
        return None
    first = struct.unpack('>I', image[start:start + 4])[0]
    for name, op, base, offset, tail in HELPERS:
        n = (first >> 21) & 31
        if first >> 26 != op or n < 14:
            continue
        expected = [(op << 26) | (r << 21) | (base << 16) | (offset(r) & 0xFFFF) for r in range(n, 32)] + list(tail)
        words = struct.unpack(f'>{len(expected)}I', image[start:start + 4 * len(expected)])
        if list(words) == expected:
            return name, n
    return find_vmx_helper(image, address)


def find_vmx_helper(image, address):
    """__savevmx_n / __restvmx_n entered at address, as (SaveVmx / RestVmx, n), else None: for each v_n..v31 (n 14-31)
    or v_n..v127 (n 64-127), `li r11,-16 * (32 - n)` (or 128 - n) and stvx / lvx (stvx128 / lvx128) at r11 + r12, then
    blr."""
    start = address - IMAGE_BASE
    if start < 0 or start + 12 > len(image):
        return None
    li, access = struct.unpack('>2I', image[start:start + 8])
    if li >> 16 != 0x3960:
        return None
    for name, xo, xo128 in (('SaveVmx', 231, 0x1C3), ('RestVmx', 103, 0x0C3)):
        for top, word in ((32, lambda r: (31 << 26) | (r << 21) | (11 << 16) | (12 << 11) | (xo << 1)),
                          (128, lambda r: (4 << 26) | ((r & 31) << 21) | (((r >> 5) & 3) << 2) | (11 << 16) | (12 << 11) | xo128)):
            n = top + s16(li & 0xFFFF) // 16
            if not (14 if top == 32 else 64) <= n < top or access != word(n):
                continue
            expected = [w for r in range(n, top) for w in (0x39600000 | (-16 * (top - r) & 0xFFFF), word(r))] + [0x4E800020]
            words = struct.unpack(f'>{len(expected)}I', image[start:start + 4 * len(expected)])
            if list(words) == expected:
                return name, n
    return None


def import_libraries(xex):
    """The names of the libraries an XEX2 file imports from (its import libraries header, 0x000103FF), in the order its
    import records number them, without their extension: ('xboxkrnl', 'xam')."""
    data = Path(xex).read_bytes()
    if data[:4] != b'XEX2':
        raise SystemExit(f'ppc_translate: {xex}: not an XEX2 file')
    count = struct.unpack_from('>I', data, 0x14)[0]
    headers = dict(struct.unpack_from('>II', data, 0x18 + 8 * i) for i in range(count))
    at = headers.get(0x000103FF)
    if at is None:
        return ()
    _, strings, libraries = struct.unpack_from('>III', data, at)
    names = [n.decode('ascii').rsplit('.', 1)[0] for n in data[at + 12:at + 12 + strings].split(b'\0') if n]
    order, offset = [], at + 12 + strings
    for _ in range(libraries):
        size = struct.unpack_from('>I', data, offset)[0]
        order.append(names[struct.unpack_from('>H', data, offset + 36)[0]])
        offset += size
    return tuple(order)


def find_import(image, address, libraries):
    """The import whose thunk is at address, as (library, ordinal), else None: the XEX loader's words
    0x01LLOOOO 0x02LLOOOO (library LL of libraries, ordinal OOOO), then mtctr r11; bctr."""
    start = address - IMAGE_BASE
    if not libraries or start < 0 or start + 16 > len(image):
        return None
    first, second, mtctr, bctr = struct.unpack('>4I', image[start:start + 16])
    if (mtctr, bctr) != (0x7D6903A6, 0x4E800420) or first >> 24 != 1 or second != first + 0x01000000:
        return None
    library = (first >> 16) & 0xFF
    return (libraries[library], first & 0xFFFF) if library < len(libraries) else None


# The XDK C runtime's setjmp and longjmp, by their first words: (word, mask) pairs. setjmp: lis r4 / lwz r0 of its
# hook's address, cmpwi r0,0; mtctr r0; bnectr; mflr r0; mfcr r4; stfd f14,0(r3); stfd f15,8(r3); stfd f16,16(r3).
# longjmp: mflr r0; stwu r1,-80(r1); stw r0,8(r1); mr r6,r4; cmpwi r4,0; lwz r0,0x138(r3); cmpwi cr1,r0,0; mr r7,r3;
# li r5,0; bne +8; li r6,1; bne cr1 (any displacement).
JUMPS = (
    ('setjmp', ((0x3C800000, 0xFFFF0000), (0x80040000, 0xFFFF0000), (0x2C000000, ~0), (0x7C0903A6, ~0),
                (0x4C820420, ~0), (0x7C0802A6, ~0), (0x7C800026, ~0), (0xD9C30000, ~0), (0xD9E30008, ~0),
                (0xDA030010, ~0))),
    ('longjmp', ((0x7C0802A6, ~0), (0x9421FFB0, ~0), (0x90010008, ~0), (0x7C862378, ~0), (0x2C040000, ~0),
                 (0x80030138, ~0), (0x2C800000, ~0), (0x7C671B78, ~0), (0x38A00000, ~0), (0x40820008, ~0),
                 (0x38C00001, ~0), (0x40860000, 0xFFFF0003))),
)


def find_jump(image, address, image_base=IMAGE_BASE):
    """'setjmp' or 'longjmp' when the C runtime's function of that name starts at address, else None."""
    start = address - image_base
    for name, words in JUMPS:
        if start < 0 or start + 4 * len(words) > len(image):
            continue
        found = struct.unpack(f'>{len(words)}I', image[start:start + 4 * len(words)])
        if all(w & mask & 0xFFFFFFFF == want for w, (want, mask) in zip(found, words)):
            return name
    return None


def jump_call(kind, address):
    """A call to setjmp or longjmp at address: the host's, through ANY360_CPU_SETJMP(buffer) (a host setjmp keyed by
    the guest buffer's address, which returns twice) and ANY360_CPU_LONGJMP(ctx, base, buffer, value); the context as
    setjmp saw it comes back when it returns from a longjmp, r3 the value."""
    if kind == 'setjmp':
        return [f'ctx.lr = 0x{address + 4:X};', 'env = ctx;', 'temp.s64 = ANY360_CPU_SETJMP(ctx.r3.u32);',
                'if (temp.s64 != 0) ctx = env;', 'ctx.r3 = temp;']
    return [f'ctx.lr = 0x{address + 4:X};', 'ANY360_CPU_LONGJMP(ctx, base, ctx.r3.u32, ctx.r4.s32);']


def tail_calls(instructions, starts, helpers=None, imports=None):
    """The branches (not calls) of a function to another function's start, a branch to its own start being a loop.
    Any other branch has to land on one of the function's instructions."""
    begin = instructions[0].address
    own = {i.address for i in instructions}
    tails = []
    for i in instructions:
        if i.target is None or i.call or i.target == begin:
            continue
        if i.target in starts or (helpers and i.target in helpers) or (imports and i.target in imports):
            tails.append(i)
        elif i.target not in own:
            raise Unsupported(f'branch out of the function to {i.target:08X}, not a function start')
    return tails


def import_call(imported):
    return f'ANY360_CPU_CALL_IMPORT(ctx, base, {imported[0]}, {imported[1]})'


RESERVATION_OPS = {20, 84, 150, 214}
KEEP_GLOBAL_LOCK = False
IMPURE = ('Load', 'Store', 'Raw(', 'sub_', 'ANY360_CPU_', 'atomic_thread_fence', 'return', 'memset', 'switch', 'fpscr',
          'Save', 'Rest')


def is_mfmsr(i):
    return i.word >> 26 == 31 and (i.word >> 1) & 0x3FF == 83


def mtmsrd_source(i):
    """The source register of `mtmsrd rS,1`, else None."""
    if i.word >> 26 == 31 and (i.word >> 1) & 0x3FF == 178 and (i.word >> 16) & 31 == 1:
        return (i.word >> 21) & 31
    return None


def reservation_sections(instructions):
    """The global lock sections that hold nothing but a reservation: `mfmsr rX; mtmsrd r13,1`, then code reached from
    there up to each `mtmsrd rX,1` that closes it, made only of lwarx / ldarx / stwcx. / stdcx., register arithmetic,
    compares and branches inside the section. Sections that share code (a failure path two of them branch to) are
    taken together, when they all save into the same register: none of them is entered from anywhere but its own
    `mfmsr`. Returns [(mfmsr, opening, closings)]."""
    index = {i.address: n for n, i in enumerate(instructions)}
    candidates = []
    for n, opening in enumerate(instructions[1:], 1):
        read = instructions[n - 1]
        if mtmsrd_source(opening) != 13 or not is_mfmsr(read):
            continue
        saved = (read.word >> 21) & 31
        body, closings, todo, pure = set(), set(), [n + 1], saved != 13
        while todo and pure:
            k = todo.pop()
            if k in body or k in closings:
                continue
            if k >= len(instructions):
                pure = False
                break
            i = instructions[k]
            if mtmsrd_source(i) == saved:
                closings.add(k)
                continue
            reservation = i.word >> 26 == 31 and (i.word >> 1) & 0x3FF in RESERVATION_OPS
            if (i.call or i.indirect or i.table or i.fpu or i.vmx or
                    (not reservation and any(word in c for c in i.code for word in IMPURE))):
                pure = False
                break
            body.add(k)
            if not i.ends:
                todo.append(k + 1)
            if i.target is not None:
                if i.target not in index:
                    pure = False
                    break
                todo.append(index[i.target])
        kinds = {(instructions[k].word >> 1) & 0x3FF for k in body if instructions[k].word >> 26 == 31}
        good = pure and bool(closings) and bool(kinds & {20, 84}) and bool(kinds & {150, 214})
        candidates.append([n, saved, body | closings | {n}, sorted(closings), good])
    groups = []
    for c in candidates:
        joined = [g for g in groups if any(c[2] & other[2] for other in g)]
        for g in joined:
            groups.remove(g)
        groups.append([c] + [other for g in joined for other in g])
    sections = []
    for group in groups:
        if not all(c[4] for c in group) or len({c[1] for c in group}) != 1:
            continue
        inside = set().union(*(c[2] for c in group))
        openings = {c[0] for c in group}
        entered = any(k not in inside and not (k + 1 in openings and is_mfmsr(instructions[k])) and
                      ((instructions[k].target is not None and index.get(instructions[k].target) in inside) or
                       (k + 1 in inside and not instructions[k].ends))
                      for k in range(len(instructions)))
        if not entered:
            sections += [(c[0] - 1, c[0], c[3]) for c in group]
    return sorted(sections)


def free_reservation_sections(instructions):
    """Takes the global lock out of reservation_sections(): under --rexglue-rules `mfmsr` reads the lock's state without
    waiting (ANY360_CPU_GLOBAL_LOCK_STATE(); elsewhere it already reads the thread's own EE), the opening and closing `mtmsrd` keep their msr update. Their fences go too:
    `mfmsr` / `mtmsrd` order no storage access on the console (only `sync` / `lwsync` / `eieio` do, and the guest keeps
    those), and the section's `stwcx.` / `stdcx.` is a locked compare and swap, a full fence on x86-64."""
    fence = 'std::atomic_thread_fence(std::memory_order_seq_cst);'
    sections = [] if KEEP_GLOBAL_LOCK else reservation_sections(instructions)
    for read, opening, closings in sections:
        instructions[read].code = [c.replace('ANY360_CPU_CHECK_GLOBAL_LOCK()', 'ANY360_CPU_GLOBAL_LOCK_STATE()')
                                   for c in instructions[read].code if c != fence]
        for k in [opening] + closings:
            instructions[k].code = [c for c in instructions[k].code
                                    if c not in ('ANY360_CPU_ENTER_GLOBAL_LOCK();', 'ANY360_CPU_LEAVE_GLOBAL_LOCK();', fence)]
    return len(sections)


def function_body(name, instructions, starts=frozenset(), helpers=None, imports=None, jumps=None):
    helpers, imports, jumps = helpers or {}, imports or {}, jumps or {}
    free_reservation_sections(instructions)
    tails = tail_calls(instructions, starts, helpers, {**imports, **jumps})
    for i in tails:
        if jumps.get(i.target) == 'setjmp':
            raise Unsupported(f'branch to setjmp at {i.address:08X}: it would return from the frame it saves')
        callee = (f'{helpers[i.target][0]}(ctx, base, {helpers[i.target][1]})' if i.target in helpers
                  else import_call(imports[i.target]) if i.target in imports
                  else 'ANY360_CPU_LONGJMP(ctx, base, ctx.r3.u32, ctx.r4.s32)' if i.target in jumps
                  else f'sub_{i.target:08X}(ctx, base)')
        i.code = [c.replace(f'goto loc_{i.target:08X};', f'{{ {callee}; return; }}') for c in i.code]
    for i in instructions:
        if i.call and i.target in helpers:
            i.code = [c.replace(f'sub_{i.target:08X}(ctx, base)', f'{helpers[i.target][0]}(ctx, base, {helpers[i.target][1]})')
                      for c in i.code]
        elif i.call and i.target in imports:
            i.code = [c.replace(f'sub_{i.target:08X}(ctx, base)', import_call(imports[i.target])) for c in i.code]
        elif i.call and i.target in jumps:
            if i.word >> 26 != 18:
                raise Unsupported(f'conditional call to {jumps[i.target]} at {i.address:08X}')
            i.code = jump_call(jumps[i.target], i.address)
    targets = {i.target for i in instructions if i.target is not None and not i.call and i not in tails}
    begin = instructions[0].address
    own = {i.address for i in instructions}
    for i in instructions:
        for target in filter(None, i.table or ()):
            if target not in own or (target != begin and target in starts):
                raise Unsupported(f'jump table at {i.address:08X} to {target:08X}, not a label of the function')
            targets.add(target)
    for i, following in zip(instructions, instructions[1:] + [None]):
        if i.ends or (following is not None and following.address == i.address + 4):
            continue
        if following is None and (i.call or i.indirect) and not i.conditional:
            continue
        raise Unsupported('falls off its end' if following is None else f'falls off a block at {i.address:08X}')
    lines = [f'inline void {name}(Ctx& ctx, const Memory& base) {{']
    if any('ea =' in c for i in instructions for c in i.code):
        lines.append('  uint32_t ea;')
    if any('temp.' in c for i in instructions for c in i.code):
        lines.append('  Reg temp{.u64 = 0};')
    if any(c == 'env = ctx;' for i in instructions for c in i.code):
        lines.append('  Ctx env{};')
    if any('vTemp' in c for i in instructions for c in i.code):
        lines.append('  VReg vTemp{.u64 = {}};')
    mode = None
    for i in instructions:
        if i.address in targets:
            lines.append(f'loc_{i.address:08X}:')
            mode = None
        wanted = 'fpu' if i.fpu else 'vmx' if i.vmx else None
        if wanted and wanted != mode:
            change = 'disable' if wanted == 'fpu' else 'enable'
            lines.append(f'  ctx.fpscr.{change}FlushMode{"Unconditional" if mode else ""}();')
            mode = wanted
        lines += [f'  {c}' for c in i.code]
        if i.call or i.indirect:
            mode = None
    lines.append('}')
    return lines


def translate_tree(image, sizes, root, done, order, leaves, libraries=(), bound=None):
    """Translates root and, depth first, every function it calls, into order (callees first). With bound (a set
    of addresses), only the callees in bound are translated: a call to any other function becomes
    ANY360_CPU_CALL_EXTERNAL(ctx, base, <address>), the title's own function of that address."""
    if root in done:
        return
    if root not in sizes:
        raise Unsupported(f'call to {root:08X}, not a known function')
    instructions = decode_at(image, discover(image, sizes, root))
    helpers = {i.target: h for i in instructions if i.target is not None and (h := find_helper(image, i.target))}
    imports = {i.target: m for i in instructions
               if i.target is not None and i.target not in sizes and (m := find_import(image, i.target, libraries))}
    jumps = {i.target: j for i in instructions if i.target is not None and (j := find_jump(image, i.target))}
    callees = [i.target for i in instructions if i.call] + [
        i.target for i in tail_calls(instructions, sizes, helpers, {**imports, **jumps})]
    callees = [c for c in callees if c not in helpers and c not in imports and c not in jumps]
    if leaves and callees:
        raise Unsupported('not a leaf')
    external = set()
    if bound is not None:
        external = {c for c in callees if c not in bound}
        unknown = sorted(c for c in external if c not in sizes)
        if unknown:
            raise Unsupported(f'call to {unknown[0]:08X}, not a known function')
        callees = [c for c in callees if c in bound]
    done.add(root)
    mark = len(order)
    try:
        for callee in callees:
            translate_tree(image, sizes, callee, done, order, leaves, libraries, bound)
        body = function_body(f'sub_{root:08X}', instructions, sizes, helpers, imports, jumps)
        if external:
            body = [CALLEE.sub(lambda m: f'ANY360_CPU_CALL_EXTERNAL(ctx, base, {m.group(1)})'
                               if int(m.group(1), 16) in external else m.group(0), line) for line in body]
    except Unsupported:
        done.discard(root)
        drop_dependents(done, order, mark)
        raise
    order.append((root, body))


CALLEE = re.compile(r'\bsub_([0-9A-F]{8})\(ctx, base\)')


def drop_dependents(done, order, mark):
    """Removes from order[mark:] (and done) every function whose body calls a function that is not done, until none
    does: the functions of a call cycle translated while its failed member was still in progress."""
    while True:
        kept = [(a, body) for a, body in order[mark:]
                if all(int(c, 16) in done for line in body for c in CALLEE.findall(line))]
        if len(kept) == len(order) - mark:
            return
        for a, _ in order[mark:]:
            if all(a != k for k, _ in kept):
                done.discard(a)
        del order[mark:]
        order.extend(kept)
