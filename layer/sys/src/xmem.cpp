#include "any360/sys/xmem.h"

#include <cstring>

namespace any360::sys {

uint32_t XMemCpy(Guest g, uint32_t destination, uint32_t source, uint32_t count) {
  if (count) std::memmove(g.host(destination), g.host(source), count);
  return destination;
}

uint32_t XMemCpyStreaming(Guest g, uint32_t destination, uint32_t source, uint32_t count) {
  return XMemCpy(g, destination, source, count);
}

uint32_t XMemSet(Guest g, uint32_t destination, uint32_t value, uint32_t count) {
  if (count) std::memset(g.host(destination), int(value & 0xFF), count);
  return destination;
}

}  // namespace any360::sys
