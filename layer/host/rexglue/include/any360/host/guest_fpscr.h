#pragma once
// The guest's FPSCR bits (rounding and flush-to-zero) put back in the host's control register, the host's other bits
// kept: FPSCRRegister::restoreGuestBits where the runtime has it, the same masking where it does not (ReXGlue 0.8).
#include <cstdint>

namespace any360::host::rexglue {

template <class Register>
void RestoreGuestFpscr(Register& fpscr, uint32_t saved) {
  if constexpr (requires { fpscr.restoreGuestBits(saved); }) {
    fpscr.restoreGuestBits(saved);
  } else {
    constexpr uint32_t mask = uint32_t(Register::RoundMaskVal) | uint32_t(Register::FlushMask);
    fpscr.csr = (fpscr.getcsr() & ~mask) | (saved & mask);
    fpscr.setcsr(fpscr.csr);
  }
}

}  // namespace any360::host::rexglue
