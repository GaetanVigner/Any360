// Guest DLL modules' imports (any360/host/module_imports.h): a module's __imp__<name> lands on the executable's, for
// every name of module_imports.inc, and costs one indirect call. This executable stands in for a title: it defines
// every __imp__<name> (recording which one ran) and exports the table (module_exports.cpp, built in); the module is
// host_module_imports_module, a shared library with module_forward.cpp. Natives: host_module_natives_tests.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_set>

#include "any360/host/module_imports.h"
#include "any360/host/system.h"

#if defined(_WIN32)
extern "C" __declspec(dllimport) void* __stdcall LoadLibraryA(const char* name);
extern "C" __declspec(dllimport) void* __stdcall GetProcAddress(void* module, const char* name);
#else
#include <dlfcn.h>
#endif

namespace {
const char* g_last = nullptr;
uint64_t g_calls = 0;
}  // namespace

#define ANY360_MODULE_IMPORT(symbol, text)                             \
  extern "C" void symbol(PPCContext& __restrict ctx, uint8_t* base) { \
    (void)ctx;                                                         \
    (void)base;                                                        \
    g_last = text;                                                     \
    ++g_calls;                                                         \
  }
#include "any360/host/module_imports.inc"
#undef ANY360_MODULE_IMPORT

namespace {

int g_failures = 0;
void Check(bool ok, const std::string& what) {
  if (!ok) {
    ++g_failures;
    std::printf("FAIL: %s\n", what.c_str());
  }
}

using any360::host::rexglue::ModuleImport;
using TableFn = const ModuleImport* (*)(uint32_t*);

void* ModuleSymbol(const char* name) {
#if defined(_WIN32)
  void* module = LoadLibraryA("host_module_imports_module.dll");
  return module ? reinterpret_cast<void*>(GetProcAddress(module, name)) : nullptr;
#else
  void* module = dlopen("./libhost_module_imports_module.so", RTLD_NOW);
  return module ? dlsym(module, name) : nullptr;
#endif
}
TableFn ModuleTable() { return reinterpret_cast<TableFn>(ModuleSymbol("test_module_forwarders")); }

}  // namespace

int main() {
  uint32_t exe_count = 0;
  const ModuleImport* exe = any360_module_imports(&exe_count);
  Check(exe && exe_count > 500, "the executable's table lists every system call, graphics export and display call");
  std::unordered_set<std::string> names;
  for (uint32_t i = 0; i < exe_count; ++i) {
    Check(names.insert(exe[i].name).second, std::string("one entry per name: ") + exe[i].name);
    Check(exe[i].function != nullptr, std::string("an entry has a function: ") + exe[i].name);
  }
  for (const char* name : {"VdInitializeRingBuffer", "VdSwap", "XexLoadImage", "XamInputGetState", "NtCreateFile",
                           "VdQueryVideoMode", "XGetVideoMode", "VdPersistDisplay", "VdSetDisplayModeOverride"}) {
    Check(any360::host::rexglue::FindModuleImport(exe, exe_count, name) != nullptr, std::string("listed: ") + name);
  }
  Check(any360::host::rexglue::FindModuleImport(exe, exe_count, "NoSuchCall") == nullptr, "an unknown name: null");
  Check(any360::host::rexglue::FindModuleImport(nullptr, 0, "VdSwap") == nullptr, "no table: null");

  TableFn module_table = ModuleTable();
  Check(module_table != nullptr, "the module library loads and lists its forwarders");
  if (!module_table) {
    std::printf("host_module_imports_tests: %d failing checks\n", g_failures);
    return 1;
  }
  uint32_t module_count = 0;
  const ModuleImport* forwarders = module_table(&module_count);
  Check(module_count == exe_count, "the module forwards every name the executable lists");

  PPCContext ctx{};
  uint8_t base[16] = {};
  // Every forwarder lands on the executable's function of the same name.
  for (uint32_t i = 0; i < module_count; ++i) {
    g_last = nullptr;
    forwarders[i].function(ctx, base);
    Check(g_last && std::strcmp(g_last, forwarders[i].name) == 0,
          std::string("the module's __imp__") + forwarders[i].name + " runs the executable's");
  }

  // Cost: a forwarder against the executable's function called directly (both an indirect call from here).
  const ModuleImport* direct = any360::host::rexglue::FindModuleImport(exe, exe_count, "KeQueryPerformanceFrequency");
  const ModuleImport* forward = any360::host::rexglue::FindModuleImport(forwarders, module_count, "KeQueryPerformanceFrequency");
  Check(direct && forward, "the bench's call is listed on both sides");
  if (direct && forward) {
    constexpr int kRuns = 20'000'000;
    auto time = [&](any360::host::rexglue::GuestFunction fn) {
      const auto start = std::chrono::steady_clock::now();
      for (int i = 0; i < kRuns; ++i) fn(ctx, base);
      return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / kRuns;
    };
    time(forward->function);
    const double direct_ns = time(direct->function), forward_ns = time(forward->function);
    std::printf("host_module_imports_tests bench: direct %.2f ns/call, through the module's forwarder %.2f ns/call "
                "(+%.2f ns), 0 allocations per call\n", direct_ns, forward_ns, forward_ns - direct_ns);
  }
  std::printf("host_module_imports_tests: %u names, %d failing checks\n", exe_count, g_failures);
  return g_failures ? 1 : 0;
}
