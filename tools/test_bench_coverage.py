"""Tests for tools/bench_coverage.py: python -I tools/test_bench_coverage.py."""
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent))
import bench_coverage as bc  # noqa: E402

TITLE = '''
enum Import : uint32_t { kNtClose, kVdSwap, kNtReadFile, kNtUnused, kXmaFirst };
const char* const kImportNames[kXmaFirst] = {"NtClose", "VdSwap", "NtReadFile", "NtUnused"};
void StreamFrame(PPCContext& ctx, uint32_t frame) {
  Call(ctx, kNtReadFile, {1});
}
void TitleMain(PPCContext& ctx, uint8_t*) {
  Call(ctx, kNtClose, {1});
  // Call(ctx, kNtUnused, {1});
  Call(ctx, kVdSwap, {1});
  put(3u << 30 | (2u - 1) << 16 | 0x3Fu << 8);
}
'''
KERNEL_H = 'class KernelCalls { enum Import : uint32_t { kSprintf, kNtSetEvent, kImportCount }; };'
KERNEL = '''
const char* const KernelCalls::kImportNames[kImportCount] = {"sprintf", "NtSetEvent",};
void KernelCalls::Frame(sys::Guest g, const Call& call, uint32_t frame) {
  call(kSprintf, {1});
}
'''
XDK = '''
void Calls(xdk::Memory m) {
  xdk::CrtMemcpy(m, 1, 2, 3);
  xdk::CrtStrlen(m, 1);
  ref::CrtPow(m, 1);
}
'''
CITY = '''
void Build(Stream& s) {
  s.Put({Type3(pm4::SET_CONSTANT, 3), 1});
  s.Put({Type0(0x2318, 4), 1});
  if (opcode == pm4::EVENT_WRITE) return;
  if (format == VertexFormat::k_32) return;
  PushAlu(words, {uc::AluVectorOpcode::kMul});
  BuildFetch();
}
'''
BUILDERS = '''
struct Alu {
  uc::AluScalarOpcode scalar = uc::AluScalarOpcode::kRetainPrev;
};
inline void PushAlu(std::vector<uint32_t>& words, const Alu& a) { words.push_back(1); }
inline void PushVertex(std::vector<uint32_t>& words) { words.push_back(uint32_t(uc::FetchOpcode::kVertexFetch)); }
inline std::vector<uint32_t> BuildFetch() {
  if (true) { PushVertex(words); }
  return Use(xenos::VertexFormat::k_32_FLOAT);
}
inline void PushOther() { Use(uc::AluVectorOpcode::kAdd); }
'''


def gpu(family, name, value=None, state='native'):
    return {'id': f'{family}:{name}', 'name': name, 'family': family, 'value': value, 'state': state}


def call(name, state='native', titles=('a',)):
    return {'name': name, 'group': 'io', 'any360': state, 'titles': list(titles), 'sites': {t: 2 for t in titles}}


def native(name, library='CRT', state='native'):
    return {'name': name, 'library': library, 'any360': state, 'titles': {'a': '0x82000000'}}


def database():
    bound = [('memcpy', 'CrtMemcpy'), ('pow', 'CrtPowNative'), ('D3DDevice_SetTexture', 'D3dState')]
    return {
        'system_calls': [call('NtClose'), call('VdSwap'), call('NtReadFile'), call('NtUnused'), call('sprintf'),
                         call('NtSetEvent'), call('NtTodo', 'todo')],
        'xdk': [native(n) for n in ('memcpy', 'pow', 'strlen (words)', 'strlen (loop of bytes)')] +
               [native('D3DDevice_SetTexture', 'D3D'), native('strtok', state='todo')],
        'xdk_seed': {'functions': [{'name': 'D3DDevice_SetTexture', 'perf': ['SetTexture (a)']}]},
        'gpu': [gpu('command processor', 'type 0 (register writes)'), gpu('command processor', 'type 2 (no-op)'),
                gpu('command processor', 'SET_CONSTANT', 45), gpu('command processor', 'INDIRECT_BUFFER', 63),
                gpu('command processor', 'EVENT_WRITE', 70), gpu('command processor', 'XE_SWAP', 100),
                gpu('command processor', 'SET_STATE', 37, 'nosource'), gpu('shader ALU vector', 'kMul'),
                gpu('shader ALU vector', 'kAdd'), gpu('shader ALU scalar', 'kRetainPrev'),
                gpu('shader fetch', 'kVertexFetch'), gpu('vertex formats', 'k_32'), gpu('vertex formats', 'k_32_FLOAT'),
                gpu('render features', 'blending')],
        'gpu_usage': {'units': {'command processor:EVENT_WRITE': {'a': 5, 'b': 6}}},
        'instructions': [{'mnemonic': 'add', 'family': 'integer', 'any360': 'todo', 'titles': {'a': 3}}],
        'library_progress': {'titles': {'a': {'bound': [{'name': n, 'handler': h} for n, h in bound]}}},
        'functions': [{'function': 'NtClose'}, {'function': 'SetTexture (a)'}],
        'call_rates': {'pow': 2500.0},
    }


