#include "any360/sys/files.h"

#include "any360/sys/activity.h"
#include "any360/sys/wait_lanes.h"
#include "any360/sys/guest_writes.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <system_error>
#include <vector>

#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"

namespace any360::sys {

// host_times.cpp
bool HostFileTimes(const std::filesystem::path& path, uint64_t& creation, uint64_t& access, uint64_t& write);
bool HostFileStat(const std::filesystem::path& path, uint64_t& creation, uint64_t& access, uint64_t& write, uint64_t& size,
                  bool& directory, uint32_t* guest_attributes);
bool HostFileSetBasic(const std::filesystem::path& path, const uint64_t (&times)[3], uint32_t attributes);
intptr_t HostFileOpen(const std::filesystem::path& path);
uint32_t HostFileRead(intptr_t file, uint64_t offset, uint8_t* to, uint32_t length);
void HostFileClose(intptr_t file);

namespace {

constexpr uint32_t kStatusSuccess = 0,
                   kStatusAccessDenied = 0xC0000022, kStatusPending = 0x103;
constexpr uint32_t kGenericRead = 0x80000000, kGenericWrite = 0x40000000, kGenericAll = 0x10000000, kFileWriteData = 0x2,
                   kFileAppendData = 0x4, kDelete = 0x10000;
constexpr uint32_t kRootDosDevices = 0xFFFFFFFD;
// The create options FILE_MODE_INFORMATION reports, and those of them FileModeInformation may set.
constexpr uint32_t kFileSequentialOnly = 0x4, kFileWriteThrough = 0x2, kFileNoIntermediateBuffering = 0x8,
                   kModeOptions = kFileWriteThrough | kFileSequentialOnly | kFileNoIntermediateBuffering | kFileSynchronousIo |
                                  kFileDeleteOnClose,
                   kModeSettable = kFileWriteThrough | kFileSequentialOnly | kFileSynchronousIo;
// The attributes kept of a set word: read-only, hidden, system, archive; normal and directory say nothing more.
constexpr uint32_t kAttributesKept = 0x27, kAttributesKnown = kAttributesKept | kAttributeNormal | kAttributeDirectory;
// A file's allocation size: its size rounded up to the 512-byte sector, as the reference answers (a title may check a
// save's allocation against its size: Crackdown calls a save rounded to 16 KB corrupt).
constexpr uint64_t kCluster = 0x200;

std::string Lower(std::string s) {
  for (char& c : s) c = char(c >= 'A' && c <= 'Z' ? c + 32 : c);
  return s;
}

// `text` in lower case: in `buffer` when it fits, else in `spill`.
std::string_view LowerView(std::string_view text, char (&buffer)[256], std::string& spill) {
  char* to = buffer;
  if (text.size() > sizeof buffer) {
    spill.resize(text.size());
    to = spill.data();
  }
  for (size_t i = 0; i < text.size(); ++i) to[i] = char(text[i] >= 'A' && text[i] <= 'Z' ? text[i] + 32 : text[i]);
  return {to, text.size()};
}

// A DOS name as the links table keys it: lower case, without "\??\".
std::string_view LinkKey(std::string_view link, char (&buffer)[256], std::string& spill) {
  std::string_view key = LowerView(link, buffer, spill);
  if (key.substr(0, 4) == "\\??\\") key.remove_prefix(4);
  return key;
}

std::vector<std::string> Split(const std::string& path) {
  std::vector<std::string> parts;
  std::string part;
  for (char c : path) {
    if (c == '\\' || c == '/') {
      if (!part.empty()) parts.push_back(part);
      part.clear();
    } else {
      part += c;
    }
  }
  if (!part.empty()) parts.push_back(part);
  return parts;
}

std::string AnsiString(Guest g, uint32_t string) {
  if (!string) return {};
  const uint16_t length = g.Load16(string);
  const uint32_t pointer = g.Load32(string + 4);
  if (!pointer) return {};
  return std::string(reinterpret_cast<const char*>(g.host(pointer)), length);
}

bool Match(const std::string& pattern, const std::string& name) {
  // '*' and '?' wildcards, case-insensitive; "*.*" matches names without a dot too, as on the console.
  if (pattern == "*" || pattern == "*.*") return true;
  const std::string p = Lower(pattern), n = Lower(name);
  size_t pi = 0, ni = 0, star = std::string::npos, mark = 0;
  while (ni < n.size()) {
    if (pi < p.size() && (p[pi] == '?' || p[pi] == n[ni])) {
      ++pi;
      ++ni;
    } else if (pi < p.size() && p[pi] == '*') {
      star = pi++;
      mark = ni;
    } else if (star != std::string::npos) {
      pi = star + 1;
      ni = ++mark;
    } else {
      return false;
    }
  }
  while (pi < p.size() && p[pi] == '*') ++pi;
  return pi == p.size();
}

uint64_t FileTime(const std::filesystem::path& path) {
  std::error_code error;
  const auto written = std::filesystem::last_write_time(path, error);
  if (error) return 0;
  const auto system = std::chrono::clock_cast<std::chrono::system_clock>(written);
  const auto units = std::chrono::duration_cast<std::chrono::nanoseconds>(system.time_since_epoch()).count() / 100;
  return uint64_t(units) + 116444736000000000ull;
}

struct Stat {
  // Creation, last access, last write and change times (the change time is the last write's): titles may compare
  // them (Crackdown calls a save corrupt when its last access is not the host's).
  uint64_t times[4] = {}, size = 0, allocation = 0;
  uint32_t attributes = 0;
};

// A file is normal and a directory a directory, but for the attributes a title set.
uint32_t AttributesOf(bool directory, uint32_t set) {
  return directory ? kAttributeDirectory | set : set ? set : kAttributeNormal;
}

Stat StatOf(const std::filesystem::path& path) {
  Stat s;
  std::error_code error;
  uint64_t creation = 0, access = 0, write = 0, size = 0;
  uint32_t set = 0;
  bool directory = false;
  // One question to the host for all of it (titles ask before every read of a file they take a byte at a time); the
  // three separate ones only where the host has no answer to that one.
  if (HostFileStat(path, creation, access, write, size, directory, &set)) {
    s.size = directory ? 0 : size;
  } else {
    directory = std::filesystem::is_directory(path, error);
    creation = access = write = FileTime(path);
    s.size = directory ? 0 : uint64_t(std::filesystem::file_size(path, error));
    if (error) s.size = 0;
  }
  s.times[0] = creation;
  s.times[1] = access;
  s.times[2] = s.times[3] = write;
  s.allocation = (s.size + kCluster - 1) / kCluster * kCluster;
  s.attributes = AttributesOf(directory, set);
  return s;
}

Stat StatOf(const FileSystem::HostEntry& e) {
  Stat s;
  s.size = e.directory ? 0 : e.size;
  s.times[0] = e.creation;
  s.times[1] = e.access;
  s.times[2] = s.times[3] = e.write;
  s.allocation = (s.size + kCluster - 1) / kCluster * kCluster;
  s.attributes = AttributesOf(e.directory, e.attributes);
  return s;
}

// The 56-byte FILE_NETWORK_OPEN_INFORMATION.
void StoreNetworkOpen(Guest g, uint32_t info, const Stat& s) {
  for (uint32_t i = 0; i < 4; ++i) g.Store64(info + 8 * i, s.times[i]);
  g.Store64(info + 32, s.allocation);
  g.Store64(info + 40, s.size);
  g.Store32(info + 48, s.attributes);
  g.Store32(info + 52, 0);
}

void StoreStatus(Guest g, uint32_t io_status, uint32_t status, uint32_t information) {
  if (!io_status) return;
  g.Store32(io_status, status);
  g.Store32(io_status + 4, information);
}

}  // namespace


FileSystem::FileSystem() { Reset(); }

FileSystem::~FileSystem() {
  {
    std::lock_guard lock(io_mutex_);
    io_stop_ = true;
  }
  io_work_.notify_all();
  for (std::thread& t : io_threads_) t.join();
}

void FileSystem::Reset() {
  DrainIo();
  {
    std::unique_lock lock(mounts_mutex_);
    mounts_.clear();
    parked_.clear();
  }
  {
    std::unique_lock lock(links_mutex_);
    links_.clear();
    parked_links_.clear();
    link_objects_.clear();
  }
  {
    std::lock_guard lock(open_mutex_);
    open_.clear();
  }
  {
    std::lock_guard lock(listings_mutex_);
    listings_.clear();
  }
  Objects().AddCloseHook([](uint32_t object) { return Files().OnClose(object); });
}

void FileSystem::Mount(std::string_view device, const std::filesystem::path& host, bool read_only) {
  AddMount(device, host, read_only, false);
}

void FileSystem::MountNull(std::string_view device) { AddMount(device, {}, false, true); }

struct FileSystem::Mounted::Kept {
  std::filesystem::path file;
  std::mutex mutex;
  std::array<uint8_t, kKeptDeviceBytes> bytes{};
};

void FileSystem::MountKept(std::string_view device, const std::filesystem::path& file) {
  auto kept = std::make_shared<Mounted::Kept>();
  kept->file = file;
  std::error_code error;
  std::filesystem::create_directories(file.parent_path(), error);
  std::ifstream(file, std::ios::binary).read(reinterpret_cast<char*>(kept->bytes.data()), std::streamsize(kept->bytes.size()));
  AddMount(device, {}, false, false, nullptr, std::move(kept));
}

bool FileSystem::KeptTransfer(Guest g, const Open& file, uint32_t buffer, uint32_t length, uint64_t offset, bool write) {
  Mounted::Kept& kept = *file.mount->kept;
  const size_t n = offset < kept.bytes.size() ? size_t(std::min<uint64_t>(length, kept.bytes.size() - offset)) : 0;
  std::lock_guard lock(kept.mutex);
  if (!write) {
    BeforeGuestWrite(buffer, length);
    if (n) std::memcpy(g.host(buffer), kept.bytes.data() + offset, n);
    std::memset(g.host(buffer) + n, 0, length - n);
    return true;
  }
  if (n < length && log_) {
    log_("files: " + file.guest + ": " + std::to_string(length - n) + " bytes written at " + std::to_string(offset + n) +
         " are not kept");
  }
  if (!n) return true;
  std::memcpy(kept.bytes.data() + offset, g.host(buffer), n);
  std::ofstream out(kept.file, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(kept.bytes.data()), std::streamsize(kept.bytes.size()));
  out.close();
  if (!out && log_) log_("files: " + file.guest + ": its kept bytes could not be written to the host file");
  return bool(out);
}

struct FileSystem::Mounted::Volume {
  static constexpr uint64_t kPageBytes = 0x1000;
  std::filesystem::path header_file;
  uint64_t bytes = 0;
  std::mutex mutex;
  std::array<uint8_t, kVolumeHeaderBytes> header{};
  uint32_t sectors_per_cluster = 0;  // 0: not formatted
  std::unordered_map<uint64_t, std::unique_ptr<uint8_t[]>> pages;  // raw bytes written since the last format, by page
};

void FileSystem::MountVolume(std::string_view device, const std::filesystem::path& host, uint64_t bytes,
                             std::string_view file_system) {
  auto volume = std::make_shared<Mounted::Volume>();
  volume->bytes = bytes;
  volume->header_file = host;
  volume->header_file += ".header";
  std::error_code error;
  std::filesystem::create_directories(host, error);
  std::ifstream in(volume->header_file, std::ios::binary);
  in.read(reinterpret_cast<char*>(volume->header.data()), volume->header.size());
  if (in.gcount() >= 12) volume->sectors_per_cluster = FatxSectorsPerCluster(volume->header.data());
  if (!file_system.empty()) AddMount(file_system, host, false, false, volume);
  AddMount(device, host, false, false, std::move(volume));
}

uint32_t FileSystem::VolumeTransfer(Guest g, const Open& file, uint32_t buffer, uint32_t length, uint64_t offset, bool write) {
  Mounted::Volume& v = *file.mount->volume;
  std::lock_guard lock(v.mutex);
  if (write) {
    if (offset == 0 && length >= 12 && FatxSectorsPerCluster(g.host(buffer))) {
      HostChanged();
      std::error_code error;
      for (const auto& entry : std::filesystem::directory_iterator(file.mount->host, error)) {
        std::filesystem::remove_all(entry.path(), error);
      }
      v.header.fill(0);
      std::memcpy(v.header.data(), g.host(buffer), std::min<size_t>(length, v.header.size()));
      v.sectors_per_cluster = FatxSectorsPerCluster(v.header.data());
      v.pages.clear();
      std::ofstream(v.header_file, std::ios::binary | std::ios::trunc)
          .write(reinterpret_cast<const char*>(v.header.data()), std::streamsize(v.header.size()));
    }
    const uint8_t* from = g.host(buffer);
    for (uint64_t at = offset, end = offset + length; at < end;) {
      const uint64_t page = at / Mounted::Volume::kPageBytes, within = at % Mounted::Volume::kPageBytes;
      const uint64_t n = std::min(end - at, Mounted::Volume::kPageBytes - within);
      auto it = v.pages.find(page);
      if (it == v.pages.end() && std::all_of(from, from + n, [](uint8_t b) { return b == 0; })) {
        from += n;
        at += n;
        continue;
      }
      if (it == v.pages.end()) {
        it = v.pages.emplace(page, std::make_unique<uint8_t[]>(Mounted::Volume::kPageBytes)).first;
        std::memset(it->second.get(), 0, Mounted::Volume::kPageBytes);
      }
      std::memcpy(it->second.get() + within, from, n);
      from += n;
      at += n;
    }
    return length;
  }
  uint8_t* to = g.host(buffer);
  std::memset(to, 0, length);
  if (offset < v.header.size() && v.sectors_per_cluster) {
    std::memcpy(to, v.header.data() + offset, std::min<uint64_t>(length, v.header.size() - offset));
  }
  for (uint64_t at = offset, end = offset + length; at < end;) {
    const uint64_t page = at / Mounted::Volume::kPageBytes, within = at % Mounted::Volume::kPageBytes;
    const uint64_t n = std::min(end - at, Mounted::Volume::kPageBytes - within);
    if (auto it = v.pages.find(page); it != v.pages.end()) std::memcpy(to + (at - offset), it->second.get() + within, n);
    at += n;
  }
  return length;
}

void FileSystem::AddMount(std::string_view device_path, const std::filesystem::path& host, bool read_only, bool null,
                          std::shared_ptr<Mounted::Volume> volume, std::shared_ptr<Mounted::Kept> kept) {
  // A device mounted again (a title opening the same content or profile twice) is replaced, not listed twice; the
  // files open on the entry it replaces keep that one.
  char buffer[256];
  std::string spill;
  const std::string_view device = LowerView(device_path, buffer, spill);
  auto same = [&](const MountRef& m) {
    return m->device == device && m->host.native() == host.native() && m->read_only == read_only && m->null == null &&
           !m->volume && !volume && !m->kept && !kept;
  };
  {
    // The same device on the same folder with the same rights (a package resolved or opened again): the entry kept
    // as it is, nothing made.
    std::shared_lock lock(mounts_mutex_);
    for (const MountRef& m : mounts_) {
      if (m->device == device) {
        if (same(m)) return;
        break;
      }
    }
  }
  std::unique_lock lock(mounts_mutex_);
  // An entry unmounted with the same device, folder and rights comes back; otherwise a new one is made.
  MountRef entry;
  if (const auto parked = std::find_if(parked_.begin(), parked_.end(), same); parked != parked_.end()) {
    entry = std::move(*parked);
    parked_.erase(parked);
  } else {
    entry = std::make_shared<const Mounted>(Mounted{std::string(device), host, read_only, null, std::move(volume), std::move(kept)});
  }
  const std::string& name = entry->device;
  std::erase_if(mounts_, [&](const MountRef& m) { return m->device == name; });
  // Longest device paths first, so "\device\harddisk0\partition1" wins over "\device\harddisk0": inserted after
  // the last entry at least as long (the order a stable sort gave, without its buffer).
  auto at = std::find_if(mounts_.begin(), mounts_.end(), [&](const MountRef& m) { return m->device.size() < name.size(); });
  mounts_.insert(at, std::move(entry));
}

void FileSystem::Link(std::string_view link, std::string_view target) {
  char buffer[256];
  std::string spill;
  const std::string_view key = LinkKey(link, buffer, spill);
  std::unique_lock lock(links_mutex_);
  if (const auto it = links_.find(key); it != links_.end()) {
    if (it->second != target) it->second.assign(target);
    return;
  }
  // A link removed under the same name comes back with its strings; otherwise a new one is made.
  const auto parked = std::find_if(parked_links_.begin(), parked_links_.end(), [&](const Links::node_type& n) { return n.key() == key; });
  if (parked != parked_links_.end()) {
    Links::node_type node = std::move(*parked);
    parked_links_.erase(parked);
    if (node.mapped() != target) node.mapped().assign(target);
    links_.insert(std::move(node));
    return;
  }
  links_.emplace(std::string(key), std::string(target));
}

uint32_t FileSystem::CancelIo(uint32_t handle) {
  if (!Find(handle)) return kStatusInvalidHandle;
  CancelQueued(Objects().Lookup(handle));
  return kStatusSuccess;
}

bool FileSystem::HasLink(std::string_view link) const {
  char buffer[256];
  std::string spill;
  const std::string_view key = LinkKey(link, buffer, spill);
  std::shared_lock lock(links_mutex_);
  return links_.find(key) != links_.end();
}

bool FileSystem::IsMountedOn(std::string_view device, const std::filesystem::path& root, std::string_view type,
                             std::string_view name) const {
  using Char = std::filesystem::path::value_type;
  constexpr Char kSeparator = std::filesystem::path::preferred_separator;
  std::shared_lock lock(mounts_mutex_);
  for (const MountRef& m : mounts_) {
    if (m->device.size() != device.size()) continue;
    size_t i = 0;
    while (i < device.size() && m->device[i] == char(device[i] >= 'A' && device[i] <= 'Z' ? device[i] + 32 : device[i])) ++i;
    if (i != device.size()) continue;
    if (m->read_only || m->null) return false;
    // The host folder as root / type / name would give it: the root, a separator unless it ends with one, the type,
    // a separator, the name.
    const auto& host = m->host.native();
    const auto& base = root.native();
    if (base.empty() || host.compare(0, base.size(), base) != 0) return false;
    size_t at = base.size();
    if (base.back() != Char('\\') && base.back() != Char('/')) {
      if (at >= host.size() || host[at] != kSeparator) return false;
      ++at;
    }
    auto part = [&](std::string_view text) {
      if (host.size() - at < text.size()) return false;
      for (const char c : text) {
        if (host[at++] != Char(static_cast<unsigned char>(c))) return false;
      }
      return true;
    };
    if (!part(type) || at >= host.size() || host[at++] != kSeparator || !part(name)) return false;
    return at == host.size();
  }
  return false;
}

void FileSystem::Unmount(std::string_view device) {
  char buffer[256];
  std::string spill;
  const std::string_view name = LowerView(device, buffer, spill);
  std::unique_lock lock(mounts_mutex_);
  const auto it = std::find_if(mounts_.begin(), mounts_.end(), [&](const MountRef& m) { return m->device == name; });
  if (it == mounts_.end()) return;
  if (parked_.size() == kParked) parked_.erase(parked_.begin());
  parked_.push_back(std::move(*it));
  mounts_.erase(it);
}

void FileSystem::Unlink(std::string_view link) {
  char buffer[256];
  std::string spill;
  const std::string_view key = LinkKey(link, buffer, spill);
  std::unique_lock lock(links_mutex_);
  const auto it = links_.find(key);
  if (it == links_.end()) return;
  if (parked_links_.size() == kParked) parked_links_.erase(parked_links_.begin());
  parked_links_.push_back(links_.extract(it));
}

uint32_t FileSystem::CreateSymbolicLink(Guest g, uint32_t link, uint32_t target) {
  const std::string name = AnsiString(g, link), to = AnsiString(g, target);
  if (name.empty() || to.empty()) return kStatusInvalidParameter;
  Link(name, to);
  return kStatusSuccess;
}

uint32_t FileSystem::DeleteSymbolicLink(Guest g, uint32_t link) {
  std::string name = Lower(AnsiString(g, link));
  if (name.rfind("\\??\\", 0) == 0) name = name.substr(4);
  std::unique_lock lock(links_mutex_);
  return links_.erase(name) ? kStatusSuccess : kStatusObjectNameNotFound;
}

// A guest path with links expanded and "\??\" removed: "\device\cdrom0\media\a.bin" (case kept for the components).
std::string_view FileSystem::CanonicalView(std::string_view path, char (&buffer)[512], std::string& spill) const {
  if (path.size() >= 4 && path[0] == '\\' && path[1] == '?' && path[2] == '?' && path[3] == '\\') path.remove_prefix(4);
  size_t colon = 0;
  while (colon < path.size() && path[colon] != ':' && path[colon] != '\\' && path[colon] != '/') ++colon;
  if (colon == path.size() || path[colon] != ':') return path;
  char key_buffer[256];
  std::string key_spill;
  const std::string_view link = LowerView(path.substr(0, colon + 1), key_buffer, key_spill);
  std::string_view rest = path.substr(colon + 1);
  while (!rest.empty() && (rest[0] == '\\' || rest[0] == '/')) rest.remove_prefix(1);  // "game:\x": one separator
  std::shared_lock lock(links_mutex_);
  const auto it = links_.find(link);
  if (it == links_.end()) return {};
  std::string_view target = it->second;
  while (!target.empty() && (target.back() == '\\' || target.back() == '/')) target.remove_suffix(1);
  const size_t size = target.size() + 1 + rest.size();
  char* to = buffer;
  if (size > sizeof buffer) {
    spill.resize(size);
    to = spill.data();
  }
  std::memcpy(to, target.data(), target.size());
  to[target.size()] = '\\';
  std::memcpy(to + target.size() + 1, rest.data(), rest.size());
  return {to, size};
}

std::string FileSystem::Canonical(const std::string& guest_path) const {
  char buffer[512];
  std::string spill;
  return std::string(CanonicalView(guest_path, buffer, spill));
}

const FileSystem::MountRef* FileSystem::FindMount(std::string_view device_path) const {
  for (const MountRef& m : mounts_) {
    const std::string& device = m->device;
    const size_t n = device.size();
    if (device_path.size() < n) continue;
    if (device_path.size() > n && device_path[n] != '\\' && device_path[n] != '/') continue;
    size_t i = 0;
    while (i < n) {
      const char c = device_path[i];
      if (char(c >= 'A' && c <= 'Z' ? c + 32 : c) != device[i]) break;
      ++i;
    }
    if (i == n) return &m;
  }
  return nullptr;
}

FileSystem::MountRef FileSystem::MountOf(const std::string& device_path, std::string& rest) const {
  std::shared_lock lock(mounts_mutex_);
  const MountRef* m = FindMount(device_path);
  if (!m) return nullptr;
  rest = device_path.substr((*m)->device.size());
  return *m;
}

std::filesystem::path FileSystem::Resolve(const std::string& guest_path, bool* parent_exists) const {
  return Resolve(guest_path, parent_exists, nullptr);
}

bool FileSystem::FindIgnoringCase(const std::filesystem::path& directory, const std::string& part, std::string& name) const {
  uint64_t creation = 0, access = 0, write = 0, size = 0;
  bool is_directory = false;
  if (!HostFileStat(directory, creation, access, write, size, is_directory, nullptr) || !is_directory) return false;
  const uint64_t changes = changes_.load(std::memory_order_acquire);
  std::lock_guard lock(listings_mutex_);
  Listing& listing = listings_[directory.string()];
  if (listing.stamp != write || listing.changes != changes) {
    listing.names.clear();
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
      const std::string on_host = entry.path().filename().string();
      listing.names.emplace(Lower(on_host), on_host);
    }
    listing.stamp = write;
    listing.changes = changes;
    listings_made_.fetch_add(1, std::memory_order_relaxed);
  }
  const auto it = listing.names.find(Lower(part));
  if (it == listing.names.end()) return false;
  name = it->second;
  return true;
}

