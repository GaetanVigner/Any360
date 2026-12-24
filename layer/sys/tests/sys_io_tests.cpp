// Runs each system call of any360::sys against the reference runtime's implementation (ReXGlue's `__imp__<name>`,
// linked from the reference SDK) on the same random inputs: registers r3..r10 and two 16 KB guest blocks seeded with
// random words, strings and structures. Compares r3 and both blocks byte for byte afterwards. A difference names the
// export, the trial and the first differing item. Where the reference runtime differs from the kernel, the case runs
// against a model of the kernel's behaviour in this file instead (MODEL).
// Run: sys_io_tests [--trials N]
#include <rex/ppc.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <random>
#include <algorithm>
#include <string>
#include <vector>

#include "any360/sys/net.h"
#include "any360/sys/camera.h"
#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"
#include "any360/sys/exports.h"
#include "guest_memory.h"

#define REFERENCE(name) extern "C" void __imp__##name(PPCContext& ctx, uint8_t* base);
REFERENCE(RtlCompareMemoryUlong)
REFERENCE(RtlFillMemoryUlong)
REFERENCE(RtlUpperChar)
REFERENCE(RtlLowerChar)
REFERENCE(RtlCompareString)
REFERENCE(RtlCompareStringN)
REFERENCE(RtlInitAnsiString)
REFERENCE(RtlInitUnicodeString)
REFERENCE(RtlMultiByteToUnicodeN)
REFERENCE(RtlUnicodeToMultiByteN)
REFERENCE(RtlTimeToTimeFields)
REFERENCE(RtlTimeFieldsToTime)
REFERENCE(RtlComputeCrc32)
REFERENCE(XGetAVPack)
REFERENCE(XGetGameRegion)
REFERENCE(XGetLanguage)
REFERENCE(XamGetSystemVersion)
REFERENCE(RtlNtStatusToDosError)
REFERENCE(ExGetXConfigSetting)
REFERENCE(RtlInitializeCriticalSection)
REFERENCE(RtlInitializeCriticalSectionAndSpinCount)
REFERENCE(VdQueryVideoMode)
REFERENCE(XGetVideoMode)
REFERENCE(VdQueryVideoFlags)
REFERENCE(VdGetCurrentDisplayInformation)
REFERENCE(VdGetCurrentDisplayGamma)
REFERENCE(VdSetDisplayMode)
REFERENCE(VdEnableDisableClockGating)
REFERENCE(VdIsHSIOTrainingSucceeded)
REFERENCE(VdRetrainEDRAM)
REFERENCE(VdRetrainEDRAMWorker)
REFERENCE(VdGetGraphicsAsicID)
REFERENCE(VdGetSystemCommandBuffer)
REFERENCE(VdCallGraphicsNotificationRoutines)
REFERENCE(VdInitializeScalerCommandBuffer)
REFERENCE(XGetVideoCapabilities)
REFERENCE(NetDll_inet_addr)
REFERENCE(NetDll_XNetInAddrToString)
REFERENCE(NetDll_XNetXnAddrToInAddr)
REFERENCE(NetDll_XNetInAddrToXnAddr)
REFERENCE(NetDll___WSAFDIsSet)
REFERENCE(sprintf)
REFERENCE(_snprintf)
REFERENCE(swprintf)
REFERENCE(_snwprintf)
REFERENCE(vsprintf)
REFERENCE(_vsnprintf)
REFERENCE(vswprintf)
REFERENCE(_vsnwprintf)
REFERENCE(_vscwprintf)
REFERENCE(DbgPrint)
REFERENCE(RtlCompareMemory)
REFERENCE(RtlCaptureContext)
REFERENCE(RtlUnwind)
REFERENCE(__C_specific_handler)
REFERENCE(VdShutdownEngines)
REFERENCE(VdSetSystemCommandBufferGpuIdentifierAddress)
REFERENCE(XeCryptSha)
REFERENCE(XamQueryLiveHiveW)
REFERENCE(XamSwapDisc)
REFERENCE(XAudioEnableDucker)
REFERENCE(XCustomRegisterDynamicActions)
REFERENCE(XCustomSetAction)
REFERENCE(XeCryptBnQwNeRsaPubCrypt)
REFERENCE(XamNuiGetDeviceStatus)
REFERENCE(HidReadKeys)
REFERENCE(HidGetCapabilities)
REFERENCE(HidReadMouseChanges)
REFERENCE(HidGetLastInputTime)
REFERENCE(OutputDebugStringA)
REFERENCE(OutputDebugStringW)
REFERENCE(RtlOutputDebugString)
REFERENCE(RtlDebugTrace)
REFERENCE(NetDll_XNetSetSystemLinkPort)
REFERENCE(XamUserGetMembershipTier)
REFERENCE(XamUserContentRestrictionGetFlags)
REFERENCE(XamUserContentRestrictionGetRating)
REFERENCE(XamUserGetDeviceContext)
REFERENCE(XamPartyGetUserList)
REFERENCE(XamPartySendGameInvites)
REFERENCE(XamPartySetCustomData)
REFERENCE(XamPartyGetBandwidth)
REFERENCE(XamShowPartyUI)
REFERENCE(XamShowCommunitySessionsUI)
REFERENCE(XamShowNuiTroubleshooterUI)
REFERENCE(XamAvatarInitialize)
REFERENCE(XamAvatarShutdown)
REFERENCE(XamIsUIActive)
REFERENCE(XamFeatureEnabled)
REFERENCE(XamVoiceIsActiveProcess)
REFERENCE(XamGetLocale)
REFERENCE(XamGetLocaleEx)
REFERENCE(XamGetOnlineCountryFromLocale)
REFERENCE(XamGetLocaleFromOnlineCountry)
REFERENCE(XamGetLanguageFromOnlineLanguage)
REFERENCE(XamGetCountryFromOnlineCountry)
REFERENCE(XamGetOnlineCountryString)
REFERENCE(XamGetCountryString)
REFERENCE(XamGetLanguageString)
REFERENCE(XamGetLocaleString)
REFERENCE(XamGetOnlineLanguageString)
REFERENCE(XamGetLanguageLocaleString)
REFERENCE(XamGetOnlineLanguageAndCountryString)
REFERENCE(XamBuildResourceLocator)
REFERENCE(XamBuildGamercardResourceLocator)
REFERENCE(XamBuildSharedSystemResourceLocator)
REFERENCE(XamBuildLegacySystemResourceLocator)
REFERENCE(XamBuildXamResourceLocator)
REFERENCE(XeCryptShaInit)
REFERENCE(XeCryptShaUpdate)
REFERENCE(XeCryptShaFinal)
REFERENCE(XeCryptSha256Init)
REFERENCE(XeCryptSha256Update)
REFERENCE(XeCryptSha256Final)
REFERENCE(XeCryptHmacSha)
REFERENCE(XeCryptRc4Key)
REFERENCE(XeCryptRc4Ecb)
REFERENCE(XeCryptRc4)
REFERENCE(XeCryptAesKey)
REFERENCE(XeCryptAesEcb)
REFERENCE(XeCryptAesCbc)
REFERENCE(XeCryptDes3Key)
REFERENCE(XeCryptDes3Ecb)
REFERENCE(XeCryptDes3Cbc)
REFERENCE(XeCryptDesParity)
REFERENCE(XeCryptBnQw_SwapDwQwLeBe)
REFERENCE(XeCryptBnDwLePkcs1Verify)
REFERENCE(XeKeysHmacSha)
REFERENCE(XeKeysObscureKey)
REFERENCE(XeKeysAesCbcUsingKey)
REFERENCE(XeKeysHmacShaUsingKey)

