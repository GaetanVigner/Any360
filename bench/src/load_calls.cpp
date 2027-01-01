#include "load_calls.h"

#include <chrono>
#include <cstring>
#include <string_view>

namespace any360::bench {

const char* const LoadCalls::kImportNames[kImportCount] = {
    "ExGetXConfigSetting", "XGetGameRegion", "XGetLanguage", "XamGetSystemVersion", "XexGetModuleHandle", "XGetVideoMode",
    "VdQueryVideoMode", "VdQueryVideoFlags", "VdGetCurrentDisplayInformation", "VdGetCurrentDisplayGamma",
    "XamUserGetSigninState", "XamUserGetXUID", "XamUserGetName", "XamUserCheckPrivilege", "XamUserGetSigninInfo",
    "XamUserReadProfileSettings", "XMsgInProcessCall", "XMsgStartIORequest", "XMsgStartIORequestEx", "XMsgCancelIORequest",
    "XamNotifyCreateListener", "XNotifyGetNext", "NtClose", "XamContentGetDeviceState", "XamContentCreateEx", "XamContentClose",
    "XamContentCreateEnumerator", "XamEnumerate", "XamContentDelete", "NtCreateFile", "NtWriteFile", "NtOpenFile",
    "NtQueryInformationFile", "NtQueryVolumeInformationFile", "NtQueryDirectoryFile", "NtFlushBuffersFile",
    "XNotifyBroadcast", "XamShowMessageBoxUI",
};

const char* const LoadCalls::kGroupNames[kGroupCount] = {
    "config, region, language, modules", "video mode and display", "user and profile", "XMsg and notifications",
    "a save through XamContent", "file and folder queries",
};

namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kBroadcast = 0x0A000001, kSystemUi = 0x9;

// The scratch block's layout.
enum : uint32_t {
  kOut = 0x000,       // words written by the calls
  kIosb = 0x0F0,      // an I/O status block
  kBuffer = 0x100,    // 0x200 bytes the calls fill
  kIds = 0x400,       // the profile setting ids
  kProfileSize = 0x410,
  kProfile = 0x500,   // the profile settings read
  kOverlapped = 0x600,
  kStrings = 0x700,   // the names
  kAnsi = 0x800, kAttributes = 0x810, kPattern = 0x820,
  kContentData = 0x900,  // XCONTENT_DATA, 0x134 bytes
  kItems = 0xB00,        // XamEnumerate's items
  kInfo = 0xD00,         // file and volume information
  kDirectory = 0xE00,    // a folder entry
  kWrite = 0x1000,       // the save's bytes
};
constexpr uint32_t kGenericRead = 0x80000000u, kGenericWrite = 0x40000000u, kSynchronize = 0x100000;
constexpr uint32_t kSynchronousNonDirectory = 0x60, kSynchronousDirectory = 0x21;
constexpr uint32_t kSave = 0, kProbe = 8, kDir = 40, kAbsent = 64, kSlot = 96, kGlob = 112, kXam = 128;
constexpr const char* kNames[] = {"save", "cache:\\load_dir\\load_probe.bin", "cache:\\load_dir",
                                  "cache:\\load_dir\\absent.bin", "save:\\slot.bin", "load_p*", "xam.xex"};
constexpr uint32_t kNameAt[] = {kSave, kProbe, kDir, kAbsent, kSlot, kGlob, kXam};

struct Timed {
  LoadCalls::Stats& s;
  LoadCalls::Group group;
  const uint32_t& made;
  uint32_t first = made;
  Clock::time_point start = Clock::now();
  ~Timed() {
    s.ns[group] += uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
    s.calls[group] += made - first;
  }
};

}  // namespace

void LoadCalls::Check(bool ok, const char* what) {
  ++stats_.checks;
  if (ok) return;
  if (!stats_.wrong++) stats_.first_wrong = std::string(what) + " (round " + std::to_string(round_) + ")";
  if (stats_.first_wrong.find(what) == std::string::npos && stats_.first_wrong.size() < 600) {
    stats_.first_wrong += "; " + std::string(what);
  }
}

uint32_t LoadCalls::Path(sys::Guest g, uint32_t string) {
  const uint16_t n = uint16_t(std::strlen(reinterpret_cast<const char*>(g.host(string))));
  g.Store16(s_ + kAnsi, n), g.Store16(s_ + kAnsi + 2, uint16_t(n + 1)), g.Store32(s_ + kAnsi + 4, string);
  g.Store32(s_ + kAttributes, 0), g.Store32(s_ + kAttributes + 4, s_ + kAnsi), g.Store32(s_ + kAttributes + 8, 0);
  return s_ + kAttributes;
}