std::filesystem::path FileSystem::Resolve(const std::string& guest_path, bool* parent_exists, HostEntry* entry) const {
  if (parent_exists) *parent_exists = false;
  if (entry) *entry = HostEntry{};
  std::string rest;
  const MountRef m = MountOf(Canonical(guest_path), rest);
  if (!m) return {};
  std::filesystem::path host = m->host;
  const std::vector<std::string> parts = Split(rest);
  for (size_t i = 0; i < parts.size(); ++i) {
    const std::string& part = parts[i];
    if (part == ".") continue;
    if (part == "..") return {};  // never above the device's root
    const bool last = i + 1 == parts.size();
    std::filesystem::path next = host / part;
    HostEntry here;
    here.exists = HostFileStat(next, here.creation, here.access, here.write, here.size, here.directory,
                               last ? &here.attributes : nullptr);
    if (!here.exists) {
      std::string name;
      if (FindIgnoringCase(host, part, name)) {
        next = host / name;
        here.exists = HostFileStat(next, here.creation, here.access, here.write, here.size, here.directory,
                               last ? &here.attributes : nullptr);
      }
      if (!here.exists && !last) return {};
    }
    if (last && entry) *entry = here;
    host = next;
  }
  if (parts.empty() && entry) {
    entry->exists = HostFileStat(host, entry->creation, entry->access, entry->write, entry->size, entry->directory,
                                 &entry->attributes);
  }
  if (parent_exists) *parent_exists = true;
  return host;
}

