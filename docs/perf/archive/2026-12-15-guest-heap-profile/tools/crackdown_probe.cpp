#include "F:/Crackdown/crackdown-fxxdk/src/guest_binding.h"
#define HEAP_PROBE_TABLE "crackdown_table.inc"
#define HEAP_PROBE(address, kind, name, size_reg, heap_reg)                                     \
  REX_EXTERN(CRACKDOWN_GUEST_ORIGINAL(address));                                               \
  REX_HOOK_RAW(CRACKDOWN_GUEST_FUNC(address)) {                                                \
    Probe(kind, name, size_reg, heap_reg, ctx, base, CRACKDOWN_GUEST_ORIGINAL(address));       \
  }
#include "heap_probe.cpp"
