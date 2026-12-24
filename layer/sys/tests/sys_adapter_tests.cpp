// The PowerPC adapters of step 12's calls (any360::sys::kExports) called as a title calls them: the arguments in
// r3..r10 (the 9th and later on the stack), each export looked up by name, its r3 and the guest bytes it writes
// checked. sys_object_tests checks the answers behind the adapters; this checks that each adapter reads its
// arguments from the registers the call's prototype puts them in and returns its answer in r3. The reference runtime
// is not run (it stubs these calls), only linked for the PowerPC context's type.
#include <rex/ppc.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <thread>

#include "any360/sys/config.h"
#include "any360/sys/exports.h"
#include "any360/sys/files.h"
#include "any360/sys/format.h"
#include "any360/sys/ldi.h"
#include "any360/sys/memory.h"
#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"
#include "any360/sys/win32.h"
#include "any360/sys/xam.h"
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
    const uint32_t high = G().Load32(kOut + 8 + 8 * i);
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
  // NtOpenFile (handle out, access, attributes, I/O status, options)
  CHECK(Call("NtOpenFile", {kOut, 0x80000000, kData + 0x350, kOut + 8, 0}) == 0);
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
  AvatarAdapters();
  MediaAdapters();
  UserAdapters();
  ContentAdapters();
  MarketplaceContentAdapters();
  InfoAdapters();
  NuiAdapters();
  MiscAdapters();
  UiAdapters();
  ModuleAdapters();
  InputNetNotifyAdapters();
  LastAdapters();
  EarlierBatchAdapters();
  Threads().SetDispatcher(nullptr, nullptr);
  std::filesystem::remove_all(root, error);
  if (g_failures) {
    std::printf("sys_adapter_tests: %d failure(s)\n", g_failures);
    return 1;
  }
  std::printf("sys_adapter_tests: all passed\n");
  return 0;
}