std::string FileSystem::PathOf(Guest g, uint32_t attributes) const {
  std::string path = AnsiString(g, g.Load32(attributes + 4));
  const uint32_t root = g.Load32(attributes);
  if (root && root != kRootDosDevices) {
    const uint32_t object = Objects().Lookup(root);
    std::lock_guard lock(open_mutex_);
    auto it = open_.find(object);
    if (it == open_.end()) return {};
    path = it->second.guest + "\\" + path;
  }
  return path;
}

bool FileSystem::Knows(const std::string& guest_path) const {
  char buffer[512];
  std::string spill;
  const std::string_view canonical = CanonicalView(guest_path, buffer, spill);
  if (canonical.empty()) return false;
  std::shared_lock lock(mounts_mutex_);
  return FindMount(canonical) != nullptr;
}

bool FileSystem::KnowsAttributes(Guest g, uint32_t attributes) const {
  if (!attributes) return false;
  const uint32_t root = g.Load32(attributes);
  if (root && root != kRootDosDevices) {
    const uint32_t object = Objects().Lookup(root);
    std::lock_guard lock(open_mutex_);
    return open_.count(object) != 0;
  }
  return Knows(AnsiString(g, g.Load32(attributes + 4)));
}

FileSystem::Open* FileSystem::Find(uint32_t handle) {
  const uint32_t object = Objects().Lookup(handle);
  std::lock_guard lock(open_mutex_);
  auto it = open_.find(object);
  return it == open_.end() ? nullptr : &it->second;  // an entry stays where it is until its own removal
}

uint32_t FileSystem::CreateFile(Guest g, uint32_t handle_out, uint32_t access, uint32_t attributes, uint32_t io_status, uint32_t,
                                uint32_t disposition, uint32_t options) {
  if (!attributes) return kStatusInvalidParameter;
  const std::string guest = PathOf(g, attributes);
  for (char c : guest) {
    if (uint8_t(c) < 32 || uint8_t(c) >= 127 || c == '"' || c == '<' || c == '>' || c == '|') return kStatusObjectNameInvalid;
  }
  uint32_t handle = 0xFFFFFFFF, action = kDoesNotExist;
  const uint32_t status = OpenPath(g, guest, access, disposition, options, handle, action);
  StoreStatus(g, io_status, status, action);
  if (handle_out) g.Store32(handle_out, handle);
  return status;
}

namespace {
std::string Hex(uint32_t value) {
  char text[12];
  std::snprintf(text, sizeof text, "%08X", value);
  return text;
}
}  // namespace

void FileSystem::LogOpen(const std::string& guest, uint32_t status, uint32_t handle, size_t open_now) {
  if (!log_) return;
  if (log_calls_) log_("files: open " + guest + (status ? ": status " + Hex(status) : ": handle " + Hex(handle)));
  uint32_t peak = log_peak_;
  if (open_now >= peak && log_peak_.compare_exchange_strong(peak, peak * 2)) {
    log_("files: " + std::to_string(open_now) + " files open at once");
  }
}

void FileSystem::LogRead(const Open& file, uint64_t offset, uint32_t length, uint32_t done, bool usable) {
  if (!log_) return;
  if (!usable) {
    // The title is told nothing: said here, or nothing says why it then goes wrong.
    if (log_unopened_++ < 32) {
      log_("files: read of " + file.guest + " at " + std::to_string(offset) + ", " + std::to_string(length) +
           " bytes: the host file does not open (" + file.host.string() + ")");
    }
  } else if (log_calls_ && done != length) {
    log_("files: read of " + file.guest + " at " + std::to_string(offset) + ", " + std::to_string(length) + " bytes: " +
         std::to_string(done) + " read");
  }
}