void LoadCalls::Run(sys::Guest g, const Call& call, uint32_t scratch) {
  s_ = scratch;
  const uint32_t s = s_;
  std::memset(g.host(s), 0, 0x2000);
  for (uint32_t i = 0; i < 7; ++i) {
    std::memcpy(g.host(s + kStrings + kNameAt[i]), kNames[i], std::strlen(kNames[i]) + 1);
  }
  const auto name = [&](uint32_t at) { return s + kStrings + at; };
  const auto text = [&](uint32_t at, const char* want) {
    return std::strcmp(reinterpret_cast<const char*>(g.host(at)), want) == 0;
  };
  // The save: device 1 (the hard disk), a saved game (1), its display and file names.
  g.Store32(s + kContentData, 1), g.Store32(s + kContentData + 4, 1);
  for (uint32_t i = 0; const char c : std::string_view("Bench save")) g.Store16(s + kContentData + 8 + 2 * i++, uint16_t(c));
  std::memcpy(g.host(s + kContentData + 0x108), "bench_save", 11);
  for (uint32_t i = 0; i < 256; ++i) g.Store8(s + kWrite + i, uint8_t(i * 7 + 1));
  g.Store32(s + kIds, 0x10040003), g.Store32(s + kIds + 4, 0x10040012);
  g.Store16(s + kPattern, 7), g.Store16(s + kPattern + 2, 8), g.Store32(s + kPattern + 4, name(kGlob));

  uint32_t made = 0;
  const auto c = [&](Import i, std::initializer_list<uint32_t> args, std::initializer_list<uint32_t> stack = {}) {
    ++made;
    return call(i, args, stack);
  };
  const uint32_t out = s + kOut, buffer = s + kBuffer, iosb = s + kIosb;

  for (round_ = 0; round_ < kRounds; ++round_) {
    {
      Timed t{stats_, kConfig, made};
      Check(c(kExGetXConfigSetting, {3, 9, out, 4, out + 8}) == 0 && g.Load32(out) == 1 && g.Load16(out + 8) == 4,
            "ExGetXConfigSetting language");
      Check(c(kExGetXConfigSetting, {2, 2, out, 4, out + 8}) == 0 && g.Load32(out) == 0x1000, "ExGetXConfigSetting AV region");
      Check(c(kExGetXConfigSetting, {3, 0xE, out, 4, out + 8}) == 0 && g.Load8(out) == 103 && g.Load16(out + 8) == 1,
            "ExGetXConfigSetting country");
      Check(c(kExGetXConfigSetting, {3, 0xA, out, 4, out + 8}) == 0 && g.Load32(out) == 0x40000, "ExGetXConfigSetting video flags");
      Check(c(kExGetXConfigSetting, {9, 1, out, 4, out + 8}) == 0xC00000EFu && g.Load16(out + 8) == 0,
            "ExGetXConfigSetting unknown category");
      Check(c(kXGetGameRegion, {}) == 0xFFFF, "XGetGameRegion");
      Check(c(kXGetLanguage, {}) == 1, "XGetLanguage");
      Check(c(kXamGetSystemVersion, {}) == 0, "XamGetSystemVersion");
      Check(c(kXexGetModuleHandle, {name(kXam), out + 16}) == 0 && g.Load32(out + 16) != 0, "XexGetModuleHandle xam.xex");
    }
    {
      Timed t{stats_, kVideo, made};
      c(kXGetVideoMode, {buffer});
      Check(g.Load32(buffer) == 1280 && g.Load32(buffer + 4) == 720 && g.Load32(buffer + 12) == 1 && g.Load32(buffer + 16) == 1 &&
                g.Load32(buffer + 20) == 0x42700000u,
            "XGetVideoMode 1280x720 widescreen HD 60 Hz");
      c(kVdQueryVideoMode, {buffer + 0x40});
      Check(std::memcmp(g.host(buffer), g.host(buffer + 0x40), 48) == 0, "VdQueryVideoMode as XGetVideoMode");
      Check(c(kVdQueryVideoFlags, {}) == 3, "VdQueryVideoFlags");
      c(kVdGetCurrentDisplayInformation, {buffer + 0x80});
      Check(g.Load16(buffer + 0x80) == 1280 && g.Load16(buffer + 0x82) == 720 && g.Load32(buffer + 0x80 + 0x4C) == 0x42700000u,
            "VdGetCurrentDisplayInformation");
      c(kVdGetCurrentDisplayGamma, {out, out + 4});
      Check(g.Load32(out) == 2 && g.Load32(out + 4) == 0x400E38E4u, "VdGetCurrentDisplayGamma");
    }
    {
      Timed t{stats_, kUser, made};
      Check(c(kXamUserGetSigninState, {0}) == 1 && c(kXamUserGetSigninState, {1}) == 0, "XamUserGetSigninState");
      Check(c(kXamUserGetXUID, {0, 1, out}) == 0 && g.Load64(out) == 0xE000000000000001ull, "XamUserGetXUID");
      Check(c(kXamUserGetXUID, {1, 1, out}) == 0x525, "XamUserGetXUID of a user not signed in");
      Check(c(kXamUserGetName, {0, buffer, 16}) == 0 && text(buffer, "Player"), "XamUserGetName");
      Check(c(kXamUserCheckPrivilege, {0, 0xFC, out}) == 0 && g.Load32(out) == 1, "XamUserCheckPrivilege");
      Check(c(kXamUserGetSigninInfo, {0, 0, buffer}) == 0 && g.Load64(buffer) == 0xE000000000000001ull &&
                g.Load32(buffer + 12) == 1 && text(buffer + 24, "Player"),
            "XamUserGetSigninInfo");
      g.Store32(s + kProfileSize, 0);
      Check(c(kXamUserReadProfileSettings, {0, 0, 0, 0, 2, s + kIds, s + kProfileSize, 0}, {0}) == 0x7A &&
                g.Load32(s + kProfileSize) == 88,
            "XamUserReadProfileSettings size");
      Check(c(kXamUserReadProfileSettings, {0, 0, 0, 0, 2, s + kIds, s + kProfileSize, s + kProfile}, {0}) == 0 &&
                g.Load32(s + kProfile) == 2 && g.Load32(s + kProfile + 8 + 16) == 0x10040003 &&
                g.Load32(s + kProfile + 8 + 32) == 3 && g.Load32(s + kProfile + 48 + 32) == 1,
            "XamUserReadProfileSettings defaults");
    }
    {
      Timed t{stats_, kMessages, made};
      Check(c(kXMsgInProcessCall, {0xFE, 0x0002000E, out, 0}) == 0, "XMsgInProcessCall");
      Check(c(kXMsgStartIORequest, {0xFE, 0x0002000E, 0, out, 4}) == 0, "XMsgStartIORequest");
      std::memset(g.host(s + kOverlapped), 0xFF, 0x1C), g.Store32(s + kOverlapped + 0xC, 0);
      Check(c(kXMsgStartIORequest, {0xFE, 0x0002000E, s + kOverlapped, out, 4}) == 0x3E5 && g.Load32(s + kOverlapped) == 0 &&
                g.Load32(s + kOverlapped + 0x18) == 0,
            "XMsgStartIORequest through an overlapped");
      Check(c(kXMsgStartIORequestEx, {0xFE, 0x0002000E, s + kOverlapped, out, 4, 0}) == 0x3E5, "XMsgStartIORequestEx");
      Check(c(kXMsgCancelIORequest, {s + kOverlapped, 1}) == 0, "XMsgCancelIORequest");
      const uint32_t listener = c(kXamNotifyCreateListener, {0x21, 1});
      Check(listener != 0, "XamNotifyCreateListener");
      Check(c(kXNotifyGetNext, {listener, 0, out, out + 4}) == 1 && g.Load32(out) == 0xA && g.Load32(out + 4) == 1,
            "XNotifyGetNext: the sign-in change");
      Check(c(kXNotifyGetNext, {listener, 0, out, out + 4}) == 0, "XNotifyGetNext: then none");
      c(kXNotifyBroadcast, {kBroadcast, round_});
      Check(c(kXNotifyGetNext, {listener, kBroadcast, out, out + 4}) == 1 && g.Load32(out + 4) == round_,
            "XNotifyBroadcast reaches the listener");
      if (round_ + 1 == kRounds) {
        g.Store32(out + 24, 1);
        Check(c(kXamShowMessageBoxUI, {0, 0, 0, 1, 0, 0, 0, out + 24}, {0}) == 0 && g.Load32(out + 24) == 0,
              "XamShowMessageBoxUI");
        Check(c(kXNotifyGetNext, {listener, kSystemUi, out, out + 4}) == 1 && g.Load32(out + 4) == 1,
              "XamShowMessageBoxUI: the system UI notification");
      }
      Check(c(kNtClose, {listener}) == 0, "NtClose the listener");
    }
    {
      Timed t{stats_, kContent, made};
      Check(c(kXamContentGetDeviceState, {1, 0}) == 0, "XamContentGetDeviceState");
      Check(c(kXamContentCreateEx, {0, name(kSave), s + kContentData, 2, out, out + 4, 0, 0}, {0}) == 0 && g.Load32(out) == 1,
            "XamContentCreateEx creates the save");
      Check(c(kNtCreateFile, {out + 8, kGenericWrite | kSynchronize, Path(g, name(kSlot)), iosb, 0, 0x80, 0, 5},
              {kSynchronousNonDirectory}) == 0,
            "NtCreateFile in the save");
      const uint32_t file = g.Load32(out + 8);
      Check(c(kNtWriteFile, {file, 0, 0, 0, iosb, s + kWrite, 256, 0}) == 0 && g.Load32(iosb + 4) == 256, "NtWriteFile in the save");
      Check(c(kNtClose, {file}) == 0, "NtClose the save's file");
      Check(c(kXamContentClose, {name(kSave), 0}) == 0, "XamContentClose");
      Check(c(kXamContentCreateEnumerator, {0, 1, 1, 0, 1, out + 12, out + 16}) == 0 && g.Load32(out + 12) == 0x134,
            "XamContentCreateEnumerator");
      const uint32_t enumerator = g.Load32(out + 16);
      Check(c(kXamEnumerate, {enumerator, 0, s + kItems, 0x134, out + 20, 0}) == 0 && g.Load32(out + 20) == 1 &&
                text(s + kItems + 0x108, "bench_save") && g.Load16(s + kItems + 8) == 'B',
            "XamEnumerate: the save");
      Check(c(kXamEnumerate, {enumerator, 0, s + kItems, 0x134, out + 20, 0}) == 0x12, "XamEnumerate: then none");
      Check(c(kNtClose, {enumerator}) == 0, "NtClose the enumerator");
      Check(c(kXamContentDelete, {0, s + kContentData, 0}) == 0, "XamContentDelete");
    }
    {
      Timed t{stats_, kFiles, made};
      Check(c(kNtOpenFile, {out, kGenericRead | kSynchronize, Path(g, name(kProbe)), iosb, kSynchronousNonDirectory}) == 0 &&
                g.Load32(iosb + 4) == 1,
            "NtOpenFile");
      const uint32_t file = g.Load32(out);
      Check(c(kNtQueryInformationFile, {file, iosb, s + kInfo, 24, 5}) == 0 && g.Load64(s + kInfo + 8) == kProbeBytes &&
                g.Load32(s + kInfo + 16) == 1,
            "NtQueryInformationFile standard");
      Check(c(kNtQueryInformationFile, {file, iosb, s + kInfo, 56, 34}) == 0 && g.Load64(s + kInfo + 40) == kProbeBytes,
            "NtQueryInformationFile network open");
      Check(c(kNtQueryInformationFile, {file, iosb, s + kInfo, 56, 99}) == 0xC0000003u, "NtQueryInformationFile unknown class");
      Check(c(kNtQueryVolumeInformationFile, {file, iosb, s + kInfo, 64, 5}) == 0 && g.Load32(s + kInfo + 4) == 255 &&
                g.Load32(s + kInfo + 8) == 4 && std::memcmp(g.host(s + kInfo + 12), "FATX", 4) == 0,
            "NtQueryVolumeInformationFile attribute");
      Check(c(kNtQueryVolumeInformationFile, {file, iosb, s + kInfo, 8, 4}) == 0 && g.Load32(s + kInfo) == 7,
            "NtQueryVolumeInformationFile device");
      Check(c(kNtFlushBuffersFile, {file, iosb}) == 0, "NtFlushBuffersFile");
      Check(c(kNtClose, {file}) == 0, "NtClose the file");
      Check(c(kNtOpenFile, {out, kGenericRead | kSynchronize, Path(g, name(kDir)), iosb, kSynchronousDirectory}) == 0,
            "NtOpenFile the folder");
      const uint32_t folder = g.Load32(out);
      Check(c(kNtQueryDirectoryFile, {folder, 0, 0, 0, iosb, s + kDirectory, 0x200, s + kPattern}, {1}) == 0 &&
                g.Load32(s + kDirectory + 0x3C) == 14 && std::memcmp(g.host(s + kDirectory + 0x40), "load_probe.bin", 14) == 0 &&
                g.Load64(s + kDirectory + 0x28) == kProbeBytes,
            "NtQueryDirectoryFile: the file");
      Check(c(kNtQueryDirectoryFile, {folder, 0, 0, 0, iosb, s + kDirectory, 0x200, 0}, {0}) == 0x80000006u,
            "NtQueryDirectoryFile: then none");
      Check(c(kNtClose, {folder}) == 0, "NtClose the folder");
      Check(c(kNtOpenFile, {out, kGenericRead | kSynchronize, Path(g, name(kAbsent)), iosb, kSynchronousNonDirectory}) ==
                0xC0000034u,
            "NtOpenFile a missing file");
    }
    ++stats_.rounds;
  }
}

}  // namespace any360::bench
