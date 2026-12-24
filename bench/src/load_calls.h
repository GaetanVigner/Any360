// The load scene's title code: the system calls the titles make while they load and the city never makes (the console
// configuration and video mode, the signed-in user and profile, XMsg and notifications, a save through XamContent,
// file and folder queries), made at load in rounds and each answer checked against what Any360 must return. Each
// group is timed as a batch under one clock pair; nothing runs a frame.
#pragma once

#include <cstdint>
#include <functional>
#include <initializer_list>
#include <string>

#include "any360/sys/guest.h"

namespace any360::bench {

class LoadCalls {
 public:
  enum Import : uint32_t {
    kExGetXConfigSetting, kXGetGameRegion, kXGetLanguage, kXamGetSystemVersion, kXexGetModuleHandle, kXGetVideoMode,
    kVdQueryVideoMode, kVdQueryVideoFlags, kVdGetCurrentDisplayInformation, kVdGetCurrentDisplayGamma,
    kXamUserGetSigninState, kXamUserGetXUID, kXamUserGetName, kXamUserCheckPrivilege, kXamUserGetSigninInfo,
    kXamUserReadProfileSettings, kXMsgInProcessCall, kXMsgStartIORequest, kXMsgStartIORequestEx, kXMsgCancelIORequest,
    kXamNotifyCreateListener, kXNotifyGetNext, kNtClose, kXamContentGetDeviceState, kXamContentCreateEx, kXamContentClose,
    kXamContentCreateEnumerator, kXamEnumerate, kXamContentDelete, kNtCreateFile, kNtWriteFile, kNtOpenFile,
    kNtQueryInformationFile, kNtQueryVolumeInformationFile, kNtQueryDirectoryFile, kNtFlushBuffersFile, kImportCount
  };
  static const char* const kImportNames[kImportCount];
  using Call = std::function<uint32_t(Import, std::initializer_list<uint32_t>, std::initializer_list<uint32_t>)>;

  enum Group : uint32_t { kConfig, kVideo, kUser, kMessages, kContent, kFiles, kGroupCount };
  static const char* const kGroupNames[kGroupCount];
  struct Stats {
    uint64_t calls[kGroupCount] = {}, ns[kGroupCount] = {}, bytes[kGroupCount] = {}, allocations[kGroupCount] = {};
    uint64_t rounds = 0, checks = 0, wrong = 0;
    std::string first_wrong;  // the first check that failed, with the round, then the other checks that failed
  };

  static constexpr uint32_t kRounds = 16;
  // The host's side, before the title starts: the folder the files group reads, under `cache` (mounted as cache:).
  static constexpr const char* kFolder = "load_dir";
  static constexpr uint32_t kProbeBytes = 4096;

  // kRounds rounds of every group; `scratch`: 64 KB of guest memory the title gives.
  void Run(sys::Guest g, const Call& call, uint32_t scratch);

  const Stats& stats() const { return stats_; }

 private:
  void Check(bool ok, const char* what);
  uint32_t Path(sys::Guest g, uint32_t string);

  uint32_t s_ = 0, round_ = 0;
  Stats stats_;
};

}  // namespace any360::bench