namespace {

using Function = void (*)(PPCContext&, uint8_t*);
constexpr uint32_t kBlockA = 0x40000000, kBlockB = 0x40010000, kBlockSize = 0x4000;
constexpr uint32_t kStack = 0x70000000, kStackSize = 0x10000;
// Named places inside the blocks the preparations use.
constexpr uint32_t kString1 = kBlockA + 0x100, kString2 = kBlockB + 0x100, kWide = kBlockB + 0x300;
constexpr uint32_t kStruct = kBlockA + 0x200, kOut = kBlockA + 0x400, kWritten = kBlockA + 0x800;
constexpr uint32_t kTime = kBlockA + 0x500, kFields = kBlockA + 0x600, kTime2 = kBlockA + 0x700;

struct Scene {
  uint8_t* base;
  void Word(uint32_t a, uint32_t v) {
    v = __builtin_bswap32(v);
    std::memcpy(base + a, &v, 4);
  }
  void Half(uint32_t a, uint16_t v) {
    v = __builtin_bswap16(v);
    std::memcpy(base + a, &v, 2);
  }
  void Quad(uint32_t a, uint64_t v) {
    v = __builtin_bswap64(v);
    std::memcpy(base + a, &v, 8);
  }
  // A NUL-terminated string of letters, digits and a few symbols, `n` characters long.
  void Text(uint32_t a, std::mt19937& rng, uint32_t n) {
    static const char kAlphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-./ ";
    for (uint32_t i = 0; i < n; ++i) base[a + i] = kAlphabet[rng() % (sizeof(kAlphabet) - 1)];
    base[a + n] = 0;
  }
  void WideText(uint32_t a, std::mt19937& rng, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) Half(a + 2 * i, uint16_t(rng() % 4 ? 0x20 + rng() % 95 : rng() % 0xFFFF + 1));
    Half(a + 2 * n, 0);
  }
};

using Prepare = std::function<void(Scene&, PPCContext&, std::mt19937&)>;

struct Case {
  const char* name;
  Function native, reference;
  Prepare prepare;
};

void Strings(Scene& s, std::mt19937& rng) {
  const uint32_t n = rng() % 40;
  s.Text(kString1, rng, n);
  switch (rng() % 4) {
    case 0: s.Text(kString2, rng, rng() % 40); break;                         // unrelated
    case 1: std::memcpy(s.base + kString2, s.base + kString1, n + 1); break;  // equal
    case 2:                                                                     // same letters, other case
      for (uint32_t i = 0; i <= n; ++i) {
        const char c = char(s.base[kString1 + i]);
        s.base[kString2 + i] = char((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ? c ^ 0x20 : c);
      }
      break;
    default:  // a prefix
      std::memcpy(s.base + kString2, s.base + kString1, n + 1);
      s.base[kString2 + rng() % (n + 1)] = 0;
  }
}

// A random printf format with its arguments: the format at `format`, the arguments as 64-bit slots. Returns the slots.
std::vector<uint64_t> RandomFormat(Scene& s, std::mt19937& rng, uint32_t format, bool wide) {
  static const char kText[] = "abcXYZ 09-_.:/%%";
  std::string f;
  std::vector<uint64_t> slots;
  const int items = 1 + rng() % 5;
  for (int i = 0; i < items; ++i) {
    for (int k = rng() % 4; k > 0; --k) f += kText[rng() % (sizeof(kText) - 3)];
    if (rng() % 8 == 0) f += "%%";
    f += '%';
    if (rng() % 3 == 0) f += "-+0 #"[rng() % 5];
    if (rng() % 3 == 0) f += std::to_string(rng() % 24);
    else if (rng() % 8 == 0) { f += '*'; slots.push_back(uint64_t(int64_t(int32_t(rng() % 30) - 8))); }
    if (rng() % 3 == 0) {
      f += '.';
      if (rng() % 6 == 0) { f += '*'; slots.push_back(uint64_t(int64_t(int32_t(rng() % 12) - 2))); }
      else f += std::to_string(rng() % 12);
    }
    static const char* kSizes[] = {"", "", "", "h", "l", "ll", "I64", "I32", "w", "L"};
    const char* size = kSizes[rng() % 10];
    f += size;
    static const char kTypes[] = "dicuxXopsSfeEgGa";
    const char type = kTypes[rng() % (sizeof(kTypes) - 1)];
    f += type;
    switch (type) {
      case 'c': case 'C': slots.push_back(0x20 + rng() % 90); break;
      case 's': case 'S': {
        const bool as_wide = (std::strcmp(size, "l") == 0 || std::strcmp(size, "w") == 0) ? true : std::strcmp(size, "h") == 0 ? false : ((type == 'S') != wide);
        slots.push_back(rng() % 8 == 0 ? 0 : as_wide ? kWide : kString2);
        break;
      }
      case 'f': case 'e': case 'E': case 'g': case 'G': case 'a': {
        double v = (rng() % 2 ? 1 : -1) * double(rng() % 100000) / double(1 + rng() % 1000);
        if (rng() % 6 == 0) v = double(rng()) * 1e12;
        uint64_t bits;
        std::memcpy(&bits, &v, 8);
        slots.push_back(bits);
        break;
      }
      default: {
        // The reference prints a negative 64-bit value with an unsigned conversion through a signed remainder (garbage
        // digits), which no CRT does: unsigned 64-bit conversions get non-negative values, the rest anything.
        const bool wide_unsigned = (std::strcmp(size, "ll") == 0 || std::strcmp(size, "I64") == 0) && std::strchr("ouxX", type);
        slots.push_back(wide_unsigned ? (uint64_t(rng()) << 31 | rng()) : rng() % 4 ? uint64_t(int64_t(int32_t(rng()))) : (uint64_t(rng()) << 32 | rng()));
      }
    }
  }
  for (int k = rng() % 4; k > 0; --k) f += kText[rng() % (sizeof(kText) - 3)];
  if (wide) {
    for (size_t i = 0; i <= f.size(); ++i) s.Half(format + 2 * uint32_t(i), uint16_t(uint8_t(f[i])));
  } else {
    std::memcpy(s.base + format, f.c_str(), f.size() + 1);
  }
  s.Text(kString2, rng, rng() % 30);
  s.WideText(kWide, rng, rng() % 30);
  return slots;
}

// Variadic call: the slots after the fixed arguments go to the remaining registers, then the stack.
void VariadicArguments(Scene& s, PPCContext& ctx, const std::vector<uint64_t>& slots, unsigned first) {
  PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  for (size_t i = 0; i < slots.size(); ++i) {
    const unsigned index = first + unsigned(i);
    if (index < 8) regs[index]->u64 = slots[i];
    else s.Quad(ctx.r1.u32 + 0x54 + (index - 8) * 8, slots[i]);
  }
}

// va_list call: the slots in guest memory at kVaList.
constexpr uint32_t kVaList = kBlockB + 0x1000, kFormat = kBlockB + 0x800;
void ArrayArguments(Scene& s, const std::vector<uint64_t>& slots) {
  for (size_t i = 0; i < slots.size(); ++i) s.Quad(kVaList + 8 * uint32_t(i), slots[i]);
}

Function Native(const char* name) {
  for (unsigned i = 0; i < any360::sys::kExportCount; ++i) {
    if (!std::strcmp(any360::sys::kExports[i].name, name)) return any360::sys::kExports[i].function;
  }
  std::printf("sys_io_tests: %s is not in any360::sys::kExports\n", name);
  std::exit(2);
}

// The USB camera as the console reports it with none connected (the reference library lacks these exports): buffers
// created and destroyed, state 0, STATUS_DEVICE_NOT_CONNECTED for every call that needs the camera, nothing written.
template <uint32_t kStatus>
void UsbcamModel(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = kStatus;
}
void UsbcamArguments(Scene&, PPCContext& ctx, std::mt19937& rng) {
  ctx.r3.u64 = rng() % 4 ? kBlockB + 0x100 + 4 * (rng() % 64) : rng() % 8;
  ctx.r4.u64 = rng() % 4 ? kBlockB + 0x400 + 4 * (rng() % 64) : 0x4B000;
  ctx.r5.u64 = rng() % 4 ? kBlockB + 0x800 : 0;
  ctx.r6.u64 = rng() % 2 ? kBlockA + 0x100 : 0;
}
#define USBCAM_CASE(name, status) {#name, Native(#name), &UsbcamModel<status>, UsbcamArguments}

// Xbox Live's background download queue, empty on a console that never signed in (the reference library lacks these
// exports): ERROR_NOT_FOUND, nothing written. The arguments are Burnout Paradise's GetStatus call (sub_88677B58: an
// item, a 592-byte block, 0, 1, then three outputs) and its history call (an item, the block, 1).
void BackgroundDownloadArguments(Scene&, PPCContext& ctx, std::mt19937& rng) {
  ctx.r3.u64 = rng() % 4 ? kBlockB + 4 * (rng() % 64) : rng() % 8;
  ctx.r4.u64 = rng() % 4 ? kBlockB + 0x100 : 0;
  ctx.r5.u64 = rng() % 2;
  ctx.r6.u64 = 1;
  ctx.r7.u64 = rng() % 4 ? kBlockA + 0x100 : 0;
  ctx.r8.u64 = rng() % 4 ? kBlockA + 0x104 : 0;
  ctx.r9.u64 = rng() % 4 ? kBlockA + 0x108 : 0;
}

// The kernel's RtlCompareMemoryUlong, where the reference runtime differs (it counts the equal words of the whole
// block): the bytes of the leading words equal to the pattern, up to the first that differs, the length cut to a
// multiple of four, any alignment.
void RtlCompareMemoryUlongModel(PPCContext& ctx, uint8_t* base) {
  const uint32_t source = ctx.r3.u32, words = ctx.r4.u32 / 4, pattern = ctx.r5.u32;
  uint32_t i = 0;
  while (i < words) {
    const uint8_t* p = base + source + 4 * i;
    if ((uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]) != pattern) break;
    ++i;
  }
  ctx.r3.u64 = 4 * i;
}

