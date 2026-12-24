// The report of a guest access violation no handler took (the runtime's memory callbacks declined it): where the host
// was, which guest function the dispatcher entered last on that thread with its registers, and which any360::sys
// thread it is (start routine, context, creator). Only the first fault of the process is reported: on Linux the
// runtime returns from such a fault, the instruction faults again, and the log fills in seconds.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace any360::host::diagnostics {

struct GuestFault {
  bool write = false;
  uint32_t address = 0;
  uintptr_t host_pc = 0;
  std::string host_where;  // "module+0xoffset [symbol]", HostWhere(host_pc)
  uint32_t entry = 0;      // the guest function the dispatcher entered last on the thread, 0 outside a dispatch
  bool registers = false;  // the dispatch's registers below are known
  std::array<uint64_t, 32> gpr{};
  uint32_t lr = 0, ctr = 0;
  std::string thread;  // the scheduler's description of the thread
  std::string outcome;  // what happens next (the process ends, the crash handlers take it)
};

// The report's lines, in order.
std::vector<std::string> GuestFaultLines(const GuestFault& fault);

// "module+0xoffset", with the nearest exported symbol when the host has one; the address alone when no module holds it.
std::string HostWhere(uintptr_t address);

// True for the first caller of the process only (any thread).
bool TakeFirstGuestFault();

// Lines another part of the host adds to the report: what it last saw of guest memory a fault may be about. Called on
// the faulting thread, inside the fault: it must not wait for a lock.
using GuestFaultNotes = std::vector<std::string> (*)();
void SetGuestFaultNotes(GuestFaultNotes notes);
GuestFaultNotes CurrentGuestFaultNotes();

}  // namespace any360::host::diagnostics
