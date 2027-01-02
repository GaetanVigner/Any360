// The PowerPC adapters of step 12's calls (any360::sys::kExports) called as a title calls them: the arguments in
// r3..r10 (the 9th and later on the stack), each export looked up by name, its r3 and the guest bytes it writes
// checked. sys_object_tests checks the answers behind the adapters; this checks that each adapter reads its
// arguments from the registers the call's prototype puts them in and returns its answer in r3. The reference runtime
// is not run (it stubs these calls), only linked for the PowerPC context's type.
#include <rex/ppc.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/config.h"
#include "any360/sys/exports.h"
#include "any360/sys/files.h"
#include "any360/sys/format.h"
#include "any360/sys/ldi.h"
#include "any360/sys/memory.h"
#include "any360/sys/net.h"
#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"
#include "any360/sys/time_zone.h"
#include "any360/sys/win32.h"
#include "any360/sys/xam.h"
#include "any360/sys/xam_messages.h"
#include "guest_memory.h"

namespace {

using namespace any360::sys;
using Function = void (*)(PPCContext& ctx, uint8_t* base);

uint8_t* g_base = nullptr;
int g_failures = 0;

#define CHECK(condition)                                                          \
  do {                                                                            \
    if (!(condition)) {                                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition);                 \
      ++g_failures;                                                               \
    }                                                                             \
  } while (0)

// Guest layout: a PCR whose +0x100 is the current KTHREAD, a stack, buffers.
constexpr uint32_t kPcr = 0x40000000, kKThread = 0x40001000, kStack = 0x40100000, kStackSize = 0x10000,
                   kHeap = 0x41000000, kBuf = 0x40020000, kOv = 0x40030000, kData = 0x40031000, kOut = 0x40032000;

Guest G() { return Guest{g_base}; }

Function Export(const char* name) {
  for (unsigned i = 0; i < kExportCount; ++i) {
    if (!std::strcmp(kExports[i].name, name)) return kExports[i].function;
  }
  std::printf("sys_adapter_tests: %s is not in any360::sys::kExports\n", name);
  std::exit(2);
}