#define CASE(name, ...) {#name, Native(#name), &__imp__##name, __VA_ARGS__}
#define MODEL(name, ...) {#name, Native(#name), &name##Model, __VA_ARGS__}

const Case kCases[] = {
    MODEL(RtlCompareMemoryUlong, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      const uint32_t source = kBlockA + (rng() % 4 ? 0 : 1 + rng() % 3), pattern = rng() % 4 ? 0x11223344 : uint32_t(rng());
      ctx.r3.u64 = source;
      ctx.r4.u64 = rng() % 64 * 4 + (rng() % 4 ? 0 : 1 + rng() % 3);
      ctx.r5.u64 = pattern;
      const uint32_t leading = rng() % 66;
      for (uint32_t i = 0; i < leading; ++i) s.Word(source + 4 * i, 0x11223344);
      if (rng() % 2) s.Word(source + 4 * leading, 0x11223344 ^ (1u << rng() % 32));
    }),
    CASE(RtlFillMemoryUlong, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + rng() % 16 * 4;
      ctx.r4.u64 = rng() % 256;
      ctx.r5.u64 = uint32_t(rng());
    }),
    CASE(RtlUpperChar, [](Scene&, PPCContext& ctx, std::mt19937& rng) { ctx.r3.u64 = uint32_t(rng()); }),
    CASE(RtlLowerChar, [](Scene&, PPCContext& ctx, std::mt19937& rng) { ctx.r3.u64 = uint32_t(rng()); }),
    CASE(RtlCompareString, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      Strings(s, rng);
      ctx.r3.u64 = kString1;
      ctx.r4.u64 = kString2;
      ctx.r5.u64 = rng() % 2;
    }),
    CASE(RtlCompareStringN, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      Strings(s, rng);
      ctx.r3.u64 = kString1;
      ctx.r4.u64 = rng() % 2 ? 0xFFFF : rng() % 45;
      ctx.r5.u64 = kString2;
      ctx.r6.u64 = rng() % 2 ? 0xFFFF : rng() % 45;
      ctx.r7.u64 = rng() % 2;
    }),
    CASE(RtlInitAnsiString, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      s.Text(kString2, rng, rng() % 60);
      ctx.r3.u64 = kStruct;
      ctx.r4.u64 = rng() % 4 ? kString2 : 0;
    }),
    CASE(RtlInitUnicodeString, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      s.WideText(kWide, rng, rng() % 60);
      ctx.r3.u64 = kStruct;
      ctx.r4.u64 = rng() % 4 ? kWide : 0;
    }),
    CASE(RtlMultiByteToUnicodeN, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      s.Text(kString2, rng, 60);
      ctx.r3.u64 = kOut;
      ctx.r4.u64 = rng() % 100;
      ctx.r5.u64 = rng() % 3 ? kWritten : 0;
      ctx.r6.u64 = kString2;
      ctx.r7.u64 = rng() % 60;
    }),
    CASE(RtlUnicodeToMultiByteN, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      s.WideText(kWide, rng, 60);
      ctx.r3.u64 = kOut;
      ctx.r4.u64 = rng() % 70;
      ctx.r5.u64 = rng() % 3 ? kWritten : 0;
      ctx.r6.u64 = kWide;
      ctx.r7.u64 = rng() % 130;
    }),
    CASE(RtlTimeToTimeFields, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      // Up to the year 9999; a quarter of the draws are the first days after 1601 or around the Unix epoch.
      uint64_t time = (uint64_t(rng()) << 32 | rng()) % 2650467743999999999ull;
      if (rng() % 4 == 0) time = rng() % 2 ? rng() % 10000000000ull : 116444736000000000ull + rng() % 1000000000000ull;
      s.Quad(kTime, time);
      ctx.r3.u64 = kTime;
      ctx.r4.u64 = kFields;
    }),
    CASE(RtlTimeFieldsToTime, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      const bool valid = rng() % 3 != 0;
      const uint16_t values[8] = {
          uint16_t(valid ? 1601 + rng() % 2500 : rng() % 3000), uint16_t(valid ? 1 + rng() % 12 : rng() % 14),
          uint16_t(valid ? 1 + rng() % 28 : rng() % 33),         uint16_t(valid ? rng() % 24 : rng() % 26),
          uint16_t(valid ? rng() % 60 : rng() % 62),             uint16_t(valid ? rng() % 60 : rng() % 62),
          uint16_t(valid ? rng() % 1000 : rng() % 1100),         uint16_t(rng() % 7)};
      for (uint32_t i = 0; i < 8; ++i) s.Half(kFields + 2 * i, values[i]);
      ctx.r3.u64 = kFields;
      ctx.r4.u64 = kTime2;
    }),
    CASE(RtlComputeCrc32, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 2 ? 0 : uint32_t(rng());
      ctx.r4.u64 = kBlockB + rng() % 64;
      ctx.r5.u64 = rng() % 4 ? rng() % 300 : 0;
    }),
    CASE(XGetAVPack, nullptr),
    CASE(XGetGameRegion, nullptr),
    CASE(XGetLanguage, nullptr),
    CASE(XamGetSystemVersion, nullptr),
    // Batch 2.
    CASE(RtlNtStatusToDosError, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      static const uint32_t kBases[] = {0x00000103, 0x40000002, 0x40020056, 0x400200AF, 0x80000001, 0x80000288, 0x80090300,
                                        0xC0000001, 0xC0000202, 0xC0020001, 0xC0030001, 0xC0030059, 0xC0050003, 0xC0980001};
      switch (rng() % 5) {
        case 0: ctx.r3.u64 = uint32_t(rng()); break;
        case 1: ctx.r3.u64 = 0x80070000 | rng() % 0x10000; break;
        case 2: ctx.r3.u64 = (rng() % 2 ? 0xD0000000 : 0xC0010000) | rng() % 0x400; break;
        default: ctx.r3.u64 = kBases[rng() % 14] + rng() % 300 - (rng() % 8 == 0 ? 3 : 0);
      }
    }),
    CASE(ExGetXConfigSetting, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 4 ? 2 + rng() % 2 : rng() % 6;
      ctx.r4.u64 = rng() % 0x1B;
      ctx.r5.u64 = rng() % 4 ? kOut : 0;
      ctx.r6.u64 = rng() % 6;
      ctx.r7.u64 = rng() % 2 ? kWritten : 0;
    }),
    CASE(RtlInitializeCriticalSection, [](Scene&, PPCContext& ctx, std::mt19937&) { ctx.r3.u64 = kStruct; }),
    CASE(RtlInitializeCriticalSectionAndSpinCount, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kStruct;
      ctx.r4.u64 = rng() % 2 ? rng() % 70000 : rng() % 1024;
    }),
    CASE(VdQueryVideoMode, [](Scene&, PPCContext& ctx, std::mt19937&) { ctx.r3.u64 = kOut; }),
    CASE(XGetVideoMode, [](Scene&, PPCContext& ctx, std::mt19937&) { ctx.r3.u64 = kOut; }),
    CASE(VdQueryVideoFlags, nullptr),
    CASE(VdGetCurrentDisplayInformation, [](Scene&, PPCContext& ctx, std::mt19937&) { ctx.r3.u64 = kOut; }),
    CASE(VdGetCurrentDisplayGamma, [](Scene&, PPCContext& ctx, std::mt19937&) { ctx.r3.u64 = kOut; ctx.r4.u64 = kOut + 8; }),
    CASE(VdSetDisplayMode, [](Scene&, PPCContext& ctx, std::mt19937& rng) { ctx.r3.u64 = uint32_t(rng()); }),
    CASE(VdEnableDisableClockGating, [](Scene&, PPCContext& ctx, std::mt19937& rng) { ctx.r3.u64 = rng() % 2; }),
    CASE(VdIsHSIOTrainingSucceeded, nullptr),
    CASE(VdRetrainEDRAM, nullptr),
    CASE(VdRetrainEDRAMWorker, nullptr),
    CASE(VdGetGraphicsAsicID, nullptr),
    CASE(XGetVideoCapabilities, nullptr),
    CASE(VdGetSystemCommandBuffer, [](Scene&, PPCContext& ctx, std::mt19937&) { ctx.r3.u64 = kOut; ctx.r4.u64 = kOut + 0x100; }),
    CASE(VdCallGraphicsNotificationRoutines, [](Scene&, PPCContext& ctx, std::mt19937&) { ctx.r3.u64 = 1; ctx.r4.u64 = kStruct; }),
    CASE(VdInitializeScalerCommandBuffer, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      s.Word(ctx.r1.u32 + 0x54 + 2 * 8, kOut);
      s.Word(ctx.r1.u32 + 0x54 + 3 * 8, rng() % 64);
    }),
    CASE(NetDll_inet_addr, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      std::string text;
      const int parts = 1 + rng() % 4;
      for (int i = 0; i < parts; ++i) {
        const uint32_t v = rng() % 8 ? rng() % 256 : rng() % 70000;
        char buffer[32];
        switch (rng() % 6) {
          case 0: std::snprintf(buffer, sizeof buffer, "0x%X", v); break;
          case 1: std::snprintf(buffer, sizeof buffer, "0%o", v); break;
          default: std::snprintf(buffer, sizeof buffer, "%u", v);
        }
        text += (i ? "." : "") + std::string(buffer);
      }
      switch (rng() % 10) {
        case 0: text.clear(); break;
        case 1: text += " "; break;
        case 2: text += "x"; break;
        case 3: text += "."; break;
        default: break;
      }
      std::memcpy(s.base + kString1, text.c_str(), text.size() + 1);
      ctx.r3.u64 = rng() % 16 ? kString1 : 0;
    }),
    CASE(NetDll_XNetInAddrToString, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r4.u64 = uint32_t(rng());
      ctx.r5.u64 = kOut;
      ctx.r6.u64 = rng() % 20;
    }),
    CASE(NetDll_XNetXnAddrToInAddr, nullptr),
    CASE(NetDll_XNetInAddrToXnAddr, nullptr),
    CASE(NetDll___WSAFDIsSet, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      const uint32_t socket = 0xF000 + rng() % 16;
      s.Word(kStruct, rng() % 70);
      for (uint32_t i = 0; i < 64; ++i) s.Word(kStruct + 4 + 4 * i, 0xF000 + rng() % 16);
      ctx.r3.u64 = socket;
      ctx.r4.u64 = kStruct;
    }),
    // Batch 3.
    CASE(sprintf, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      const auto slots = RandomFormat(s, rng, kFormat, false);
      ctx.r3.u64 = rng() % 16 ? kOut : 0;
      ctx.r4.u64 = kFormat;
      VariadicArguments(s, ctx, slots, 2);
    }),
    CASE(_snprintf, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      const auto slots = RandomFormat(s, rng, kFormat, false);
      ctx.r3.u64 = rng() % 16 ? kOut : 0;
      ctx.r4.u64 = rng() % 8 ? rng() % 40 : uint32_t(int32_t(rng() % 3) - 1);
      ctx.r5.u64 = kFormat;
      VariadicArguments(s, ctx, slots, 3);
    }),
    CASE(swprintf, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      const auto slots = RandomFormat(s, rng, kFormat, true);
      ctx.r3.u64 = rng() % 16 ? kOut : 0;
      ctx.r4.u64 = kFormat;
      VariadicArguments(s, ctx, slots, 2);
    }),
    CASE(_snwprintf, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      const auto slots = RandomFormat(s, rng, kFormat, true);
      ctx.r3.u64 = rng() % 16 ? kOut : 0;
      ctx.r4.u64 = rng() % 8 ? rng() % 40 : uint32_t(int32_t(rng() % 3) - 1);
      ctx.r5.u64 = kFormat;
      VariadicArguments(s, ctx, slots, 3);
    }),
    CASE(vsprintf, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      ArrayArguments(s, RandomFormat(s, rng, kFormat, false));
      ctx.r3.u64 = rng() % 16 ? kOut : 0;
      ctx.r4.u64 = kFormat;
      ctx.r5.u64 = kVaList;
    }),
    CASE(_vsnprintf, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      ArrayArguments(s, RandomFormat(s, rng, kFormat, false));
      ctx.r3.u64 = rng() % 16 ? kOut : 0;
      ctx.r4.u64 = rng() % 8 ? rng() % 40 : uint32_t(int32_t(rng() % 3) - 1);
      ctx.r5.u64 = kFormat;
      ctx.r6.u64 = kVaList;
    }),
    CASE(vswprintf, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      ArrayArguments(s, RandomFormat(s, rng, kFormat, true));
      ctx.r3.u64 = rng() % 16 ? kOut : 0;
      ctx.r4.u64 = kFormat;
      ctx.r5.u64 = kVaList;
    }),
    CASE(_vsnwprintf, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      ArrayArguments(s, RandomFormat(s, rng, kFormat, true));
      ctx.r3.u64 = rng() % 16 ? kOut : 0;
      ctx.r4.u64 = rng() % 8 ? rng() % 40 : uint32_t(int32_t(rng() % 3) - 1);
      ctx.r5.u64 = kFormat;
      ctx.r6.u64 = kVaList;
    }),
    CASE(_vscwprintf, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      ArrayArguments(s, RandomFormat(s, rng, kFormat, true));
      ctx.r3.u64 = rng() % 16 ? kFormat : 0;
      ctx.r4.u64 = kVaList;
    }),
    CASE(DbgPrint, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      const auto slots = RandomFormat(s, rng, kFormat, false);
      ctx.r3.u64 = rng() % 16 ? kFormat : 0;
      VariadicArguments(s, ctx, slots, 1);
    }),
    CASE(RtlCompareMemory, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + rng() % 64;
      ctx.r4.u64 = kBlockB + rng() % 64;
      ctx.r5.u64 = rng() % 200;
      if (rng() % 2) std::memcpy(s.base + ctx.r4.u32, s.base + ctx.r3.u32, rng() % 200);
    }),
    CASE(RtlCaptureContext, nullptr),
    CASE(RtlUnwind, nullptr),
    CASE(__C_specific_handler, nullptr),
    CASE(VdShutdownEngines, nullptr),
    CASE(VdSetSystemCommandBufferGpuIdentifierAddress, nullptr),
    // Batch 11.
    CASE(XeCryptSha, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 6 ? kBlockA + rng() % 0x100 : 0;
      ctx.r4.u64 = rng() % 0x900;
      ctx.r5.u64 = rng() % 2 ? kBlockA + 0x1000 + rng() % 0x100 : 0;
      ctx.r6.u64 = rng() % 200;
      ctx.r7.u64 = rng() % 3 ? kBlockA + 0x2000 : 0;
      ctx.r8.u64 = rng() % 64;
      ctx.r9.u64 = kBlockB + 0x3000;
      ctx.r10.u64 = rng() % 24;
    }),

    // The cryptography: states taken from random memory as often as from their Init/Key call.
    CASE(XeCryptShaInit, [](Scene&, PPCContext& ctx, std::mt19937&) { ctx.r3.u64 = kBlockA + 0x100; }),
    CASE(XeCryptShaUpdate, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x100;
      ctx.r4.u64 = kBlockB + rng() % 0x100;
      ctx.r5.u64 = rng() % 4 ? rng() % 0x300 : 0;
    }),
    CASE(XeCryptShaFinal, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x100;
      ctx.r4.u64 = kBlockB + 0x2000;
      ctx.r5.u64 = rng() % 24;
    }),
    CASE(XeCryptSha256Init, [](Scene&, PPCContext& ctx, std::mt19937&) { ctx.r3.u64 = kBlockA + 0x100; }),
    CASE(XeCryptSha256Update, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x100;
      ctx.r4.u64 = kBlockB + rng() % 0x100;
      ctx.r5.u64 = rng() % 4 ? rng() % 0x300 : 0;
    }),
    CASE(XeCryptSha256Final, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x100;
      ctx.r4.u64 = kBlockB + 0x2000;
      ctx.r5.u64 = rng() % 40;
    }),
    CASE(XeCryptHmacSha, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x200;
      ctx.r4.u64 = rng() % 100;  // past 64 bytes the key is hashed first
      ctx.r5.u64 = kBlockB + rng() % 0x100;
      ctx.r6.u64 = rng() % 0x200;
      ctx.r7.u64 = kBlockB + 0x800;
      ctx.r8.u64 = rng() % 2 ? rng() % 80 : 0;
      ctx.r9.u64 = kBlockA + 0x1000;
      ctx.r10.u64 = rng() % 2 ? rng() % 80 : 0;
      s.Word(ctx.r1.u32 + 0x54, kBlockB + 0x3000);
      s.Word(ctx.r1.u32 + 0x5C, rng() % 24);
    }),
    CASE(XeCryptRc4Key, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x400;
      ctx.r4.u64 = kBlockB + rng() % 0x100;
      ctx.r5.u64 = rng() % 32;
    }),
    CASE(XeCryptRc4Ecb, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x400;
      ctx.r4.u64 = kBlockB + 0x1000 + rng() % 0x100;
      ctx.r5.u64 = rng() % 0x200;
    }),
    CASE(XeCryptRc4, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + rng() % 0x100;
      ctx.r4.u64 = rng() % 32;
      ctx.r5.u64 = kBlockB + 0x1000 + rng() % 0x100;
      ctx.r6.u64 = rng() % 0x200;
    }),
    CASE(XeCryptAesKey, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x800;
      ctx.r4.u64 = kBlockB + rng() % 0x100;
    }),
    CASE(XeCryptAesEcb, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x800;
      ctx.r4.u64 = kBlockB + 0x100;
      ctx.r5.u64 = rng() % 2 ? kBlockB + 0x100 : kBlockB + 0x2000;
      ctx.r6.u64 = rng() % 2;
    }),
    CASE(XeCryptAesCbc, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x800;
      ctx.r4.u64 = kBlockB + 0x100;
      ctx.r5.u64 = 16 * (rng() % 9);
      ctx.r6.u64 = rng() % 2 ? kBlockB + 0x100 : kBlockB + 0x2000;
      ctx.r7.u64 = kBlockA + 0x3800;
      ctx.r8.u64 = rng() % 2;
    }),
    CASE(XeCryptDes3Key, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x1000;
      ctx.r4.u64 = kBlockB + 8 * (rng() % 32);
    }),
    CASE(XeCryptDes3Ecb, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x1000;
      ctx.r4.u64 = kBlockB + 0x100;
      ctx.r5.u64 = rng() % 2 ? kBlockB + 0x100 : kBlockB + 0x2000;
      ctx.r6.u64 = rng() % 2;
    }),
    CASE(XeCryptDes3Cbc, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x1000;
      ctx.r4.u64 = kBlockB + 0x100;
      ctx.r5.u64 = 8 * (rng() % 9);
      ctx.r6.u64 = rng() % 2 ? kBlockB + 0x100 : kBlockB + 0x2000;
      ctx.r7.u64 = kBlockA + 0x3800;
      ctx.r8.u64 = rng() % 2;
    }),
    CASE(XeCryptDesParity, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + rng() % 0x100;
      ctx.r4.u64 = rng() % 64;
      ctx.r5.u64 = kBlockB + 0x2000;
    }),
    CASE(XeCryptBnQw_SwapDwQwLeBe, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x100;
      ctx.r4.u64 = rng() % 2 ? kBlockA + 0x100 : kBlockB + 0x2000;
      ctx.r5.u64 = rng() % 32;
    }),
    CASE(XeCryptBnDwLePkcs1Verify, nullptr),
    CASE(XamQueryLiveHiveW, nullptr),
    CASE(XamSwapDisc, nullptr),
    CASE(XAudioEnableDucker, nullptr),
    CASE(XCustomRegisterDynamicActions, nullptr),
    CASE(XCustomSetAction, nullptr),
    // RSA: an odd modulus of 512 to 2048 bits with its top bit set, an input below it, exponent 3 or 65537.
    CASE(XeCryptBnQwNeRsaPubCrypt, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      const uint32_t words = 8 + rng() % 25, key = kBlockA + 0x400, in = kBlockB + 0x100, out = kBlockB + 0x800;
      s.Word(key, words);
      s.Word(key + 4, rng() % 2 ? 3 : 65537);
      for (uint32_t i = 0; i < words; ++i) {
        uint64_t m = uint64_t(rng()) << 32 | rng(), a = uint64_t(rng()) << 32 | rng();
        if (i == 0) m |= 1;
        if (i == words - 1) {
          m |= 0x8000000000000000ull;
          a &= 0x7FFFFFFFFFFFFFFFull;
        }
        s.Quad(key + 16 + 8 * i, m);
        s.Quad(in + 8 * i, a);
      }
      ctx.r3.u64 = in;
      ctx.r4.u64 = out;
      ctx.r5.u64 = key;
    }),
    // Devices the console does not have: Kinect, HID keyboard and mouse, the USB camera (against its model).
    CASE(XamNuiGetDeviceStatus, [](Scene&, PPCContext& ctx, std::mt19937&) { ctx.r3.u64 = kBlockB + 0x100; }),
    CASE(HidReadKeys, nullptr),
    CASE(HidGetCapabilities, nullptr),
    CASE(HidReadMouseChanges, nullptr),
    CASE(HidGetLastInputTime, [](Scene&, PPCContext& ctx, std::mt19937& rng) { ctx.r3.u64 = rng() % 4 ? kBlockB + 0x100 : 0; }),
    USBCAM_CASE(XUsbcamCreate, 0),
    USBCAM_CASE(XUsbcamDestroy, 0),
    USBCAM_CASE(XUsbcamGetState, 0),
    USBCAM_CASE(XUsbcamSetCaptureMode, 0xC000009D),
    USBCAM_CASE(XUsbcamGetConfig, 0xC000009D),
    USBCAM_CASE(XUsbcamSetConfig, 0xC000009D),
    USBCAM_CASE(XUsbcamReadFrame, 0xC000009D),
    USBCAM_CASE(XUsbcamSnapshot, 0xC000009D),
    USBCAM_CASE(XUsbcamSetView, 0xC000009D),
    USBCAM_CASE(XUsbcamGetView, 0xC000009D),
    USBCAM_CASE(XUsbcamReset, 0xC000009D),
    {"XamBackgroundDownloadItemGetStatus", Native("XamBackgroundDownloadItemGetStatus"), &UsbcamModel<1168>,
     BackgroundDownloadArguments},
    {"XamBackgroundDownloadItemGetHistoryStatus", Native("XamBackgroundDownloadItemGetHistoryStatus"), &UsbcamModel<1168>,
     BackgroundDownloadArguments},
    CASE(OutputDebugStringA, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      s.Text(kString1, rng, rng() % 40);
      ctx.r3.u64 = kString1;
    }),
    CASE(OutputDebugStringW, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      s.WideText(kWide, rng, rng() % 40);
      ctx.r3.u64 = kWide;
    }),
    CASE(RtlOutputDebugString, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      s.Text(kString1, rng, rng() % 40);
      ctx.r3.u64 = kString1;
    }),
    CASE(RtlDebugTrace, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      s.Text(kString1, rng, rng() % 40);
      ctx.r3.u64 = kString1;
    }),
    CASE(NetDll_XNetSetSystemLinkPort, [](Scene&, PPCContext& ctx, std::mt19937& rng) { ctx.r4.u64 = rng() % 0x10000; }),
    // XAM's user answers that follow the reference (users 0 to 5, outputs in block B).
    CASE(XamUserGetMembershipTier, [](Scene&, PPCContext& ctx, std::mt19937& rng) { ctx.r3.u64 = rng() % 6; }),
    CASE(XamUserContentRestrictionGetFlags, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 3 ? 0 : rng() % 6;
      ctx.r4.u64 = kBlockB + 0x100;
    }),
    CASE(XamUserContentRestrictionGetRating, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 3 ? 0 : rng() % 6;
      ctx.r5.u64 = kBlockB + 0x100;
      ctx.r6.u64 = kBlockB + 0x104;
    }),
    CASE(XamUserGetDeviceContext, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 3 ? rng() % 4 : 0xFF | (rng() % 4) << 8;
      ctx.r5.u64 = kBlockB + 0x100;
    }),
    CASE(XamPartyGetUserList, nullptr),
    CASE(XamPartySendGameInvites, nullptr),
    CASE(XamPartySetCustomData, nullptr),
    CASE(XamPartyGetBandwidth, nullptr),
    CASE(XamShowPartyUI, nullptr),
    CASE(XamShowCommunitySessionsUI, nullptr),
    CASE(XamShowNuiTroubleshooterUI, nullptr),
    CASE(XamAvatarInitialize, nullptr),
    CASE(XamAvatarShutdown, nullptr),
    CASE(XamIsUIActive, nullptr),
    CASE(XamFeatureEnabled, nullptr),
    CASE(XamVoiceIsActiveProcess, nullptr),
    // XAM's locales: ids in and out of the tables (and past 255, which wrap), buffers too short or the right size.
    CASE(XamGetLocale, nullptr),
    CASE(XamGetLocaleEx, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 0x140;
      ctx.r4.u64 = rng() % 0x40;
    }),
    CASE(XamGetOnlineCountryFromLocale, [](Scene&, PPCContext& ctx, std::mt19937& rng) { ctx.r3.u64 = rng() % 0x140; }),
    CASE(XamGetLocaleFromOnlineCountry, [](Scene&, PPCContext& ctx, std::mt19937& rng) { ctx.r3.u64 = rng() % 0x140; }),
    CASE(XamGetLanguageFromOnlineLanguage, [](Scene&, PPCContext& ctx, std::mt19937& rng) { ctx.r3.u64 = rng() % 0x140; }),
    CASE(XamGetCountryFromOnlineCountry, [](Scene&, PPCContext& ctx, std::mt19937& rng) { ctx.r3.u64 = rng() % 0x140; }),
    CASE(XamGetOnlineCountryString, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 0x140;
      ctx.r4.u64 = rng() % 8 ? rng() % 12 : 0x80000000u + rng() % 4;
      ctx.r5.u64 = kBlockB + 0x100;
    }),
    CASE(XamGetCountryString, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 0x140;
      ctx.r4.u64 = rng() % 8 ? rng() % 12 : 0x80000000u + rng() % 4;
      ctx.r5.u64 = kBlockB + 0x100;
    }),
    CASE(XamGetLanguageString, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 0x140;
      ctx.r4.u64 = rng() % 8 ? rng() % 12 : 0x80000000u + rng() % 4;
      ctx.r5.u64 = kBlockB + 0x100;
    }),
    CASE(XamGetLocaleString, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 0x140;
      ctx.r4.u64 = rng() % 8 ? rng() % 12 : 0x80000000u + rng() % 4;
      ctx.r5.u64 = kBlockB + 0x100;
    }),
    CASE(XamGetOnlineLanguageString, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 0x140;
      ctx.r4.u64 = rng() % 8 ? rng() % 12 : 0x80000000u + rng() % 4;
      ctx.r5.u64 = kBlockB + 0x100;
    }),
    CASE(XamGetLanguageLocaleString, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 0x140;
      ctx.r4.u64 = rng() % 0x140;
      ctx.r5.u64 = rng() % 8 ? rng() % 12 : 0x80000000u + rng() % 4;
      ctx.r6.u64 = kBlockB + 0x100;
    }),
    CASE(XamGetOnlineLanguageAndCountryString, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 0x140;
      ctx.r4.u64 = rng() % 0x140;
      ctx.r5.u64 = rng() % 8 ? rng() % 12 : 0x80000000u + rng() % 4;
      ctx.r6.u64 = kBlockB + 0x100;
    }),
    CASE(XamBuildResourceLocator, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 2 ? 0 : uint64_t(rng()) << 32 | rng();
      // Empty container and resource: the reference byte-swaps the characters it copies from guest strings.
      s.WideText(kWide, rng, 0);
      s.WideText(kBlockA + 0x900, rng, 0);
      ctx.r4.u64 = kWide;
      ctx.r5.u64 = kBlockA + 0x900;
      ctx.r6.u64 = kBlockB + 0x1000;
      ctx.r7.u64 = rng() % 64;
    }),
    CASE(XamBuildGamercardResourceLocator, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      s.WideText(kWide, rng, 0);  // see XamBuildResourceLocator
      ctx.r3.u64 = kWide;
      ctx.r4.u64 = kBlockB + 0x1000;
      ctx.r5.u64 = rng() % 64;
    }),
    CASE(XamBuildSharedSystemResourceLocator, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      s.WideText(kWide, rng, 0);  // see XamBuildResourceLocator
      ctx.r3.u64 = kWide;
      ctx.r4.u64 = kBlockB + 0x1000;
      ctx.r5.u64 = rng() % 64;
    }),
    CASE(XamBuildLegacySystemResourceLocator, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      s.WideText(kWide, rng, 0);  // see XamBuildResourceLocator
      ctx.r3.u64 = kWide;
      ctx.r4.u64 = kBlockB + 0x1000;
      ctx.r5.u64 = rng() % 64;
    }),
    CASE(XamBuildXamResourceLocator, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      s.WideText(kWide, rng, 0);  // see XamBuildResourceLocator
      ctx.r3.u64 = kWide;
      ctx.r4.u64 = kBlockB + 0x1000;
      ctx.r5.u64 = rng() % 64;
    }),
    CASE(XeKeysHmacSha, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 2 ? 0x19 : rng() % 0x40;
      ctx.r4.u64 = kBlockB + rng() % 0x100;
      ctx.r5.u64 = rng() % 0x200;
      ctx.r6.u64 = kBlockB + 0x800;
      ctx.r7.u64 = rng() % 80;
      ctx.r8.u64 = kBlockA + 0x1000;
      ctx.r9.u64 = rng() % 80;
      ctx.r10.u64 = kBlockB + 0x3000;
      s.Word(ctx.r1.u32 + 0x54, rng() % 24);
    }),
    CASE(XeKeysObscureKey, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x100;
      ctx.r4.u64 = rng() % 2 ? kBlockA + 0x100 : kBlockB + 0x2000;
    }),
    CASE(XeKeysAesCbcUsingKey, [](Scene&, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = kBlockA + 0x200;
      ctx.r4.u64 = kBlockB + 0x100;
      ctx.r5.u64 = 16 * (rng() % 9);
      ctx.r6.u64 = rng() % 2 ? kBlockB + 0x100 : kBlockB + 0x2000;
      ctx.r7.u64 = kBlockA + 0x3800;
      ctx.r8.u64 = rng() % 2;
    }),
    CASE(XeKeysHmacShaUsingKey, [](Scene& s, PPCContext& ctx, std::mt19937& rng) {
      ctx.r3.u64 = rng() % 8 ? kBlockA + 0x200 : 0;
      ctx.r4.u64 = kBlockB + rng() % 0x100;
      ctx.r5.u64 = rng() % 0x200;
      ctx.r6.u64 = kBlockB + 0x800;
      ctx.r7.u64 = rng() % 80;
      ctx.r8.u64 = kBlockA + 0x1000;
      ctx.r9.u64 = rng() % 80;
      ctx.r10.u64 = kBlockB + 0x3000;
      s.Word(ctx.r1.u32 + 0x54, rng() % 24);
    }),
};