uint32_t FileSystem::OpenPath(Guest g, const std::string& guest, uint32_t access, uint32_t disposition, uint32_t options,
                              uint32_t& handle_out, uint32_t& action_out) {
  auto fail = [&](uint32_t status, uint32_t action) {
    action_out = action;
    handle_out = 0xFFFFFFFF;
    LogOpen(guest, status, 0, 0);
    return status;
  };
  std::string rest;
  const MountRef mount = MountOf(Canonical(guest), rest);
  const bool volume_raw = mount && mount->volume && rest.empty() && !(options & kFileDirectoryFile);
  if (mount && (mount->null || mount->kept || volume_raw)) {  // the device itself, nothing under it
    if (!rest.empty() && rest != "\\") return fail(kStatusObjectPathNotFound, kDoesNotExist);
    const uint32_t object = Objects().AllocateObject(16, true);
    if (!object) return fail(0xC0000017, kDoesNotExist);
    std::memset(g.host(object), 0, 16);
    Open file;
    file.guest = guest;
    file.mount = mount;
    file.raw = true;
    file.asynchronous = (options & kFileSynchronousIo) == 0;
    file.mode = options & kModeOptions;
    size_t open_now = 0;
    {
      std::lock_guard lock(open_mutex_);
      open_[object] = file;
      open_now = open_.size();
    }
    handle_out = Objects().OpenHandle(object);
    action_out = kOpened;
    LogOpen(guest, kStatusSuccess, handle_out, open_now);
    return kStatusSuccess;
  }
  bool parent = false;
  HostEntry entry;
  const std::filesystem::path host = Resolve(guest, &parent, &entry);
  if (!mount || !parent) return fail(kStatusObjectPathNotFound, kDoesNotExist);
  if (access & kGenericRead) access |= 0x1;
  if (access & (kGenericWrite | kGenericAll)) access |= kFileWriteData;
  const bool wants_write = (access & (kFileWriteData | kFileAppendData | kDelete)) || disposition != kOpen || (options & kFileDeleteOnClose);
  std::error_code error;
  const bool exists = entry.exists;
  const bool directory = exists && entry.directory;
  if (exists && directory && (options & kFileNonDirectoryFile)) return fail(kStatusFileIsADirectory, kExists);
  if (exists && !directory && (options & kFileDirectoryFile)) return fail(kStatusNotADirectory, kExists);
  if (!exists && (disposition == kOpen || disposition == kOverwrite)) return fail(kStatusObjectNameNotFound, kDoesNotExist);
  if (exists && disposition == kCreate) return fail(kStatusObjectNameCollision, kExists);
  if (mount->read_only && wants_write && !(exists && disposition == kOpenIf && !(access & (kFileWriteData | kFileAppendData | kDelete)))) {
    return fail(kStatusAccessDenied, exists ? kExists : kDoesNotExist);
  }
  uint32_t action = kOpened;
  if (!exists || (!directory && disposition != kOpen && disposition != kOpenIf)) HostChanged();
  if (!exists) {
    if (options & kFileDirectoryFile) std::filesystem::create_directory(host, error);
    else std::ofstream(host, std::ios::binary).close();
    if (error) return fail(kStatusAccessDenied, kDoesNotExist);
    action = kCreated;
  } else if (!directory && (disposition == kSupersede || disposition == kOverwrite || disposition == kOverwriteIf)) {
    std::filesystem::resize_file(host, 0, error);
    action = disposition == kSupersede ? kSuperseded : kOverwritten;
  }
  const uint32_t object = Objects().AllocateObject(16, true);
  if (!object) return fail(0xC0000017, kDoesNotExist);
  std::memset(g.host(object), 0, 16);
  Open file;
  file.host = host;
  file.guest = guest;
  file.mount = mount;
  file.host_file = std::make_shared<HostFile>();
  file.directory = exists ? directory : (options & kFileDirectoryFile) != 0 && std::filesystem::is_directory(host, error);
  file.delete_on_close = (options & kFileDeleteOnClose) != 0;
  file.asynchronous = (options & kFileSynchronousIo) == 0;
  file.mode = options & kModeOptions;
  size_t open_now = 0;
  {
    std::lock_guard lock(open_mutex_);
    open_[object] = file;
    open_now = open_.size();
  }
  handle_out = Objects().OpenHandle(object);
  action_out = action;
  LogOpen(guest, kStatusSuccess, handle_out, open_now);
  return kStatusSuccess;
}

uint32_t FileSystem::Pending(uint32_t handle, uint32_t status) {
  const Open* file = Find(handle);
  return file && file->asynchronous && status == kStatusSuccess ? kStatusPending : status;
}

// What an open handle keeps of its host file between calls. Titles read files a byte at a time and ask for the
// file's size before every byte (Crackdown reads 22,000 bytes that way before its title screen); opening the host
// file for each read and asking the host for its times and size at each query made that 25 seconds of its start.
// So a handle keeps its host file open for its reads: the host's own handle (every read is the file as it is on the
// host, whoever wrote it), not a stream of the C library, of which a process holds 512 at most with MSVC's: the
// 513th would read nothing and the title not be told. The handles together keep kKeptHostFiles host files at most
// (a host has its own limit, 1024 descriptors a process on many a Linux): past it, the one read longest ago gives
// its own up and opens it again at its next read. No title at hand comes near either limit (The Simpsons Game
// holds a few files at once); the unit tests do. A handle keeps nothing of what the host says about the file
// (size, times): a title may compare what it gets by a handle with what it gets by a path, and the host is asked
// every time, in one question instead of three.
constexpr uint32_t kKeptHostFiles = 256;
namespace {
std::atomic<uint32_t> g_kept_host_files{0};
std::atomic<uint64_t> g_host_reads{0};
}  // namespace

struct FileSystem::HostFile {
  std::mutex mutex;  // a handle may be read on several threads, and made to release its host file by another
  intptr_t file = -1;
  // The layer's count of reads at this one's last read; 0 while it keeps no host file.
  std::atomic<uint64_t> used{0};

  ~HostFile() { Release(); }

  // Up to `length` bytes from `offset`; `usable` is false when the host file cannot be opened. Without `keep`, the
  // host file is opened for the call alone.
  uint32_t Read(const std::filesystem::path& host, uint64_t offset, uint8_t* to, uint32_t length, bool& usable, bool keep) {
    Activity& activity = SysActivity();
    const ActivityTimer timer(activity.file_ns, &activity.file_slowest_ns);
    const WaitScope waits(WaitCause::kFile);
    activity.file_reads.fetch_add(1, std::memory_order_relaxed);
    activity.file_bytes.fetch_add(length, std::memory_order_relaxed);
    if (!keep) {
      const intptr_t once = HostFileOpen(host);
      usable = once != -1;
      if (!usable) return 0;
      const uint32_t done = HostFileRead(once, offset, to, length);
      HostFileClose(once);
      return done;
    }
    std::lock_guard lock(mutex);
    if (file == -1) {
      file = HostFileOpen(host);
      if (file != -1) ++g_kept_host_files;
    }
    usable = file != -1;
    if (!usable) return 0;
    used = ++g_host_reads;
    return HostFileRead(file, offset, to, length);
  }
  void Release() {
    std::lock_guard lock(mutex);
    if (file == -1) return;
    HostFileClose(file);
    file = -1;
    used = 0;
    --g_kept_host_files;
  }
};

void FileSystem::HostChanged() {
  changes_.fetch_add(1, std::memory_order_acq_rel);
  std::lock_guard lock(open_mutex_);
  for (auto& [object, file] : open_) {
    if (file.host_file) file.host_file->Release();
  }
}

uint32_t FileSystem::ReadHost(Open& file, uint64_t offset, uint8_t* to, uint32_t length, bool& usable) {
  if (!file.host_file) return 0;
  if (keep_host_files_ && !file.host_file->used && g_kept_host_files >= kKeptHostFiles) {
    // This handle is about to open its host file and the handles keep as many as they may: the one read longest
    // ago lets go of its own.
    std::lock_guard lock(open_mutex_);
    HostFile* oldest = nullptr;
    uint64_t when = ~0ull;
    for (auto& [object, other] : open_) {
      const uint64_t used = other.host_file ? other.host_file->used.load() : 0;
      if (used && used < when) {
        when = used;
        oldest = other.host_file.get();
      }
    }
    if (oldest) oldest->Release();
    if (log_ && !log_gave_up_.exchange(true)) {
      log_("files: the title reads more than " + std::to_string(kKeptHostFiles) +
           " files in turn: the ones read longest ago give their host files up and open them again at their next read");
    }
  }
  uint32_t done = file.host_file->Read(file.host, offset, to, length, usable, keep_host_files_);
  // Fewer bytes than asked is the file's end, or guest memory the host's kernel will not write to: a renderer
  // protects the pages it has taken a texture or a vertex buffer from, to see the title write them again, and the
  // title's own writes go through its fault handler; the kernel's do not, the read gives nothing and says nothing
  // (The Simpsons Game loads a level into memory its menus drew from: every read of the level gave 0 bytes, and
  // the level started without its characters). So what is left is read into memory of the layer's own and copied
  // from there, as the title's code would write it. At the file's end that costs one more read, of nothing.
  if (usable && done < length) {
    static thread_local std::vector<uint8_t> own;
    constexpr uint32_t kStep = 1u << 20;
    own.resize(std::min(length - done, kStep));
    while (done < length) {
      const uint32_t n = std::min<uint32_t>(length - done, uint32_t(own.size()));
      const uint32_t got = file.host_file->Read(file.host, offset + done, own.data(), n, usable, keep_host_files_);
      std::memcpy(to + done, own.data(), got);
      done += got;
      if (got < n) break;
    }
  }
  return done;
}

