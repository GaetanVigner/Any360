// The machine state register a guest thread's context holds.
#pragma once

#include <cstdint>

namespace any360::xdk {

// EE clear in `msr` for the life of the object, as the console enters an interrupt; the value before is put back.
class InterruptsOff {
 public:
  explicit InterruptsOff(uint32_t& msr) : msr_(msr), before_(msr) { msr_ &= ~0x8000u; }
  ~InterruptsOff() { msr_ = before_; }
  InterruptsOff(const InterruptsOff&) = delete;
  InterruptsOff& operator=(const InterruptsOff&) = delete;

 private:
  uint32_t& msr_;
  const uint32_t before_;
};

}  // namespace any360::xdk