struct Result {
  uint64_t r3;
  std::vector<uint8_t> a, b;
};

Result Run(const Case& c, Function f, uint32_t trial, std::vector<uint8_t>& image) {
  // The same seed for both runs: the same scene and registers.
  std::mt19937 rng(trial * 7919u + 17u);
  auto& memory = any360::test::GuestMemory::Get();
  uint8_t* base = memory.base();
  for (uint32_t i = 0; i < kBlockSize; i += 4) {
    const uint32_t v = rng();
    std::memcpy(base + kBlockA + i, &v, 4);
    const uint32_t w = rng();
    std::memcpy(base + kBlockB + i, &w, 4);
  }
  memory.Fill(kStack, kStackSize, 0);
  PPCContext ctx{};
  ctx.fpscr.InitHost();
  ctx.r1.u64 = kStack + kStackSize - 0x1000;
  ctx.r3.u64 = kBlockA;
  ctx.r4.u64 = kBlockB;
  for (PPCRegister* reg : {&ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10}) reg->u64 = rng() % 64;
  ctx.lr = 0x82000000;
  Scene scene{base};
  if (c.prepare) c.prepare(scene, ctx, rng);
  image.assign(base + kBlockA, base + kBlockA + kBlockSize);
  image.insert(image.end(), base + kBlockB, base + kBlockB + kBlockSize);
  f(ctx, base);
  Result r;
  r.r3 = ctx.r3.u64;
  r.a.assign(base + kBlockA, base + kBlockA + kBlockSize);
  r.b.assign(base + kBlockB, base + kBlockB + kBlockSize);
  return r;
}


