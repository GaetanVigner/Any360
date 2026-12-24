// The compact indirect-call table's entry format (include/any360/sys/dispatch_table.h): near functions round-trip
// through their offset from the anchor, a function out of 32-bit reach and a null one have no entry, and a module's
// compact table is half its 8-byte one.
#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "any360/sys/dispatch_table.h"

namespace {

namespace dispatch = any360::sys::dispatch;

int failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
  }
}

const void* At(uintptr_t address) { return reinterpret_cast<const void*>(address); }

}  // namespace

int main() {
  const uintptr_t anchor = uintptr_t(0x7FF600000000);
  const void* a = At(anchor);

  for (int64_t offset : {int64_t(16), int64_t(-16), int64_t(0x7FFFFFF0), int64_t(-0x7FFFFFF0), int64_t(INT32_MAX),
                         int64_t(INT32_MIN), int64_t(3)}) {
    const void* f = At(uintptr_t(int64_t(anchor) + offset));
    const int32_t entry = dispatch::Encode(f, a);
    Check(entry == int32_t(offset), "a near function's entry is its offset from the anchor");
    Check(dispatch::Decode(entry, a) == f, "a near entry decodes to its function");
  }
  for (int64_t offset : {int64_t(INT32_MAX) + 1, int64_t(INT32_MIN) - 1, int64_t(8) << 30, -(int64_t(8) << 30)}) {
    Check(dispatch::Encode(At(uintptr_t(int64_t(anchor) + offset)), a) == dispatch::kNoEntry,
          "a function out of 32-bit reach has no entry");
  }
  Check(dispatch::Encode(nullptr, a) == dispatch::kNoEntry, "no function, no entry");
  Check(dispatch::Encode(a, a) == dispatch::kNoEntry, "the anchor itself has no entry");
  Check(dispatch::Encode(At(anchor + 16), nullptr) == dispatch::kNoEntry, "no anchor, no entry");
  Check(dispatch::Decode(dispatch::kNoEntry, a) == nullptr, "no entry decodes to no function");

  Check(dispatch::CompactTableBytes(0xA485F4, 0x10000) == 0xA585F4, "compact table: a byte a guest code byte");
  Check(dispatch::WideTableBytes(0xA485F4, 0x10000) == 2 * dispatch::CompactTableBytes(0xA485F4, 0x10000),
        "the 8-byte table is twice the compact one");

  std::printf("sys_dispatch_table_tests: %d failing checks\n", failures);
  return failures ? 1 : 0;
}
