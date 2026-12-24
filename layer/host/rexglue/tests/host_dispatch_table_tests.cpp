// The compact indirect-call table (any360/sys/dispatch_table.h) inside a running reference runtime (tool mode): the
// runtime writes the entries a module's call sites read, in Any360's format, and keeps them coherent with overrides.
// One guest address goes near, far (a host function out of the anchor's 32-bit reach), near again and cleared; after
// each step the raw entry, the runtime's own read of it and the resolve path must agree on the function a call
// reaches, and the resolve path must not write a far function back. A module that declares no anchor keeps 8-byte
// entries beside it.
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/xmemory.h>

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>

#include "any360/sys/dispatch_table.h"

namespace {

namespace dispatch = any360::sys::dispatch;

int g_failures = 0;
#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint32_t kCompactCode = 0x82000000, kCompactCodeSize = 0x10000, kCompactImageSize = 0x20000;
constexpr uint32_t kWideCode = 0x83000000, kWideCodeSize = 0x10000, kWideImageSize = 0x20000;
constexpr uint32_t kThunks = rex::runtime::FunctionDispatcher::kThunkReserveSize;

int g_calls = 0;
__attribute__((noinline)) void Anchor(PPCContext&, uint8_t*) {}
const void* AnchorAddress() { return reinterpret_cast<const void*>(&Anchor); }
__attribute__((noinline)) void Near(PPCContext&, uint8_t*) { ++g_calls; }
__attribute__((noinline)) void NearOther(PPCContext&, uint8_t*) { g_calls += 10; }

// A host function (a bare `ret`) more than 2 GB from Anchor.
PPCFunc* FarFunction() {
  const uintptr_t anchor = reinterpret_cast<uintptr_t>(&Anchor);
  for (uintptr_t distance : {uintptr_t(8) << 30, uintptr_t(16) << 30, uintptr_t(64) << 30}) {
    for (uintptr_t at : {anchor + distance, anchor > distance ? anchor - distance : 0}) {
      if (!at) continue;
      at &= ~uintptr_t(0xFFFF);
      void* page = VirtualAlloc(reinterpret_cast<void*>(at), 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
      if (!page) continue;
      static_cast<uint8_t*>(page)[0] = 0xC3;
      DWORD old = 0;
      VirtualProtect(page, 4096, PAGE_EXECUTE_READ, &old);
      FlushInstructionCache(GetCurrentProcess(), page, 4096);
      return reinterpret_cast<PPCFunc*>(page);
    }
  }
  return nullptr;
}

int32_t RawEntry(rex::memory::Memory* memory, uint32_t guest) {
  int32_t entry;
  std::memcpy(&entry, memory->TranslateVirtual<const uint8_t*>(kCompactCode + kCompactImageSize + (guest - kCompactCode)), 4);
  return entry;
}

// What a compact call site reaches without the resolve path (REX_CALL_INDIRECT_FUNC's fast path).
PPCFunc* SiteFunction(rex::memory::Memory* memory, uint32_t guest) {
  return reinterpret_cast<PPCFunc*>(const_cast<void*>(dispatch::Decode(RawEntry(memory, guest), AnchorAddress())));
}

PPCFunc* Reached(rex::memory::Memory* memory, uint32_t guest) {
  if (PPCFunc* f = SiteFunction(memory, guest)) return f;
  return rex::runtime::ResolveIndirectFunction(guest);
}

}  // namespace

int main() {
  const std::filesystem::path root = std::filesystem::temp_directory_path() / "any360-host-dispatch-table-tests";
  std::filesystem::create_directories(root);
  rex::Runtime runtime(root);
  rex::RuntimeConfig config;
  config.tool_mode = true;
  if (runtime.Setup(std::move(config)) != 0) {
    std::printf("host_dispatch_table_tests: the reference runtime did not set up\n");
    return 2;
  }
  auto* dispatcher = runtime.function_dispatcher();
  auto* memory = runtime.memory();
  PPCFunc* distant = FarFunction();
  CHECK(distant != nullptr);
  if (distant) {
    const int64_t distance = int64_t(reinterpret_cast<intptr_t>(distant)) - int64_t(reinterpret_cast<intptr_t>(&Anchor));
    CHECK(distance > INT32_MAX || distance < INT32_MIN);
    CHECK(dispatch::Encode(reinterpret_cast<const void*>(distant), AnchorAddress()) == dispatch::kNoEntry);
  }

  rex::memory::DeclareCompactFunctionTable(kCompactCode, reinterpret_cast<const void*>(&Anchor));
  CHECK(dispatcher->InitializeFunctionTable(kCompactCode, kCompactCodeSize, kCompactCode, kCompactImageSize, true));
  CHECK(dispatcher->InitializeFunctionTable(kWideCode, kWideCodeSize, kWideCode, kWideImageSize));

  const uint32_t site = kCompactCode + 0x40, thunk = kCompactCode + kCompactCodeSize + 0x10;
  const uint32_t last = kCompactCode + kCompactCodeSize + kThunks - 4;

  // Near.
  CHECK(dispatcher->SetFunction(site, &Near));
  CHECK(RawEntry(memory, site) == dispatch::Encode(reinterpret_cast<const void*>(&Near), AnchorAddress()));
  CHECK(RawEntry(memory, site) != dispatch::kNoEntry);
  CHECK(memory->TableFunction(site) == &Near);
  CHECK(Reached(memory, site) == &Near);
  CHECK(RawEntry(memory, site + 4) == dispatch::kNoEntry && RawEntry(memory, site - 4) == dispatch::kNoEntry);

  // Far: no entry, the resolve path reaches it, and resolving writes nothing back.
  if (distant) {
    CHECK(dispatcher->SetFunction(site, distant));
    CHECK(RawEntry(memory, site) == dispatch::kNoEntry);
    CHECK(memory->TableFunction(site) == nullptr);
    CHECK(Reached(memory, site) == distant);
    PPCContext ctx{};
    Reached(memory, site)(ctx, memory->virtual_membase());
    CHECK(RawEntry(memory, site) == dispatch::kNoEntry);
  }

  // Near again, another function: the entry follows the override.
  CHECK(dispatcher->SetFunction(site, &NearOther));
  CHECK(memory->TableFunction(site) == &NearOther);
  CHECK(Reached(memory, site) == &NearOther);
  {
    PPCContext ctx{};
    g_calls = 0;
    Reached(memory, site)(ctx, memory->virtual_membase());
    CHECK(g_calls == 10);
  }

  // Cleared: no entry and the resolve path no longer finds a function there.
  CHECK(dispatcher->SetFunction(site, nullptr));
  CHECK(RawEntry(memory, site) == dispatch::kNoEntry);
  CHECK(memory->TableFunction(site) == nullptr);
  CHECK(Reached(memory, site) != &NearOther && Reached(memory, site) != &Near);

  // The thunk reserve and its last slot use the same 4-byte entries.
  CHECK(dispatcher->SetFunction(thunk, &Near));
  CHECK(SiteFunction(memory, thunk) == &Near);
  CHECK(dispatcher->SetFunction(last, &NearOther));
  CHECK(SiteFunction(memory, last) == &NearOther);
  const uint32_t thunk_address = dispatcher->AllocateThunk(&Near, 0);
  CHECK(thunk_address >= kCompactCode + kCompactCodeSize && thunk_address < kCompactCode + kCompactCodeSize + kThunks);
  CHECK(SiteFunction(memory, thunk_address) == &Near);

  // The module with no anchor keeps 8-byte host pointers.
  CHECK(dispatcher->SetFunction(kWideCode + 8, &Near));
  PPCFunc* wide = nullptr;
  std::memcpy(&wide, memory->TranslateVirtual<const uint8_t*>(kWideCode + kWideImageSize + 8 * 2), sizeof(wide));
  CHECK(wide == &Near);
  CHECK(memory->TableFunction(kWideCode + 8) == &Near);
  if (distant) {
    CHECK(dispatcher->SetFunction(kWideCode + 12, distant));
    CHECK(memory->TableFunction(kWideCode + 12) == distant);
  }

  // Table sizes: the compact table is half the 8-byte one.
  CHECK(dispatch::CompactTableBytes(kCompactCodeSize, kThunks) * 2 == dispatch::WideTableBytes(kCompactCodeSize, kThunks));

  std::printf("host_dispatch_table_tests: far function %s, %d failing checks\n", distant ? "placed" : "NOT placed", g_failures);
  std::fflush(stdout);
  std::_Exit(g_failures ? 1 : 0);
}