// Calls an export with r3..r10 set; returns r3.
uint64_t Call(const char* name, std::initializer_list<uint64_t> registers) {
  PPCContext ctx{};
  ctx.fpscr.InitHost();
  PPCRegister* r[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  int i = 0;
  for (const uint64_t v : registers) r[i++]->u64 = v;
  ctx.r1.u64 = kStack + kStackSize - 0x1000;
  ctx.r13.u64 = kPcr;
  Export(name)(ctx, g_base);
  return ctx.r3.u64;
}

// An XOVERLAPPED with no event, its fields set to a marker.
void FreshOverlapped() {
  std::memset(g_base + kOv, 0xEE, 0x1C);
  G().Store32(kOv + 0x0C, 0);
}
bool Completed(uint32_t result, uint32_t extended) {
  return G().Load32(kOv) == result && G().Load32(kOv + 4) == 0 && G().Load32(kOv + 0x18) == extended;
}

void Win32AnswerAdapters() {
  Memory().Reset({{0x48000000, 0x100000, 0x1000, false}});
  G().Store32(kOut, 0), G().Store32(kOut + 4, 0x1000);
  CHECK(Memory().AllocateVirtual(G(), kOut, kOut + 4, kMemReserve | kMemCommit, kPageReadWrite, 0) == 0);
  const uint32_t page = G().Load32(kOut);
  CHECK(Call("IsBadReadPtr", {page, 0x1000}) == 0 && Call("IsBadWritePtr", {page, 0x1000}) == 0);
  CHECK(Call("IsBadReadPtr", {0, 1}) == 1 && Call("IsBadWritePtr", {0, 1}) == 1);
  Memory().SetProtect(page, 0x1000, kPageReadOnly);
  CHECK(Call("IsBadReadPtr", {page, 4}) == 0 && Call("IsBadWritePtr", {page, 4}) == 1);
  CHECK(Call("IsBadReadPtr", {0x70000000, 4}) == 0x70000000);

  std::memcpy(g_base + kData, "Ab", 3);
  std::memset(g_base + kOut, 0xAA, 16);
  CHECK(Call("MultiByteToWideChar", {0, 0, kData, 0xFFFFFFFF, kOut, 8}) == 3);
  CHECK(G().Load16(kOut) == 'A' && G().Load16(kOut + 2) == 'b' && G().Load16(kOut + 4) == 0 && g_base[kOut + 6] == 0xAA);
  std::memset(g_base + kData, 0xAA, 8);
  CHECK(Call("WideCharToMultiByte", {0, 0, kOut, 0xFFFFFFFF, kData, 8, 0, 0}) == 3);
  CHECK(std::memcmp(g_base + kData, "Ab", 3) == 0 && g_base[kData + 3] == 0xAA);

  std::memset(g_base + kOut, 0xAA, 32);
  Call("GetLocalTime", {kOut});
  CHECK(G().Load16(kOut) >= 2020 && G().Load16(kOut + 2) >= 1 && G().Load16(kOut + 2) <= 12 && g_base[kOut + 16] == 0xAA);
  const uint64_t time = 133000000000000000ull;
  G().Store64(kData, time);
  CHECK(Call("FileTimeToLocalFileTime", {kData, kOut}) == 1);
  CHECK(G().Load64(kOut) == time + uint64_t(LocalTimeOffset(SystemTime())));
  CHECK(Call("FileTimeToLocalFileTime", {0, kOut}) == 0);

  G().Store32(kOv, 0), G().Store32(kOv + 4, 12), G().Store32(kOut, 0);
  CHECK(Call("GetOverlappedResult", {0, kOv, kOut, 0}) == 1 && G().Load32(kOut) == 12);
  G().Store32(kOv, 0x103);
  CHECK(Call("GetOverlappedResult", {0, kOv, kOut, 0}) == 0);
  CHECK(Call("GetOverlappedResult", {0, 0, kOut, 0}) == 0);
  Memory().Reset({{0x48000000, 0x1000000, 0x1000, false}, {0x49000000, 0x1000000, 0x1000, true}});
}

void AvatarAdapters() {
  // The asynchronous ones: success, or ERROR_IO_PENDING with the overlapped completed (its register checked).
  const std::pair<const char*, int> overlapped_in[] = {
      {"XamAvatarBeginEnumAssets", 5}, {"XamAvatarEndEnumAssets", 0}, {"XamAvatarGenerateMipMaps", 4},
      {"XamAvatarGetAssetBinary", 4}, {"XamAvatarGetAssetIcon", 4}, {"XamAvatarGetManifestsByXuid", 5},
      {"XamAvatarGetMetadataRandom", 3}, {"XamAvatarGetMetadataSignedOutProfile", 2},
      {"XamAvatarGetMetadataSignedOutProfileCount", 1}, {"XamAvatarLoadAnimation", 3}, {"XamAvatarWearNow", 2}};
  for (const auto& [name, slot] : overlapped_in) {
    uint64_t regs[8] = {kData, 1, kData + 0x40, 2, kData + 0x80, 3, 0, 0};
    regs[slot] = 0;
    CHECK(Call(name, {regs[0], regs[1], regs[2], regs[3], regs[4], regs[5]}) == 0);
    regs[slot] = kOv;
    FreshOverlapped();
    const uint64_t r3 = Call(name, {regs[0], regs[1], regs[2], regs[3], regs[4], regs[5]});
    if (r3 != 997 || !Completed(0, 0)) std::printf("  %s: r3 %#llx\n", name, (unsigned long long)r3);
    CHECK(r3 == 997 && Completed(0, 0));
  }
  CHECK(Call("XamAvatarEnumAssets", {kData, kData + 8, kOv}) == 0x80070012);
  // XamAvatarGetAssets: through an overlapped ERROR_FUNCTION_FAILED with E_FAIL.
  CHECK(Call("XamAvatarGetAssets", {kData, 0xFF, 0, kOut, kOut + 4, 0}) == 0);
  FreshOverlapped();
  CHECK(Call("XamAvatarGetAssets", {kData, 0xFF, 0, kOut, kOut + 4, kOv}) == 997 && Completed(0x65B, 0x80004005));
  G().Store32(kOut, 7), G().Store32(kOut + 4, 9);
  CHECK(Call("XamAvatarGetAssetsResultSize", {0xFF, kOut, kOut + 4}) == 0 && G().Load32(kOut) == 0 && G().Load32(kOut + 4) == 0);
  G().Store32(kOut, 7);
  CHECK(Call("XamAvatarGetInstrumentation", {6, kOut}) == 1 && G().Load32(kOut) == 0);
  CHECK(Call("XamAvatarManifestGetBodyType", {kData}) == 1);
  CHECK(Call("XamAvatarReinstallAwardedAsset", {kOut, 16, kOut + 0x20}) == 0);
  CHECK(Call("XamAvatarSetCustomAsset", {16, kData, 0, 0, kData}) == 0);
  Call("XamAvatarSetMocks", {});
  // The package of an asset: X_ASSET_ID (big-endian) to XCONTENT_DATA_AGGREGATE.
  G().Store64(kData, 0x0123456789ABCDEFull), G().Store32(kData + 8, 0x11223344), G().Store32(kData + 12, 0x4D5307E6);
  std::memset(g_base + kOut, 0xAA, 0x160);
  Call("XamAvatarGetInstalledAssetPackageDescription", {kData, kOut});
  CHECK(G().Load32(kOut) == 0 && G().Load32(kOut + 4) == 0x9000 && G().Load32(kOut + 0x140) == 0x4D5307E6);
  CHECK(std::string(reinterpret_cast<const char*>(g_base + kOut + 0x108)) == "0123456789ABCDEF112233444D5307E6");
  CHECK(G().Load64(kOut + 0x138) == 0 && g_base[kOut + 0x148] == 0xAA);
  // The manifest: none kept, then set and read back, through registers and overlapped.
  CHECK(Call("XamAvatarGetManifestLocalUser", {0, kOut, 0}) == 0x80004005);
  CHECK(Call("XamAvatarGetManifestLocalUser", {4, kOut, 0}) == 0x80070057);
  CHECK(Call("XamAvatarGetManifestLocalUser", {0, 0, 0}) == 0x80070057);
  CHECK(Call("XamAvatarGetManifestLocalUser", {1, kOut, 0}) == 0x80070525);
  for (uint32_t i = 0; i < 0x3E8; ++i) g_base[kData + i] = uint8_t(i * 7);
  CHECK(Call("XamAvatarSetManifest", {1, kData, 0}) == 0x80070525);
  FreshOverlapped();
  CHECK(Call("XamAvatarSetManifest", {0, kData, kOv}) == 997 && Completed(0, 0));
  std::memset(g_base + kOut, 0, 0x400);
  CHECK(Call("XamAvatarGetManifestLocalUser", {0, kOut, 0}) == 0 && std::memcmp(g_base + kOut, g_base + kData, 0x3E8) == 0);
  FreshOverlapped();
  CHECK(Call("XamAvatarGetManifestLocalUser", {2, kOut, kOv}) == 997 && Completed(0x65B, 0x80070525));
  // It is the profile setting XPROFILE_GAMERCARD_AVATAR_INFO_1 a title reads too.
  const uint32_t ids = kData + 0x800, size = kData + 0x804, buffer = kData + 0x1000;
  G().Store32(ids, 0x63E80044);
  G().Store32(size, 0x1000);
  CHECK(Call("XamUserReadProfileSettings", {0, 0, 0, 0, 1, ids, size, buffer}) == 0);
  const uint32_t setting = G().Load32(buffer + 4);
  CHECK(G().Load32(setting + 32) == 0x3E8 && std::memcmp(g_base + G().Load32(setting + 36), g_base + kData, 0x3E8) == 0);
}

void UserAdapters() {
  const uint64_t xuid = XamState().title().xuid;
  // XamProfileClose: a profile XamProfileOpen mounted is unmounted (closing it again fails), an unknown name fails.
  std::memcpy(g_base + kData + 0x100, "UPROF", 6);
  CHECK(Call("XamProfileOpen", {xuid, kData + 0x100, 0, 0}) == 0 && !Files().Resolve("UPROF:\\a").empty());
  CHECK(Call("XamProfileClose", {kData + 0x100}) == 0 && Files().Resolve("UPROF:\\a").empty());
  CHECK(Call("XamProfileClose", {kData + 0x100}) == 0x65B);
  // XamProfileClose closes content opened under the name too (Xenia's CloseContent), as XamContentClose would.
  std::memset(g_base + kData + 0x200, 0, 0x134);
  G().Store32(kData + 0x200, 1), G().Store32(kData + 0x204, 1);
  std::memcpy(g_base + kData + 0x200 + 0x108, "pclose", 7);
  std::memcpy(g_base + kData + 0x180, "PSAVE", 6);
  CHECK(Call("XamContentCreate", {0, kData + 0x180, kData + 0x200, 4, 0, 0, 0}) == 0);
  CHECK(!Files().Resolve("PSAVE:\\a").empty());
  CHECK(Call("XamProfileClose", {kData + 0x180}) == 0 && Files().Resolve("PSAVE:\\a").empty());
  CHECK(Call("XamContentClose", {kData + 0x180, 0}) == 2);  // already closed: ERROR_FILE_NOT_FOUND
  CHECK(Call("XamContentDelete", {0, kData + 0x200, 0}) == 0);
  // XamProfileCreate: no other profile; the creation info out set to 0, the device out 1 (as Xenia's).
  G().Store32(kOut, 0x1234), G().Store32(kOut + 4, 0x5678);
  CHECK(Call("XamProfileCreate", {0, kOut + 4, 0, kData, 0, 0, 0, kOut}) == 87);
  CHECK(G().Load32(kOut) == 0 && G().Load32(kOut + 4) == 1);
  // XamProfileGetCreationStatus: the info's offline XUID (at 0xA78: after the flags, device, account 0x17C, payment
  // info 0x8F0 and a word) out; no info, success and nothing written.
  G().Store64(kBuf + 0xA70, 0xBAD), G().Store64(kBuf + 0xA78, 0xE000000000001234ull);
  CHECK(Call("XamProfileGetCreationStatus", {kBuf, kOut + 8}) == 0 && G().Load64(kOut + 8) == 0xE000000000001234ull);
  G().Store64(kOut + 8, 7);
  CHECK(Call("XamProfileGetCreationStatus", {0, kOut + 8}) == 0 && G().Load64(kOut + 8) == 7);
  // XamProfileLoadAccountInfo: the account XamProfileFindAccount gives, for the local XUID only.
  std::memset(g_base + kOut + 0x100, 0xAA, 0x400);
  CHECK(Call("XamProfileFindAccount", {xuid, kOut + 0x100, 0}) == 0);
  CHECK(Call("XamProfileLoadAccountInfo", {1, xuid, kOut + 0x300}) == 0);
  CHECK(!std::memcmp(g_base + kOut + 0x100, g_base + kOut + 0x300, XamState().kAccountSize));
  CHECK(Call("XamProfileLoadAccountInfo", {1, xuid + 1, kOut + 0x300}) == 87);
  CHECK(Call("XamProfileLoadAccountInfo", {1, 0, kOut + 0x300}) == 87 && Call("XamProfileLoadAccountInfo", {1, xuid, 0}) == 87);
  // XamUserCreateTitlesPlayedEnumerator: an empty enumerator of 0xA8-byte items; its first enumeration is the end.
  CHECK(Call("XamUserCreateTitlesPlayedEnumerator", {0, 0, 0, 0, 5, kOut, kOut + 4}) == 0 && G().Load32(kOut) == 5 * 0xA8);
  const uint32_t titles = G().Load32(kOut + 4);
  CHECK(titles != 0 && Call("XamEnumerate", {titles, 0, kBuf, 5 * 0xA8, kOut + 8, 0}) == 18);
  CHECK(Call("NtClose", {titles}) == 0);
  CHECK(Call("XamUserCreateTitlesPlayedEnumerator", {0, 1, 0, 0, 5, kOut, kOut + 4}) == 0x65B);
  CHECK(Call("XamUserCreateTitlesPlayedEnumerator", {0, 4, 0, 0, 5, kOut, kOut + 4}) == 87);
  CHECK(Call("XamUserCreateTitlesPlayedEnumerator", {0, 0, 0, 0, 0, kOut, kOut + 4}) == 87);
  CHECK(Call("XamUserCreateTitlesPlayedEnumerator", {0, 0, 0, 0, 5, 0, kOut + 4}) == 87);
  CHECK(Call("XamUserCreateTitlesPlayedEnumerator", {0, 0, 0, 0, 5, kOut, 0}) == 87);
  CHECK(Call("XamUserIsGuest", {0}) == 0 && Call("XamUserIsGuest", {7}) == 0);
  // XamUserIsUnsafeProgrammingAllowed: allowed for users 0-3 and XUSER_INDEX_ANY.
  for (const uint32_t user : {0u, 3u, 0xFFu}) {
    G().Store32(kOut, 0);
    CHECK(Call("XamUserIsUnsafeProgrammingAllowed", {user, 0, kOut}) == 0 && G().Load32(kOut) == 1);
  }
  CHECK(Call("XamUserIsUnsafeProgrammingAllowed", {4, 0, kOut}) == 87 && Call("XamUserIsUnsafeProgrammingAllowed", {0, 0, 0}) == 87);
  // XamUserLogonEx: success, through the overlapped when given.
  CHECK(Call("XamUserLogonEx", {kData, 0, 0}) == 0);
  FreshOverlapped();
  CHECK(Call("XamUserLogonEx", {kData, 0, kOv}) == 997 && Completed(0, 0));
  CHECK(Call("XamUserNuiEnableBiometric", {0, 1}) == 0x80070057);
  CHECK(Call("XamUserNuiGetUserIndex", {0, kOut}) == 0x80070525);
  CHECK(Call("XamUserNuiGetUserIndexForBind", {kOut}) == 0x80004005 && Call("XamUserNuiGetUserIndexForBind", {0}) == 0x80070057);
}

// An XCONTENT_DATA_INTERNAL at `at` naming the saved game `name` on `device`.
void ContentData(uint32_t at, const char* name, uint32_t device = 1) {
  std::memset(g_base + at, 0, 0x148);
  G().Store32(at, device), G().Store32(at + 4, 1);
  std::memcpy(g_base + at + 0x108, name, std::strlen(name));
}

// Marketplace content (DLC) as a launcher installs it: under marketplace_root (the zero XUID's folder), not the
// profile's content_root, with a header that keeps the package's licence mask after the aggregate data. Enumerated
// with its display name, opened with its licence, its files found through the root name.
void MarketplaceContentAdapters() {
  const std::filesystem::path market = XamState().title().content_root.parent_path() / "market";
  XamState().title().marketplace_root = market;
  const char* id = "E4DDBC100F97B6954B84E82ED807E79B5A4314C0";
  std::filesystem::create_directories(market / "00000002" / id / "Streaming");
  std::ofstream(market / "00000002" / id / "Streaming" / "pack.bin") << "dlc";
  std::vector<uint8_t> header(0x148 + 4, 0);
  header[3] = 1, header[7] = 2;  // device 1, type 2 (big-endian)
  for (int i = 0; i < 4; ++i) header[8 + 2 * i + 1] = uint8_t("Pack"[i]);
  std::memcpy(header.data() + 0x108, id, 40);
  header[0x140] = 0x4D, header[0x141] = 0x53, header[0x142] = 0x07, header[0x143] = 0xDC;
  header[0x148] = 0x0B;  // licence mask 0x0000000B, little-endian
  std::filesystem::create_directories(market / "Headers" / "00000002");
  std::ofstream(market / "Headers" / "00000002" / (std::string(id) + ".header"), std::ios::binary)
      .write(reinterpret_cast<const char*>(header.data()), std::streamsize(header.size()));
  // A saved game of the profile stays under content_root: the two roots are kept apart.
  std::filesystem::create_directories(XamState().title().content_root / "00000002" / "not-a-pack");

  // Enumerated from the shared folder only, with the header's display name and the folder's name.
  CHECK(Call("XamContentCreateEnumerator", {0, 1, 2, 0, 4, kOut + 4, kOut}) == 0);
  std::memset(g_base + kBuf, 0, 4 * 0x134);
  CHECK(Call("XamEnumerate", {G().Load32(kOut), 0, kBuf, 4 * 0x134, kOut + 8, 0}) == 0 && G().Load32(kOut + 8) == 1);
  CHECK(G().Load32(kBuf + 4) == 2 && G().Load16(kBuf + 8) == 'P' && G().Load16(kBuf + 14) == 'k');
  CHECK(!std::memcmp(g_base + kBuf + 0x108, id, 40));
  Call("NtClose", {G().Load32(kOut)});

  // Opened (open existing) with its licence; its files through the root name; closed.
  std::memcpy(g_base + kData + 0x400, g_base + kBuf, 0x134);
  std::memcpy(g_base + kData + 0x180, "DLC1", 5);
  G().Store32(kOut + 0x20, 0xAAAAAAAA);
  CHECK(Call("XamContentCreate", {0, kData + 0x180, kData + 0x400, 3, 0, kOut + 0x20, 0}) == 0);
  CHECK(G().Load32(kOut + 0x20) == 0x0000000B);
  CHECK(Files().Resolve("DLC1:\\Streaming\\pack.bin") == market / "00000002" / id / "Streaming" / "pack.bin");
  CHECK(Call("XamContentClose", {kData + 0x180, 0}) == 0);
  // A saved game (type 1) still gets licence 0.
  ContentData(kData + 0x200, "lsave");
  G().Store32(kOut + 0x20, 0xAAAAAAAA);
  CHECK(Call("XamContentCreate", {0, kData + 0x180, kData + 0x200, 4, 0, kOut + 0x20, 0}) == 0 && G().Load32(kOut + 0x20) == 0);
  CHECK(Call("XamContentClose", {kData + 0x180, 0}) == 0 && Call("XamContentDelete", {0, kData + 0x200, 0}) == 0);
  // Without a marketplace root, Marketplace content is under content_root as before.
  XamState().title().marketplace_root.clear();
  CHECK(Call("XamContentCreateEnumerator", {0, 1, 2, 0, 4, kOut + 4, kOut}) == 0);
  CHECK(Call("XamEnumerate", {G().Load32(kOut), 0, kBuf, 4 * 0x134, kOut + 8, 0}) == 0 && G().Load32(kOut + 8) == 1);
  CHECK(!std::memcmp(g_base + kBuf + 0x108, "not-a-pack", 10));
  Call("NtClose", {G().Load32(kOut)});
  std::error_code error;
  std::filesystem::remove_all(XamState().title().content_root / "00000002", error);
}

void ContentAdapters() {
  // A package made as a title makes it (its folder and header), closed again.
  ContentData(kData + 0x200, "cpkg");
  std::memcpy(g_base + kData + 0x180, "CPKG", 5);
  CHECK(Call("XamContentCreate", {0, kData + 0x180, kData + 0x200, 4, 0, 0, 0}) == 0 && Call("XamContentClose", {kData + 0x180, 0}) == 0);

  // XamContentGetAttributesInternal: attributes 0, the folder's three times (FILETIMEs of this century: 2015-2070),
  // size 0; 36 bytes and no more. A missing package: ERROR_FUNCTION_FAILED, the overlapped untouched.
  std::memset(g_base + kOut, 0xAA, 0x30);
  CHECK(Call("XamContentGetAttributesInternal", {kData + 0x200, kOut, 0}) == 0);
  CHECK(G().Load32(kOut) == 0 && G().Load32(kOut + 28) == 0 && G().Load32(kOut + 32) == 0 && g_base[kOut + 36] == 0xAA);
  for (uint32_t i = 0; i < 3; ++i) {
    const uint32_t high = G().Load32(kOut + 4 + 8 * i);
    CHECK(high > 0x01D00000 && high < 0x02200000);
  }
  FreshOverlapped();
  CHECK(Call("XamContentGetAttributesInternal", {kData + 0x200, kOut, kOv}) == 997 && Completed(0, 0));
  ContentData(kData + 0x400, "missing");
  FreshOverlapped();
  CHECK(Call("XamContentGetAttributesInternal", {kData + 0x400, kOut, kOv}) == 0x65B && G().Load32(kOv) == 0xEEEEEEEE);

  // XamContentGetDeviceVolumePath: "hdd0\", truncated to the size and terminated; another device fails.
  std::memset(g_base + kOut, 0xAA, 16);
  CHECK(Call("XamContentGetDeviceVolumePath", {1, kOut, 16, 1}) == 0 && !std::memcmp(g_base + kOut, "hdd0\\\0", 6));
  std::memset(g_base + kOut, 0xAA, 16);
  CHECK(Call("XamContentGetDeviceVolumePath", {1, kOut, 3, 0}) == 0 && !std::memcmp(g_base + kOut, "hd\0", 3) && g_base[kOut + 3] == 0xAA);
  CHECK(Call("XamContentGetDeviceVolumePath", {2, kOut, 16, 0}) == 0x65B);

  // XamContentGetLocalizedDeviceData: XamContentGetDeviceData's bytes, the disc named "Optical Drive".
  CHECK(Call("XamContentGetDeviceData", {1, kOut}) == 0 && Call("XamContentGetLocalizedDeviceData", {1, kOut + 0x100}) == 0);
  CHECK(!std::memcmp(g_base + kOut, g_base + kOut + 0x100, 0x50));
  CHECK(Call("XamContentGetLocalizedDeviceData", {2, kOut + 0x100}) == 0 && G().Load32(kOut + 0x100) == 2);
  for (uint32_t i = 0; i < 14; ++i) CHECK(G().Load16(kOut + 0x100 + 24 + 2 * i) == uint16_t(u"Optical Drive"[i]));
  CHECK(Call("XamContentGetLocalizedDeviceData", {3, kOut + 0x100}) == 1167);  // ERROR_DEVICE_NOT_CONNECTED

  // XamContentGetLocalizedString: the console language's display name and description, truncated and terminated.
  const uint32_t metadata = kBuf;  // 0x93D6 bytes
  std::memset(g_base + metadata, 0, 0x93D6);
  G().Store32(metadata + 4, 2);
  const uint32_t saved_language = Console().language;
  auto put = [&](uint32_t at, const char16_t* text) {
    for (uint32_t i = 0; text[i]; ++i) G().Store16(at + 2 * i, uint16_t(text[i]));
  };
  Console().language = 3;  // German: the third slot
  put(metadata + 0xCD + 2 * 0x100, u"Spielstand");
  put(metadata + 0x9CD + 2 * 0x100, u"Beschreibung");
  std::memset(g_base + kOut, 0xAA, 0x100);
  CHECK(Call("XamContentGetLocalizedString", {metadata, kOut, 6, kOut + 0x80, 64}) == 0);
  for (uint32_t i = 0; i < 5; ++i) CHECK(G().Load16(kOut + 2 * i) == uint16_t(u"Spiel"[i]));
  CHECK(G().Load16(kOut + 10) == 0 && G().Load16(kOut + 12) == 0xAAAA);
  for (uint32_t i = 0; i < 13; ++i) CHECK(G().Load16(kOut + 0x80 + 2 * i) == uint16_t(u"Beschreibung"[i]));
  // Language 10 (Polish) sits in the version 2 slots; with version 1 it is empty.
  Console().language = 10;
  put(metadata + 0x50D6, u"Zapis");
  CHECK(Call("XamContentGetLocalizedString", {metadata, kOut, 64, 0, 0}) == 0 && G().Load16(kOut) == 'Z' && G().Load16(kOut + 10) == 0);
  G().Store32(metadata + 4, 1);
  CHECK(Call("XamContentGetLocalizedString", {metadata, kOut, 64, 0, 0}) == 0 && G().Load16(kOut) == 0);
  Console().language = saved_language;
  CHECK(Call("XamContentGetLocalizedString", {0, kOut, 64, 0, 0}) == 87);

  // The language the player chose (--any360_language): every language call answers it; an id outside 1-17 is refused.
  CHECK(Call("XGetLanguage", {}) == 1 && Call("XamGetLanguage", {}) == 1);
  CHECK(SetConsoleLanguage(4) && Call("XGetLanguage", {}) == 4 && Call("XamGetLanguage", {}) == 4);
  std::memset(g_base + kOut, 0, 8);
  CHECK(Call("ExGetXConfigSetting", {3, 0x09, kOut, 4, 0}) == 0 && G().Load32(kOut) == 4);
  CHECK(SetConsoleLanguage(13) && Call("XGetLanguage", {}) == 1 && Call("XamGetLanguage", {}) == 13);  // Swedish: not a base language
  CHECK(!SetConsoleLanguage(0) && !SetConsoleLanguage(18) && Console().language == 13);
  Console().language = saved_language;

  // XamContentResolveInternal: the package's device path, mounted on its folder (made when asked); through a root
  // name, the name (taken: ERROR_ALREADY_EXISTS, the path still given); the disc's path as Xenia gives it.
  ContentData(kData + 0x400, "rpkg");
  std::memset(g_base + kOut, 0xAA, 0x100);
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 0x100, 1, 0, 0}) == 0);
  CHECK(!std::strcmp(reinterpret_cast<const char*>(g_base + kOut), "\\Device\\Content\\00000001\\rpkg"));
  CHECK(std::filesystem::is_directory(XamState().title().content_root / "00000001" / "rpkg"));
  CHECK(!Files().Resolve("\\Device\\Content\\00000001\\rpkg\\file.bin").empty());
  std::memset(g_base + kOut, 0xAA, 0x100);
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 8, 0, 0, 0}) == 0 && !std::memcmp(g_base + kOut, "\\Device\0", 8));
  std::memcpy(g_base + kData + 0x180, "RROOT", 6);
  FreshOverlapped();
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 0x100, 0, kData + 0x180, kOv}) == 997 && Completed(0, 0));
  CHECK(!std::strcmp(reinterpret_cast<const char*>(g_base + kOut), "RROOT:") && Files().HasLink("RROOT:"));
  CHECK(!Files().Resolve("RROOT:\\file.bin").empty());
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 0x100, 0, kData + 0x180, 0}) == 0xB7);
  CHECK(!std::strcmp(reinterpret_cast<const char*>(g_base + kOut), "RROOT:"));
  Files().Unlink("RROOT:");
  // Asked again (the package mounted): the same path from the fast path, truncated the same way, through an
  // overlapped too; a name with ':' cleaned as ContentPath cleans it.
  std::memset(g_base + kOut, 0xAA, 0x100);
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 0x100, 0, 0, 0}) == 0);
  CHECK(!std::strcmp(reinterpret_cast<const char*>(g_base + kOut), "\\Device\\Content\\00000001\\rpkg"));
  std::memset(g_base + kOut, 0xAA, 0x100);
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 8, 0, 0, 0}) == 0 && !std::memcmp(g_base + kOut, "\\Device\0", 8));
  FreshOverlapped();
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 0x100, 0, 0, kOv}) == 997 && Completed(0, 0));
  ContentData(kData + 0x600, "a:b");
  CHECK(Call("XamContentResolveInternal", {kData + 0x600, kOut, 0x100, 1, 0, 0}) == 0);
  CHECK(Call("XamContentResolveInternal", {kData + 0x600, kOut, 0x100, 0, 0, 0}) == 0);
  CHECK(!std::strcmp(reinterpret_cast<const char*>(g_base + kOut), "\\Device\\Content\\00000001\\a_b"));
  CHECK(std::filesystem::is_directory(XamState().title().content_root / "00000001" / "a_b"));
  // The content root moved: the mount on the old folder is not taken as resolved; the package mounted again on the
  // new root's folder (made when asked), its files found there.
  const std::filesystem::path old_root = XamState().title().content_root;
  XamState().title().content_root = old_root.parent_path() / "content2";
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 0x100, 1, 0, 0}) == 0);
  CHECK(Files().Resolve("\\Device\\Content\\00000001\\rpkg\\file.bin") ==
        XamState().title().content_root / "00000001" / "rpkg" / "file.bin");
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 0x100, 0, 0, 0}) == 0);
  CHECK(Files().Resolve("\\Device\\Content\\00000001\\rpkg\\file.bin") ==
        XamState().title().content_root / "00000001" / "rpkg" / "file.bin");
  XamState().title().content_root = old_root;
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 0x100, 0, 0, 0}) == 0);
  CHECK(Files().Resolve("\\Device\\Content\\00000001\\rpkg\\file.bin") == old_root / "00000001" / "rpkg" / "file.bin");
  ContentData(kData + 0x400, "dpkg", 2);
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 0x100, 0, 0, 0}) == 0);
  char disc[160];
  std::snprintf(disc, sizeof disc, "D:\\content\\%016llX\\%08X\\00000001\\dpkg",
                static_cast<unsigned long long>(XamState().title().xuid), XamState().title().title_id);
  CHECK(!std::strcmp(reinterpret_cast<const char*>(g_base + kOut), disc));
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 0x100, 0, kData + 0x180, 0}) == 87);  // a root off the drive
  ContentData(kData + 0x400, "xpkg", 3);
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 0x100, 0, 0, 0}) == 87);
  ContentData(kData + 0x400, "..");
  CHECK(Call("XamContentResolveInternal", {kData + 0x400, kOut, 0x100, 1, 0, 0}) == 87);  // names no folder of its own

  // XamReadTile / XamReadTileEx: no tiles in the profile.
  const uint64_t xuid = XamState().title().xuid;
  G().Store32(kOut, 0x1000);
  CHECK(Call("XamReadTile", {1, 0, 7, 0, kBuf, kOut, 0}) == 2 && G().Load32(kOut) == 0);
  CHECK(Call("XamReadTile", {1, 0, 7, 0, 0, kOut, 0}) == 122);
  CHECK(Call("XamReadTile", {1, 0, xuid, 2, kBuf, kOut, 0}) == 2);  // the item id names the profile
  CHECK(Call("XamReadTile", {1, 0, 7, 2, kBuf, kOut, 0}) == 87 && Call("XamReadTile", {1, 0, 7, 0, kBuf, 0, 0}) == 87);
  FreshOverlapped();
  CHECK(Call("XamReadTile", {1, 0, 7, 0, kBuf, kOut, kOv}) == 997 && Completed(2, 0x80070002));
  // XamReadTileEx: the overlapped is its ninth argument, on the caller's stack.
  FreshOverlapped();
  G().Store32(kStack + kStackSize - 0x1000 + 0x54, kOv);
  CHECK(Call("XamReadTileEx", {1, 0, 7, 0, 0, 0, 0, kOut}) == 997 && Completed(122, 0x8007007A));
  G().Store32(kStack + kStackSize - 0x1000 + 0x54, 0);
  CHECK(Call("XamReadTileEx", {1, 0, 7, 0, 0, 0, kBuf, kOut}) == 2);

  // The launch calls: no image besides the title's.
  CHECK(Call("XamContentLaunchImageFromFileInternal", {kData, kData}) == 2);
  CHECK(Call("XamContentLaunchImageInternal", {kData + 0x200, kData}) == 2);
  CHECK(Call("XamContentLaunchImageInternalEx", {kData + 0x200, kData, 0}) == 2);
}

