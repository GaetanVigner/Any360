#include "any360/host/guest_fault.h"

#include <atomic>
#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace any360::host::diagnostics {

namespace {
std::atomic<bool> g_first_taken{false};
}

bool TakeFirstGuestFault() { return !g_first_taken.exchange(true, std::memory_order_acq_rel); }

namespace {
std::atomic<GuestFaultNotes> g_notes{nullptr};
}
void SetGuestFaultNotes(GuestFaultNotes notes) { g_notes.store(notes, std::memory_order_release); }
GuestFaultNotes CurrentGuestFaultNotes() { return g_notes.load(std::memory_order_acquire); }

std::string HostWhere(uintptr_t address) {
  char text[600];
#if defined(_WIN32)
  HMODULE module = nullptr;
  char name[MAX_PATH] = "";
  if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCSTR>(address), &module) ||
      !module || !GetModuleFileNameA(module, name, sizeof name)) {
    std::snprintf(text, sizeof text, "%016llX", static_cast<unsigned long long>(address));
    return text;
  }
  const char* base = std::strrchr(name, '\\');
  std::snprintf(text, sizeof text, "%s+0x%llX", base ? base + 1 : name,
                static_cast<unsigned long long>(address - reinterpret_cast<uintptr_t>(module)));
#else
  Dl_info info{};
  if (!dladdr(reinterpret_cast<void*>(address), &info) || !info.dli_fname) {
    std::snprintf(text, sizeof text, "%016llX", static_cast<unsigned long long>(address));
    return text;
  }
  const char* base = std::strrchr(info.dli_fname, '/');
  const int length = std::snprintf(text, sizeof text, "%s+0x%llX", base ? base + 1 : info.dli_fname,
                                   static_cast<unsigned long long>(address - reinterpret_cast<uintptr_t>(info.dli_fbase)));
  if (info.dli_sname && length > 0 && size_t(length) < sizeof text) {
    std::snprintf(text + length, sizeof text - length, " [%s+0x%llX]", info.dli_sname,
                  static_cast<unsigned long long>(address - reinterpret_cast<uintptr_t>(info.dli_saddr)));
  }
#endif
  return text;
}

std::vector<std::string> GuestFaultLines(const GuestFault& fault) {
  std::vector<std::string> lines;
  char line[512];
  std::snprintf(line, sizeof line, "Any360 guest fault: %s of guest %08X at host %s, on %s", fault.write ? "write" : "read",
                fault.address, fault.host_where.c_str(), fault.thread.c_str());
  lines.emplace_back(line);
  if (!fault.registers) {
    lines.emplace_back("Any360 guest fault: outside any guest function the any360::sys dispatcher entered: registers unknown");
  } else {
    char entry[48] = "a runtime thread's guest code";
    if (fault.entry) std::snprintf(entry, sizeof entry, "guest code entered at %08X", fault.entry);
    std::snprintf(line, sizeof line, "Any360 guest fault: in %s: lr %08X ctr %08X r1 %08X r2 %08X r13 %08X", entry, fault.lr,
                  fault.ctr, uint32_t(fault.gpr[1]), uint32_t(fault.gpr[2]), uint32_t(fault.gpr[13]));
    lines.emplace_back(line);
    for (int first : {0, 8, 16, 24}) {
      int at = std::snprintf(line, sizeof line, "Any360 guest fault: ");
      for (int r = first; r < first + 8; ++r) {
        at += std::snprintf(line + at, sizeof line - at, "%sr%d %08X", r == first ? "" : " ", r, uint32_t(fault.gpr[r]));
      }
      lines.emplace_back(line);
    }
  }
  if (!fault.outcome.empty()) lines.emplace_back("Any360 guest fault: " + fault.outcome);
  return lines;
}

}  // namespace any360::host::diagnostics