SOURCES = {'title.cpp': TITLE, 'kernel_calls.h': KERNEL_H, 'kernel_calls.cpp': KERNEL, 'xdk_calls.cpp': XDK, 'city.cpp': CITY}


def run(sources=None, db=None):
    units, unattributed = bc.coverage({**SOURCES, **(sources or {})}, BUILDERS, db or database())
    return {u['id']: u for u in units}, unattributed


class SystemCalls(unittest.TestCase):
    def test_called_names_carry_their_scene(self):
        units, _ = run()
        self.assertEqual(units['NtClose']['scenes'], ['city'])
        self.assertEqual(units['NtReadFile']['scenes'], ['stream'])
        self.assertEqual(units['sprintf']['scenes'], ['kernel'])
        self.assertEqual(units['NtClose']['timing'], 'call')
        self.assertTrue(units['NtClose']['unit_bench'])
        self.assertFalse(units['VdSwap']['unit_bench'])

    def test_a_listed_name_never_called_is_not_exercised(self):
        units, _ = run()
        self.assertEqual(units['NtUnused']['state'], bc.NOT_FOUND)
        self.assertEqual(units['NtSetEvent']['state'], bc.NOT_FOUND)

    def test_only_natives_are_units(self):
        units, _ = run()
        self.assertNotIn('NtTodo', units)
        self.assertNotIn('strtok', units)
        self.assertNotIn('command processor:SET_STATE', units)
        self.assertNotIn('add', units)

    def test_a_message_sent_is_a_unit_of_its_own(self):
        db = database()
        db['system_calls'] = [dict(call(name), kind='message', ordinal=number, group='messages') for name, number in
                              (('XOnlineGetNatType (0x58006)', 0x58006), ('Other (0x58007)', 0x58007))]
        sent = 'void F() { c(kXMsgInProcessCall, {0xFC, 0x00058006, out, 0}); }'
        states = {u['name']: (u['state'], u['scenes']) for u in bc.coverage({'load_calls.cpp': sent}, BUILDERS, db)[0]}
        self.assertEqual(states['XOnlineGetNatType (0x58006)'], (bc.EXERCISED, ['load']))
        self.assertEqual(states['Other (0x58007)'], (bc.NOT_FOUND, []))
        states = {u['name']: u['state'] for u in
                  bc.coverage({'load_calls.cpp': sent + 'void G() { c(kXMsgStartIORequest, {0xFC, message, 0}); }'}, BUILDERS, db)[0]}
        self.assertEqual(states['Other (0x58007)'], bc.CANNOT_TELL)

    def test_a_stub_is_listed_apart_and_never_counted(self):
        db = database()
        db['system_calls'] = [call('NtClose', 'stub'), call('NtSetEvent', 'stub')]
        sources = {'title.cpp': TITLE}
        self.assertFalse([u for u in bc.coverage(sources, BUILDERS, db)[0] if u['section'] == bc.SYSTEM])
        self.assertEqual(bc.stubs(db, sources), ['system calls, stub: NtClose (called by city: not counted)',
                                                 'system calls, stub: NtSetEvent'])

    def test_a_new_native_without_a_scene_shows_as_missing(self):
        db = database()
        db['system_calls'].append(call('NtNew', titles=('a', 'b')))
        units, _ = run(db=db)
        self.assertEqual(units['NtNew']['state'], bc.NOT_FOUND)
        self.assertEqual(bc.missing(units.values(), bc.SYSTEM)[0]['name'], 'NtNew')