void InfoAdapters() {
  // The country: the console's, set for the run (ExGetXConfigSetting reads the same value).
  const uint8_t country = Console().country;
  CHECK(Call("XamGetCountry", {}) == country);
  CHECK(Call("XamSetCountry", {0x22}) == 0 && Call("XamGetCountry", {}) == 0x22 && Console().country == 0x22);
  Console().country = country;
  // DVR storage: none; the third out untouched.
  G().Store32(kOut, 5), G().Store32(kOut + 4, 6), G().Store32(kOut + 8, 7);
  CHECK(Call("XamGetDvrStorage", {kOut, kOut + 4, kOut + 8}) == 0);
  CHECK(G().Load32(kOut) == 0 && G().Load32(kOut + 4) == 0 && G().Load32(kOut + 8) == 7);
  CHECK(Call("XamSetDvrStorage", {0x100000, 0}) == 0);
  // The font patch names: big-endian UTF-16, laid out once.
  auto patch = [&](uint32_t language, const char16_t* expected) {
    const uint32_t at = uint32_t(Call("XamGetLanguageTypefacePatch", {language}));
    bool same = at != 0;
    for (uint32_t i = 0; same; ++i) {
      same = G().Load16(at + 2 * i) == uint16_t(expected[i]);
      if (!expected[i]) break;
    }
    return same ? at : 0u;
  };
  const uint32_t jk = patch(1, u"file://media:/XenonJKLatin.xttp2");
  CHECK(jk != 0 && patch(9, u"file://media:/XenonJKLatin.xttp2") == jk);
  CHECK(patch(17, u"file://media:/XenonSCLatin.xttp2") != 0 && patch(8, u"file://media:/XenonCLatin.xttp2") != 0);
  // The Live hive: not signed in; E_INVALIDARG without a name, a value or its size; through an overlapped, the
  // result as the extended error too, the length ~0.
  for (const char* name : {"XamGetLiveHiveValueA", "XamGetLiveHiveValueW"}) {
    CHECK(Call(name, {kData, kOut, 64, 0, 0}) == 0x80151802);
    CHECK(Call(name, {0, kOut, 64, 0, 0}) == 0x80070057 && Call(name, {kData, 0, 64, 0, 0}) == 0x80070057);
    CHECK(Call(name, {kData, kOut, 0, 0, 0}) == 0x80070057);
    FreshOverlapped();
    CHECK(Call(name, {kData, kOut, 64, 0xFFFFFFFF, kOv}) == 997);
    CHECK(G().Load32(kOv) == 0x80151802 && G().Load32(kOv + 4) == 0xFFFFFFFF && G().Load32(kOv + 0x18) == 0x80151802);
  }
  CHECK(Call("XamGetStagingMode", {}) == 0);
  CHECK(Call("XamIsNatalPlaybackEnabled", {1, 2}) == 0 && Call("XamIsNuiAutomationEnabled", {1, 2}) == 0);
}

void NuiAdapters() {
  // No Kinect: no tilt controller, the motor's status and the angle fail with nothing written, the flags find no
  // device; the tilt callback kept.
  CHECK(Call("XamNuiCameraGetTiltControllerType", {}) == 0);
  G().Store32(kOut, 0x50), G().Store32(kOut + 4, 0x58745373);  // a status buffer: its size and "XtSs"
  CHECK(Call("XamNuiCameraTiltGetStatus", {kOut}) == 0x80004005 && Call("XamNuiCameraTiltGetStatus", {0}) == 0x80004005);
  G().Store32(kOut + 0x60, 7), G().Store32(kOut + 0x64, 8);
  CHECK(Call("XamNuiCameraElevationGetAngle", {kOut + 0x60, kOut + 0x64}) == 0x80004005);
  CHECK(G().Load32(kOut + 0x60) == 7 && G().Load32(kOut + 0x64) == 8);
  CHECK(Call("XamNuiCameraSetFlags", {1, 2}) == 0x8007048F);
  CHECK(Call("XamNuiCameraTiltSetCallback", {0x82001000}) == 0 && XamState().nui_tilt_callback() == 0x82001000);
  // The depth calibration cleared (0x30 bytes, no more), none stored.
  std::memset(g_base + kOut, 0xAA, 0x40);
  CHECK(Call("XamNuiGetDepthCalibration", {kOut}) == 0xD000000F);
  for (uint32_t i = 0; i < 0x30; ++i) CHECK(g_base[kOut + i] == 0);
  CHECK(g_base[kOut + 0x30] == 0xAA);
  // Identity: the HUD is not enabled.
  CHECK(Call("XamNuiIdentityAbort", {1}) == 0x80004005 && Call("XamNuiIdentityEnrollForSignIn", {1, 2, 3, 4}) == 0x80004005);
  // The engagement update cleared (0x1C bytes, no more), r3 left as it was.
  std::memset(g_base + kOut, 0xAA, 0x20);
  CHECK(Call("XamNuiPlayerEngagementUpdate", {0x1234, 0, kOut}) == 0x1234);
  for (uint32_t i = 0; i < 0x1C; ++i) CHECK(g_base[kOut + i] == 0);
  CHECK(g_base[kOut + 0x1C] == 0xAA);
  CHECK(Call("XamNuiSkeletonGetBestSkeletonIndex", {0}) == ~0ull);
}

// XamGetSystemVersion answers what the host set for the title: 0 by default.
void SystemVersionAdapter() {
  CHECK(XamState().title().system_version == 0);
  for (const uint32_t version : {0x2011C800u, 0u}) {
    XamState().title().system_version = version;
    PPCContext ctx{};
    ctx.r3.u64 = 0xEEEEEEEE;
    Export("XamGetSystemVersion")(ctx, g_base);
    CHECK(ctx.r3.u32 == version);
  }
}

// The ducker's getters answer unity in f1 and leave r3 and guest memory alone.
void DuckerAdapters() {
  PPCContext first{};
  Export("XAudioGetDuckerLevel")(first, g_base);
  for (const char* name : {"XAudioGetDuckerAttackTime", "XAudioGetDuckerHoldTime", "XAudioGetDuckerLevel",
                           "XAudioGetDuckerReleaseTime", "XAudioGetDuckerThreshold"}) {
    PPCContext ctx{};
    ctx.fpscr.InitHost();
    ctx.r3.u64 = 0x1122334455667788ull;
    ctx.f1.f64 = -3.5;
    const AllocCounts before = ThreadAllocations();
    Export(name)(ctx, g_base);
    CHECK(ctx.f1.f64 == 1.0 && ctx.r3.u64 == 0x1122334455667788ull && ThreadAllocations().count == before.count);
  }
}

void MiscAdapters() {
  const ConsoleSettings saved = Console();
  // ExSetXConfigSetting: what ExGetXConfigSetting reads next (a word, a byte); a setting not kept or a size given
  // smaller than the setting's: success all the same (Xenia); no buffer: STATUS_INVALID_PARAMETER_3.
  G().Store32(kData, 0x00080000);
  CHECK(Call("ExSetXConfigSetting", {3, 0x0A, kData, 4}) == 0);
  CHECK(Call("ExGetXConfigSetting", {3, 0x0A, kOut, 4, kOut + 8}) == 0 && G().Load32(kOut) == 0x00080000 && G().Load16(kOut + 8) == 4);
  G().Store8(kData, 0x24);
  CHECK(Call("ExSetXConfigSetting", {3, 0x0E, kData, 1}) == 0 && Console().country == 0x24 && Call("XamGetCountry", {}) == 0x24);
  G().Store32(kData, 5);
  CHECK(Call("ExSetXConfigSetting", {3, 0x09, kData, 2}) == 0 && Console().language == 5);
  CHECK(Call("ExSetXConfigSetting", {3, 0x30, kData, 4}) == 0 && Call("ExSetXConfigSetting", {9, 1, kData, 4}) == 0);
  CHECK(Call("ExSetXConfigSetting", {3, 0x0A, 0, 4}) == 0xC00000F1);
  // ExReadModifyWriteXConfigSettingUlong: (value & kept) | set.
  CHECK(Call("ExReadModifyWriteXConfigSettingUlong", {3, 0x0C, 0xFFFFFFBF, 0x01000000}) == 0);
  CHECK(Console().retail_flags == 0x01000000);
  CHECK(Call("ExGetXConfigSetting", {3, 0x0C, kOut, 4, 0}) == 0 && G().Load32(kOut) == 0x01000000);
  CHECK(Call("ExReadModifyWriteXConfigSettingUlong", {3, 0x19, 0xFFFFFFFE, 0x10}) == 0 && Console().pc_flags == 0x12);
  CHECK(Call("ExReadModifyWriteXConfigSettingUlong", {3, 0x30, 0, 1}) == 0);
  Console() = saved;
  CHECK(Call("XamDoesOmniNeedConfiguration", {}) == 0 && Call("XamFirstRunExperienceShouldRun", {}) == 0);
  CHECK(Call("XamLogLocalizationEtx", {0x80300034, 1}) == 0 && Call("XamLogLocalizationEtx", {0x80300035, 1}) == 0);
  CHECK(Call("XamLogLocalizationEtx", {0x80300036, 1}) == 0x80004001);
  CHECK(Call("XamLookupCommonStringByIndex", {3}) == 0);
  // XamQueryLiveHiveA: the extended error without an overlapped; with one, success and that extended error, E_PENDING.
  CHECK(Call("XamQueryLiveHiveA", {kData, kOut, 64, 0}) == 0x80151802 && Call("XamQueryLiveHiveA", {0, kOut, 64, 0}) == 0x80070057);
  FreshOverlapped();
  CHECK(Call("XamQueryLiveHiveA", {kData, kOut, 64, kOv}) == 0x8000000A && Completed(0, 0x80151802));
  FreshOverlapped();
  CHECK(Call("XamQueryLiveHiveA", {kData, kOut, 0, kOv}) == 0x8000000A && Completed(0, 0x80070057));
  CHECK(Call("XamXStudioRequest", {1, kOut}) == 0x80004005);
}

void UiAdapters() {
  // XamShowSigninUIEx: the profile already signed in, the guide opened and closed (XN_SYS_UI 1 then 0 to a listener);
  // through an overlapped, completed and ERROR_IO_PENDING.
  const uint32_t listener = uint32_t(Call("XamNotifyCreateListener", {1, 0}));  // XNOTIFY_SYSTEM
  CHECK(listener != 0);
  CHECK(Call("XamShowSigninUIEx", {1, 0, 0}) == 0);
  auto next = [&](uint32_t& id, uint32_t& param) {
    const bool got = Call("XNotifyGetNext", {listener, 0, kOut, kOut + 4}) != 0;
    id = G().Load32(kOut), param = G().Load32(kOut + 4);
    return got;
  };
  uint32_t id = 0, param = 0;
  bool opened = false, closed = false;
  while (next(id, param)) {
    if (id == 9) (param ? opened : closed) = true;  // XN_SYS_UI
  }
  CHECK(opened && closed);
  FreshOverlapped();
  CHECK(Call("XamShowSigninUIEx", {1, 0, kOv}) == 997 && Completed(0, 0) && G().Load32(kOv + 4) == 0);
  while (next(id, param)) {}
  // XamShowMarketplaceUIEx: the guide opened and closed for user 0; refused for user 4 or entry point 25, no such user
  // for users 1-3.
  CHECK(Call("XamShowMarketplaceUIEx", {0, 1, 0x4D5308BC00000001ull, 0xFFFFFFFF, 0xFFFFFFFF, 0, 0, 0}) == 0);
  opened = closed = false;
  while (next(id, param)) {
    if (id == 9) (param ? opened : closed) = true;
  }
  CHECK(opened && closed);
  CHECK(Call("XamShowMarketplaceUIEx", {4, 0, 0, 0, 0, 0, 0, 0}) == 87 && Call("XamShowMarketplaceUIEx", {0, 25, 0, 0, 0, 0, 0, 0}) == 87);
  CHECK(Call("XamShowMarketplaceUIEx", {2, 0, 0, 0, 0, 0, 0, 0}) == 0x525);
  CHECK(!next(id, param));  // the refused calls opened nothing
  CHECK(Call("NtClose", {listener}) == 0);
  CHECK(Call("XamShowGoldUpgradeUI", {0, 0, 0}) == 0x65B);
  // The Kinect forms: no Kinect HUD, ERROR_ACCESS_DENIED.
  for (const char* name : {"XamShowNuiDeviceSelectorUI", "XamShowNuiDirtyDiscErrorUI", "XamShowNuiGuideUI",
                           "XamShowNuiMessageBoxUI", "XamShowNuiSigninUI"}) {
    CHECK(Call(name, {1, 0, kData, kData, 1, kData, 0, 0}) == 5);
  }
}

void ModuleAdapters() {
  // XexLoadExecutable: XexLoadImage's answers (the title's module, the system's, nothing else).
  const uint32_t saved_handle = XamState().title().module_handle;
  XamState().title().module_handle = 0x80001234;
  std::memcpy(g_base + kData, "game:\\default.xex", 18);
  CHECK(Call("XexLoadExecutable", {kData, 0, 0, kOut}) == 0 && G().Load32(kOut) == 0x80001234);
  std::memcpy(g_base + kData, "xam.xex", 8);
  CHECK(Call("XexLoadExecutable", {kData, 0, 0, kOut}) == Call("XexLoadImage", {kData, 0, 0, kOut + 4}));
  CHECK(G().Load32(kOut) == G().Load32(kOut + 4) && G().Load32(kOut) != 0);
  std::memcpy(g_base + kData, "other.xex", 10);
  CHECK(Call("XexLoadExecutable", {kData, 0, 0, kOut}) == 0xC000000F && G().Load32(kOut) == 0);
  XamState().title().module_handle = saved_handle;
  // XamLoaderGetMediaInfo(Ex): a game disc, the title's id, the third word 0; r3 untouched (no result).
  const uint32_t saved_title = XamState().title().title_id;
  XamState().title().title_id = 0x4D5307E6;
  std::memset(g_base + kOut, 0xAA, 12);
  CHECK(Call("XamLoaderGetMediaInfo", {kOut, kOut + 4}) == kOut);
  CHECK(G().Load32(kOut) == 1 && G().Load32(kOut + 4) == 0x4D5307E6 && G().Load32(kOut + 8) == 0xAAAAAAAA);
  CHECK(Call("XamLoaderGetMediaInfoEx", {kOut, kOut + 4, kOut + 8}) == kOut && G().Load32(kOut + 8) == 0);
  Call("XamLoaderGetMediaInfoEx", {0, 0, 0});
  XamState().title().title_id = saved_title;
  CHECK(Call("XamUpdateGetBaseSystemVersion", {}) == 1888 && Call("XamUpdateGetCurrentSystemVersion", {}) == 0xFFFF);
}

