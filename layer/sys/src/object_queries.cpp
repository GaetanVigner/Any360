#include "any360/sys/object_queries.h"

#include "any360/sys/objects.h"

namespace any360::sys {

namespace {

constexpr uint32_t kQueryTypeMismatch = 0xC0000024;

uint32_t ObjectOfType(Guest g, uint32_t handle, ObjectType type, uint32_t& object) {
  object = Objects().Lookup(handle);
  if (!object) return kStatusInvalidHandle;
  return g.Load8(object + kHeaderType) == type ? 0 : kQueryTypeMismatch;
}

}  // namespace

uint32_t NtQuerySemaphore(Guest g, uint32_t handle, uint32_t information) {
  uint32_t object;
  if (const uint32_t status = ObjectOfType(g, handle, kSemaphore, object)) return status;
  g.Store32(information, g.Load32(object + kHeaderSignalState));
  g.Store32(information + 4, g.Load32(object + kSemaphoreLimit));
  return 0;
}

uint32_t NtQueryMutant(Guest g, uint32_t handle, uint32_t information, uint32_t thread) {
  uint32_t object;
  if (const uint32_t status = ObjectOfType(g, handle, kMutant, object)) return status;
  g.Store32(information, g.Load32(object + kHeaderSignalState));
  g.Store8(information + 4, thread && g.Load32(object + kMutantOwner) == thread ? 1 : 0);
  g.Store8(information + 5, g.Load8(object + kMutantAbandoned) ? 1 : 0);
  return 0;
}

}  // namespace any360::sys