class LibraryFunctions(unittest.TestCase):
    def test_a_direct_call_is_attributed_through_the_binding(self):
        units, unattributed = run()
        self.assertEqual((units['memcpy']['state'], units['memcpy']['timing']), (bc.EXERCISED, 'group'))
        self.assertEqual(units['pow']['state'], bc.NOT_FOUND)
        self.assertEqual(unattributed, [])

    def test_a_function_two_natives_share_cannot_be_told(self):
        units, _ = run()
        self.assertEqual(units['strlen (words)']['state'], bc.CANNOT_TELL)
        self.assertEqual(units['strlen (loop of bytes)']['state'], bc.CANNOT_TELL)
        self.assertEqual(units['strlen (words)']['timing'], '')

    def test_an_unmapped_native_is_never_exercised(self):
        self.assertEqual(run()[0]['D3DDevice_SetTexture']['state'], bc.NOT_FOUND)
        units, unattributed = run({'d3d_calls.cpp': 'void F() {\n  xdk::D3dSetTexture(m, 1);\n}\n'})
        self.assertEqual(unattributed, ['D3dSetTexture'])
        self.assertEqual(units['D3DDevice_SetTexture']['state'], bc.CANNOT_TELL)

    def test_a_name_table_exercises_its_natives(self):
        table = 'const char* const D3dCalls::kNativeNames[] = {"D3DDevice_SetTexture"};\n'
        units, _ = run({'d3d_calls.cpp': table})
        unit = units['D3DDevice_SetTexture']
        self.assertEqual((unit['state'], unit['scenes'], unit['timing']), (bc.EXERCISED, ['d3d_calls'], 'call'))
        self.assertTrue(unit['unit_bench'])

    def test_missing_starts_with_the_most_called(self):
        units, _ = run()
        self.assertEqual(bc.missing(units.values(), bc.LIBRARY)[0]['name'], 'pow')


class GpuUnits(unittest.TestCase):
    def test_packets_written_and_not_those_compared(self):
        units, _ = run()
        for name in ('type 0 (register writes)', 'SET_CONSTANT', 'INDIRECT_BUFFER'):
            self.assertEqual(units[f'command processor:{name}']['state'], bc.EXERCISED, name)
        self.assertEqual(units['command processor:EVENT_WRITE']['state'], bc.NOT_FOUND)
        self.assertEqual(units['command processor:EVENT_WRITE']['rank'], [11, 2])

    def test_the_packets_a_system_call_writes(self):
        self.assertEqual(run()[0]['command processor:XE_SWAP']['state'], bc.EXERCISED)
        units, _ = run({'title.cpp': TITLE.replace('Call(ctx, kVdSwap, {1});', '')})
        self.assertEqual(units['command processor:XE_SWAP']['state'], bc.NOT_FOUND)
        self.assertEqual(units['command processor:type 2 (no-op)']['state'], bc.NOT_FOUND)

    def test_shader_units_through_the_builders_called(self):
        units, _ = run()
        self.assertEqual(units['shader ALU vector:kMul']['state'], bc.EXERCISED)
        self.assertEqual(units['shader ALU scalar:kRetainPrev']['state'], bc.EXERCISED)
        self.assertEqual(units['shader fetch:kVertexFetch']['state'], bc.EXERCISED)
        self.assertEqual(units['vertex formats:k_32_FLOAT']['state'], bc.EXERCISED)
        self.assertEqual(units['shader ALU vector:kAdd']['state'], bc.NOT_FOUND)
        self.assertEqual(units['vertex formats:k_32']['state'], bc.NOT_FOUND)

    def test_units_given_as_numbers_cannot_be_told_until_counted(self):
        units, _ = run()
        self.assertEqual(units['render features:blending']['state'], bc.CANNOT_TELL)
        db, known = database(), {('city', 1, 0, 0), ('hdr', 1, 1, 0), ('stream', 1, 0, 0)}
        families = ['command processor', 'shader ALU vector', 'render features']
        hdr = {'scene': 'hdr', 'hdr': 1, 'families': families, 'counts': {'render features:blending': 4, 'nothing': 1, 'NtClose': 0}}
        city = {'scene': 'city', 'families': families, 'counts': {'NtClose': 9, 'command processor#45': 3}}
        unknown = bc.apply_counts(units.values(), [hdr, city], db['gpu'], known)
        self.assertEqual(units['render features:blending']['scenes'], ['hdr'])
        self.assertEqual(units['render features:blending']['timing'], 'frame')
        self.assertEqual(unknown, ['nothing'])
        self.assertEqual(units['NtClose']['scenes'], ['city'])
        self.assertEqual(units['command processor:SET_CONSTANT']['scenes'], ['city'])
        self.assertEqual(units['VdSwap']['state'], bc.NOT_FOUND)
        self.assertEqual(units['NtReadFile']['state'], bc.EXERCISED)
        self.assertEqual(units['command processor:type 0 (register writes)']['state'], bc.EXERCISED)
        self.assertEqual(units['memcpy']['state'], bc.EXERCISED)

    def test_what_cannot_be_told_is_settled_by_every_run(self):
        known = {('city', 1, 0, 0), ('msaa', 2, 0, 0), ('msaa', 4, 0, 0)}
        city, msaa2, msaa4 = {'scene': 'city'}, {'scene': 'msaa', 'samples': 2}, {'scene': 'msaa', 'samples': 4}
        for ran, state in (([city, msaa2], bc.CANNOT_TELL), ([city, msaa2, msaa4], bc.NOT_FOUND)):
            units, _ = run()
            runs = [{**r, 'families': ['render features'], 'counts': {}} for r in ran]
            bc.apply_counts(units.values(), runs, database()['gpu'], known)
            self.assertEqual(units['render features:blending']['state'], state)

    def test_a_scene_keeps_what_the_sources_say_until_all_its_variants_ran(self):
        known = {('city', 1, 0, 0), ('city', 1, 0, 1)}
        city = {'scene': 'city', 'families': [], 'counts': {}}
        for ran, state in (([city], bc.EXERCISED), ([city, {**city, 'memexport': 1}], bc.NOT_FOUND)):
            units, _ = run()
            bc.apply_counts(units.values(), ran, database()['gpu'], known)
            self.assertEqual(units['VdSwap']['state'], state)

    def test_a_function_whose_native_took_no_call_is_not_exercised(self):
        units, _ = run()
        scenes = units['memcpy']['scenes']
        self.assertTrue(scenes)
        for taken, state in ((3, bc.EXERCISED), (0, bc.NOT_FOUND)):
            units, _ = run()
            runs = [{'scene': s, 'families': [], 'counts': {}, 'functions': {'memcpy': taken}} for s in scenes]
            bc.apply_counts(units.values(), runs, database()['gpu'], {('city', 1, 0, 0)})
            self.assertEqual(units['memcpy']['state'], state)

    def test_the_runs_of_the_expected_files(self):
        texts = ['frames 240\npm4_hash 0x1\n', 'scene msaa\nsamples 4\nframes 240\n', 'scene hdr\nsamples 1\nhdr 2\n', 'memexport 1\n']
        self.assertEqual(bc.expected_runs(texts), {('city', 1, 0, 0), ('msaa', 4, 0, 0), ('hdr', 1, 2, 0), ('city', 1, 0, 1)})