void InputNetNotifyAdapters() {
  // The non-controller devices: the checks, then no device (ERROR_DEVICE_NOT_CONNECTED); nothing written.
  G().Store32(kOut, 0x20), G().Store16(kOut + 4, 0x1234);
  CHECK(Call("XamInputNonControllerGetRawEx", {5, kBuf, kOut, kOut + 4}) == 0x48F);
  CHECK(Call("XamInputNonControllerGetRawEx", {6, kBuf, kOut, kOut + 4}) == 0x48F);
  CHECK(G().Load32(kOut) == 0x20 && G().Load16(kOut + 4) == 0x1234);
  CHECK(Call("XamInputNonControllerGetRawEx", {4, kBuf, kOut, kOut + 4}) == 0x57);
  CHECK(Call("XamInputNonControllerGetRawEx", {5, 0, kOut, kOut + 4}) == 0x57);
  CHECK(Call("XamInputNonControllerGetRawEx", {5, kBuf, kOut, 0}) == 0x57);
  G().Store32(kOut, 0x21);
  CHECK(Call("XamInputNonControllerGetRawEx", {5, kBuf, kOut, kOut + 4}) == 0x57);
  G().Store32(kOut, 0);
  CHECK(Call("XamInputNonControllerGetRawEx", {5, kBuf, kOut, kOut + 4}) == 0x57);
  G().Store32(kOut, 8);
  CHECK(Call("XamInputNonControllerGetRaw", {kOut + 4, kOut, kBuf}) == 0x48F && Call("XamInputNonControllerGetRaw", {0, kOut, kBuf}) == 0x57);
  CHECK(Call("XamInputNonControllerSetRawEx", {6, kBuf, 0x20}) == 0x48F && Call("XamInputNonControllerSetRawEx", {6, kBuf, 0x21}) == 0x57);
  CHECK(Call("XamInputNonControllerSetRawEx", {7, kBuf, 8}) == 0x57 && Call("XamInputNonControllerSetRawEx", {5, 0, 8}) == 0x57);
  CHECK(Call("XamInputNonControllerSetRaw", {8, kBuf}) == 0x48F && Call("XamInputNonControllerSetRaw", {0, kBuf}) == 0x57);
  // XHTTP: started, no session; the calling thread's last error set each time.
  SetWin32LastError(G(), kKThread, 99);
  CHECK(Call("NetDll_XHttpStartup", {1, 0, 0}) == 1 && Win32LastError(G(), kKThread) == 0);
  CHECK(Call("NetDll_XHttpOpen", {1, kData, 0, 0, 0, 0}) == 0 && Win32LastError(G(), kKThread) == 50);
  // No session, so no handle: each handle call fails with ERROR_INVALID_HANDLE and writes nothing; shutdown succeeds.
  G().Store32(kOut, 0x55), G().Store32(kOut + 4, 0x66);
  for (const char* name : {"NetDll_XHttpCloseHandle", "NetDll_XHttpConnect", "NetDll_XHttpOpenRequest",
                           "NetDll_XHttpSendRequest", "NetDll_XHttpReceiveResponse", "NetDll_XHttpQueryHeaders",
                           "NetDll_XHttpReadData", "NetDll_XHttpWriteData", "NetDll_XHttpSetOption", "NetDll_XHttpDoWork"}) {
    SetWin32LastError(G(), kKThread, 99);
    CHECK(Call(name, {1, 0, kOut, kOut + 4, kOut, kOut + 4, 0, 0}) == 0 && Win32LastError(G(), kKThread) == 6);
  }
  SetWin32LastError(G(), kKThread, 99);
  CHECK(Call("NetDll_XHttpSetStatusCallback", {1, 0, 0x82001000, 0xFFFFFFFF, 0}) == 0xFFFFFFFF &&
        Win32LastError(G(), kKThread) == 6);
  CHECK(G().Load32(kOut) == 0x55 && G().Load32(kOut + 4) == 0x66);
  CHECK(Call("NetDll_XHttpShutdown", {1}) == 1 && Win32LastError(G(), kKThread) == 0);
  // RtlSetLastError: kept for the thread, nothing while the word at r13 + 0x150 is set (a DPC runs).
  SetWin32LastError(G(), kKThread, 99);
  Call("RtlSetLastError", {7});
  CHECK(Win32LastError(G(), kKThread) == 7);
  const uint32_t dpc = G().Load32(kPcr + 0x150);
  G().Store32(kPcr + 0x150, 1);
  Call("RtlSetLastError", {8});
  CHECK(Win32LastError(G(), kKThread) == 7);
  G().Store32(kPcr + 0x150, dpc);
  // NtYieldExecution: STATUS_SUCCESS when another thread of this processor ran, else STATUS_NO_YIELD_PERFORMED.
  {
    const uint32_t alone = Call("NtYieldExecution", {});
    CHECK(alone == 0 || alone == 0x40000024);
#if defined(_WIN32)
    const DWORD_PTR one = DWORD_PTR(1) << (GetActiveProcessorCount(ALL_PROCESSOR_GROUPS) - 1);
    const DWORD_PTR previous = SetThreadAffinityMask(GetCurrentThread(), one);
    std::atomic<bool> stop{false}, started{false};
    std::thread spinner([&] {
      SetThreadAffinityMask(GetCurrentThread(), one);
      started = true;
      while (!stop.load(std::memory_order_relaxed)) {
      }
    });
    while (!started) Sleep(1);
    int yielded = 0, statuses_known = 0;
    for (int i = 0; i < 100; ++i) {
      const uint32_t status = Call("NtYieldExecution", {});
      yielded += status == 0;
      statuses_known += status == 0 || status == 0x40000024;
    }
    stop = true;
    spinner.join();
    SetThreadAffinityMask(GetCurrentThread(), previous);
    CHECK(statuses_known == 100);
    std::printf("sys_adapter_tests: NtYieldExecution beside a spinner on its processor: %d of 100 yielded\n", yielded);
#endif
  }
  // Yield pacing: a thread that keeps yielding with nothing else ready (a lock's spin) goes through the zero-delay
  // pacer. After aperiodic short waits (no cadence), a 20 ms streak of yields sleeps idle back-off slices of at least
  // 100 us once it has gone on for 2 ms; off, the same streak only yields.
  {
    auto longest_call = [&](bool pacing) {
      any360::sys::Threads().SetSpinPacing(true);
      any360::sys::Threads().SetIdleBackoff(true);
      any360::sys::Threads().SetYieldPacing(pacing);
      for (int i = 0; i < 48; ++i) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::microseconds(200);
        while (std::chrono::steady_clock::now() < end) Call("NtYieldExecution", {});
        const auto gap = std::chrono::steady_clock::now() + std::chrono::milliseconds(i % 2 ? 9 : 3);
        while (std::chrono::steady_clock::now() < gap) {
        }
      }
      std::chrono::nanoseconds longest{0};
      uint64_t calls = 0;
      const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(20);
      while (std::chrono::steady_clock::now() < end) {
        const auto start = std::chrono::steady_clock::now();
        const uint32_t status = Call("NtYieldExecution", {});
        longest = std::max(longest, std::chrono::steady_clock::now() - start);
        CHECK(status == 0 || status == 0x40000024);
        ++calls;
      }
      any360::sys::Threads().SetYieldPacing(false);
      any360::sys::Threads().SetSpinPacing(false);
      any360::sys::Threads().SetIdleBackoff(false);
      std::printf("sys_adapter_tests: a 20 ms yield streak, pacing %s: %llu calls, longest %.0f us\n", pacing ? "on" : "off",
                  (unsigned long long)calls, longest.count() / 1e3);
      return longest;
    };
    longest_call(false);
    CHECK(longest_call(true) >= std::chrono::microseconds(100));
    // Each caller of a zero delay is a waiting place of its own.
    std::string lines;
    std::thread waiter([&] {
      any360::sys::Threads().SetSpinPacing(true, [&](const std::string& line) { lines += line + "\n"; });
      any360::sys::Threads().SetYieldPacing(true);
      const uint32_t sp = kStack + kStackSize - 0x1000, caller = sp + 0x70;
      const uint32_t old_chain = G().Load32(sp), old_return = G().Load32(caller - 8);
      const uint32_t old_base = G().Load32(kPcr + 0x70), old_limit = G().Load32(kPcr + 0x74);
      G().Store32(kPcr + 0x70, kStack + kStackSize);
      G().Store32(kPcr + 0x74, kStack);
      G().Store32(sp, caller);
      G().Store64(kOut, 0);
      const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
      for (uint32_t i = 0; std::chrono::steady_clock::now() < end; ++i) {
        G().Store32(caller - 8, 0x82001000 + i % 3 * 4);
        if (i & 1) {
          Call("NtYieldExecution", {});
        } else {
          Call("KeDelayExecutionThread", {1, 0, kOut});
        }
      }
      G().Store32(sp, old_chain);
      G().Store32(caller - 8, old_return);
      G().Store32(kPcr + 0x70, old_base);
      G().Store32(kPcr + 0x74, old_limit);
      any360::sys::Threads().SetYieldPacing(false);
      any360::sys::Threads().SetSpinPacing(false);
    });
    waiter.join();
    CHECK(lines.find("3 waiting places") != std::string::npos);
  }
  // Network storage: off unless the user's preference says on (user 0 only).
  CHECK(Call("XamNetworkStorageHasUserEnabledStorage", {0}) == 0 && Call("XamNetworkStorageHasUserEnabledStorage", {4}) == 0);
  CHECK(Call("XamUserWriteUserPreference", {0, 0x20, 0x20, 0}) == 0);
  CHECK(Call("XamNetworkStorageHasUserEnabledStorage", {0}) == 1 && Call("XamNetworkStorageHasUserEnabledStorage", {1}) == 0);
  // XNotifyBroadcast: to a listener whose areas take it (XNOTIFY_SYSTEM, area 0); XNotifyQueueUI: success.
  const uint32_t listener = uint32_t(Call("XamNotifyCreateListener", {1, 0}));
  while (Call("XNotifyGetNext", {listener, 0, kOut, kOut + 4}) != 0) {}
  CHECK(Call("XNotifyBroadcast", {0x00000011, 7}) == 0);
  CHECK(Call("XNotifyGetNext", {listener, 0, kOut, kOut + 4}) != 0 && G().Load32(kOut) == 0x11 && G().Load32(kOut + 4) == 7);
  CHECK(Call("XNotifyBroadcast", {0x02000001, 7}) == 0 && Call("XNotifyGetNext", {listener, 0, kOut, kOut + 4}) == 0);  // another area
  CHECK(Call("NtClose", {listener}) == 0);
  CHECK(Call("XNotifyQueueUI", {0, 0, 0, kData, 0}) == 0);
}

std::string g_debug_text;
void DebugSink(const char* text, size_t size) { g_debug_text.assign(text, size); }
uint32_t g_mic_device = 0, g_mic_status = 0;
uint64_t MicCompletion(uint32_t, uint32_t, uint32_t, const uint64_t* args, uint32_t count, void*) {
  g_mic_device = count > 0 ? uint32_t(args[0]) : 0;
  g_mic_status = count > 1 ? uint32_t(args[1]) : 0;
  return 0;
}

void LastAdapters() {
  CHECK(Call("XAutomationpUnbindController", {3}) == 1 && Call("XAutomationpUnbindController", {4}) == 0);
  CHECK(Call("XamVoiceGetMicArrayStatus", {}) == 0);
  // MicDeviceRequest: no microphone. The state set to not connected; a status request succeeds; capabilities are
  // filled and, like any other request, call the completion routine (the device, STATUS_UNSUCCESSFUL) and pend.
  const uint32_t mic = kBuf;
  std::memset(g_base + mic, 0, 0x40);
  G().Store16(mic, 0), G().Store16(mic + 2, 0), G().Store32(mic + 4, 7);
  CHECK(Call("MicDeviceRequest", {mic}) == 0 && G().Load32(mic + 4) == 0);
  CHECK(Call("MicDeviceRequest", {0}) == 0xC000000D);
  G().Store16(mic + 2, 5);
  CHECK(Call("MicDeviceRequest", {mic}) == 0xC000000D);
  G().Store16(mic + 2, 0), G().Store16(mic, 0x0C);
  CHECK(Call("MicDeviceRequest", {mic}) == 0xC0000010);
  Threads().SetDispatcher(&MicCompletion, nullptr);
  G().Store16(mic, 9), G().Store32(mic + 0x10, 0x82001000);
  g_mic_device = g_mic_status = 0;
  CHECK(Call("MicDeviceRequest", {mic}) == 0x103);
  CHECK(G().Load32(mic + 0x18) == 0x100 && G().Load16(mic + 0x1C) == 1 && g_base[mic + 0x28] == 0);
  CHECK(g_mic_device == mic && g_mic_status == 0xC0000001);
  G().Store16(mic, 1), G().Store32(mic + 0x10, 0);
  g_mic_device = 0;
  CHECK(Call("MicDeviceRequest", {mic}) == 0x103 && g_mic_device == 0);  // no completion routine: none called
  Threads().SetDispatcher(nullptr, nullptr);
  // RmcDeviceRequest: no media remote receiver. A status request succeeds with the state not connected; any other
  // request answers STATUS_DEVICE_NOT_CONNECTED (the state set too); no request: STATUS_INVALID_PARAMETER. Only the
  // state word is written.
  const uint32_t rmc = kBuf + 0x40;
  std::memset(g_base + rmc, 0xAA, 0x20);
  G().Store16(rmc, 0), G().Store16(rmc + 2, 1);
  CHECK(Call("RmcDeviceRequest", {rmc}) == 0 && G().Load32(rmc + 4) == 0 && G().Load32(rmc + 8) == 0xAAAAAAAA);
  G().Store16(rmc, 9), G().Store32(rmc + 4, 7);
  CHECK(Call("RmcDeviceRequest", {rmc}) == 0xC000009D && G().Load32(rmc + 4) == 0 && G().Load32(rmc + 8) == 0xAAAAAAAA);
  CHECK(Call("RmcDeviceRequest", {0}) == 0xC000000D);
  // CurlOpenTitleBackingFile: no title backing file. STATUS_OBJECT_NAME_NOT_FOUND, the handle and size left as they
  // were.
  const uint32_t backing = kBuf + 0x60;
  std::memset(g_base + backing, 0x5A, 0x18);
  CHECK(Call("CurlOpenTitleBackingFile", {backing + 0x10, backing}) == 0xC0000034);
  CHECK(G().Load32(backing + 0x10) == 0x5A5A5A5A && G().Load32(backing) == 0x5A5A5A5A && G().Load32(backing + 4) == 0x5A5A5A5A);
  // The SMC: the queries' answers (command byte and fields, the rest left), the tray through HalOpenCloseODDTray and
  // SET_DVD_TRAY with its notification, the fans and LEDs kept, an unknown command answered nothing.
  const uint32_t message = kData + 0x700, response = kData + 0x720;
  auto smc = [&](std::initializer_list<uint8_t> bytes) {
    std::memset(g_base + message, 0, 16);
    std::memset(g_base + response, 0xAA, 16);
    uint32_t at = message;
    for (const uint8_t b : bytes) g_base[at++] = b;
    Call("HalSendSMCMessage", {message, response});
  };
  auto answered = [&](std::initializer_list<uint8_t> bytes) {
    uint32_t at = response;
    for (const uint8_t b : bytes) {
      if (g_base[at++] != b) return false;
    }
    return g_base[at] == 0xAA;
  };
  smc({0x07});
  CHECK(answered({0x07, 0x99, 0x45, 0xE6, 0x45, 0x99, 0x45, 0xE6, 0x45}));
  smc({0x0A});
  CHECK(answered({0x0A, 2}));  // closed: the title's disc is in
  smc({0x0F});
  CHECK(answered({0x0F, 0x5B}));
  smc({0x12});
  CHECK(answered({0x12, 65, 2, 1}));
  smc({0x16});
  CHECK(answered({0x16, 0x0F}));
  smc({0x17});
  CHECK(answered({0x17, 0}));
  smc({0x95, 0x01});
  CHECK(answered({0x95, 0x0F}));  // the IR address answered, not changed (as Xenia)
  smc({0x42});
  CHECK(answered({}) && g_base[response] == 0xAA);
  Call("HalSendSMCMessage", {0, response});  // no message: nothing
  const uint32_t listener = uint32_t(Call("XamNotifyCreateListener", {1, 0}));
  while (Call("XNotifyGetNext", {listener, 0, kOut, kOut + 4}) != 0) {}
  Call("HalOpenCloseODDTray", {1});
  CHECK(XamState().smc_tray() == 0);
  CHECK(Call("XNotifyGetNext", {listener, 0, kOut, kOut + 4}) != 0 && G().Load32(kOut) == 0x8000000D && G().Load32(kOut + 4) == 0);
  smc({0x0A});
  CHECK(answered({0x0A, 0}));
  smc({0x8B, 0x17});  // SET_DVD_TRAY: (0x17 & 15) % 5 = 2, closed
  CHECK(XamState().smc_tray() == 2);
  CHECK(Call("XNotifyGetNext", {listener, 0, kOut, kOut + 4}) != 0 && G().Load32(kOut + 4) == 2);
  Call("HalOpenCloseODDTray", {0});
  CHECK(XamState().smc_tray() == 2);
  CHECK(Call("NtClose", {listener}) == 0);
  smc({0x89, 0x80 + 60});
  smc({0x94, 0x80 + 45});
  CHECK(XamState().smc_fan_speed(false) == 60 && XamState().smc_fan_speed(true) == 45);
  smc({0x8C, 0x10, 1});
  smc({0x99, 0x08, 0x0F});
  CHECK(XamState().smc_power_led() == 0x1001 && XamState().smc_leds() == 0x080F);
  // NtCancelIoFile: success for an open file, STATUS_INVALID_HANDLE for another handle.
  const std::filesystem::path folder = XamState().title().content_root.parent_path() / "cancel";
  std::filesystem::create_directories(folder);
  { std::ofstream(folder / "a.bin", std::ios::binary) << "data"; }
  Files().Mount("\\Device\\CancelTest", folder, false);
  std::memcpy(g_base + kData + 0x300, "\\Device\\CancelTest\\a.bin", 25);
  G().Store16(kData + 0x340, 24), G().Store16(kData + 0x342, 25), G().Store32(kData + 0x344, kData + 0x300);
  G().Store32(kData + 0x350, 0), G().Store32(kData + 0x354, kData + 0x340), G().Store32(kData + 0x358, 0);
  // NtOpenFile (handle out, access, attributes, I/O status, share access, options), with the pairs XAPI passes in the
  // known titles: SetFileAttributes and MoveFile (7, 0x4020), DeleteFile (7, 0x4040), a plain file (1, 0x60),
  // RemoveDirectory (7, 0x4021), FindFirstFile (3, 0x4021).
  for (const auto& [share, options, on_file, on_folder] :
       {std::array<uint32_t, 4>{7, 0x4020, 0, 0}, {7, 0x4040, 0, 0xC00000BA}, {1, 0x60, 0, 0xC00000BA}, {7, 0x4021, 0xC0000103, 0},
        {3, 0x4021, 0xC0000103, 0}}) {
    for (const bool folder_path : {false, true}) {
      G().Store16(kData + 0x340, folder_path ? 18 : 24);
      const uint32_t status = uint32_t(Call("NtOpenFile", {kOut, 0x100080, kData + 0x350, kOut + 8, share, options}));
      CHECK(status == (folder_path ? on_folder : on_file) && G().Load32(kOut + 8) == status);
      if (!status) CHECK(G().Load32(kOut + 12) == 1 && Call("NtClose", {G().Load32(kOut)}) == 0);
    }
  }
  G().Store16(kData + 0x340, 24);
  CHECK(Call("NtOpenFile", {kOut, 0x80000000, kData + 0x350, kOut + 8, 7, 0x20}) == 0);
  const uint32_t file = G().Load32(kOut);
  CHECK(Call("NtCancelIoFile", {file}) == 0);
  CHECK(Call("NtClose", {file}) == 0 && Call("NtCancelIoFile", {file}) == 0xC0000008);
  Files().Unmount("\\Device\\CancelTest");
  // RtlRip: the two messages to the debug sink; the title goes on.
  SetDebugPrintSink(&DebugSink);
  std::memcpy(g_base + kData + 0x380, "assert", 7);
  std::memcpy(g_base + kData + 0x390, "x > 0", 6);
  Call("RtlRip", {kData + 0x380, kData + 0x390});
  CHECK(g_debug_text == "RtlRip: assert x > 0");
  Call("RtlRip", {0, kData + 0x390});
  CHECK(g_debug_text == "RtlRip: x > 0");
  SetDebugPrintSink(nullptr);
}