// The USB camera with a host device chosen: a fake device the test feeds frames to, the calls made through the ABI as
// Burnout Paradise's camera library makes them, every completion routine recorded by the dispatcher.
namespace camera {

using any360::sys::Guest;
using any360::sys::HostFrame;
using any360::sys::PixelFormat;

constexpr uint32_t kHeap = 0x50000000, kHeapSize = 0x400000, kHandle = 0x40020000, kValue = 0x40020010,
                   kSubtype = 0x40020020, kFrame = 0x40030000, kFrameArea = 0x8000, kRoutine = 0x82001000;

struct FakeDevice : any360::sys::CameraDevice {
  uint32_t width = 0, height = 0, fps = 0, starts = 0, stops = 0;
  bool Start(uint32_t w, uint32_t h, uint32_t f, any360::sys::CameraSink*) override {
    width = w, height = h, fps = f, ++starts;
    return true;
  }
  void Stop() override { ++stops; }
};

struct Done {
  uint32_t routine, context, result, bytes;
};
std::mutex g_mutex;
std::condition_variable g_done;
std::vector<Done> g_completions;

uint64_t Record(uint32_t address, uint32_t, uint32_t, const uint64_t* args, uint32_t count, void*) {
  std::lock_guard lock(g_mutex);
  g_completions.push_back({address, count > 0 ? uint32_t(args[0]) : 0, count > 1 ? uint32_t(args[1]) : 0,
                           count > 2 ? uint32_t(args[2]) : 0});
  g_done.notify_all();
  return 0;
}

bool WaitCompletions(size_t n) {
  std::unique_lock lock(g_mutex);
  return g_done.wait_for(lock, std::chrono::seconds(5), [&] { return g_completions.size() >= n; });
}

uint64_t Call(uint8_t* base, const char* name, std::initializer_list<uint64_t> args, uint32_t stack_argument = 0) {
  PPCContext ctx{};
  ctx.fpscr.InitHost();
  ctx.r1.u64 = kStack + kStackSize - 0x1000;
  Guest{base}.Store32(ctx.r1.u32 + 0x54, stack_argument);
  PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  size_t i = 0;
  for (const uint64_t a : args) regs[i++]->u64 = a;
  ctx.lr = 0x82000000;
  Native(name)(ctx, base);
  return ctx.r3.u64;
}

void StoreSubtype(Guest g, const char* fourcc) {
  static const uint8_t kTail[12] = {0x00, 0x00, 0x00, 0x10, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
  for (int i = 0; i < 4; ++i) g.Store8(kSubtype + i, uint8_t(fourcc[3 - i]));
  std::memcpy(g.host(kSubtype + 4), kTail, sizeof(kTail));
}

// A YUY2 128 x 96 source scaled to NV12 64 x 48: every luma the source's, every chroma pair its U and V.
int ConvertYuy2ToNv12() {
  int failures = 0;
  std::vector<uint8_t> src(128 * 96 * 2);
  for (size_t i = 0; i < src.size(); i += 4) src[i] = 200, src[i + 1] = 60, src[i + 2] = 200, src[i + 3] = 180;
  std::vector<uint8_t> out(any360::sys::FrameBytes(PixelFormat::kNv12, 64, 48) + 4, 0xEE);
  any360::sys::ConvertFrame({PixelFormat::kYuy2, 128, 96, 256, src.data(), src.size()}, PixelFormat::kNv12, 64, 48,
                            out.data());
  for (size_t i = 0; i < out.size(); ++i) {
    const uint8_t want = i < 64 * 48 ? 200 : i < 64 * 48 * 3 / 2 ? ((i - 64 * 48) % 2 ? 180 : 60) : 0xEE;
    if (out[i] != want) {
      std::printf("camera convert: byte %zu is %u, not %u\n", i, out[i], want);
      ++failures;
      break;
    }
  }
  return failures;
}

int Scenario() {
  int failures = 0;
#define CAMERA_CHECK(cond)                                                    \
  do {                                                                        \
    if (!(cond)) {                                                            \
      std::printf("camera scenario: line %d: %s\n", __LINE__, #cond);        \
      ++failures;                                                             \
    }                                                                         \
  } while (0)
  auto& memory = any360::test::GuestMemory::Get();
  uint8_t* base = memory.base();
  const Guest g{base};
  memory.Fill(kHeap, kHeapSize, 0);
  memory.Fill(kHandle, 0x100, 0);
  memory.Fill(kFrame, kFrameArea, 0xEE);
  any360::sys::Objects().SetKernelHeap(kHeap, kHeapSize);
  any360::sys::Objects().SetGuest(g);
  any360::sys::Objects().Reset();
  any360::sys::Threads().SetDispatcher(&Record, nullptr);
  FakeDevice device;
  auto& cam = any360::sys::Usbcam();
  cam.SetDevice(&device);
  std::vector<std::string> lines;
  cam.SetLog([&](const std::string& line) { lines.push_back(line); });
  const auto logged = [&](const char* text) {
    return std::count_if(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; });
  };

  CAMERA_CHECK(Call(base, "XUsbcamGetState", {}) == 2);
  CAMERA_CHECK(Call(base, "XUsbcamCreate", {kFrame, 0x4B000, kHandle}) == 0);
  CAMERA_CHECK(g.Load32(kHandle) == any360::sys::kUsbcamHandle);
  const uint32_t handle = g.Load32(kHandle);
  CAMERA_CHECK(Call(base, "XUsbcamSetCaptureMode", {handle, 4, kSubtype, 64, 48, 333333, 0, kRoutine}, 0x1111) == 50);

  // A UVC control: (unit 2, selector 5) of one byte, through a completion routine and without one.
  g.Store8(kValue, 1);
  CAMERA_CHECK(Call(base, "XUsbcamSetConfig", {handle, 2, 5, kValue, 1, kRoutine, 0x2222}) == 997);
  CAMERA_CHECK(WaitCompletions(1));
  g.Store16(kValue, 0x1234);
  CAMERA_CHECK(Call(base, "XUsbcamSetConfig", {handle, 2, 2, kValue, 2, 0, 0}) == 0);
  CAMERA_CHECK(Call(base, "XUsbcamSetConfig", {handle, 2, 2, kValue, 3, 0, 0}) == 87);
  CAMERA_CHECK(Call(base, "XUsbcamSetConfig", {handle + 1, 2, 2, kValue, 2, 0, 0}) == 6);
  CAMERA_CHECK(cam.Config(2, 5) == 1 && cam.Config(2, 2) == 0x1234 && cam.Config(1, 4) == 0);

  // NV12 at 64 x 48, 30 frames a second (an interval of 333333 x 100 ns), the context the ninth argument.
  StoreSubtype(g, "NV12");
  CAMERA_CHECK(Call(base, "XUsbcamReadFrame", {handle, kFrame, 0x1000, kRoutine, 0x3333}) == 21);
  CAMERA_CHECK(Call(base, "XUsbcamSetCaptureMode", {handle, 4, kSubtype, 64, 48, 333333, 0, kRoutine}, 0x4444) == 997);
  CAMERA_CHECK(WaitCompletions(2));
  CAMERA_CHECK(device.width == 64 && device.height == 48 && device.fps == 30 && device.starts == 1);
  // The pitch argument as the XDK's camera library passes it: 2 x width, the buffer width x height x 2 bytes.
  CAMERA_CHECK(Call(base, "XUsbcamReadFrame", {handle, kFrame, 2 * 64 - 1, kRoutine, 0x5555}) == 122);
  memory.Fill(kFrame, 64 * 48 * 2, 0xCD);
  CAMERA_CHECK(Call(base, "XUsbcamReadFrame", {handle, kFrame, 2 * 64, kRoutine, 0x5555}) == 997);
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  {
    std::lock_guard lock(g_mutex);
    CAMERA_CHECK(g_completions.size() == 2);  // no frame yet: the read waits
  }
  // A red 128 x 96 BGRA frame: Y 82, U 90, V 240 (BT.601, limited range) everywhere, read as YUY2 rows whatever the
  // subtype: the XDK camera library's buffers are 2 bytes a pixel at its pitch.
  std::vector<uint8_t> red(128 * 96 * 4);
  for (size_t i = 0; i < red.size(); i += 4) red[i] = 0, red[i + 1] = 0, red[i + 2] = 255, red[i + 3] = 255;
  cam.Frame({PixelFormat::kBgra, 128, 96, 128 * 4, red.data(), red.size()});
  CAMERA_CHECK(WaitCompletions(3));
  bool bytes_ok = true;
  for (uint32_t i = 0; i < kFrameArea; ++i) {
    static const uint8_t kYuy2Red[4] = {82, 90, 82, 240};  // Y0 U Y1 V
    const uint8_t want = i < 64 * 48 * 2 ? kYuy2Red[i % 4] : 0xEE;
    bytes_ok = bytes_ok && base[kFrame + i] == want;
  }
  CAMERA_CHECK(bytes_ok);

  CAMERA_CHECK(logged("(none) 64x48, interval 333333: subtype not supported") == 1);
  CAMERA_CHECK(logged("(NV12) 64x48, interval 333333: capturing") == 1);
  CAMERA_CHECK(logged("control unit 2 selector 5 = 1") == 1);
  CAMERA_CHECK(logged("a frame read answered 21") == 1 && logged("a frame read answered 122 (pitch 127 bytes, width 64)") == 1);
  CAMERA_CHECK(logged("camera: 1 frame reads completed, 2 refused") == 1);
  CAMERA_CHECK(logged("first frame BGRA 128x96, stride 512, mean luma 82 as YUY2 rows") == 1);
  CAMERA_CHECK(Call(base, "XUsbcamSnapshot", {handle}) == 0xC000009D && Call(base, "XUsbcamSnapshot", {handle}) == 0xC000009D);
  CAMERA_CHECK(logged("XUsbcamSnapshot is not implemented") == 1);

  // YUY2 at the source's own size, read at a pitch of 80 bytes: each 64-byte row unchanged at its pitch, the 16
  // bytes after it untouched.
  StoreSubtype(g, "YUY2");
  CAMERA_CHECK(Call(base, "XUsbcamSetCaptureMode", {handle, 4, kSubtype, 32, 8, 0, 0, 0}, 0) == 0);
  CAMERA_CHECK(device.width == 32 && device.height == 8 && device.starts == 2 && device.stops == 1);
  std::vector<uint8_t> yuy2(32 * 8 * 2);
  for (size_t i = 0; i < yuy2.size(); ++i) yuy2[i] = uint8_t(i * 7 + 3);
  memory.Fill(kFrame, kFrameArea, 0xEE);
  CAMERA_CHECK(Call(base, "XUsbcamReadFrame", {handle, kFrame, 80, kRoutine, 0x6666}) == 997);
  cam.Frame({PixelFormat::kYuy2, 32, 8, 64, yuy2.data(), yuy2.size()});
  CAMERA_CHECK(WaitCompletions(4));
  bool rows_ok = true;
  for (uint32_t y = 0; y < 8; ++y) {
    rows_ok = rows_ok && std::memcmp(base + kFrame + y * 80, yuy2.data() + y * 64, 64) == 0;
    for (uint32_t i = 64; i < 80; ++i) rows_ok = rows_ok && base[kFrame + y * 80 + i] == 0xEE;
  }
  CAMERA_CHECK(rows_ok && base[kFrame + 8 * 80] == 0xEE);
  {
    std::lock_guard lock(g_mutex);
    CAMERA_CHECK(g_completions.back().bytes == 32 * 8 * 2);
  }

  // Destroy with a read pending: the read completes, aborted, before Destroy returns.
  CAMERA_CHECK(Call(base, "XUsbcamReadFrame", {handle, kFrame, uint32_t(yuy2.size()), kRoutine, 0x7777}) == 997);
  CAMERA_CHECK(Call(base, "XUsbcamDestroy", {handle}) == 0);
  {
    std::lock_guard lock(g_mutex);
    CAMERA_CHECK(g_completions.size() == 5);
  }
  CAMERA_CHECK(Call(base, "XUsbcamReadFrame", {handle, kFrame, uint32_t(yuy2.size()), kRoutine, 0x8888}) == 6);
  CAMERA_CHECK(device.stops == 2);

  const Done want[] = {{kRoutine, 0x2222, 0, 0}, {kRoutine, 0x4444, 0, 0}, {kRoutine, 0x5555, 0, 64 * 48 * 2},
                       {kRoutine, 0x6666, 0, uint32_t(yuy2.size())}, {kRoutine, 0x7777, 995, 0}};
  for (size_t i = 0; i < std::size(want) && i < g_completions.size(); ++i) {
    const Done& d = g_completions[i];
    if (d.routine != want[i].routine || d.context != want[i].context || d.result != want[i].result ||
        d.bytes != want[i].bytes) {
      std::printf("camera scenario: completion %zu: (%#x, %#x, %u, %u)\n", i, d.routine, d.context, d.result, d.bytes);
      ++failures;
    }
  }

  CAMERA_CHECK(logged("first frame YUY2 32x8, stride 64") == 1);
  cam.SetLog(nullptr);

  // No camera again: today's answers.
  cam.SetDevice(nullptr);
  any360::sys::Threads().SetDispatcher(nullptr, nullptr);
  CAMERA_CHECK(Call(base, "XUsbcamGetState", {}) == 0);
  CAMERA_CHECK(Call(base, "XUsbcamReadFrame", {handle, kFrame, 0x1000, kRoutine, 0}) == 0xC000009D);
#undef CAMERA_CHECK
  std::printf("camera scenario: %s\n", failures ? "failing" : "fake device equal to the model");
  return failures;
}

}  // namespace camera
}  // namespace