class CallRates(unittest.TestCase):
    def test_the_highest_rate_of_the_profiles(self):
        with tempfile.TemporaryDirectory() as folder:
            for title, rate in (('a', '10.5'), ('b', '99'), ('c', '')):
                path = Path(folder) / title / 'hot_functions.csv'
                path.parent.mkdir()
                path.write_text(f'rank,name,calls_per_s,note\n1,memcpy,{rate},"x, y"\n2,,5,\n', encoding='utf-8')
            self.assertEqual(bc.call_rates(Path(folder)), {'memcpy': 99.0})


class Repository(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sources, cls.builders, cls.db = bc.load()
        cls.units, cls.unattributed = bc.coverage(cls.sources, cls.builders, cls.db)

    def test_every_native_is_a_unit_once(self):
        natives = (sum(r['any360'] == 'native' for r in self.db['system_calls']) +
                   len({r['name'] for r in self.db['xdk'] if r['any360'] == 'native'}) +
                   sum(r['state'] == 'native' for r in self.db['gpu']) +
                   sum(r['any360'] == 'native' for r in self.db['instructions']))
        self.assertEqual(len(self.units), natives)

    def test_the_tables_name_known_system_calls(self):
        uses = bc.table_uses(self.sources, 'kImportNames')
        self.assertGreater(len(uses), 100)
        self.assertEqual(set(uses) - {r['name'] for r in self.db['system_calls']}, set())

    def test_every_library_call_is_attributed(self):
        self.assertEqual(self.unattributed, [])

    def test_the_aliases_name_known_functions(self):
        self.assertEqual(set(bc.LIBRARY_SYMBOLS) - {r['name'] for r in self.db['xdk']}, set())

    def test_the_gpu_names_are_units(self):
        names = {(r['family'], r['name']) for r in self.db['gpu']}
        written = {(bc.PACKET, p) for packets in bc.PACKETS_OF_CALLS.values() for p in packets}
        self.assertEqual((set(bc.GPU_SCENES) | written) - names, set())
        self.assertEqual(set(bc.NAMED_FAMILIES) - {family for family, _ in names}, set())

    def test_naming_a_unit_to_count_it_does_not_exercise_it(self):
        states = {u['id']: u['state'] for u in self.units}
        self.assertEqual(states['shader ALU vector:kSetpEqPush'], bc.NOT_FOUND)
        self.assertNotIn('unit_counts.cpp', self.sources)

    def test_the_city_draws(self):
        states = {u['id']: u['state'] for u in self.units}
        for name in ('command processor:DRAW_INDX', 'command processor:XE_SWAP', 'shader fetch:kVertexFetch', 'NtClose'):
            self.assertEqual(states[name], bc.EXERCISED, name)


if __name__ == '__main__':
    unittest.main()
