// NtDeleteFile (OBJECT_ATTRIBUTES): the file or empty directory removed. STATUS_OBJECT_PATH_NOT_FOUND,
// STATUS_OBJECT_NAME_NOT_FOUND, STATUS_DIRECTORY_NOT_EMPTY, STATUS_CANNOT_DELETE for a read-only file,
// STATUS_ACCESS_DENIED for a read-only mount, a device itself or a host file that cannot be removed.
#include <filesystem>
#include <string>
#include <system_error>

#include "any360/sys/files.h"
#include "any360/sys/objects.h"

namespace any360::sys {

namespace {
constexpr uint32_t kDeleteAccessDenied = 0xC0000022, kDeleteCannot = 0xC0000121;
}

uint32_t FileSystem::NtDeleteFile(Guest g, uint32_t attributes) {
  if (!attributes) return kStatusInvalidParameter;
  const std::string guest = PathOf(g, attributes);
  std::string rest;
  const MountRef mount = MountOf(Canonical(guest), rest);
  if (!mount) return kStatusObjectPathNotFound;
  if (rest.empty() || rest == "\\") return kDeleteAccessDenied;
  bool parent = false;
  HostEntry entry;
  const std::filesystem::path host = Resolve(guest, &parent, &entry);
  if (!parent) return kStatusObjectPathNotFound;
  if (!entry.exists) return kStatusObjectNameNotFound;
  if (mount->read_only || mount->null || mount->kept) return kDeleteAccessDenied;
  if (entry.attributes & kAttributeReadOnly) return kDeleteCannot;
  std::error_code error;
  if (entry.directory && !std::filesystem::is_empty(host, error)) return kStatusDirectoryNotEmpty;
  HostChanged();
  return std::filesystem::remove(host, error) && !error ? 0 : kDeleteAccessDenied;
}

}  // namespace any360::sys
