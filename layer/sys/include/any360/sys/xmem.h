// xam.xex's XMemCpy, XMemCpyStreaming and XMemSet, as the XDK declares them: each returns the destination.
#pragma once

#include <cstdint>

#include "guest.h"

namespace any360::sys {

uint32_t XMemCpy(Guest g, uint32_t destination, uint32_t source, uint32_t count);
uint32_t XMemCpyStreaming(Guest g, uint32_t destination, uint32_t source, uint32_t count);
// The low byte of `value`, `count` times.
uint32_t XMemSet(Guest g, uint32_t destination, uint32_t value, uint32_t count);

}  // namespace any360::sys