uint32_t FileSystem::Transfer(Guest g, uint32_t handle, uint32_t event, uint32_t io_status, uint32_t buffer, uint32_t length,
                              uint32_t offset_ptr, bool write, const uint64_t* at) {
  if (event && !Objects().EventHandleValid(event)) return kStatusInvalidHandle;
  Open* file = Find(handle);
  if (!file) return kStatusInvalidHandle;
  const uint32_t object = Objects().Lookup(handle);
  auto complete = [&](uint32_t status, uint32_t done) {
    StoreStatus(g, io_status, status, done);
    if (event) Objects().NtSetEvent(g, event, 0);
    Objects().SetEvent(Objects().guest(), object);
    return status;
  };
  if (file->directory) return kStatusInvalidParameter;
  Objects().ResetEvent(Objects().guest(), object);
  if (file->mount && file->mount->null) {  // done, nothing moved
    return complete(kStatusSuccess, 0);
  }
  uint64_t offset = at ? *at : offset_ptr ? g.Load64(offset_ptr) : ~0ull;
  if (!at && offset >= 0xFFFFFFFFFFFFFFFEull) offset = file->position;  // FILE_USE_FILE_POINTER_POSITION
  if (file->mount && file->mount->kept) {
    if (!KeptTransfer(g, *file, buffer, length, offset, write)) return complete(kStatusAccessDenied, 0);
    file->position = offset + length;
    return complete(kStatusSuccess, length);
  }
  if (file->raw) {
    const uint32_t moved = VolumeTransfer(g, *file, buffer, length, offset, write);
    file->position = offset + moved;
    return complete(kStatusSuccess, moved);
  }
  uint32_t done = 0, status = kStatusSuccess;
  if (write) {
    if (file->mount->read_only) return kStatusAccessDenied;
    std::fstream stream(file->host, std::ios::binary | std::ios::in | std::ios::out);
    stream.seekp(std::streamoff(offset));
    stream.write(reinterpret_cast<const char*>(g.host(buffer)), length);
    done = stream ? length : 0;
    if (!stream) status = kStatusAccessDenied;
  } else if (length) {
    // Nothing read from a file that opens is its end; from one that does not open, nothing and no error.
    bool usable = false;
    if (file->host_file) BeforeGuestWrite(buffer, length);
    done = ReadHost(*file, offset, g.host(buffer), length, usable);
    if (!done && usable) status = kStatusEndOfFile;
    LogRead(*file, offset, length, done, usable);
  }
  file->position = offset + done;
  return complete(status, done);
}

uint32_t FileSystem::ReadFile(Guest g, uint32_t handle, uint32_t event, uint32_t io_status, uint32_t buffer, uint32_t length,
                              uint32_t offset_ptr) {
  return Pending(handle, Transfer(g, handle, event, io_status, buffer, length, offset_ptr, false));
}

uint32_t FileSystem::ReadFileScatter(Guest g, uint32_t handle, uint32_t event, uint32_t io_status, uint32_t segments, uint32_t length,
                                     uint32_t offset_ptr) {
  if (event && !Objects().EventHandleValid(event)) return kStatusInvalidHandle;
  Open* file = Find(handle);
  if (!file) return kStatusInvalidHandle;
  uint64_t offset = offset_ptr ? g.Load64(offset_ptr) : ~0ull;
  if (offset >= 0xFFFFFFFFFFFFFFFEull) offset = file->position;
  const uint32_t object = Objects().Lookup(handle);
  Objects().ResetEvent(Objects().guest(), object);
  uint32_t done = 0, status = kStatusSuccess;
  bool usable = false;
  for (uint32_t page = 0; file->host_file && done < length; ++page) {
    const uint32_t n = std::min<uint32_t>(0x1000, length - done);
    BeforeGuestWrite(g.Load32(segments + 4 * page), n);
    const uint32_t got = ReadHost(*file, offset + done, g.host(g.Load32(segments + 4 * page)), n, usable);
    done += got;
    if (got != n) break;
  }
  if (length && !done && usable) status = kStatusEndOfFile;
  if (length && file->host_file) LogRead(*file, offset, length, done, usable);
  file->position = offset + done;
  StoreStatus(g, io_status, status, done);
  if (event) Objects().NtSetEvent(g, event, 0);
  Objects().SetEvent(Objects().guest(), object);
  return status;
}

uint32_t FileSystem::WriteFileGather(Guest g, uint32_t handle, uint32_t event, uint32_t io_status, uint32_t segments, uint32_t length,
                                     uint32_t offset_ptr) {
  if (event && !Objects().EventHandleValid(event)) return kStatusInvalidHandle;
  Open* file = Find(handle);
  if (!file) return kStatusInvalidHandle;
  if (file->directory) return kStatusInvalidParameter;
  if (file->mount->read_only) return kStatusAccessDenied;
  uint64_t offset = offset_ptr ? g.Load64(offset_ptr) : ~0ull;
  if (offset >= 0xFFFFFFFFFFFFFFFEull) offset = file->position;
  const uint32_t object = Objects().Lookup(handle);
  Objects().ResetEvent(Objects().guest(), object);
  std::fstream stream(file->host, std::ios::binary | std::ios::in | std::ios::out);
  stream.seekp(std::streamoff(offset));
  uint32_t done = 0;
  for (uint32_t page = 0; done < length && stream; ++page) {
    const uint32_t n = std::min<uint32_t>(0x1000, length - done);
    stream.write(reinterpret_cast<const char*>(g.host(g.Load32(segments + 4 * page))), n);
    if (stream) done += n;
  }
  const uint32_t status = done == length ? kStatusSuccess : kStatusAccessDenied;
  file->position = offset + done;
  StoreStatus(g, io_status, status, done);
  if (event) Objects().NtSetEvent(g, event, 0);
  Objects().SetEvent(Objects().guest(), object);
  return status;
}

uint32_t FileSystem::WriteFile(Guest g, uint32_t handle, uint32_t event, uint32_t io_status, uint32_t buffer, uint32_t length,
                               uint32_t offset_ptr) {
  return Pending(handle, Transfer(g, handle, event, io_status, buffer, length, offset_ptr, true));
}

uint32_t FileSystem::DeviceControl(Guest g, uint32_t code, uint32_t output, uint32_t output_length, uint32_t& written) {
  constexpr uint32_t kGetDriveGeometry = 0x70000, kGetPartitionInfo = 0x74004;
  constexpr uint64_t kCacheBytes = kCachePartitionBytes;
  constexpr uint32_t kStatusBufferTooSmall = 0xC0000023;
  written = 0;
  if (code == kGetDriveGeometry) {
    if (output_length < 8) return kStatusBufferTooSmall;
    g.Store32(output, uint32_t(kCacheBytes / 512));  // sectors
    g.Store32(output + 4, 512);            // bytes a sector
    written = 8;
  } else if (code == kGetPartitionInfo) {
    if (output_length < 16) return kStatusBufferTooSmall;
    g.Store64(output, 0);                // starting offset
    g.Store64(output + 8, kCacheBytes);  // length
    written = 16;
  } else {
    return kStatusInvalidParameter;
  }
  return kStatusSuccess;
}

uint32_t FileSystem::DeviceIoControl(Guest g, uint32_t io_status, uint32_t code, uint32_t output, uint32_t output_length) {
  uint32_t written;
  const uint32_t status = DeviceControl(g, code, output, output_length, written);
  if (status == kStatusSuccess && io_status) {
    g.Store32(io_status, kStatusSuccess);
    g.Store32(io_status + 4, written);
  }
  return status;
}

uint32_t FileSystem::SynchronousDeviceIoControl(Guest g, uint32_t code, uint32_t output, uint32_t output_length, uint32_t returned) {
  uint32_t written;
  const uint32_t status = DeviceControl(g, code, output, output_length, written);
  if (status == kStatusSuccess && returned) g.Store32(returned, written);
  return status;
}

uint32_t FileSystem::QueryInformation(Guest g, uint32_t handle, uint32_t io_status, uint32_t info, uint32_t length, uint32_t info_class) {
  uint32_t minimum;
  switch (info_class) {
    case kFileBasicInformation: minimum = 40; break;
    case kFileStandardInformation: minimum = 24; break;
    case kFileInternalInformation: case kFilePositionInformation: minimum = 8; break;
    case kFileModeInformation: case kFileAlignmentInformation: minimum = 4; break;
    case kFileNetworkOpenInformation: minimum = 56; break;
    default: return kStatusInvalidInfoClass;
  }
  if (length < minimum) return kStatusInfoLengthMismatch;
  Open* file = Find(handle);
  if (!file) return kStatusInvalidHandle;
  std::memset(g.host(info), 0, length);
  Stat s;
  if (info_class == kFileBasicInformation || info_class == kFileStandardInformation ||
      info_class == kFileNetworkOpenInformation) {
    s = StatOf(file->host);
  }
  switch (info_class) {
    case kFileBasicInformation:
      for (uint32_t i = 0; i < 4; ++i) g.Store64(info + 8 * i, s.times[i]);
      g.Store32(info + 32, s.attributes);
      break;
    case kFileStandardInformation:
      g.Store64(info, s.allocation);
      g.Store64(info + 8, s.size);
      g.Store32(info + 16, 1);
      g.Store8(info + 20, file->delete_on_close ? 1 : 0);
      g.Store8(info + 21, file->directory ? 1 : 0);
      break;
    case kFileInternalInformation:
      g.Store64(info, std::hash<std::string>{}(Lower(Canonical(file->guest))));
      break;
    case kFilePositionInformation:
      g.Store64(info, file->position);
      break;
    case kFileNetworkOpenInformation:
      StoreNetworkOpen(g, info, s);
      break;
    case kFileModeInformation:
      g.Store32(info, file->mode);
      break;
    default:
      break;  // alignment: 0
  }
  StoreStatus(g, io_status, kStatusSuccess, minimum);
  return kStatusSuccess;
}

void FileSystem::LogUnapplied(const Open& file, const std::string& what) {
  if (log_ && log_unapplied_++ < 32) log_("files: set information of " + file.guest + ": " + what);
}

uint32_t FileSystem::SetBasic(Guest g, const Open& file, uint32_t info) {
  return SetBasic(file, {g.Load64(info), g.Load64(info + 8), g.Load64(info + 16)}, g.Load64(info + 24), g.Load32(info + 32));
}
uint32_t FileSystem::SetBasic(const Open& file, const std::array<uint64_t, 3>& asked, uint64_t change, uint32_t attributes) {
  uint64_t times[3];
  std::string left;
  for (uint32_t i = 0; i < 3; ++i) {
    times[i] = asked[i];
    if (int64_t(times[i]) < 0) {
      left += " time " + Hex(uint32_t(times[i] >> 32)) + Hex(uint32_t(times[i]));
      times[i] = 0;
    }
  }
  if (change) left += " change time";
  if (attributes & ~kAttributesKnown) left += " attributes " + Hex(attributes);
  const bool nothing = !times[0] && !times[1] && !times[2] && !attributes;
  if (!nothing && file.host.empty()) left += " times and attributes of a device";
  if (!left.empty()) LogUnapplied(file, "not applied:" + left);
  if (nothing || file.host.empty()) return kStatusSuccess;
  if (file.mount->read_only) return kStatusAccessDenied;
  if (file.directory) changes_.fetch_add(1, std::memory_order_acq_rel);  // the names kept go by the directory's time
  if (HostFileSetBasic(file.host, times, attributes)) return kStatusSuccess;
  LogUnapplied(file, "refused by the host (" + file.host.string() + ")");
  return kStatusAccessDenied;
}