// The Win32 file calls as XAPI's own copies in the titles answer them: 64-bit values and FILETIMEs whole, big-endian
// (GetDiskFreeSpaceEx: GTA IV 829E8BA0), SetFilePointerEx's distance in one register (Crackdown 82743E50),
// GetFileAttributesEx's name first (82AD6B70).
void Win32FileAdapters() {
  const std::filesystem::path folder = XamState().title().content_root.parent_path() / "win32";
  std::filesystem::create_directories(folder);
  { std::ofstream(folder / "a.bin", std::ios::binary) << "0123456789"; }
  Files().Mount("\\Device\\Win32Test", folder, false);
  constexpr uint32_t kPath = kData + 0x300, kTimes = kData + 0x380;
  const auto path = [&](const char* text) {
    std::memcpy(g_base + kPath, text, std::strlen(text) + 1);
    return kPath;
  };
  const char* const name = "\\Device\\Win32Test\\a.bin";
  const auto word = [&](uint32_t at) { return G().Load64(at); };
  const uint32_t file = uint32_t(Call("CreateFileA", {path(name), 0xC0000000, 0, 0, 3, 0, 0}));
  CHECK(file != 0xFFFFFFFF);
  // (handle, distance, new position, method): begin, current, end; any other method moves from the current position.
  const auto move = [&](uint64_t distance, uint32_t method) {
    G().Store64(kOut, 0xAAAAAAAAAAAAAAAAull), G().Store64(kOut + 8, 0xAAAAAAAAAAAAAAAAull);
    return Call("SetFilePointerEx", {file, distance, kOut, method});
  };
  CHECK(move(3, 0) == 1 && word(kOut) == 3 && word(kOut + 8) == 0xAAAAAAAAAAAAAAAAull);
  CHECK(move(uint64_t(-1), 1) == 1 && word(kOut) == 2);
  CHECK(move(uint64_t(-4), 2) == 1 && word(kOut) == 6);
  CHECK(move(1, 3) == 1 && word(kOut) == 7);
  CHECK(move(uint64_t(-8), 1) == 0 && word(kOut) == 0xAAAAAAAAAAAAAAAAull);
  CHECK(move(0x123456789ull, 0) == 1 && word(kOut) == 0x123456789ull);
  CHECK(Call("SetFilePointerEx", {file, 5, 0, 0}) == 1 && move(0, 1) == 1 && word(kOut) == 5);
  CHECK(Call("SetFilePointerEx", {0x12345678, 5, 0, 0}) == 0);
  // SetFilePointer: a distance of 32 bits signed, or of 64 with its high word in memory; a position before the start, or
  // over 4 GB with nowhere for its high word, is refused and the position stays.
  const auto pointer = [&](uint32_t low, uint32_t high_ptr, uint32_t method) {
    return uint32_t(Call("SetFilePointer", {file, low, high_ptr, method}));
  };
  const auto position = [&] { return move(0, 1) == 1 ? word(kOut) : ~0ull; };
  CHECK(pointer(uint32_t(-2), 0, 1) == 3 && pointer(uint32_t(-6), 0, 1) == 0xFFFFFFFF && position() == 3);
  CHECK(pointer(2, 0, 7) == 5);
  G().Store32(kTimes, 1);
  CHECK(pointer(0x10, kTimes, 0) == 0x10 && G().Load32(kTimes) == 1 && position() == 0x100000010ull);
  CHECK(pointer(1, 0, 1) == 0xFFFFFFFF && position() == 0x100000010ull);
  CHECK(pointer(0, 0, 0) == 0);
  // SetFileTime: each time given is set, a null pointer leaves its time; then every call reads the same.
  constexpr uint64_t kCreation = 128539712961234567ull, kAccess = kCreation + 0x100000003ull, kWrite = kCreation + 0x300000005ull;
  G().Store64(kTimes, kCreation), G().Store64(kTimes + 8, kAccess), G().Store64(kTimes + 16, kWrite);
  CHECK(Call("SetFileTime", {file, kTimes, kTimes + 8, kTimes + 16}) == 1);
  const auto times = [&](uint64_t creation, uint64_t access, uint64_t write, uint32_t attributes) {
    std::memset(g_base + kOut, 0xEE, 0x140);
    CHECK(Call("GetFileAttributesExA", {path(name), 0, kOut}) == 1);
    CHECK(G().Load32(kOut) == attributes && word(kOut + 4) == creation && word(kOut + 12) == access && word(kOut + 20) == write);
    CHECK(G().Load32(kOut + 28) == 0 && G().Load32(kOut + 32) == 10 && g_base[kOut + 36] == 0xEE);
    const uint32_t search = uint32_t(Call("FindFirstFileA", {path(name), kOut}));
    CHECK(search != 0xFFFFFFFF && G().Load32(kOut) == attributes);
    CHECK(word(kOut + 4) == creation && word(kOut + 12) == access && word(kOut + 20) == write);
    CHECK(Call("CloseHandle", {search}) == 1);
  };
  times(kCreation, kAccess, kWrite, 0x80);
  G().Store64(kTimes + 16, kWrite + 1);
  CHECK(Call("SetFileTime", {file, 0, 0, kTimes + 16}) == 1);
  times(kCreation, kAccess, kWrite + 1, 0x80);
  CHECK(Call("SetFileTime", {0x12345678, 0, 0, kTimes + 16}) == 0);
  // SetFileAttributesA: XAPI adds NORMAL to the word, so 0 takes the attributes away; a missing file is refused.
  CHECK(Call("SetFileAttributesA", {path(name), 0x3}) == 1 && Call("GetFileAttributesA", {path(name)}) == 0x3);
  times(kCreation, kAccess, kWrite + 1, 0x3);
  CHECK(Call("SetFileAttributesA", {path(name), 0}) == 1);
  times(kCreation, kAccess, kWrite + 1, 0x80);
  CHECK(Call("SetFileAttributesA", {path("\\Device\\Win32Test\\none.bin"), 0x1}) == 0);
  // CompareFileTime orders by the high word first.
  G().Store64(kTimes, 0x0000000100000000ull), G().Store64(kTimes + 8, 0x00000000FFFFFFFFull);
  CHECK(uint32_t(Call("CompareFileTime", {kTimes, kTimes + 8})) == 1);
  CHECK(uint32_t(Call("CompareFileTime", {kTimes + 8, kTimes})) == 0xFFFFFFFF);
  CHECK(uint32_t(Call("CompareFileTime", {kTimes, kTimes})) == 0);
  // GetDiskFreeSpaceExA: three 64-bit counts, each where it is asked for.
  std::memset(g_base + kOut, 0xEE, 32);
  CHECK(Call("GetDiskFreeSpaceExA", {path("\\Device\\Win32Test\\"), kOut, kOut + 8, kOut + 16}) == 1);
  const uint64_t total = std::filesystem::space(folder).capacity;
  CHECK(word(kOut + 8) == total && word(kOut) <= total && word(kOut) > 0 && word(kOut + 16) <= total && g_base[kOut + 24] == 0xEE);
  CHECK(Call("CloseHandle", {file}) == 1);
  Files().Unmount("\\Device\\Win32Test");
  std::filesystem::remove_all(folder);
}

void MediaAdapters() {
  for (const char* name : {"EnumerateMediaObjects", "EnumerateMediaObjects_", "EnumerateMediaObjects_0", "EnumerateMediaObjects_1"}) {
    CHECK(Call(name, {kData, 1, kOut}) == 0x80004001);
  }
  CHECK(Call("XamMediaVerificationCreate", {1}) == 0 && Call("XamMediaVerificationClose", {}) == 0);
  CHECK(Call("XamMediaVerificationInject", {1, 2}) == 0);
  // Verify: a callback becomes a user APC on the calling thread (its low bit cleared); none without one.
  const size_t queued = Threads().PendingApcs(kKThread);
  CHECK(Call("XamMediaVerificationVerify", {0, kOv, 0}) == 0 && Threads().PendingApcs(kKThread) == queued);
  CHECK(Call("XamMediaVerificationVerify", {0, kOv, 0x82001235}) == 0 && Threads().PendingApcs(kKThread) == queued + 1);
  // FailedBlocks: the structure's size first; 0x18 gets zeros and "complete", another size ERROR_NOT_ENOUGH_MEMORY.
  std::memset(g_base + kOut, 0xAA, 0x20);
  G().Store32(kOut, 0x18);
  CHECK(Call("XamMediaVerificationFailedBlocks", {kOut}) == 0);
  CHECK(G().Load32(kOut) == 0x18 && G().Load32(kOut + 4) == 0 && G().Load32(kOut + 16) == 0 && G().Load32(kOut + 20) == 1);
  CHECK(g_base[kOut + 0x18] == 0xAA);
  G().Store32(kOut, 0x14);
  G().Store32(kOut + 4, 0x55);
  CHECK(Call("XamMediaVerificationFailedBlocks", {kOut}) == 8 && G().Load32(kOut + 4) == 0x55);
  CHECK(Call("XamMediaVerificationFailedBlocks", {0}) == 0);
  Call("XampWebInstrumentationSetProfileCounts", {0, 1, 1, 0});
  // XAuth: not there.
  G().Store32(kData, 8);
  CHECK(Call("XampXAuthStartup", {kData}) == 0x80158406);
  G().Store32(kData, 12);
  CHECK(Call("XampXAuthStartup", {kData}) == 0x80158401 && Call("XampXAuthStartup", {0}) == 0x80158401);
  G().Store32(kOut, 5);
  Call("XampXAuthShutdown", {kOut});
  CHECK(G().Load32(kOut) == 0);
  Call("XampXAuthShutdown", {0});
  CHECK(Call("XampXAuthGetTitleBuffer", {}) == 0);
}

// Step 12's eighth to tenth batches: the registers of the adapters sys_object_tests checks only behind them.
uint64_t AllocateProcedure(uint32_t, uint32_t, uint32_t, const uint64_t* args, uint32_t count, void*) {
  return count == 3 && args[1] == 0x54657374 ? 0x40038000 : 0;
}