int main(int argc, char** argv) {
  int trials = 64;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--trials") && i + 1 < argc) trials = std::atoi(argv[++i]);
  }
  // The reference answers the XNet conversions as a console with no network: Any360's network off is that console.
  any360::sys::Net().SetMode(any360::sys::Network::Mode::kOff);
  int failures = 0;
  for (const Case& c : kCases) {
    bool ok = true;
    for (int trial = 0; trial < trials && ok; ++trial) {
      std::vector<uint8_t> image_native, image_reference;
      const Result native = Run(c, c.native, uint32_t(trial), image_native);
      const Result reference = Run(c, c.reference, uint32_t(trial), image_reference);
      if (native.r3 != reference.r3) {
        std::printf("%s: trial %d: r3 native %#llx, reference %#llx\n", c.name, trial, (unsigned long long)native.r3,
                    (unsigned long long)reference.r3);
        ok = false;
      }
      for (uint32_t i = 0; i < kBlockSize && ok; ++i) {
        if (native.a[i] != reference.a[i]) {
          std::printf("%s: trial %d: byte %08X native %02X, reference %02X\n", c.name, trial, kBlockA + i, native.a[i], reference.a[i]);
          ok = false;
        } else if (native.b[i] != reference.b[i]) {
          std::printf("%s: trial %d: byte %08X native %02X, reference %02X\n", c.name, trial, kBlockB + i, native.b[i], reference.b[i]);
          ok = false;
        }
        if (!ok) {
          // The bytes around the difference, printable ones as they are.
          const std::vector<uint8_t>& n = native.a[i] != reference.a[i] ? native.a : native.b;
          const std::vector<uint8_t>& r = native.a[i] != reference.a[i] ? reference.a : reference.b;
          auto show = [&](const std::vector<uint8_t>& block) {
            std::string out;
            for (uint32_t k = i > 32 ? i - 32 : 0; k < std::min<uint32_t>(i + 32, kBlockSize); ++k) {
              out += block[k] >= 32 && block[k] < 127 ? char(block[k]) : '.';
            }
            return out;
          };
          std::printf("  native    \"%s\"\n  reference \"%s\"\n", show(n).c_str(), show(r).c_str());
        }
      }
      if (!ok && std::strstr(c.name, "printf")) {
        // The format and both outputs of the failing trial, from the images (wide text shown by its low bytes).
        const bool wide = std::strchr(c.name, 'w') != nullptr;
        auto text = [&](const std::vector<uint8_t>& block, uint32_t offset) {
          std::string out;
          for (uint32_t k = offset + (wide ? 1 : 0); k < block.size() && out.size() < 160; k += wide ? 2 : 1) {
            if (!block[k]) break;
            out += block[k] >= 32 && block[k] < 127 ? char(block[k]) : '.';
          }
          return out;
        };
        std::printf("  format    \"%s\"\n  native    \"%s\"\n  reference \"%s\"\n", text(image_reference, kBlockSize + kFormat - kBlockB).c_str(),
                    text(native.a, kOut - kBlockA).c_str(), text(reference.a, kOut - kBlockA).c_str());
      }
    }
    if (ok) std::printf("%s: %d trials equal\n", c.name, trials);
    else ++failures;
    std::fflush(stdout);  // a case that crashes leaves the ones before it on screen
  }
  failures += camera::Scenario() ? 1 : 0;
  failures += camera::ConvertYuy2ToNv12() ? 1 : 0;
  std::printf("sys_io_tests: %zu system calls, %d failing\n", sizeof(kCases) / sizeof(kCases[0]), failures);
  return failures ? 1 : 0;
}