uint32_t FileSystem::SetInformation(Guest g, uint32_t handle, uint32_t io_status, uint32_t info, uint32_t length, uint32_t info_class) {
  uint32_t minimum;
  switch (info_class) {
    case kFileBasicInformation: minimum = 40; break;
    case kFileRenameInformation: minimum = 16; break;
    case kFileDispositionInformation: minimum = 1; break;
    case kFilePositionInformation: case kFileAllocationInformation: case kFileEndOfFileInformation: minimum = 8; break;
    case kFileModeInformation: minimum = 4; break;
    case kFileCompletionInformation: minimum = 8; break;
    default: return kStatusInvalidInfoClass;
  }
  if (length < minimum) return kStatusInfoLengthMismatch;
  Open* file = Find(handle);
  if (!file) return kStatusInvalidHandle;
  uint32_t status = kStatusSuccess;
  std::error_code error;
  switch (info_class) {
    case kFileBasicInformation:
      status = SetBasic(g, *file, info);
      break;
    case kFilePositionInformation:
      file->position = g.Load64(info);
      break;
    case kFileDispositionInformation:
      if (file->mount->read_only) status = kStatusAccessDenied;
      else if (file->directory && g.Load8(info) && !std::filesystem::is_empty(file->host, error)) status = kStatusDirectoryNotEmpty;
      else file->delete_on_close = g.Load8(info) != 0;
      break;
    case kFileAllocationInformation:
    case kFileEndOfFileInformation:
      if (file->mount->read_only) {
        status = kStatusAccessDenied;
      } else if (info_class == kFileAllocationInformation && g.Load64(info) >= std::filesystem::file_size(file->host, error) &&
                 !error) {
        // An allocation that holds the file leaves its end where it is.
      } else {
        HostChanged();
        std::filesystem::resize_file(file->host, g.Load64(info), error);
        if (error) status = kStatusAccessDenied;
      }
      break;
    case kFileRenameInformation: {
      // REPLACE_EXISTING, a root directory handle, then the new name as an ANSI_STRING (same device).
      const std::string target = AnsiString(g, info + 8);
      bool parent = false;
      const std::filesystem::path to = Resolve(target, &parent);
      std::string rest_from, rest_to;
      const MountRef target_mount = MountOf(Canonical(target), rest_to);
      const bool same_volume = target_mount && (target_mount->device == file->mount->device ||
                                                (!target_mount->host.empty() && target_mount->host == file->mount->host));
      if (!parent || !same_volume) {
        status = kStatusObjectPathNotFound;
      } else if (file->mount->read_only) {
        status = kStatusAccessDenied;
      } else if (std::filesystem::exists(to, error) && !g.Load32(info)) {
        status = kStatusObjectNameCollision;
      } else {
        HostChanged();
        std::filesystem::rename(file->host, to, error);
        if (error) status = kStatusAccessDenied;
        else {
          file->host = to;
          file->guest = target;
        }
      }
      break;
    }
    case kFileCompletionInformation: {
      // The port's handle and the key of the file's packets.
      const uint32_t port = Objects().Lookup(g.Load32(info));
      if (!port || !Objects().IsCompletionPort(g, port)) {
        status = kStatusInvalidHandle;
      } else {
        Objects().ReferenceObject(port);
        if (file->port) Objects().DereferenceObject(g, file->port);
        file->port = port;
        file->key = g.Load32(info + 4);
      }
      break;
    }
    case kFileModeInformation: {
      // A synchronous handle stays one, of either kind, and an asynchronous one stays asynchronous.
      const uint32_t mode = g.Load32(info), kind = mode & kFileSynchronousIo;
      if ((mode & ~kModeSettable) || kind == kFileSynchronousIo || file->asynchronous != (kind == 0)) {
        status = kStatusInvalidParameter;
      } else {
        file->mode = (file->mode & ~kModeSettable) | mode;
      }
      break;
    }
    default:
      break;
  }
  StoreStatus(g, io_status, status, status ? 0 : minimum);
  return status;
}

uint32_t FileSystem::QueryFullAttributes(Guest g, uint32_t attributes, uint32_t info) {
  bool parent = false;
  HostEntry entry;
  Resolve(PathOf(g, attributes), &parent, &entry);
  if (!parent) return kStatusObjectPathNotFound;
  if (!entry.exists) return kStatusObjectNameNotFound;
  StoreNetworkOpen(g, info, StatOf(entry));
  return kStatusSuccess;
}

uint32_t FileSystem::QueryDirectory(Guest g, uint32_t handle, uint32_t io_status, uint32_t info, uint32_t length, uint32_t pattern,
                                    uint32_t restart) {
  if (length < 72) return kStatusInfoLengthMismatch;
  Open* file = Find(handle);
  if (!file) return kStatusInvalidHandle;
  if (!file->directory) return kStatusInvalidParameter;
  const std::string rule = AnsiString(g, pattern);
  // A new pattern restarts the search; the listing is taken then, sorted, so the order is the same on every host.
  if (!rule.empty() || restart || (file->listing.empty() && file->next == 0)) {
    file->pattern = rule.empty() ? (file->pattern.empty() ? "*" : file->pattern) : rule;
    file->listing.clear();
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(file->host, error)) {
      const std::string name = entry.path().filename().string();
      if (Match(file->pattern, name)) file->listing.push_back(name);
    }
    std::sort(file->listing.begin(), file->listing.end(), [](const std::string& a, const std::string& b) { return Lower(a) < Lower(b); });
    file->next = 0;
    if (file->listing.empty()) {
      StoreStatus(g, io_status, rule.empty() ? kStatusNoMoreFiles : kStatusNoSuchFile, 0);
      return rule.empty() ? kStatusNoMoreFiles : kStatusNoSuchFile;
    }
  }
  if (file->next >= file->listing.size()) {
    StoreStatus(g, io_status, kStatusNoMoreFiles, 0);
    return kStatusNoMoreFiles;
  }
  const std::string& name = file->listing[file->next];
  if (0x40 + name.size() > length) {
    StoreStatus(g, io_status, kStatusInfoLengthMismatch, 0);
    return kStatusInfoLengthMismatch;
  }
  ++file->next;
  const Stat s = StatOf(file->host / name);
  std::memset(g.host(info), 0, 0x40);
  g.Store32(info + 0, 0);
  g.Store32(info + 4, uint32_t(file->next));
  for (uint32_t i = 0; i < 4; ++i) g.Store64(info + 8 + 8 * i, s.times[i]);
  g.Store64(info + 0x28, s.size);
  g.Store64(info + 0x30, s.allocation);
  g.Store32(info + 0x38, s.attributes);
  g.Store32(info + 0x3C, uint32_t(name.size()));
  std::memcpy(g.host(info + 0x40), name.data(), name.size());
  StoreStatus(g, io_status, kStatusSuccess, length);
  return kStatusSuccess;
}

uint32_t FileSystem::QueryVolume(Guest g, uint32_t handle, uint32_t io_status, uint32_t info, uint32_t length, uint32_t info_class) {
  uint32_t minimum;
  switch (info_class) {
    case kFsVolumeInformation: minimum = 24; break;
    case kFsSizeInformation: minimum = 24; break;
    case kFsDeviceInformation: minimum = 8; break;
    case kFsAttributeInformation: minimum = 16; break;
    default: return kStatusInvalidInfoClass;
  }
  if (length < minimum) return kStatusInfoLengthMismatch;
  Open* file = Find(handle);
  if (!file) return kStatusInvalidHandle;
  std::memset(g.host(info), 0, length);
  uint32_t written = minimum;
  switch (info_class) {
    case kFsVolumeInformation:
      written = 17;  // up to the label, which is empty
      break;
    case kFsSizeInformation: {
      if (const auto& v = file->mount->volume) {
        uint32_t sectors;
        {
          std::lock_guard lock(v->mutex);
          sectors = v->sectors_per_cluster;
        }
        if (!sectors) return kStatusUnrecognizedVolume;
        const uint64_t unit = uint64_t(sectors) * 0x200;
        uint64_t used = 0;
        std::error_code error;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(file->mount->host, error)) {
          if (entry.is_regular_file(error)) used += (entry.file_size(error) + unit - 1) / unit * unit;
        }
        g.Store64(info, v->bytes / unit);
        g.Store64(info + 8, used < v->bytes ? (v->bytes - used) / unit : 0);
        g.Store32(info + 16, sectors);
        g.Store32(info + 20, 0x200);
        break;
      }
      std::error_code error;
      const auto space = std::filesystem::space(file->mount->host, error);
      const uint64_t unit = 0x200 * 32;  // 32 sectors of 512 bytes
      g.Store64(info, error ? 0 : space.capacity / unit);
      g.Store64(info + 8, error ? 0 : (file->mount->read_only ? 0 : space.available / unit));
      g.Store32(info + 16, 32);
      g.Store32(info + 20, 0x200);
      break;
    }
    case kFsDeviceInformation:
      g.Store32(info, 0x7);  // FILE_DEVICE_DISK
      break;
    case kFsAttributeInformation: {
      static const char kName[] = "FATX";
      g.Store32(info, 0);
      g.Store32(info + 4, 255);
      g.Store32(info + 8, 4);
      if (length >= 12 + 4) {
        std::memcpy(g.host(info + 12), kName, 4);
        written = 16;
      }
      break;
    }
    default:
      break;
  }
  StoreStatus(g, io_status, kStatusSuccess, written);
  return kStatusSuccess;
}

uint32_t FileSystem::Flush(Guest g, uint32_t handle, uint32_t io_status) {
  if (!Find(handle)) return kStatusInvalidHandle;
  StoreStatus(g, io_status, kStatusSuccess, 0);
  return kStatusSuccess;
}