void EarlierBatchAdapters() {
  // Eighth batch.
  CHECK(Call("XTLGetLanguageV2", {}) == 1);
  std::memset(g_base + kOut, 0xAA, 16);
  CHECK(Call("XapipGetLocale", {3, kOut}) == 0 && std::memcmp(g_base + kOut, "en\0", 3) == 0 && g_base[kOut + 3] == 0xAA);
  CHECK(Call("XapiFormatTimeOut", {kOut, 1500}) == kOut && int64_t(G().Load64(kOut)) == -15000000);
  CHECK(Call("XapiFormatTimeOut", {kOut, 0xFFFFFFFF}) == 0);
  CHECK(Call("XamIptvGetServiceName", {kOut}) == 0 && G().Load32(kOut) != 0);
  CHECK(Call("XamAllocEx", {0x20000000, 0x40000000, 0x2345, kOut}) == 0 && G().Load32(kOut) >= 0x49000000);
  CHECK(Memory().QueryProtect(G().Load32(kOut)) == 4);
  // LDI on scratch memory: one uncompressed chunk of 6 bytes.
  const uint32_t io = kData + 0x100, scratch = kData + 0x3000, chunk = kData + 0x200;
  G().Store32(io, 0x8000), G().Store32(io + 4, 0x8000);
  CHECK(Call("LDICreateDecompression", {io, io + 4, 0, 0, scratch, io + 8, io + 12}) == 0);
  CHECK(G().Load32(io + 8) == 0x9800 && G().Load32(io + 12) == scratch);
  const uint8_t stream[] = {0x00, 0x30, 0x60, 0x00, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0,
                            'L', 'Z', 'X', 'o', 'k', '!'};
  // E8 bit 0, type 3, length 6 (0 011 then 24 bits): the 16-bit words 0x3000 and 0x0060, little-endian; then R0-R2.
  std::memcpy(g_base + chunk, stream, sizeof stream);
  G().Store32(io + 16, 6);
  CHECK(Call("LDIDecompress", {scratch, chunk, sizeof stream, kOut, io + 16}) == 0);
  CHECK(G().Load32(io + 16) == 6 && std::memcmp(g_base + kOut, "LZXok!", 6) == 0);
  // LDIResetDecompression: the decoder back at a stream's start, so the same first chunk decodes again.
  CHECK(Call("LDIResetDecompression", {scratch}) == 0);
  std::memset(g_base + kOut, 0, 8);
  G().Store32(io + 16, 6);
  CHECK(Call("LDIDecompress", {scratch, chunk, sizeof stream, kOut, io + 16}) == 0);
  CHECK(G().Load32(io + 16) == 6 && std::memcmp(g_base + kOut, "LZXok!", 6) == 0);
  CHECK(Call("LDIDestroyDecompression", {scratch}) == 0 && Call("LDIDestroyDecompression", {scratch}) == 2);
  CHECK(Call("LDIResetDecompression", {scratch}) == 2);  // destroyed
  // Ninth batch.
  CHECK(Call("XamContentCreateEnumeratorInternal", {0, 3, 1, 0, 0, 1, kOut + 4, kOut}) == 0x80070057 && G().Load32(kOut + 4) == 0);
  CHECK(Call("XamContentCreateEnumeratorInternal", {0, 1, 1, 0, 0, 4, kOut + 4, kOut}) == 0 && G().Load32(kOut + 4) == 4 * 0x134);
  std::memset(g_base + kData, 0, 0x200);
  std::memcpy(g_base + kData + 0x108, "missing", 8);
  FreshOverlapped();
  CHECK(Call("XamContentGetMetaDataInternal", {kData, kOut, kOv}) == 0x65B && G().Load32(kOv) == 0xEEEEEEEE);
  CHECK(Call("XamContentSetThumbnailInternal", {kData, kBuf, 4}) == 2);  // ERROR_FILE_NOT_FOUND: no such package
  Call("XamContentRegisterChangeCallback", {0x82001234});
  Call("XamLoaderRegisterLaunchRequestCallback", {0x82005678});
  CHECK(XamState().content_change_callback() == 0x82001234 && XamState().launch_request_callback() == 0x82005678);
  G().Store32(kOut + 8, 4);
  G().Store32(kOut + 16, 0xAAAAAAAA);
  CHECK(Call("XamReadString", {0x4D5307E6, 5, 0, kOut + 16, kOut + 8, 0}) == 0 && G().Load16(kOut + 16) == 0);
  CHECK(Call("XamReadString", {0x4D5307E6, 0xFFFF, 0, kOut + 16, kOut + 8, 0}) == 0x80070057);
  CHECK(Call("NetDll_WSAStartupEx", {0, 0x0202, kOut + 0x100, 0x0202}) == 0 && G().Load16(kOut + 0x100) == 0x0202);
  CHECK(Call("NetDll_XNetStartupEx", {0, 0, 0x20501400}) == 0);
  // The system link port: 0, which titles go on from.
  for (const uint32_t port : {0u, 1000u, 3074u, 0xFFFFu}) CHECK(Call("NetDll_XNetSetSystemLinkPort", {1, port}) == 0);
  CHECK(Call("XamNetworkStorageUserHasPrivilege", {0}) == 0);
  CHECK(Call("ObLookupAnyThreadByThreadId", {0x7777, kOut}) == 0xC0000225);
  // Tenth batch: the allocate procedure through the scheduler's dispatcher, on the calling thread.
  const uint32_t type = kData + 0x400;
  std::memset(g_base + type, 0, 0x20);
  G().Store32(type, 0x82001000), G().Store32(type + 0x18, 0x54657374);
  Threads().SetDispatcher(&AllocateProcedure, nullptr);
  CHECK(Call("ObCreateObject", {type, 0, 0x40, kOut}) == 0 && G().Load32(kOut) == 0x40038010);
  CHECK(G().Load32(0x40038000) == 1 && G().Load32(0x40038008) == type);
  std::memcpy(g_base + kOut + 0x40, "xam.xex", 8);
  CHECK(Call("XexLoadImageFromMemory", {kBuf, 0x100, kOut + 0x40, 0, 0, kOut + 0x80}) == 0xC0000035);
  std::memcpy(g_base + kOut + 0x40, "dlc.xex", 8);
  CHECK(Call("XexLoadImageFromMemory", {kBuf, 0x100, kOut + 0x40, 0, 0, kOut + 0x80}) == 0xC000000F);
}

// XeKeysConsolePrivateKeySign and XeKeysConsoleSignatureVerification as a title's cache header uses them: the SHA-1 of
// its data signed into 0x228 bytes, checked later with the word it wants set beside the answer.
void ConsoleSignatures() {
  constexpr uint32_t kHash = kData + 0x800, kSignature = kData + 0x820, kOwn = kData + 0xA60, kSize = 0x228;
  for (uint32_t i = 0; i < 20; ++i) g_base[kHash + i] = uint8_t(i * 13 + 5);
  std::memset(g_base + kSignature - 4, 0xEE, kSize + 8);
  CHECK(Call("XeKeysConsolePrivateKeySign", {kHash, kSignature}) == 0);
  CHECK(G().Load32(kSignature - 4) == 0xEEEEEEEE && G().Load32(kSignature + kSize) == 0xEEEEEEEE);
  CHECK(G().Load16(kSignature) == 0x1A8);
  CHECK(Call("XeKeysGetConsoleID", {kOut, 0}) == 0 && std::memcmp(g_base + kSignature + 2, g_base + kOut, 5) == 0);
  bool zero = true;
  for (uint32_t i = 7; i < 0x1A8; ++i) zero = zero && g_base[kSignature + i] == 0;
  CHECK(zero);
  const auto verify = [&](uint32_t answer) {
    G().Store32(kOwn, 0xEEEEEEEE), G().Store32(kOwn + 4, 0xEEEEEEEE);
    return Call("XeKeysConsoleSignatureVerification", {kHash, kSignature, kOwn}) == answer && G().Load32(kOwn) == answer &&
           G().Load32(kOwn + 4) == 0xEEEEEEEE;
  };
  CHECK(verify(1));
  CHECK(Call("XeKeysConsoleSignatureVerification", {kHash, kSignature, 0}) == 1);
  // Every byte of the hash and of the signature counts.
  bool seen = true;
  for (uint32_t i = 0; i < 20 + kSize; ++i) {
    const uint32_t at = i < 20 ? kHash + i : kSignature + i - 20;
    g_base[at] ^= 0x10;
    seen = seen && verify(0);
    g_base[at] ^= 0x10;
  }
  CHECK(seen && verify(1));
  // The same hash signs the same way; another console's signature is not this one's.
  std::memcpy(g_base + kOut, g_base + kSignature, kSize);
  CHECK(Call("XeKeysConsolePrivateKeySign", {kHash, kSignature}) == 0 &&
        std::memcmp(g_base + kOut, g_base + kSignature, kSize) == 0);
  const uint64_t machine = XamState().title().machine_id;
  XamState().title().machine_id = machine + 1;
  CHECK(verify(0));
  XamState().title().machine_id = machine;
  CHECK(verify(1));
  // From one run to the next, on this console: the bytes an earlier run left (worked out apart from this code) are
  // the ones signed now, and pass.
  static const uint8_t kEarlier[0x80] = {
      0xB8, 0x61, 0x1D, 0x98, 0x71, 0xB4, 0xFB, 0xBA, 0x8C, 0xFB, 0xBA, 0x37, 0x09, 0x16, 0x75, 0xE7, 0x24, 0xBE, 0xEB, 0xAF, 0x20, 0x33,
      0x40, 0x6E, 0xF9, 0x96, 0xF6, 0xFF, 0xC7, 0xF6, 0xE2, 0xD9, 0xC5, 0x42, 0x73, 0x07, 0x36, 0x5D, 0x38, 0xEF, 0xB0, 0xA1, 0x9D, 0xBC,
      0x41, 0xA7, 0xF3, 0x74, 0x0E, 0x6A, 0x8B, 0xFE, 0xBC, 0x67, 0x5E, 0x63, 0x0D, 0x8A, 0x7E, 0x09, 0x0E, 0xD1, 0x61, 0x7A, 0xD2, 0x14,
      0xF0, 0x9A, 0x8F, 0xB6, 0xAF, 0x2F, 0x54, 0xA2, 0xDE, 0x10, 0x72, 0x29, 0xA8, 0xA3, 0x3D, 0x46, 0xAB, 0x57, 0xA4, 0xE0, 0x23, 0x47,
      0xD8, 0xE2, 0x62, 0x6F, 0x0D, 0x0A, 0x0F, 0xE9, 0x5B, 0x6D, 0x67, 0x38, 0x04, 0x47, 0x0D, 0xD7, 0xA1, 0x84, 0x1D, 0xD7, 0x63, 0xEE,
      0xEF, 0xE6, 0x26, 0xB2, 0x01, 0x7D, 0x6D, 0xE5, 0x4D, 0xB9, 0xB2, 0xA0, 0x98, 0x3F, 0xE2, 0x93, 0x23, 0x83};
  CHECK(machine == 0xFA00000000000001ull && std::memcmp(g_base + kSignature + 0x1A8, kEarlier, sizeof kEarlier) == 0);
  std::memcpy(g_base + kOut, g_base + kSignature, kSize);
  XamState().Reset();
  std::memset(g_base + kSignature, 0, kSize);
  G().Store16(kSignature, 0x1A8), std::memcpy(g_base + kSignature + 2, "\x93\x01\x64\xE6\x07", 5);
  std::memcpy(g_base + kSignature + 0x1A8, kEarlier, sizeof kEarlier);
  CHECK(verify(1));
  // A signature cut short or half written, at any length: the rest zero, then the rest what was on the disk before.
  bool refused = true;
  for (const uint8_t rest : {uint8_t(0), uint8_t(0xEE)}) {
    for (uint32_t written = 0; written < kSize; ++written) {
      std::memset(g_base + kSignature, rest, kSize);
      std::memcpy(g_base + kSignature, g_base + kOut, written);
      refused = refused && (std::memcmp(g_base + kSignature, g_base + kOut, kSize) == 0 || verify(0));
    }
  }
  CHECK(refused);
  // The title's header as it keeps it on its cache partition: a 0x3FC-byte block whose signature is at +4 and whose
  // data, from +0x22C on, is hashed over 88 bytes. One an earlier Any360 left was never signed (the signature zero, or
  // whatever the title's stack held): refused, so the title formats once; formatted and signed, it passes.
  constexpr uint32_t kHeader = kData + 0xC00, kDigest = kData + 0xAA0;
  const auto accepted = [&] {
    Call("XeCryptSha", {kHeader + 0x22C, 88, 0, 0, 0, 0, kDigest, 20});
    G().Store32(kOwn, 0);
    return Call("XeKeysConsoleSignatureVerification", {kDigest, kHeader + 4, kOwn}) != 0 && G().Load32(kOwn) != 0;
  };
  for (const int fill : {0, 0xEE}) {
    std::memset(g_base + kHeader, fill, 0x400);
    G().Store32(kHeader, 0x4A6F7368), G().Store32(kHeader + 0x274, 1);
    CHECK(!accepted());
    Call("XeKeysConsolePrivateKeySign", {kDigest, kHeader + 4});
    CHECK(accepted());
    g_base[kHeader + 0x22C + 87] ^= 1;
    CHECK(!accepted());
  }
}

// The routines registered for the title's end: played by the dispatcher, one of them unregistering itself as XAPI's
// does, one unregistering another, one never returning.
constexpr uint32_t kTerminate = kData + 0xB00, kEndPlain = 0x82002000, kEndSelf = 0x82002100, kEndOther = 0x82002200,
                   kEndHangs = 0x82002300;
std::mutex g_end_mutex;
std::condition_variable g_end_wake;
bool g_end_release = false;
std::vector<std::pair<uint32_t, uint32_t>> g_ended;  // routine, r3
std::vector<std::string> g_stops;
uint64_t EndRoutine(uint32_t address, uint32_t stack_top, uint32_t pcr, const uint64_t* args, uint32_t count, void*) {
  {
    std::lock_guard lock(g_end_mutex);
    g_ended.push_back({address, count == 1 && stack_top && pcr && pcr != kPcr ? uint32_t(args[0]) : 0});
  }
  if (address == kEndSelf) Call("ExRegisterTitleTerminateNotification", {args[0], 0});
  if (address == kEndOther) Call("ExRegisterTitleTerminateNotification", {kTerminate + 0x40, 0});
  if (address == kEndHangs) {
    std::unique_lock lock(g_end_mutex);
    g_end_wake.wait(lock, [] { return g_end_release; });
    g_end_release = false;
    g_end_wake.notify_all();
  }
  return 0;
}
void EndStop(const char* reason, uint32_t code) {
  std::lock_guard lock(g_end_mutex);
  g_stops.push_back(std::to_string(g_ended.size()) + " " + reason + " " + std::to_string(code));
}

