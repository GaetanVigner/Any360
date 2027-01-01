// XNetGetOpt and XnpLogonGetStatus through their PowerPC adapters: r3, every guest byte written
// and the bytes around them, and the host heap. The reference runtime is not run, only linked for the context's type.
#include <rex/ppc.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "any360/sys/exports.h"
#include "any360/sys/guest.h"
#include "guest_memory.h"

namespace {

using Function = void (*)(PPCContext& ctx, uint8_t* base);

int g_failures = 0;

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint32_t kStack = 0x40100000, kStackSize = 0x10000, kStart = 0x40010000, kSize = 0x4000,
                   kParams = kStart + 0x100, kBuffer = kStart + 0x200, kSizePtr = kStart + 0x300;
constexpr uint8_t kFill = 0xEE;
constexpr uint32_t kSuccess = 0, kWsaEFault = 10014, kWsaEInval = 10022, kWsaEMsgSize = 10040;

uint8_t* g_base = nullptr;

any360::sys::Guest Mem() { return any360::sys::Guest{g_base}; }

Function Export(const char* name) {
  for (unsigned i = 0; i < any360::sys::kExportCount; ++i) {
    if (!std::strcmp(any360::sys::kExports[i].name, name)) {
      return reinterpret_cast<Function>(any360::sys::kExports[i].function);
    }
  }
  std::printf("%s: no adapter\n", name);
  ++g_failures;
  return nullptr;
}

uint32_t Call(Function f, std::initializer_list<uint64_t> args) {
  PPCContext ctx{};
  ctx.fpscr.InitHost();
  PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  int i = 0;
  for (const uint64_t a : args) regs[i++]->u64 = a;
  ctx.r1.u64 = kStack + kStackSize - 0x1000;
  f(ctx, g_base);
  return ctx.r3.u32;
}

void Clear() { any360::test::GuestMemory::Get().Fill(kStart, kSize, kFill); }

// Every byte of the guest block but [at, at + size) still holds the fill.
bool UntouchedBut(uint32_t at = 0, uint32_t size = 0) {
  for (uint32_t a = kStart; a < kStart + kSize; ++a) {
    if (a - at < size) continue;
    if (Mem().Load8(a) != kFill) return false;
  }
  return true;
}

// (caller, option, value, size in and out)
void GetOpt() {
  const Function get = Export("NetDll_XNetGetOpt"), startup = Export("NetDll_XNetStartup");
  if (!get || !startup) return;
  Clear();
  Mem().Store32(kSizePtr, 13);
  CHECK(Call(get, {1, 2, kBuffer, kSizePtr}) == kWsaEInval);
  CHECK(Call(get, {1, 1, kBuffer, 0}) == kWsaEInval);
  CHECK(Mem().Load32(kSizePtr) == 13 && UntouchedBut(kSizePtr, 4));

  for (const uint32_t room : {0u, 12u}) {
    Clear();
    Mem().Store32(kSizePtr, room);
    CHECK(Call(get, {1, 1, 0, kSizePtr}) == kWsaEMsgSize);
    CHECK(Mem().Load32(kSizePtr) == 13 && UntouchedBut(kSizePtr, 4));
  }

  Clear();
  Mem().Store32(kSizePtr, 13);
  CHECK(Call(get, {1, 1, 0, kSizePtr}) == kWsaEFault);
  CHECK(Mem().Load32(kSizePtr) == 13 && UntouchedBut(kSizePtr, 4));

  // The startup parameters, their first byte their size: at most 13 bytes are kept, a shorter set is zero-filled.
  for (const uint32_t given : {13u, 20u, 5u}) {
    Clear();
    for (uint32_t i = 0; i < 20; ++i) Mem().Store8(kParams + i, uint8_t(i ? i : given));
    CHECK(Call(startup, {1, kParams}) == kSuccess);
    for (const uint32_t room : {13u, 0xFFFFFFFFu}) {
      Clear();
      Mem().Store32(kSizePtr, room);
      CHECK(Call(get, {1, 1, kBuffer, kSizePtr}) == kSuccess);
      CHECK(Mem().Load32(kSizePtr) == 13);
      const uint32_t kept = given < 13 ? given : 13;
      CHECK(Mem().Load8(kBuffer) == given);
      for (uint32_t i = 1; i < 13; ++i) CHECK(Mem().Load8(kBuffer + i) == (i < kept ? i : 0));
      Mem().Store32(kSizePtr, 0xEEEEEEEE);
      for (uint32_t i = 0; i < 13; ++i) Mem().Store8(kBuffer + i, kFill);
      CHECK(UntouchedBut());
    }
  }
}

// (caller, status block)
void LogonGetStatus() {
  const Function status = Export("NetDll_XnpLogonGetStatus");
  if (!status) return;
  Clear();
  CHECK(Call(status, {1, 0}) == kSuccess);
  CHECK(UntouchedBut());
  CHECK(Call(status, {1, kBuffer}) == kSuccess);
  CHECK(Mem().Load32(kBuffer + 4) == 0 && Mem().Load64(kBuffer + 8) == 0);
  for (uint32_t i = 4; i < 16; ++i) Mem().Store8(kBuffer + i, kFill);
  CHECK(UntouchedBut());
}

}  // namespace

int main() {
  auto& memory = any360::test::GuestMemory::Get();
  g_base = memory.base();
  memory.Fill(kStack, kStackSize, 0);
  GetOpt();
  LogonGetStatus();
  std::printf("sys_net_xnp_tests: XNetGetOpt, XnpLogonGetStatus, %d failures\n", g_failures);
  return g_failures ? 1 : 0;
}