bool FileSystem::OnClose(uint32_t object) {
  bool link;
  {
    std::unique_lock lock(links_mutex_);
    link = link_objects_.erase(object) != 0;
  }
  bool remove = false;
  std::filesystem::path host;
  uint32_t port = 0;
  {
    std::lock_guard lock(open_mutex_);
    auto it = open_.find(object);
    if (it == open_.end()) return link;
    remove = it->second.delete_on_close;
    host = it->second.host;
    port = it->second.port;
    if (log_ && log_calls_) log_("files: close " + it->second.guest);
    open_.erase(it);
  }
  // Reads queued on the file go on: each holds the host file, and a close does not cancel them (CancelIo does).
  if (remove) {
    HostChanged();
    std::error_code error;
    std::filesystem::remove(host, error);
  }
  if (port) Objects().DereferenceObject(Objects().guest(), port);
  return true;
}

// --- overlapped reads ---------------------------------------------------------------------------------------------

constexpr uint32_t kStatusCancelled = 0xC0000120;
constexpr size_t kIoThreads = 1;  // one queue: reads complete in the order they were asked, as a device's queue does

struct FileSystem::Request {
  Guest g;
  uint32_t object = 0;  // the file's, for cancelling
  Open file;            // what the read needs of the open file (its host file shared: a close does not end it)
  uint64_t offset = 0;
  uint32_t buffer = 0, length = 0, event = 0, io_status = 0, port = 0, key = 0;
  IoCompletion completion;
  bool cancelled = false;  // under io_mutex_
};

uint32_t FileSystem::ReadFileOverlapped(Guest g, uint32_t handle, uint32_t event, const IoCompletion& completion,
                                        uint32_t io_status, uint32_t buffer, uint32_t length, uint32_t offset_ptr,
                                        bool& queued) {
  queued = false;
  const Open* file = Find(handle);
  const uint64_t offset = offset_ptr ? g.Load64(offset_ptr) : ~0ull;
  const bool told_when_done = event || completion.apc_routine || (file && file->port);
  if (!async_io() || !file || !file->asynchronous || file->directory || !file->host_file || !length || offset >= 0xFFFFFFFFFFFFFFFEull ||
      !told_when_done || (event && !Objects().EventHandleValid(event))) {
    return ReadFile(g, handle, event, io_status, buffer, length, offset_ptr);
  }
  auto r = std::make_shared<Request>();
  r->g = g;
  r->object = Objects().Lookup(handle);
  r->file.host = file->host;
  r->file.guest = file->guest;
  r->file.mount = file->mount;
  r->file.host_file = file->host_file;
  r->offset = offset;
  r->buffer = buffer;
  r->length = length;
  r->event = event;
  r->io_status = io_status;
  r->port = file->port;
  r->key = file->key;
  r->completion = completion;
  if (r->port) Objects().ReferenceObject(r->port);
  if (r->completion.apc_routine && r->completion.thread) Objects().ReferenceObject(r->completion.thread);
  if (r->object) {
    Objects().ReferenceObject(r->object);
    Objects().ResetEvent(Objects().guest(), r->object);
  }
  if (event) Objects().NtClearEvent(g, event);
  {
    std::lock_guard lock(io_mutex_);
    while (io_threads_.size() < kIoThreads) io_threads_.emplace_back([this] { IoThread(); });
    io_queue_.push_back(std::move(r));
    ++io_in_flight_;
  }
  reads_queued_.fetch_add(1, std::memory_order_relaxed);
  io_work_.notify_one();
  queued = true;
  return kStatusPending;
}

void FileSystem::IoThread() {
  for (;;) {
    std::shared_ptr<Request> r;
    bool cancelled = false;
    {
      std::unique_lock lock(io_mutex_);
      io_work_.wait(lock, [this] { return io_stop_ || (!io_hold_ && !io_queue_.empty()); });
      if (io_queue_.empty() || io_hold_) return;
      r = std::move(io_queue_.front());
      io_queue_.pop_front();
      cancelled = r->cancelled;
    }
    if (cancelled) {
      Complete(*r, kStatusCancelled, 0);
      continue;
    }
    BeforeGuestWrite(r->buffer, r->length);
    bool usable = false;
    const uint32_t done = ReadHost(r->file, r->offset, r->g.host(r->buffer), r->length, usable);
    LogRead(r->file, r->offset, r->length, done, usable);
    Complete(*r, !done && usable ? kStatusEndOfFile : kStatusSuccess, done);
  }
}

// The I/O status block last of what the title reads, then what wakes it.
void FileSystem::Complete(Request& r, uint32_t status, uint32_t done) {
  StoreStatus(r.g, r.io_status, status, done);
  if (r.event) Objects().NtSetEvent(r.g, r.event, 0);
  if (r.object) {
    Objects().SetEvent(Objects().guest(), r.object);
    Objects().DereferenceObject(r.g, r.object);
  }
  if (r.port) {
    Objects().QueueCompletion(r.port, r.key, r.completion.apc_context, status, done);
    Objects().DereferenceObject(r.g, r.port);
  }
  if (r.completion.apc_routine) {
    Threads().QueueIoApc(r.completion.thread, r.completion.apc_routine, r.completion.apc_context, r.io_status, kStatusPending);
    if (r.completion.thread) Objects().DereferenceObject(r.g, r.completion.thread);
  }
  {
    std::lock_guard lock(io_mutex_);
    --io_in_flight_;
  }
  io_idle_.notify_all();
}

void FileSystem::CancelQueued(uint32_t object) {
  std::lock_guard lock(io_mutex_);
  for (const auto& r : io_queue_) {
    if (r->object == object) r->cancelled = true;
  }
}

size_t FileSystem::reads_in_flight() const {
  std::lock_guard lock(io_mutex_);
  return io_in_flight_;
}

void FileSystem::HoldIo(bool hold) {
  {
    std::lock_guard lock(io_mutex_);
    io_hold_ = hold;
  }
  io_work_.notify_all();
}

void FileSystem::DrainIo() {
  std::unique_lock lock(io_mutex_);
  io_idle_.wait(lock, [this] { return io_in_flight_ == 0; });
}

// --- the Win32 file calls XAM exports, on the same open files ---------------------------------------------------

namespace {

constexpr uint32_t kInvalid = 0xFFFFFFFF;  // INVALID_HANDLE_VALUE, INVALID_FILE_ATTRIBUTES, INVALID_SET_FILE_POINTER

std::string CString(Guest g, uint32_t string) {
  return string ? std::string(reinterpret_cast<const char*>(g.host(string))) : std::string();
}

// The attributes, three times and size of WIN32_FILE_ATTRIBUTE_DATA, the start of WIN32_FIND_DATA too (36 bytes).
void StoreAttributeData(Guest g, uint32_t at, const Stat& s) {
  g.Store32(at, s.attributes);
  for (uint32_t i = 0; i < 3; ++i) g.Store64(at + 4 + 8 * i, s.times[i]);
  g.Store32(at + 28, uint32_t(s.size >> 32));
  g.Store32(at + 32, uint32_t(s.size));
}

}  // namespace

uint32_t FileSystem::Win32CreateFile(Guest g, uint32_t name, uint32_t access, uint32_t disposition) {
  // CREATE_NEW, CREATE_ALWAYS, OPEN_EXISTING, OPEN_ALWAYS, TRUNCATE_EXISTING; anything else opens.
  static constexpr uint32_t kDispositions[] = {kOpen, kCreate, kOverwriteIf, kOpen, kOpenIf, kOverwrite};
  uint32_t handle = kInvalid, action = 0;
  OpenPath(g, CString(g, name), access, disposition < 6 ? kDispositions[disposition] : kOpen, 0, handle, action);
  return handle;
}

uint32_t FileSystem::Win32Transfer(Guest g, uint32_t handle, uint32_t buffer, uint32_t length, uint32_t done_out, uint32_t overlapped,
                                   bool write) {
  Open* file = Find(handle);
  if (!file || file->directory) {
    if (done_out && !overlapped) g.Store32(done_out, 0);
    return 0;
  }
  // With an OVERLAPPED the transfer happens at its offset (+8 low, +12 high) at once; its status and count are set.
  uint64_t offset = overlapped ? uint64_t(g.Load32(overlapped + 12)) << 32 | g.Load32(overlapped + 8) : file->position;
  uint64_t start = offset;
  uint32_t status = Transfer(g, handle, 0, 0, buffer, length, 0, write, &start);
  const uint32_t done = status == kStatusSuccess ? uint32_t(file->position - offset) : 0;
  if (status == kStatusEndOfFile) status = kStatusSuccess;  // a read at the end is a success of no bytes
  if (overlapped) {
    g.Store32(overlapped, status);
    g.Store32(overlapped + 4, done);
  } else if (done_out) {
    g.Store32(done_out, done);
  }
  return status == kStatusSuccess ? 1 : 0;
}

uint64_t FileSystem::Moved(const Open& file, uint64_t distance, uint32_t method) {
  if (method == 0) return distance;
  if (method != 2) return file.position + distance;
  std::error_code error;
  const uint64_t size = file.directory ? 0 : std::filesystem::file_size(file.host, error);
  return (error ? 0 : size) + distance;
}

uint32_t FileSystem::Win32SetFilePointer(Guest g, uint32_t handle, uint32_t low, uint32_t high_ptr, uint32_t method) {
  Open* file = Find(handle);
  if (!file) return kInvalid;
  const uint64_t distance = high_ptr ? uint64_t(g.Load32(high_ptr)) << 32 | low : uint64_t(int64_t(int32_t(low)));
  const uint64_t position = Moved(*file, distance, method);
  if (int64_t(position) < 0 || (!high_ptr && position >> 32)) return kInvalid;
  file->position = position;
  if (high_ptr) g.Store32(high_ptr, uint32_t(position >> 32));
  return uint32_t(position);
}

uint32_t FileSystem::Win32SetFilePointerEx(Guest g, uint32_t handle, uint64_t distance, uint32_t position_out, uint32_t method) {
  Open* file = Find(handle);
  if (!file) return 0;
  const uint64_t position = Moved(*file, distance, method);
  if (int64_t(position) < 0) return 0;
  file->position = position;
  if (position_out) g.Store64(position_out, position);
  return 1;
}

