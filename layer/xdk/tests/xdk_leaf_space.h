// A 4 GB guest address space with chosen ranges committed, for tests whose title functions load fixed addresses.
#pragma once

#include <cstdint>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "any360/xdk/crt.h"

namespace leaf_space {

inline bool Reserve(any360::xdk::Memory& memory) {
#if defined(_WIN32)
  memory.base = static_cast<uint8_t*>(VirtualAlloc(nullptr, 1ull << 32, MEM_RESERVE, PAGE_NOACCESS));
  return memory.base != nullptr;
#else
  void* base = mmap(nullptr, 1ull << 32, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (base == MAP_FAILED) return false;
  memory.base = static_cast<uint8_t*>(base);
  return true;
#endif
}

inline bool Commit(const any360::xdk::Memory& memory, uint32_t at, uint32_t size) {
#if defined(_WIN32)
  return VirtualAlloc(memory.Host(at), size, MEM_COMMIT, PAGE_READWRITE) != nullptr;
#else
  return mprotect(memory.Host(at), size, PROT_READ | PROT_WRITE) == 0;
#endif
}

}  // namespace leaf_space
