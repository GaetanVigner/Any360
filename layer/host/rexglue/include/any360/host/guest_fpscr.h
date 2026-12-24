#pragma once
// The guest's FPSCR bits (rounding and flush-to-zero) in the host's control register: which they are, and putting them
// back with the host's other bits kept, by FPSCRRegister::restoreGuestBits where the runtime has it, by the same
// masking where it does not (ReXGlue 0.8, without GuestMask either).
#include <cstdint>

namespace any360::host::rexglue {

template <class Register>
inline constexpr uint32_t kGuestFpscrMask = uint32_t(Register::RoundMaskVal) | uint32_t(Register::FlushMask);

template <class Register>
void RestoreGuestFpscr(Register& fpscr, uint32_t saved) {
  if constexpr (requires { fpscr.restoreGuestBits(saved); }) {
    fpscr.restoreGuestBits(saved);
  } else {
    constexpr uint32_t mask = kGuestFpscrMask<Register>;
    fpscr.csr = (fpscr.getcsr() & ~mask) | (saved & mask);
    fpscr.setcsr(fpscr.csr);
  }
}

}  // namespace any360::host::rexglue