uint32_t FileSystem::Win32GetFileSize(Guest g, uint32_t handle, uint32_t high_out) {
  Open* file = Find(handle);
  if (!file) return kInvalid;
  std::error_code error;
  const uint64_t size = file->directory ? 0 : std::filesystem::file_size(file->host, error);
  if (high_out) g.Store32(high_out, uint32_t(size >> 32));
  return uint32_t(size);
}

uint32_t FileSystem::Win32GetFileSizeEx(Guest g, uint32_t handle, uint32_t size_out) {
  Open* file = Find(handle);
  if (!file) return 0;
  std::error_code error;
  const uint64_t size = file->directory ? 0 : std::filesystem::file_size(file->host, error);
  if (size_out) g.Store64(size_out, size);
  return 1;
}

uint32_t FileSystem::Win32SetEndOfFile(uint32_t handle) {
  Open* file = Find(handle);
  if (!file || file->directory || file->mount->read_only) return 0;
  std::error_code error;
  HostChanged();
  std::filesystem::resize_file(file->host, file->position, error);
  return error ? 0 : 1;
}

uint32_t FileSystem::Win32FlushFileBuffers(uint32_t handle) { return Find(handle) ? 1 : 0; }

uint32_t FileSystem::Win32DeleteFile(Guest g, uint32_t name) {
  std::string rest;
  const std::string guest = CString(g, name);
  const MountRef mount = MountOf(Canonical(guest), rest);
  const std::filesystem::path host = Resolve(guest);
  std::error_code error;
  if (!mount || mount->read_only || host.empty() || !std::filesystem::is_regular_file(host, error)) return 0;
  HostChanged();
  return std::filesystem::remove(host, error) ? 1 : 0;
}

uint32_t FileSystem::Win32CreateDirectory(Guest g, uint32_t name) {
  std::string rest;
  const std::string guest = CString(g, name);
  const MountRef mount = MountOf(Canonical(guest), rest);
  bool parent = false;
  const std::filesystem::path host = Resolve(guest, &parent);
  std::error_code error;
  if (!mount || mount->read_only || !parent || std::filesystem::exists(host, error)) return 0;
  changes_.fetch_add(1, std::memory_order_acq_rel);
  return std::filesystem::create_directory(host, error) ? 1 : 0;
}

uint32_t FileSystem::Win32MoveFile(Guest g, uint32_t from, uint32_t to) {
  std::string rest;
  const std::string source = CString(g, from), target = CString(g, to);
  const MountRef mount = MountOf(Canonical(source), rest);
  bool parent = false;
  const std::filesystem::path from_host = Resolve(source), to_host = Resolve(target, &parent);
  std::error_code error;
  if (!mount || mount->read_only || MountOf(Canonical(target), rest) != mount || from_host.empty() ||
      !std::filesystem::exists(from_host, error) || !parent || std::filesystem::exists(to_host, error)) {
    return 0;  // MoveFile never replaces an existing file
  }
  HostChanged();
  std::filesystem::rename(from_host, to_host, error);
  return error ? 0 : 1;
}

uint32_t FileSystem::Win32CopyFile(Guest g, uint32_t from, uint32_t to, uint32_t fail_if_exists) {
  std::string rest;
  const std::string source = CString(g, from), target = CString(g, to);
  const MountRef mount = MountOf(Canonical(target), rest);
  bool parent = false;
  const std::filesystem::path from_host = Resolve(source), to_host = Resolve(target, &parent);
  std::error_code error;
  if (from_host.empty() || !std::filesystem::is_regular_file(from_host, error) || !mount || mount->read_only || !parent) return 0;
  const auto options = fail_if_exists ? std::filesystem::copy_options::none : std::filesystem::copy_options::overwrite_existing;
  HostChanged();
  return std::filesystem::copy_file(from_host, to_host, options, error) ? 1 : 0;
}

uint32_t FileSystem::Win32GetFileAttributes(Guest g, uint32_t name) {
  const std::filesystem::path host = Resolve(CString(g, name));
  std::error_code error;
  if (host.empty() || !std::filesystem::exists(host, error)) return kInvalid;
  return StatOf(host).attributes;
}

uint32_t FileSystem::Win32GetFileAttributesEx(Guest g, uint32_t name, uint32_t info) {
  bool parent = false;
  HostEntry entry;
  Resolve(CString(g, name), &parent, &entry);
  if (!parent || !entry.exists) return 0;
  StoreAttributeData(g, info, StatOf(entry));
  return 1;
}

uint32_t FileSystem::Win32SetFileAttributes(Guest g, uint32_t name, uint32_t attributes) {
  uint32_t handle = kInvalid, action = 0;
  if (OpenPath(g, CString(g, name), 0x100100, kOpen, 0x4020, handle, action) != kStatusSuccess) return 0;
  const uint32_t status = SetBasic(*Find(handle), {}, 0, (attributes & 0x3127) | kAttributeNormal);
  Objects().Close(handle);
  return status == kStatusSuccess ? 1 : 0;
}

uint32_t FileSystem::Win32SetFileTime(Guest g, uint32_t handle, uint32_t creation, uint32_t access, uint32_t write) {
  const Open* file = Find(handle);
  if (!file) return 0;
  const auto time = [&](uint32_t at) { return at ? g.Load64(at) : 0; };
  return SetBasic(*file, {time(creation), time(access), time(write)}, 0, 0) == kStatusSuccess ? 1 : 0;
}

uint32_t FileSystem::Win32GetDiskFreeSpace(Guest g, uint32_t name, uint32_t free_to_caller, uint32_t total, uint32_t free) {
  std::string rest;
  const std::string guest = CString(g, name);
  const MountRef mount = MountOf(Canonical(guest), rest);
  const std::filesystem::path host = Resolve(guest);
  std::error_code error;
  if (!mount || host.empty() || !std::filesystem::exists(host, error)) return 0;
  const auto space = std::filesystem::space(mount->host, error);
  const uint64_t capacity = error ? 0 : space.capacity, available = error || mount->read_only ? 0 : space.available;
  for (const auto& [at, value] : {std::pair{free_to_caller, available}, std::pair{total, capacity}, std::pair{free, available}}) {
    if (at) g.Store64(at, value);
  }
  return 1;
}

uint32_t FileSystem::Win32FindFirstFile(Guest g, uint32_t name, uint32_t data) {
  const std::string path = CString(g, name);
  const size_t slash = path.find_last_of('\\');
  const std::string directory = slash == std::string::npos ? std::string() : path.substr(0, slash);
  const std::string pattern = slash == std::string::npos ? path : path.substr(slash + 1);
  uint32_t handle = kInvalid, action = 0;
  if (OpenPath(g, directory, 0x1, kOpen, kFileDirectoryFile, handle, action) != kStatusSuccess) return kInvalid;
  Open* file = Find(handle);
  file->pattern = pattern.empty() ? "*" : pattern;
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(file->host, error)) {
    const std::string entry_name = entry.path().filename().string();
    if (Match(file->pattern, entry_name)) file->listing.push_back(entry_name);
  }
  std::sort(file->listing.begin(), file->listing.end(), [](const std::string& a, const std::string& b) { return Lower(a) < Lower(b); });
  if (!Win32FindNextFile(g, handle, data)) {
    Objects().Close(handle);
    return kInvalid;
  }
  return handle;
}

uint32_t FileSystem::Win32FindNextFile(Guest g, uint32_t handle, uint32_t data) {
  Open* file = Find(handle);
  if (!file || !file->directory || file->next >= file->listing.size()) return 0;
  const std::string& entry = file->listing[file->next++];
  // WIN32_FIND_DATA (0x140 bytes): the attribute data, two reserved words, the name (260), the short name (14).
  std::memset(g.host(data), 0, 0x140);
  StoreAttributeData(g, data, StatOf(file->host / entry));
  std::memcpy(g.host(data + 0x2C), entry.data(), std::min<size_t>(entry.size(), 259));
  return 1;
}

void FileSystem::Completed(Guest g, uint32_t handle, uint32_t apc_context, uint32_t status, uint32_t io_status) {
  Open* file = Find(handle);
  if (!file || !file->port) return;
  Objects().QueueCompletion(file->port, file->key, apc_context, status, io_status ? g.Load32(io_status + 4) : 0);
}

uint32_t FileSystem::OpenSymbolicLink(Guest g, uint32_t handle_out, uint32_t attributes) {
  if (!attributes) return kStatusInvalidParameter;
  std::string name = PathOf(g, attributes);
  for (char c : name) {
    if (uint8_t(c) < 32 || uint8_t(c) >= 127) return kStatusObjectNameInvalid;
  }
  name = Lower(name);
  if (name.rfind("\\??\\", 0) == 0) name = name.substr(4);
  std::string target;
  {
    std::shared_lock lock(links_mutex_);
    const auto it = links_.find(name);
    if (it == links_.end()) return kStatusNoSuchFile;
    target = it->second;
  }
  const uint32_t object = Objects().AllocateObject(16, true);
  if (!object) return 0xC0000017;
  std::memset(g.host(object), 0, 16);
  {
    std::unique_lock lock(links_mutex_);
    link_objects_[object] = std::move(target);
  }
  const uint32_t handle = Objects().OpenHandle(object);
  if (handle_out) g.Store32(handle_out, handle);
  return kStatusSuccess;
}

uint32_t FileSystem::QuerySymbolicLink(Guest g, uint32_t handle, uint32_t target) {
  const uint32_t object = Objects().Lookup(handle);
  std::shared_lock lock(links_mutex_);
  const auto it = link_objects_.find(object);
  if (it == link_objects_.end()) return kStatusNoSuchFile;
  const uint16_t length = uint16_t(std::min<size_t>(g.Load16(target + 2), it->second.size()));
  if (length) std::memcpy(g.host(g.Load32(target + 4)), it->second.data(), length);
  g.Store16(target, length);
  return kStatusSuccess;
}

}  // namespace any360::sys
