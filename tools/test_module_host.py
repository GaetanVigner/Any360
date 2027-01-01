"""The functions of the executable a guest DLL module's natives call (any360/host/module_host.inc) against the headers
the natives are in: every function declared there and defined elsewhere is listed once with the same signature, and
nothing else is. A handler that calls a function missing from the list would not link in a module."""

import pathlib
import re
import unittest

HOST = pathlib.Path(__file__).resolve().parent.parent / 'layer' / 'host' / 'rexglue' / 'include' / 'any360' / 'host'
# Declared in the headers and not in the list, on purpose.
OTHERWISE = {
    'd3d::FirstDevice',      # ModuleHost::first_device: the count of calls left comes back with it
    'xdk::DescribeBytes',    # the verify lines' byte summary, called inside xdk_natives.cpp and by its tests
    'xdk::SetVerifyScratch',  # the buffer of the verify's frozen copies, given by host_xdk_crt_tests
    'xdk::RegisterBound',  # defined in each image: a module keeps its bindings until it attaches (module_host.cpp)
    'xdk::GetBoundCounts',  # the verify's counts by bound address, read by host_xdk_crt_tests
    'xdk::ReportVerifyByAddress',  # logged by the executable when the runtime stops
    'xdk::VerifyByAddressLines',  # that report's lines, read by host_xdk_crt_tests
    'xdk::XapiCalls',  # the XAPI handlers' counts, read by host_xdk_xapi_tests
    'xdk::LuaVerifyTotals',  # the Lua verify's counts, read by host_xdk_lua_tests
}
# rexglue.h is the title's side of the binding (start, stop, settings): its functions the natives call.
REXGLUE = {'GraphicsBound', 'GpuProgress', 'GuestTimeBase', 'WaitGpuProgress', 'SubmitIndirect', 'SubmitBins'}


def strip(text):
    text = re.sub(r'//[^\n]*', '', text)
    text = re.sub(r'^[ \t]*#(?:[^\n]*\\\n)*[^\n]*', '', text, flags=re.M)
    return re.sub(r'extern "C"[^;{]*;', '', text)


def signature(parameters):
    """The parameters without names, defaults, namespaces or spaces."""
    out = []
    depth, current = 0, ''
    for c in parameters + ',':
        depth += {'(': 1, '<': 1, '{': 1, ')': -1, '>': -1, '}': -1}.get(c, 0)
        if c == ',' and depth == 0:
            p = re.sub(r'=.*', '', current, flags=re.S).strip()
            if p:
                p = re.sub(r'(?:\w+::)+', '', re.sub(r'\b\w+$', '', p) if re.search(r'[\w&*>]\s+\w+$|[&*]\w+$', p) else p)
                out.append(re.sub(r'\s+', '', p))
            current = ''
        else:
            current += c
    return tuple(out)


def declared(text):
    """namespace::name -> signature of every free function declared, not defined, at namespace scope."""
    text = strip(text)
    out, scope, i, statement = {}, [], 0, ''
    while i < len(text):
        c = text[i]
        if c == '{':
            m = re.search(r'namespace\s+([\w:]+)\s*$', statement)
            if m:
                scope.append(m.group(1).split('::')[-1])
            else:
                depth = 1
                while depth:
                    i += 1
                    depth += {'{': 1, '}': -1}.get(text[i], 0)
                if text[i + 1:i + 2] == ';':
                    i += 1
            statement = ''
        elif c == '}':
            scope.pop()
            statement = ''
        elif c == ';':
            s = ' '.join(statement.split())
            m = re.match(r'(?!using|inline|constexpr|template|extern|static|struct|enum|typedef|return)'
                         r'[\w:<>&*, ]+?[ &*](\w+)\((.*)\)$', s)
            if m and '=' not in s.split('(')[0]:
                out.setdefault('%s::%s' % (scope[-1] if scope else '', m.group(1)), set()).add(signature(m.group(2)))
            statement = ''
        else:
            statement += c
        i += 1
    return out


def listed():
    out = {}
    for m in re.finditer(r'^ANY360_HOST_(RUN|CALL)\((.*?), rexglue(?:::(\w+))?, (\w+), \((.*)\), \((.*)\)\)$',
                         (HOST / 'module_host.inc').read_text(encoding='utf-8'), re.M):
        out['%s::%s' % (m.group(3) or 'rexglue', m.group(4))] = (m.group(1), signature(m.group(5)))
    return out


class ModuleHost(unittest.TestCase):
    def test_every_function_listed(self):
        headers = {}
        for name in ('xdk_natives.h', 'xapi_natives.h', 'lua_natives.h', 'd3d_draw.h', 'd3d_selftest.h', 'guest_fibers.h', 'rexglue.h'):
            for f, s in declared((HOST / name).read_text(encoding='utf-8')).items():
                if name == 'rexglue.h' and f.split('::')[1] not in REXGLUE:
                    continue
                headers.setdefault(f, set()).update(s)
        entries = listed()
        self.assertGreater(len(entries), 40)
        self.assertEqual(sorted(set(headers) - OTHERWISE), sorted(entries))
        for f, (_, s) in entries.items():
            self.assertIn(s, headers[f], f)

    def test_run_entries_take_the_guest_base(self):
        for f, (kind, s) in listed().items():
            self.assertEqual(kind == 'RUN', 'uint8_t*' in s, f)

    def test_the_import_list_redefines_every_binding_macro(self):
        """module_imports.inc reads system_exports.inc as a list: a macro it leaves alone would define its function."""
        used = set(re.findall(r'^(ANY360_REXGLUE_BIND_\w+)\(', (HOST / 'system_exports.inc').read_text(encoding='utf-8'), re.M))
        text = (HOST / 'module_imports.inc').read_text(encoding='utf-8')
        self.assertGreater(len(used), 4)
        for step in (r'^#pragma push_macro\("(\w+)"\)', r'^#undef (\w+)', r'^#define (\w+)\(', r'^#pragma pop_macro\("(\w+)"\)'):
            self.assertLessEqual(used, set(re.findall(step, text, re.M)), step)

    def test_a_missing_function_is_seen(self):
        text = 'namespace a::xdk {\nvoid New(PPCContext& ctx, int n = 1);\ninline void Not() { New(); }\n}\n'
        self.assertEqual(declared(text), {'xdk::New': {('PPCContext&', 'int')}})


if __name__ == '__main__':
    unittest.main()
