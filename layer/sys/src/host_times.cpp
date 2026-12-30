// What the file layer asks of the host through the host's own interface: a file's creation, last access and last
// write times as FILETIMEs (100 ns since 1601), its size and whether it is a directory, in one question; and a file
// open for reads at any offset; the times and attributes a title sets on a file, kept with the file itself. Kept apart
// from files.cpp so the platform headers (windows.h and its CreateFile macros) stay out of it.
#include <cstdint>
#include <filesystem>
#include <string>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>
#endif

namespace any360::sys {
namespace {

// The attributes a file of the console's hard drive keeps that a title may set: read-only, hidden, system, archive.
constexpr uint32_t kGuestAttributes = 0x27;

// What a title set that the host's own fields do not hold, kept with the file: it follows a rename, goes with a
// deletion and is there at the next start. Windows: a stream of the file, looked for only where the host file carries
// kMark. POSIX: an extended attribute, which holds a set creation time too.
struct GuestRecord {
  uint32_t attributes = 0;  // the bits set, 0 when a title set none
  uint32_t reserved = 0;
  uint64_t creation = 0;    // FILETIME, 0 when a title set none (POSIX)
};

#ifdef _WIN32
constexpr DWORD kMark = FILE_ATTRIBUTE_NOT_CONTENT_INDEXED;
constexpr DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

std::wstring RecordPath(const std::filesystem::path& path) { return path.native() + L":any360.attributes"; }

GuestRecord ReadRecord(const std::filesystem::path& path) {
  GuestRecord record;
  const HANDLE stream = CreateFileW(RecordPath(path).c_str(), GENERIC_READ | FILE_WRITE_ATTRIBUTES, kShareAll, nullptr,
                                    OPEN_EXISTING, 0, nullptr);
  if (stream == INVALID_HANDLE_VALUE) return record;
  // All ones: the reads of this handle leave the file's last access time alone.
  const FILETIME keep{0xFFFFFFFF, 0xFFFFFFFF};
  SetFileTime(stream, nullptr, &keep, nullptr);
  DWORD got = 0;
  if (!ReadFile(stream, &record, sizeof record, &got, nullptr) || got != sizeof record) record = {};
  CloseHandle(stream);
  return record;
}

bool WriteRecord(const std::filesystem::path& path, const GuestRecord& record) {
  if (!record.attributes) return DeleteFileW(RecordPath(path).c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
  const HANDLE stream = CreateFileW(RecordPath(path).c_str(), GENERIC_WRITE, kShareAll, nullptr, CREATE_ALWAYS, 0, nullptr);
  if (stream == INVALID_HANDLE_VALUE) return false;
  DWORD put = 0;
  const bool done = WriteFile(stream, &record, sizeof record, &put, nullptr) && put == sizeof record;
  CloseHandle(stream);
  return done;
}
#else
constexpr char kRecordName[] = "user.any360.attributes";
constexpr uint64_t kUnixEpoch = 116444736000000000ull;  // 1970-01-01 as a FILETIME

GuestRecord ReadRecord(const std::filesystem::path& path) {
  GuestRecord record;
#ifdef __APPLE__
  const ssize_t got = getxattr(path.c_str(), kRecordName, &record, sizeof record, 0, 0);
#else
  const ssize_t got = getxattr(path.c_str(), kRecordName, &record, sizeof record);
#endif
  return got == ssize_t(sizeof record) ? record : GuestRecord{};
}

bool WriteRecord(const std::filesystem::path& path, const GuestRecord& record) {
#ifdef __APPLE__
  return setxattr(path.c_str(), kRecordName, &record, sizeof record, 0, 0) == 0;
#else
  return setxattr(path.c_str(), kRecordName, &record, sizeof record, 0) == 0;
#endif
}

timespec HostTime(uint64_t time) {
  if (!time) return {0, UTIME_OMIT};
  const int64_t units = int64_t(time) - int64_t(kUnixEpoch);
  int64_t seconds = units / 10000000, rest = units % 10000000;
  if (rest < 0) --seconds, rest += 10000000;
  return {time_t(seconds), long(rest * 100)};
}
#endif

}  // namespace

// `guest_attributes`, when given, is what a title set on the file (HostFileSetBasic), 0 when it set none.
bool HostFileStat(const std::filesystem::path& path, uint64_t& creation, uint64_t& access, uint64_t& write, uint64_t& size,
                  bool& directory, uint32_t* guest_attributes) {
  if (guest_attributes) *guest_attributes = 0;
#ifdef _WIN32
  WIN32_FILE_ATTRIBUTE_DATA data;
  if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return false;
  auto join = [](const FILETIME& t) { return uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime; };
  creation = join(data.ftCreationTime);
  access = join(data.ftLastAccessTime);
  write = join(data.ftLastWriteTime);
  size = uint64_t(data.nFileSizeHigh) << 32 | data.nFileSizeLow;
  directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
  if (guest_attributes && (data.dwFileAttributes & kMark)) *guest_attributes = ReadRecord(path).attributes;
  return true;
#else
  struct stat s;
  if (stat(path.c_str(), &s) != 0) return false;
  size = uint64_t(s.st_size);
  directory = S_ISDIR(s.st_mode);
  auto join = [](const timespec& t) { return uint64_t(t.tv_sec) * 10000000ull + uint64_t(t.tv_nsec) / 100 + 116444736000000000ull; };
#ifdef __APPLE__
  access = join(s.st_atimespec);
  write = join(s.st_mtimespec);
#else
  access = join(s.st_atim);
  write = join(s.st_mtim);
#endif
  creation = write;  // no creation time on every POSIX file system
  if (guest_attributes) {
    const GuestRecord record = ReadRecord(path);
    *guest_attributes = record.attributes;
    if (record.creation) creation = record.creation;
  }
  return true;
#endif
}

// Sets a file's or a directory's creation, last access and last write times (FILETIMEs, 0: left as it is) and its
// attributes (0: left; the guest's bits of the word are kept, none of them is a normal file). False when the host
// refuses a part; what it takes is set.
bool HostFileSetBasic(const std::filesystem::path& path, const uint64_t (&times)[3], uint32_t attributes) {
#ifdef _WIN32
  if (!times[0] && !times[1] && !times[2] && !(attributes & kGuestAttributes)) {
    // Back to a normal file: nothing to do for one that is.
    const DWORD now = GetFileAttributesW(path.c_str());
    if (now != INVALID_FILE_ATTRIBUTES && !(now & kMark)) return true;
  }
  const HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, kShareAll, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  FILE_BASIC_INFO info{}, now{};
  info.CreationTime.QuadPart = LONGLONG(times[0]);
  info.LastAccessTime.QuadPart = LONGLONG(times[1]);
  info.LastWriteTime.QuadPart = LONGLONG(times[2]);
  bool done = true;
  if (attributes) {
    const uint32_t bits = attributes & kGuestAttributes;
    done = GetFileInformationByHandleEx(file, FileBasicInfo, &now, sizeof now) != 0;
    const bool marked = (now.FileAttributes & kMark) != 0;
    if (done && (marked ? !bits || ReadRecord(path).attributes != bits : bits != 0)) {
      done = WriteRecord(path, {bits});
      // Writing the record moves the file's own times.
      if (!times[1]) info.LastAccessTime = now.LastAccessTime;
      if (!times[2]) info.LastWriteTime = now.LastWriteTime;
      const DWORD host = bits && done ? now.FileAttributes | kMark : now.FileAttributes & ~kMark;
      info.FileAttributes = host ? host : FILE_ATTRIBUTE_NORMAL;
    }
  }
  if (!SetFileInformationByHandle(file, FileBasicInfo, &info, sizeof info)) done = false;
  CloseHandle(file);
  return done;
#else
  bool done = true;
  if (attributes || times[0]) {
    const GuestRecord now = ReadRecord(path);
    GuestRecord record = now;
    if (attributes) record.attributes = attributes & kGuestAttributes;
    if (times[0]) record.creation = times[0];
    if (record.attributes != now.attributes || record.creation != now.creation) done = WriteRecord(path, record);
  }
  if (times[1] || times[2]) {
    const timespec set[2] = {HostTime(times[1]), HostTime(times[2])};
    if (utimensat(AT_FDCWD, path.c_str(), set, 0) != 0) done = false;
  }
  return done;
#endif
}

// A host file open for reads: the host's own handle, not a stream of the C library, of which a process holds 512
// at most with MSVC's. -1 when it does not open. Whoever else opens, writes, renames or removes the file may.
intptr_t HostFileOpen(const std::filesystem::path& path) {
#ifdef _WIN32
  const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  return file == INVALID_HANDLE_VALUE ? -1 : intptr_t(file);
#else
  return open(path.c_str(), O_RDONLY | O_CLOEXEC);
#endif
}

// Up to `length` bytes from `offset`, the file as it is on the host at this moment; fewer at its end. No position
// is kept: any thread may read at any offset.
uint32_t HostFileRead(intptr_t file, uint64_t offset, uint8_t* to, uint32_t length) {
  uint32_t done = 0;
  while (done < length) {
#ifdef _WIN32
    OVERLAPPED at{};
    at.Offset = DWORD(offset + done);
    at.OffsetHigh = DWORD((offset + done) >> 32);
    DWORD got = 0;
    if (!ReadFile(HANDLE(file), to + done, length - done, &got, &at) || !got) break;
#else
    const ssize_t got = pread(int(file), to + done, length - done, off_t(offset + done));
    if (got <= 0) break;
#endif
    done += uint32_t(got);
  }
  return done;
}

void HostFileClose(intptr_t file) {
#ifdef _WIN32
  CloseHandle(HANDLE(file));
#else
  close(int(file));
#endif
}

bool HostFileTimes(const std::filesystem::path& path, uint64_t& creation, uint64_t& access, uint64_t& write) {
  uint64_t size = 0;
  bool directory = false;
  return HostFileStat(path, creation, access, write, size, directory, nullptr);
}

}  // namespace any360::sys