void TitleEnd() {
  using Ended = std::vector<std::pair<uint32_t, uint32_t>>;
  const auto fresh = [] {
    XamState().Reset();
    XamState().host().stop = &EndStop;
    g_ended.clear(), g_stops.clear();
  };
  const auto add = [](uint32_t slot, uint32_t routine, uint32_t priority) {
    const uint32_t at = kTerminate + slot * 0x20;
    G().Store32(at, routine), G().Store32(at + 4, priority), G().Store32(at + 8, 0), G().Store32(at + 12, 0);
    Call("ExRegisterTitleTerminateNotification", {at, 1});
    return at;
  };
  Threads().SetDispatcher(&EndRoutine, nullptr);
  // Highest priority first, each with its registration, before the stop.
  fresh();
  const uint32_t low = add(0, kEndPlain, 0x10), cache = add(1, kEndSelf, 0x6F000000), high = add(3, kEndPlain, 0x7D800000);
  Call("ExRegisterTitleTerminateNotification", {low, 1});
  Call("XamLoaderTerminateTitle", {});
  CHECK((g_ended == Ended{{kEndPlain, high}, {kEndSelf, cache}, {kEndPlain, low}}));
  CHECK(g_stops == std::vector<std::string>{"3 title terminated 0"});
  Call("XamLoaderTerminateTitle", {});
  CHECK(g_ended.size() == 3 && g_stops.size() == 2);
  // Taken off by itself before the end, or by another routine during it: not called.
  fresh();
  add(0, kEndPlain, 1), add(2, kEndPlain, 2);
  const uint32_t other = add(4, kEndOther, 3);
  Call("ExRegisterTitleTerminateNotification", {kTerminate, 0});
  Call("XamLoaderLaunchTitle", {0, 0});
  CHECK((g_ended == Ended{{kEndOther, other}}) && g_stops == std::vector<std::string>{"1 title launched another title 0"});
  // None registered, and a bug check: the stop alone.
  fresh();
  Call("XamLoaderTerminateTitle", {});
  CHECK(g_ended.empty() && g_stops.size() == 1);
  fresh();
  add(0, kEndPlain, 1);
  Call("KeBugCheck", {0x1234});
  CHECK(g_ended.empty() && g_stops == std::vector<std::string>{"0 bug check 4660"});
  // A routine that never returns: the title still ends, with a log line; the routines after it are not reached.
  fresh();
  add(0, kEndPlain, 1), add(1, kEndHangs, 2);
  std::vector<std::string> lines;
  xmsg::SetLog([&](const std::string& line) { lines.push_back(line); });
  const auto start = std::chrono::steady_clock::now();
  Call("XamLoaderTerminateTitle", {});
  const auto took = std::chrono::steady_clock::now() - start;
  CHECK(g_stops.size() == 1 && took >= std::chrono::milliseconds(1900) && took < std::chrono::seconds(10));
  CHECK(lines.size() == 1 && lines[0].find("82002300") != std::string::npos);
  xmsg::SetLog(nullptr);
  {
    std::unique_lock lock(g_end_mutex);
    CHECK((g_ended == Ended{{kEndHangs, kTerminate + 0x20}}));
    g_end_release = true;
    g_end_wake.notify_all();
    g_end_wake.wait_for(lock, std::chrono::seconds(10), [] { return !g_end_release; });
  }
  for (int i = 0; i < 1000; ++i) {
    {
      std::lock_guard lock(g_end_mutex);
      if (g_ended.size() == 2) break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  XamState().Reset();
}

// Overlapped Winsock and WSAEventSelect over real loopback sockets, called as titles do: the forms with an address
// have their overlapped structure and completion routine on the stack.
constexpr uint32_t kNet = kData + 0x1000, kNetOv = kNet + 0x100, kNetOv2 = kNet + 0x120, kNetBufs = kNet + 0x140,
                   kNetBytes = kNet + 0x180, kNetFlags = kNet + 0x184, kNetName = kNet + 0x190, kNetFrom = kNet + 0x1A0,
                   kNetLength = kNet + 0x1B0, kNetEvents = kNet + 0x1C0, kNetSend = kNet + 0x200, kNetReceive = kNet + 0x400;

uint64_t CallOnStack(const char* name, std::initializer_list<uint64_t> registers, uint32_t ninth, uint32_t tenth) {
  const uint32_t stack = kStack + kStackSize - 0x1000;
  G().Store32(stack + 0x54, ninth), G().Store32(stack + 0x5C, tenth);
  return Call(name, registers);
}
uint32_t NetError() { return uint32_t(Call("NetDll_WSAGetLastError", {})); }
void NetAddress(uint32_t at, uint16_t port) {
  std::memset(g_base + at, 0, 16);
  G().Store16(at, 2), G().Store16(at + 2, port), G().Store32(at + 4, 0x7F000001);
}
uint16_t NetBind(uint64_t s) {
  NetAddress(kNetName, 0);
  G().Store32(kNetLength, 16);
  CHECK(Call("NetDll_bind", {1, s, kNetName, 16}) == 0);
  CHECK(Call("NetDll_getsockname", {1, s, kNetName, kNetLength}) == 0);
  return G().Load16(kNetName + 2);
}
void NetOverlapped(uint32_t at, uint32_t event) {
  std::memset(g_base + at, 0xEE, 0x14);
  G().Store32(at + 0x10, event);
}
uint32_t EventState(uint32_t event, uint32_t ms) {
  G().Store32(kNetEvents, event);
  return uint32_t(Call("NetDll_WSAWaitForMultipleEvents", {1, kNetEvents, 0, ms, 0}));
}
uint64_t NetResult(uint64_t s, uint32_t overlapped, uint32_t wait) {
  G().Store32(kNetBytes, 0xEEEEEEEE), G().Store32(kNetFlags, 0xEEEEEEEE);
  return Call("NetDll_WSAGetOverlappedResult", {1, s, overlapped, kNetBytes, wait, kNetFlags});
}

// A title's network loop, as Crackdown's system link runs it: both sockets re-selected, one wait, never a reset of its
// own. A signal a call already answered must not keep the other socket from being seen.
void ReselectedSockets() {
  const uint64_t listening = Call("NetDll_socket", {1, 2, 1, 6}), client = Call("NetDll_socket", {1, 2, 1, 6});
  const uint32_t to = kNetName + 0x100;
  NetAddress(to, NetBind(listening));
  CHECK(Call("NetDll_listen", {1, listening, 4}) == 0 && Call("NetDll_connect", {1, client, to, 16}) == 0);
  const uint64_t stream = Call("NetDll_accept", {1, listening, 0, 0});
  const uint64_t datagrams = Call("NetDll_socket", {1, 2, 2, 17}), sender = Call("NetDll_socket", {1, 2, 2, 17});
  NetAddress(to, NetBind(datagrams));
  const uint32_t first = uint32_t(Call("NetDll_WSACreateEvent", {})), second = uint32_t(Call("NetDll_WSACreateEvent", {}));
  const auto wait = [&](uint32_t ms) {
    CHECK(Call("NetDll_WSAEventSelect", {1, stream, first, 1}) == 0);
    CHECK(Call("NetDll_WSAEventSelect", {1, datagrams, second, 1}) == 0);
    G().Store32(kNetEvents, first), G().Store32(kNetEvents + 4, second);
    return uint32_t(Call("NetDll_WSAWaitForMultipleEvents", {2, kNetEvents, 0, ms, 0}));
  };
  std::memcpy(g_base + kNetSend, "reselect", 8);
  CHECK(wait(20) == 0x102);
  CHECK(Call("NetDll_send", {1, client, kNetSend, 8, 0}) == 8);
  CHECK(wait(5000) == 0);
  CHECK(Call("NetDll_recv", {1, stream, kNetReceive, 64, 0}) == 8);
  CHECK(wait(20) == 0x102);
  CHECK(Call("NetDll_sendto", {1, sender, kNetSend, 8, 0, to, 16}) == 8);
  CHECK(wait(5000) == 1);
  // Data still there is signalled again by the call itself: no wait for the watch.
  CHECK(wait(0) == 1);
  CHECK(Call("NetDll_send", {1, client, kNetSend, 8, 0}) == 8);
  for (int i = 0; i < 100 && wait(50) != 0; ++i) {
  }
  CHECK(wait(0) == 0);
  CHECK(Call("NetDll_recv", {1, stream, kNetReceive, 64, 0}) == 8);
  CHECK(wait(0) == 1);
  CHECK(Call("NetDll_recvfrom", {1, datagrams, kNetReceive, 64, 0, 0, 0}) == 8);
  CHECK(wait(20) == 0x102);
  // One event for both: re-selecting one socket keeps the other's data signalled.
  CHECK(Call("NetDll_sendto", {1, sender, kNetSend, 8, 0, to, 16}) == 8);
  CHECK(wait(5000) == 1);
  CHECK(Call("NetDll_WSAEventSelect", {1, datagrams, first, 1}) == 0);
  CHECK(Call("NetDll_WSAEventSelect", {1, stream, first, 1}) == 0 && EventState(first, 0) == 0);
  // FD_CONNECT and FD_CLOSE, once signalled, are signalled again by a re-select: neither happens twice.
  const uint64_t listener = Call("NetDll_socket", {1, 2, 1, 6}), caller = Call("NetDll_socket", {1, 2, 1, 6});
  NetAddress(to, NetBind(listener));
  CHECK(Call("NetDll_listen", {1, listener, 4}) == 0 && Call("NetDll_WSAEventSelect", {1, caller, first, 0x30}) == 0);
  CHECK(Call("NetDll_connect", {1, caller, to, 16}) == 0 || NetError() == 10035);
  CHECK(EventState(first, 5000) == 0);
  CHECK(Call("NetDll_WSAEventSelect", {1, caller, first, 0x30}) == 0 && EventState(first, 0) == 0);
  const uint64_t taken = Call("NetDll_accept", {1, listener, 0, 0});
  CHECK(Call("NetDll_closesocket", {1, taken}) == 0);
  CHECK(EventState(first, 5000) == 0);
  for (int i = 0; i < 2; ++i) CHECK(Call("NetDll_WSAEventSelect", {1, caller, second, 0x20}) == 0 && EventState(second, 5000) == 0);
  CHECK(Call("NetDll_closesocket", {1, caller}) == 0 && Call("NetDll_closesocket", {1, listener}) == 0);
  // A new connect starts over: the failed one's signals are not raised again while it is still pending.
  const uint64_t deaf = Call("NetDll_socket", {1, 2, 1, 6}), again = Call("NetDll_socket", {1, 2, 1, 6});
  const uint32_t own = uint32_t(Call("NetDll_WSACreateEvent", {}));
  NetAddress(to, NetBind(deaf));
  CHECK(Call("NetDll_WSAEventSelect", {1, again, own, 0x30}) == 0);
  CHECK(Call("NetDll_connect", {1, again, to, 16}) != 0 && NetError() == 10035);
  CHECK(EventState(own, 10000) == 0);
  CHECK(Call("NetDll_connect", {1, again, to, 16}) != 0 && NetError() == 10035);
  CHECK(Call("NetDll_WSAEventSelect", {1, again, own, 0x30}) == 0 && EventState(own, 0) == 0x102);
  CHECK(Call("NetDll_closesocket", {1, again}) == 0 && Call("NetDll_closesocket", {1, deaf}) == 0);
  for (const uint64_t socket : {stream, client, listening, datagrams, sender}) {
    CHECK(Call("NetDll_closesocket", {1, socket}) == 0);
  }
}

void OverlappedSockets() {
  constexpr uint64_t kSocketError = 0xFFFFFFFF;
  const uint64_t a = Call("NetDll_socket", {1, 2, 2, 17}), b = Call("NetDll_socket", {1, 2, 2, 17});
  const uint16_t port = NetBind(a), sender = NetBind(b);
  const uint32_t event = uint32_t(Call("NetDll_WSACreateEvent", {})), sent = uint32_t(Call("NetDll_WSACreateEvent", {}));
  std::memcpy(g_base + kNetSend, "overlapped", 10);
  // Nothing there: pending, its event cleared; not over; then the datagram ends it, in two buffers, with its sender.
  Call("NetDll_WSASetEvent", {event});
  G().Store32(kNetBufs, 4), G().Store32(kNetBufs + 4, kNetReceive);
  G().Store32(kNetBufs + 8, 32), G().Store32(kNetBufs + 12, kNetReceive + 0x40);
  std::memset(g_base + kNetReceive, 0xEE, 0x80);
  NetOverlapped(kNetOv, event);
  G().Store32(kNetLength, 16), G().Store32(kNetFlags, 0);
  CHECK(CallOnStack("NetDll_WSARecvFrom", {1, a, kNetBufs, 2, kNetBytes, kNetFlags, kNetFrom, kNetLength}, kNetOv, 0) ==
        kSocketError);
  CHECK(NetError() == 997 && G().Load32(kNetOv) == 0x103);
  CHECK(EventState(event, 0) == 0x102 && NetResult(a, kNetOv, 0) == 0 && NetError() == 996);
  // Sent at once: 0, the bytes, the structure and the event.
  G().Store32(kNetBufs + 16, 10), G().Store32(kNetBufs + 20, kNetSend);
  NetOverlapped(kNetOv2, sent);
  NetAddress(kNetName, port);
  G().Store32(kNetBytes, 0);
  CHECK(CallOnStack("NetDll_WSASendTo", {1, b, kNetBufs + 16, 1, kNetBytes, 0, kNetName, 16}, kNetOv2, 0) == 0);
  CHECK(G().Load32(kNetBytes) == 10 && G().Load32(kNetOv2) == 0 && G().Load32(kNetOv2 + 4) == 10);
  CHECK(EventState(sent, 0) == 0 && NetResult(b, kNetOv2, 0) == 1 && G().Load32(kNetBytes) == 10);
  CHECK(EventState(event, 5000) == 0);
  CHECK(NetResult(a, kNetOv, 1) == 1 && G().Load32(kNetBytes) == 10 && G().Load32(kNetFlags) == 0);
  CHECK(G().Load32(kNetOv) == 0 && G().Load32(kNetOv + 4) == 10);
  CHECK(std::memcmp(g_base + kNetReceive, "over", 4) == 0 && g_base[kNetReceive + 4] == 0xEE);
  CHECK(std::memcmp(g_base + kNetReceive + 0x40, "lapped", 6) == 0 && g_base[kNetReceive + 0x46] == 0xEE);
  CHECK(G().Load16(kNetFrom + 2) == sender && G().Load32(kNetFrom + 4) == 0x7F000001 && G().Load32(kNetLength) == 16);
  // Already there: received by the call.
  CHECK(Call("NetDll_sendto", {1, b, kNetSend, 6, 0, kNetName, 16}) == 6);
  G().Store32(kNetEvents + 0x10, 1), G().Store32(kNetEvents + 0x14, uint32_t(a));
  G().Store32(kNetEvents + 0x20, 5), G().Store32(kNetEvents + 0x24, 0);
  CHECK(Call("NetDll_select", {1, 0, kNetEvents + 0x10, 0, 0, kNetEvents + 0x20}) == 1);
  NetOverlapped(kNetOv, event);
  G().Store32(kNetFlags, 0);
  CHECK(Call("NetDll_WSARecv", {1, a, kNetBufs + 8, 1, kNetBytes, kNetFlags, kNetOv, 0}) == 0);
  CHECK(G().Load32(kNetBytes) == 6 && std::memcmp(g_base + kNetReceive + 0x40, "overla", 6) == 0 && EventState(event, 0) == 0);
  // Two waiting on one socket end in the order asked.
  NetOverlapped(kNetOv, 0), NetOverlapped(kNetOv2, 0);
  G().Store32(kNetFlags, 0);
  CHECK(Call("NetDll_WSARecv", {1, a, kNetBufs, 1, 0, kNetFlags, kNetOv, 0}) == kSocketError);
  CHECK(Call("NetDll_WSARecv", {1, a, kNetBufs + 8, 1, 0, kNetFlags, kNetOv2, 0}) == kSocketError && NetError() == 997);
  CHECK(Call("NetDll_sendto", {1, b, kNetSend, 3, 0, kNetName, 16}) == 3);
  CHECK(NetResult(a, kNetOv, 1) == 1 && G().Load32(kNetBytes) == 3 && NetResult(a, kNetOv2, 0) == 0 && NetError() == 996);
  // Cancelled, and closed: WSA_OPERATION_ABORTED.
  CHECK(Call("NetDll_WSACancelOverlappedIO", {1, a}) == 0);
  CHECK(NetResult(a, kNetOv2, 0) == 0 && NetError() == 995 && G().Load32(kNetBytes) == 0xEEEEEEEE);
  NetOverlapped(kNetOv, event);
  CHECK(Call("NetDll_WSARecv", {1, a, kNetBufs, 1, 0, kNetFlags, kNetOv, 0}) == kSocketError && NetError() == 997);
  CHECK(Call("NetDll_closesocket", {1, a}) == 0 && EventState(event, 0) == 0 && G().Load32(kNetOv) == 0xC0000120);
  CHECK(NetResult(a, kNetOv, 0) == 0 && NetError() == 10038);
  for (const char* name : {"NetDll_WSARecv", "NetDll_WSASend"}) {
    CHECK(Call(name, {1, a, kNetBufs, 1, kNetBytes, kNetFlags, kNetOv, 0}) == kSocketError && NetError() == 10038);
  }
  CHECK(Call("NetDll_WSACancelOverlappedIO", {1, a}) == kSocketError && NetError() == 10038);
  CHECK(Call("NetDll_WSAEventSelect", {1, a, event, 1}) == kSocketError && NetError() == 10038);

  // FD_READ: set once a datagram is there, again only after a receive that leaves one.
  const uint64_t c = Call("NetDll_socket", {1, 2, 2, 17});
  NetAddress(kNetName + 0x100, NetBind(c));
  const uint32_t to = kNetName + 0x100;
  Call("NetDll_WSAResetEvent", {event});
  CHECK(Call("NetDll_WSAEventSelect", {1, c, event, 1}) == 0 && EventState(event, 20) == 0x102);
  CHECK(Call("NetDll_recvfrom", {1, c, kNetReceive, 64, 0, 0, 0}) == kSocketError && NetError() == 10035);
  CHECK(Call("NetDll_sendto", {1, b, kNetSend, 4, 0, to, 16}) == 4 && Call("NetDll_sendto", {1, b, kNetSend, 5, 0, to, 16}) == 5);
  CHECK(EventState(event, 5000) == 0);
  Call("NetDll_WSAResetEvent", {event});
  CHECK(EventState(event, 20) == 0x102);
  CHECK(Call("NetDll_recvfrom", {1, c, kNetReceive, 64, 0, 0, 0}) == 4 && EventState(event, 5000) == 0);
  Call("NetDll_WSAResetEvent", {event});
  CHECK(Call("NetDll_recvfrom", {1, c, kNetReceive, 64, 0, 0, 0}) == 5 && EventState(event, 20) == 0x102);
  CHECK(Call("NetDll_WSAEventSelect", {1, c, 0, 0}) == 0);
  CHECK(Call("NetDll_sendto", {1, b, kNetSend, 4, 0, to, 16}) == 4 && EventState(event, 20) == 0x102);

  // Streams: FD_ACCEPT, then bytes through WSASend and WSARecv, FD_CLOSE and the end of the stream.
  const uint64_t listening = Call("NetDll_socket", {1, 2, 1, 6}), client = Call("NetDll_socket", {1, 2, 1, 6});
  NetAddress(to, NetBind(listening));
  NetOverlapped(kNetOv, 0);
  CHECK(Call("NetDll_WSARecv", {1, client, kNetBufs, 1, 0, kNetFlags, kNetOv, 0}) == kSocketError && NetError() == 10057);
  CHECK(Call("NetDll_listen", {1, listening, 4}) == 0 && Call("NetDll_WSAEventSelect", {1, listening, event, 8}) == 0);
  CHECK(EventState(event, 20) == 0x102);
  CHECK(Call("NetDll_connect", {1, client, to, 16}) == 0 && EventState(event, 5000) == 0);
  const uint64_t accepted = Call("NetDll_accept", {1, listening, 0, 0});
  CHECK(accepted != kSocketError);
  Call("NetDll_WSAResetEvent", {event});
  CHECK(Call("NetDll_WSAEventSelect", {1, accepted, event, 0x20}) == 0);
  G().Store32(kNetFlags, 0);
  NetOverlapped(kNetOv, 0), NetOverlapped(kNetOv2, 0);
  CHECK(Call("NetDll_WSARecv", {1, accepted, kNetBufs + 8, 1, 0, kNetFlags, kNetOv, 0}) == kSocketError && NetError() == 997);
  CHECK(Call("NetDll_WSASend", {1, client, kNetBufs + 16, 1, kNetBytes, 0, kNetOv2, 0}) == 0 && G().Load32(kNetBytes) == 10);
  CHECK(NetResult(accepted, kNetOv, 1) == 1 && G().Load32(kNetBytes) == 10);
  CHECK(std::memcmp(g_base + kNetReceive + 0x40, "overlapped", 10) == 0 && EventState(event, 20) == 0x102);
  NetOverlapped(kNetOv, 0);
  CHECK(Call("NetDll_WSARecv", {1, accepted, kNetBufs + 8, 1, 0, kNetFlags, kNetOv, 0}) == kSocketError && NetError() == 997);
  CHECK(Call("NetDll_closesocket", {1, client}) == 0);
  CHECK(NetResult(accepted, kNetOv, 1) == 1 && G().Load32(kNetBytes) == 0 && EventState(event, 5000) == 0);

  // A completion routine: queued to the calling thread, (error, bytes, overlapped).
  const uint32_t before = Threads().PendingApcs(kKThread);
  Call("NetDll_WSAResetEvent", {sent});
  NetOverlapped(kNetOv, sent);
  NetAddress(kNetName, 9);
  CHECK(CallOnStack("NetDll_WSASendTo", {1, b, kNetBufs + 16, 1, kNetBytes, 0, kNetName, 16}, kNetOv, 0x82003000) == 0);
  CHECK(Threads().PendingApcs(kKThread) == before + 1 && EventState(sent, 0) == 0x102);
  // Without an overlapped structure: a plain send of every buffer.
  G().Store32(kNetBufs, 4), G().Store32(kNetBufs + 4, kNetSend), G().Store32(kNetBufs + 8, 3), G().Store32(kNetBufs + 12, kNetSend + 4);
  NetAddress(to, NetBind(Call("NetDll_socket", {1, 2, 2, 17})));
  CHECK(CallOnStack("NetDll_WSASendTo", {1, b, kNetBufs, 2, kNetBytes, 0, to, 16}, 0, 0) == 0 && G().Load32(kNetBytes) == 7);
  for (const uint64_t s : {b, c, listening, accepted}) CHECK(Call("NetDll_closesocket", {1, s}) == 0);
  CHECK(Call("NetDll_WSACloseEvent", {event}) == 1 && Call("NetDll_WSACloseEvent", {sent}) == 1);
  Net().Reset();
}

// Crackdown's system link loop: a TCP stream and a VDP socket, each with its own event selected for FD_READ, selected
// again before every wait-any over both, with no WSAResetEvent or WSAEnumNetworkEvents. Once the stream's bytes are
// read, a datagram on the VDP socket must be what the wait reports.
void StreamAndDatagramEvents() {
  constexpr uint64_t kSocketError = 0xFFFFFFFF;
  const uint64_t listening = Call("NetDll_socket", {1, 2, 1, 6}), client = Call("NetDll_socket", {1, 2, 1, 6});
  const uint64_t vdp = Call("NetDll_socket", {1, 2, 2, 254}), sender = Call("NetDll_socket", {1, 2, 2, 254});
  const uint32_t stream_to = kNetName + 0x100, datagram_to = kNetName + 0x120;
  NetAddress(stream_to, NetBind(listening));
  NetAddress(datagram_to, NetBind(vdp));
  NetBind(sender);
  CHECK(Call("NetDll_listen", {1, listening, 4}) == 0 && Call("NetDll_connect", {1, client, stream_to, 16}) == 0);
  const uint64_t accepted = Call("NetDll_accept", {1, listening, 0, 0});
  CHECK(accepted != kSocketError);
  const uint32_t stream_event = uint32_t(Call("NetDll_WSACreateEvent", {}));
  const uint32_t datagram_event = uint32_t(Call("NetDll_WSACreateEvent", {}));
  G().Store32(kNetEvents + 0x30, stream_event), G().Store32(kNetEvents + 0x34, datagram_event);
  const auto select_both = [&] {
    CHECK(Call("NetDll_WSAEventSelect", {1, accepted, stream_event, 1}) == 0);
    CHECK(Call("NetDll_WSAEventSelect", {1, vdp, datagram_event, 1}) == 0);
  };
  const auto wait_any = [&](uint32_t ms) {
    return uint32_t(Call("NetDll_WSAWaitForMultipleEvents", {2, kNetEvents + 0x30, 0, ms, 0}));
  };
  select_both();
  CHECK(wait_any(20) == 0x102);
  std::memcpy(g_base + kNetSend, "tcp!vdp-frame", 13);
  CHECK(Call("NetDll_send", {1, client, kNetSend, 4, 0}) == 4);
  CHECK(wait_any(5000) == 0);
  CHECK(Call("NetDll_recv", {1, accepted, kNetReceive, 64, 0}) == 4);
  select_both();
  CHECK(Call("NetDll_recv", {1, accepted, kNetReceive, 64, 0}) == kSocketError && NetError() == 10035);
  CHECK(Call("NetDll_sendto", {1, sender, kNetSend + 4, 9, 0, datagram_to, 16}) == 9);
  select_both();
  CHECK(wait_any(5000) == 1);
  CHECK(Call("NetDll_recvfrom", {1, vdp, kNetReceive, 64, 0, 0, 0}) == 9);
  CHECK(std::memcmp(g_base + kNetReceive, "vdp-frame", 9) == 0);
  select_both();
  CHECK(wait_any(20) == 0x102);
  for (const uint64_t s : {listening, client, accepted, vdp, sender}) CHECK(Call("NetDll_closesocket", {1, s}) == 0);
  CHECK(Call("NetDll_WSACloseEvent", {stream_event}) == 1 && Call("NetDll_WSACloseEvent", {datagram_event}) == 1);
  Net().Reset();
}

// RtlCaptureContext: the caller's registers in a 0xA40-byte CONTEXT, every byte of it.
void CapturedContext() {
  constexpr uint32_t kContext = kData + 0x2000, kSize = 0xA40;
  auto context = std::make_unique<PPCContext>();
  PPCContext& ctx = *context;
  ctx.fpscr.InitHost();
  PPCRegister* const gpr[] = {&ctx.r0,  &ctx.r1,  &ctx.r2,  &ctx.r3,  &ctx.r4,  &ctx.r5,  &ctx.r6,  &ctx.r7,
                              &ctx.r8,  &ctx.r9,  &ctx.r10, &ctx.r11, &ctx.r12, &ctx.r13, &ctx.r14, &ctx.r15,
                              &ctx.r16, &ctx.r17, &ctx.r18, &ctx.r19, &ctx.r20, &ctx.r21, &ctx.r22, &ctx.r23,
                              &ctx.r24, &ctx.r25, &ctx.r26, &ctx.r27, &ctx.r28, &ctx.r29, &ctx.r30, &ctx.r31};
  for (uint32_t i = 0; i < 32; ++i) gpr[i]->u64 = 0x1111000000000000ull + i * 0x0101010101ull;
  ctx.r3.u64 = kContext;
  PPCRegister* const fpr[] = {&ctx.f0, &ctx.f1, &ctx.f2, &ctx.f14, &ctx.f30, &ctx.f31};
  const uint32_t fpr_index[] = {0, 1, 2, 14, 30, 31};
  for (uint32_t i = 0; i < 6; ++i) fpr[i]->f64 = 1.5 + fpr_index[i];
  PPCVRegister* const vr[] = {&ctx.v0, &ctx.v1, &ctx.v14, &ctx.v64, &ctx.v126, &ctx.v127};
  const uint32_t vr_index[] = {0, 1, 14, 64, 126, 127};
  for (uint32_t i = 0; i < 6; ++i) {
    for (uint32_t k = 0; k < 16; ++k) vr[i]->u8[15 - k] = uint8_t(vr_index[i] + k * 3 + 1);
  }
  ctx.lr = 0x82345678;
  ctx.ctr.u64 = 0x0000000182ABCDE0ull;
  ctx.cr0.set_raw(8), ctx.cr1.set_raw(4), ctx.cr2.set_raw(2), ctx.cr3.set_raw(1);
  ctx.cr4.set_raw(9), ctx.cr5.set_raw(0), ctx.cr6.set_raw(2), ctx.cr7.set_raw(4);
  ctx.xer.so = 1, ctx.xer.ov = 0, ctx.xer.ca = 1;
  std::memset(g_base + kContext - 16, 0xEE, kSize + 32);
  Export("RtlCaptureContext")(ctx, g_base);
  const auto kept = [](uint32_t at, uint32_t size) {
    for (uint32_t i = 0; i < size; ++i) {
      if (g_base[at + i] != 0xEE) return false;
    }
    return true;
  };
  CHECK(kept(kContext - 16, 16) && kept(kContext, 8) && kept(kContext + 0x228, 0x18) && kept(kContext + kSize, 16));
  CHECK(G().Load32(kContext + 8) == 0x82345678 && G().Load32(kContext + 0xC) == 0x82345678);
  CHECK(G().Load64(kContext + 0x10) == 0x0000000182ABCDE0ull);
  bool same = true;
  for (uint32_t i = 0; i < 32; ++i) {
    same = same && G().Load64(kContext + 0x18 + 8 * i) == (i == 3 ? kContext : 0x1111000000000000ull + i * 0x0101010101ull);
  }
  CHECK(same);
  CHECK(G().Load32(kContext + 0x118) == 0x84219024 && G().Load32(kContext + 0x11C) == 0xA0000000);
  CHECK(G().Load64(kContext + 0x120) == 0);
  for (uint32_t i = 0; i < 32; ++i) {
    double value = 0;
    for (uint32_t k = 0; k < 6; ++k) value = fpr_index[k] == i ? 1.5 + i : value;
    uint64_t bits;
    std::memcpy(&bits, &value, 8);
    same = same && G().Load64(kContext + 0x128 + 8 * i) == bits;
  }
  CHECK(same);
  for (uint32_t i = 0; i < 128; ++i) {
    bool written = false;
    for (uint32_t k = 0; k < 6; ++k) written = written || vr_index[k] == i;
    for (uint32_t k = 0; k < 16; ++k) {
      same = same && g_base[kContext + 0x240 + 16 * i + k] == (written ? uint8_t(i + k * 3 + 1) : 0);
    }
  }
  CHECK(same);
}

// Every byte of the CONTEXT and around it for random registers, the output at an aligned and at unaligned addresses.
void CapturedContextRandom() {
  constexpr uint32_t kSize = 0xA40;
  auto context = std::make_unique<PPCContext>();
  PPCContext& ctx = *context;
  std::mt19937_64 rng(360);
  PPCRegister* const gpr[] = {&ctx.r0,  &ctx.r1,  &ctx.r2,  &ctx.r3,  &ctx.r4,  &ctx.r5,  &ctx.r6,  &ctx.r7,
                              &ctx.r8,  &ctx.r9,  &ctx.r10, &ctx.r11, &ctx.r12, &ctx.r13, &ctx.r14, &ctx.r15,
                              &ctx.r16, &ctx.r17, &ctx.r18, &ctx.r19, &ctx.r20, &ctx.r21, &ctx.r22, &ctx.r23,
                              &ctx.r24, &ctx.r25, &ctx.r26, &ctx.r27, &ctx.r28, &ctx.r29, &ctx.r30, &ctx.r31};
  PPCRegister* const fpr = &ctx.f0;
  PPCVRegister* const vr = &ctx.v0;
  PPCCRRegister* const cr[] = {&ctx.cr0, &ctx.cr1, &ctx.cr2, &ctx.cr3, &ctx.cr4, &ctx.cr5, &ctx.cr6, &ctx.cr7};
  for (uint32_t run = 0; run < 64; ++run) {
    ctx.fpscr.InitHost();
    for (PPCRegister* r : gpr) r->u64 = rng();
    for (uint32_t i = 0; i < 32; ++i) fpr[i].u64 = rng();
    for (uint32_t i = 0; i < 128; ++i) {
      for (uint32_t k = 0; k < 16; ++k) vr[i].u8[k] = uint8_t(rng());
    }
    for (PPCCRRegister* field : cr) field->set_raw(uint32_t(rng()) & 15);
    ctx.xer.so = rng() & 1, ctx.xer.ov = rng() & 1, ctx.xer.ca = rng() & 1;
    ctx.ctr.u64 = rng();
    ctx.lr = rng();
    const uint32_t out = kData + 0x2000 + run % 16;
    ctx.r3.u64 = out;
    std::vector<uint8_t> expected(kSize + 32, 0xEE);
    const auto put = [&](uint32_t at, uint64_t value, uint32_t size) {
      for (uint32_t k = 0; k < size; ++k) expected[16 + at + k] = uint8_t(value >> (8 * (size - 1 - k)));
    };
    put(0x08, uint32_t(ctx.lr), 4), put(0x0C, uint32_t(ctx.lr), 4), put(0x10, ctx.ctr.u64, 8);
    uint32_t condition = 0;
    for (uint32_t i = 0; i < 8; ++i) condition |= cr[i]->raw() << (28 - 4 * i);
    put(0x118, condition, 4);
    put(0x11C, uint32_t(ctx.xer.so) << 31 | uint32_t(ctx.xer.ov) << 30 | uint32_t(ctx.xer.ca) << 29, 4);
    for (uint32_t i = 0; i < 32; ++i) put(0x18 + 8 * i, gpr[i]->u64, 8), put(0x128 + 8 * i, fpr[i].u64, 8);
    for (uint32_t i = 0; i < 128; ++i) {
      for (uint32_t k = 0; k < 16; ++k) expected[16 + 0x240 + 16 * i + k] = vr[i].u8[15 - k];
    }
    put(0x120, ctx.fpscr.loadFromHost(), 8);
    std::memset(g_base + out - 16, 0xEE, kSize + 32);
    Export("RtlCaptureContext")(ctx, g_base);
    CHECK(std::memcmp(g_base + out - 16, expected.data(), expected.size()) == 0);
  }
}

// IoCompleteRequest: the packet is left as it was, one log line a run.
void CompletedRequest() {
  std::vector<std::string> lines;
  xmsg::SetLog([&](const std::string& line) { lines.push_back(line); });
  std::memset(g_base + kData, 0xA5, 0x100);
  Call("IoCompleteRequest", {kData, 0});
  Call("IoCompleteRequest", {kData + 0x40, 1});
  bool kept = true;
  for (uint32_t i = 0; i < 0x100; ++i) kept = kept && g_base[kData + i] == 0xA5;
  CHECK(kept && lines.size() == 1 && lines[0].find("IoCompleteRequest") != std::string::npos);
  xmsg::SetLog(nullptr);
}

}  // namespace

int main() {
  g_base = any360::test::GuestMemory::Get().base();
  std::memset(g_base + kPcr, 0, 0x2000);
  std::memset(g_base + kHeap, 0, 0x100000);
  G().Store32(kPcr + 0x100, kKThread);
  Objects().SetKernelHeap(kHeap, 0x100000);
  Objects().SetGuest(G());
  Objects().Reset();
  Memory().Reset({{0x48000000, 0x1000000, 0x1000, false}, {0x49000000, 0x1000000, 0x1000, true}});
  XamState().Reset();
  const std::filesystem::path root = std::filesystem::temp_directory_path() / "any360-adapter-tests";
  std::error_code error;
  std::filesystem::remove_all(root, error);
  XamState().title().content_root = root / "content";
  XamState().title().profile_root = root / "profile";
  Win32AnswerAdapters();
  AvatarAdapters();
  Win32FileAdapters();
  MediaAdapters();
  UserAdapters();
  ContentAdapters();
  MarketplaceContentAdapters();
  InfoAdapters();
  NuiAdapters();
  MiscAdapters();
  DuckerAdapters();
  SystemVersionAdapter();
  UiAdapters();
  ModuleAdapters();
  InputNetNotifyAdapters();
  LastAdapters();
  EarlierBatchAdapters();
  ConsoleSignatures();
  OverlappedSockets();
  ReselectedSockets();
  StreamAndDatagramEvents();
  CapturedContext();
  CapturedContextRandom();
  CompletedRequest();
  TitleEnd();
  Threads().SetDispatcher(nullptr, nullptr);
  std::filesystem::remove_all(root, error);
  if (g_failures) {
    std::printf("sys_adapter_tests: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("sys_adapter_tests: all passed\n");
  return 0;
}
