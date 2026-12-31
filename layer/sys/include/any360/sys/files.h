// The file system: guest devices mounted on host directories, the kernel's symbolic links ("game:", "\??\D:"), and
// the Nt* file calls on top. Guest paths are case-insensitive and resolved component by component against the host,
// so a title's data works the same on case-sensitive hosts. A device mounted read-only refuses write access.
// Open files are objects of the object manager (handles from the same table, closed by NtClose).
#pragma once

#include <functional>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <thread>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <shared_mutex>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "guest.h"
#include "instance.h"

namespace any360::sys {

// Statuses of the file calls.
constexpr uint32_t kStatusNoMoreFiles = 0x80000006, kStatusInvalidInfoClass = 0xC0000003,
                   kStatusInfoLengthMismatch = 0xC0000004, kStatusNoSuchFile = 0xC000000F, kStatusEndOfFile = 0xC0000011,
                   kStatusObjectNameInvalid = 0xC0000033, kStatusObjectNameNotFound = 0xC0000034,
                   kStatusObjectNameCollision = 0xC0000035, kStatusObjectPathNotFound = 0xC000003A,
                   kStatusFileIsADirectory = 0xC00000BA, kStatusNotADirectory = 0xC0000103,
                   kStatusDirectoryNotEmpty = 0xC0000101, kStatusUnrecognizedVolume = 0xC000014F;
// A hard drive cache partition (Cache0, Cache1): its length, and the bytes of its first block kept as its header.
constexpr uint64_t kCachePartitionBytes = 0x80000000;
constexpr size_t kVolumeHeaderBytes = 0x1000;
constexpr size_t kKeptDeviceBytes = 0x1000;
// The sectors a cluster of the FATX header at `header` ("XTAF", serial, sectors a cluster: big-endian words); 0 when
// it is not one.
inline uint32_t FatxSectorsPerCluster(const uint8_t* header) {
  if (header[0] != 'X' || header[1] != 'T' || header[2] != 'A' || header[3] != 'F') return 0;
  return uint32_t(header[8]) << 24 | uint32_t(header[9]) << 16 | uint32_t(header[10]) << 8 | header[11];
}
// Creation dispositions, the action reported in the I/O status block, create options, attributes.
enum Disposition : uint32_t { kSupersede = 0, kOpen = 1, kCreate = 2, kOpenIf = 3, kOverwrite = 4, kOverwriteIf = 5 };
enum Action : uint32_t { kSuperseded = 0, kOpened = 1, kCreated = 2, kOverwritten = 3, kExists = 4, kDoesNotExist = 5 };
constexpr uint32_t kFileDirectoryFile = 0x1, kFileNonDirectoryFile = 0x40, kFileDeleteOnClose = 0x1000,
                   kFileSynchronousIo = 0x30;  // FILE_SYNCHRONOUS_IO_ALERT | FILE_SYNCHRONOUS_IO_NONALERT
constexpr uint32_t kAttributeReadOnly = 0x1, kAttributeDirectory = 0x10, kAttributeNormal = 0x80;
// Information classes.
enum FileInfo : uint32_t {
  kFileDirectoryInformation = 1, kFileBasicInformation = 4, kFileStandardInformation = 5, kFileInternalInformation = 6,
  kFileRenameInformation = 10, kFileDispositionInformation = 13, kFilePositionInformation = 14, kFileModeInformation = 16,
  kFileAlignmentInformation = 17, kFileAllocationInformation = 19, kFileEndOfFileInformation = 20, kFileCompletionInformation = 30,
  kFileNetworkOpenInformation = 34
};
enum VolumeInfo : uint32_t { kFsVolumeInformation = 1, kFsSizeInformation = 3, kFsDeviceInformation = 4, kFsAttributeInformation = 5 };

class FileSystem {
 public:
  FileSystem();
  ~FileSystem();
  void Reset();

  // Overlapped reads. An NtReadFile on a handle opened without FILE_SYNCHRONOUS_IO_* and given its offset goes to the
  // layer's I/O thread, which takes the reads one after the other in the order asked, and answers STATUS_PENDING at
  // once, when something tells the title it ended (an event, an APC routine, or a completion port the file is bound
  // to); when its bytes are in (the guest write hook told first), the I/O status block is written, then the event set,
  // the completion port's packet queued and the APC routine queued on the thread that asked. Synchronous handles, reads
  // at the file's position, NtReadFileScatter and XAM's Win32 ReadFile complete inside their call, as before. On by
  // default; off (SetAsyncIo(false)): every read completes inside its call.
  struct IoCompletion {
    // thread: the KTHREAD the APC goes to, referenced until the APC is queued.
    uint32_t apc_routine = 0, apc_context = 0, thread = 0;
  };
  void SetAsyncIo(bool on) { async_io_.store(on, std::memory_order_relaxed); }
  bool async_io() const { return async_io_.load(std::memory_order_relaxed); }
  // NtReadFile with its completion. `queued`: the read went to the I/O threads, whose completion is all theirs;
  // otherwise it completed in the call and the caller completes it (APC, port packet) as for any read.
  uint32_t ReadFileOverlapped(Guest g, uint32_t handle, uint32_t event, const IoCompletion& completion, uint32_t io_status,
                              uint32_t buffer, uint32_t length, uint32_t offset_ptr, bool& queued);
  // Reads queued and not completed yet; reads queued since the start.
  size_t reads_in_flight() const;
  uint64_t reads_queued() const { return reads_queued_.load(std::memory_order_relaxed); }
  // Until no read is in flight.
  void DrainIo();
  // While held, the I/O threads take no queued read (a cancellation or a close then finds them all queued).
  void HoldIo(bool hold);
  // `device` is a guest device path ("\Device\Cdrom0", "\Device\Harddisk0\Partition1").
  void Mount(std::string_view device, const std::filesystem::path& host, bool read_only);
  // A raw device titles probe and format but need not keep (the hard drive's Partition0, Cache0, Cache1, as the
  // reference answers them): the device opens, reads and writes succeed and transfer nothing.
  void MountNull(std::string_view device);
  // A raw device whose first kKeptDeviceBytes bytes are kept in `file` from one run to the next (the hard drive's
  // Partition0, where XAPI's cache code keeps the signed block that says which title each cache partition holds). A
  // write is in the file when the call returns; bytes never written, and those past the kept ones, read as zeros.
  void MountKept(std::string_view device, const std::filesystem::path& file);
  // A hard drive cache (utility) partition kept in the host folder `host` for `bytes` bytes. Opened as the device
  // itself it is the raw partition a title formats: a FATX header written at offset 0 empties the folder and sets the
  // cluster size FsSizeInformation reports, the header kept beside the folder (`host` + ".header") and read back at
  // offset 0; other raw reads give zeros and other raw writes move nothing. Opened as a directory, or a path under
  // it, it is the folder. Unformatted, the volume's size query answers STATUS_UNRECOGNIZED_VOLUME. `file_system`,
  // when given, names the same volume as the file system device XAPI's utility drive mounts on it
  // ("\Device\cache1" over "\Device\Harddisk0\Cache1"), the target of the title's cache: link.
  void MountVolume(std::string_view device, const std::filesystem::path& host, uint64_t bytes,
                   std::string_view file_system = {});
  // A symbolic link from a DOS name ("game:", "\??\D:") to a device path.
  void Link(std::string_view link, std::string_view target);
  // The device's entry is set aside, not freed: mounted again on the same folder with the same rights, it comes back
  // as it was (the last kParked unmounted entries, and as many removed links, are kept).
  void Unmount(std::string_view device);
  bool HasLink(std::string_view link) const;  // whether a DOS name ("<name>:") is linked
  // NtCancelIoFile: the handle's queued reads that have not started complete with STATUS_CANCELLED (a started
  // one completes as it ends); STATUS_SUCCESS for an open file's handle, STATUS_INVALID_HANDLE otherwise.
  uint32_t CancelIo(uint32_t handle);
  // Whether `device` (any case) is mounted, writable, on the folder `root` / `type` / `name` (ASCII parts), compared
  // in place: no host path is built.
  bool IsMountedOn(std::string_view device, const std::filesystem::path& root, std::string_view type,
                   std::string_view name) const;
  void Unlink(std::string_view link);

  // ObCreateSymbolicLink / ObDeleteSymbolicLink: ANSI_STRING pointers.
  uint32_t CreateSymbolicLink(Guest g, uint32_t link, uint32_t target);
  uint32_t DeleteSymbolicLink(Guest g, uint32_t link);
  // NtOpenSymbolicLinkObject: a handle on a link by its name ("\??\D:" or "D:"); STATUS_NO_SUCH_FILE when there is
  // none. NtQuerySymbolicLinkObject: its target into an ANSI_STRING, up to the buffer's maximum length.
  uint32_t OpenSymbolicLink(Guest g, uint32_t handle_out, uint32_t attributes);
  uint32_t QuerySymbolicLink(Guest g, uint32_t handle, uint32_t target);

  uint32_t CreateFile(Guest g, uint32_t handle_out, uint32_t access, uint32_t attributes, uint32_t io_status, uint32_t file_attributes,
                      uint32_t disposition, uint32_t options);
  uint32_t ReadFile(Guest g, uint32_t handle, uint32_t event, uint32_t io_status, uint32_t buffer, uint32_t length, uint32_t offset_ptr);
  // NtReadFileScatter: `length` bytes into the 4 KB pages listed (one 32-bit pointer each) at `segments`.
  uint32_t ReadFileScatter(Guest g, uint32_t handle, uint32_t event, uint32_t io_status, uint32_t segments, uint32_t length,
                           uint32_t offset_ptr);
  uint32_t WriteFile(Guest g, uint32_t handle, uint32_t event, uint32_t io_status, uint32_t buffer, uint32_t length, uint32_t offset_ptr);
  // NtWriteFileGather: `length` bytes from the 4 KB pages listed (one 32-bit pointer each) at `segments`.
  uint32_t WriteFileGather(Guest g, uint32_t handle, uint32_t event, uint32_t io_status, uint32_t segments, uint32_t length,
                           uint32_t offset_ptr);
  uint32_t QueryInformation(Guest g, uint32_t handle, uint32_t io_status, uint32_t info, uint32_t length, uint32_t info_class);
  // NtDeviceIoControlFile: the disk queries the cache (utility) partition's mount makes, answered for a
  // kCachePartitionBytes partition of 512-byte sectors (drive geometry, partition info); others are invalid.
  uint32_t DeviceIoControl(Guest g, uint32_t io_status, uint32_t code, uint32_t output, uint32_t output_length);
  // IoSynchronousDeviceIoControlRequest: the same queries, the bytes written stored at `returned` when given.
  uint32_t SynchronousDeviceIoControl(Guest g, uint32_t code, uint32_t output, uint32_t output_length, uint32_t returned);
  // NtSetInformationFile. FileBasicInformation: the times and the attributes word that are not 0 are set on the host file
  // (0: left as it is) and every later question answers them; the change time is the last write's, a negative time and
  // attributes the hard drive does not keep are left out and logged.
  uint32_t SetInformation(Guest g, uint32_t handle, uint32_t io_status, uint32_t info, uint32_t length, uint32_t info_class);
  uint32_t QueryFullAttributes(Guest g, uint32_t attributes, uint32_t info);
  uint32_t QueryDirectory(Guest g, uint32_t handle, uint32_t io_status, uint32_t info, uint32_t length, uint32_t pattern, uint32_t restart);
  uint32_t QueryVolume(Guest g, uint32_t handle, uint32_t io_status, uint32_t info, uint32_t length, uint32_t info_class);
  uint32_t Flush(Guest g, uint32_t handle, uint32_t io_status);
  uint32_t NtDeleteFile(Guest g, uint32_t attributes);

  // The Win32 file calls XAM exports (CreateFileA, ReadFile...), on the same open files and handles. They answer as
  // Win32 does (a handle or INVALID_HANDLE_VALUE, TRUE or FALSE) without setting the last error, as the reference.
  // Reads and writes with an OVERLAPPED complete at once at its offset, its status and count set.
  uint32_t Win32CreateFile(Guest g, uint32_t name, uint32_t access, uint32_t disposition);
  uint32_t Win32Transfer(Guest g, uint32_t handle, uint32_t buffer, uint32_t length, uint32_t done_out, uint32_t overlapped, bool write);
  uint32_t Win32SetFilePointer(Guest g, uint32_t handle, uint32_t low, uint32_t high_ptr, uint32_t method);
  uint32_t Win32SetFilePointerEx(Guest g, uint32_t handle, uint64_t distance, uint32_t position_out, uint32_t method);
  uint32_t Win32GetFileSize(Guest g, uint32_t handle, uint32_t high_out);
  uint32_t Win32GetFileSizeEx(Guest g, uint32_t handle, uint32_t size_out);
  uint32_t Win32SetEndOfFile(uint32_t handle);
  uint32_t Win32FlushFileBuffers(uint32_t handle);
  uint32_t Win32DeleteFile(Guest g, uint32_t name);
  uint32_t Win32CreateDirectory(Guest g, uint32_t name);
  uint32_t Win32MoveFile(Guest g, uint32_t from, uint32_t to);
  uint32_t Win32CopyFile(Guest g, uint32_t from, uint32_t to, uint32_t fail_if_exists);
  uint32_t Win32GetFileAttributes(Guest g, uint32_t name);
  uint32_t Win32GetFileAttributesEx(Guest g, uint32_t name, uint32_t info);
  uint32_t Win32SetFileAttributes(Guest g, uint32_t name, uint32_t attributes);
  // The addresses of three FILETIMEs; a null one leaves its time.
  uint32_t Win32SetFileTime(Guest g, uint32_t handle, uint32_t creation, uint32_t access, uint32_t write);
  // Free and total bytes of the drive holding a path (its host volume; none free on a read-only device).
  uint32_t Win32GetDiskFreeSpace(Guest g, uint32_t name, uint32_t free_to_caller, uint32_t total, uint32_t free);
  // A search: "<directory>\<pattern>", the matches sorted; the handle is a directory handle, closed by CloseHandle.
  uint32_t Win32FindFirstFile(Guest g, uint32_t name, uint32_t data);
  uint32_t Win32FindNextFile(Guest g, uint32_t handle, uint32_t data);

  // After an Nt* read or write on `handle`: a packet (the file's key, the APC context, the status and the count from the
  // I/O status block, 0 without one) on the completion port the file is associated with, if any.
  void Completed(Guest g, uint32_t handle, uint32_t apc_context, uint32_t status, uint32_t io_status);

  // Whether a guest path names a device mounted here (links followed); a binder sends the paths of devices it does not
  // know to another file system. With OBJECT_ATTRIBUTES, a root directory handle must be an open directory here.
  bool Knows(const std::string& guest_path) const;
  bool KnowsAttributes(Guest g, uint32_t attributes) const;

  // The host path a guest path resolves to; empty when the device or a parent directory does not exist.
  std::filesystem::path Resolve(const std::string& guest_path, bool* parent_exists = nullptr) const;
  // What Resolve found at the path's last part, from the one question it asked the host about it.
  struct HostEntry {
    bool exists = false, directory = false;
    uint64_t creation = 0, access = 0, write = 0, size = 0;
    uint32_t attributes = 0;  // those a title set, 0 when it set none
  };
  std::filesystem::path Resolve(const std::string& guest_path, bool* parent_exists, HostEntry* entry) const;
  // Called by the object manager when the last handle of an object closes.
  bool OnClose(uint32_t object);  // whether it held state for the object (a link or an open file)

 private:
  struct Mounted {
    std::string device;  // lower case
    std::filesystem::path host;
    bool read_only;
    bool null = false;  // a raw device whose opens, reads and writes succeed and move nothing (MountNull)
    struct Volume;
    std::shared_ptr<Volume> volume;  // a cache partition (MountVolume)
    struct Kept;
    std::shared_ptr<Kept> kept;  // a raw device's first bytes (MountKept)
  };
  // A mount entry is shared, never changed once listed: an open file keeps the one it was opened on, so a Mount,
  // a remount of the same device or an Unmount while it is open leaves it valid (the list itself is reordered).
  using MountRef = std::shared_ptr<const Mounted>;
  // What an open handle keeps of its host file between calls (files.cpp).
  struct HostFile;
  struct Open {
    std::filesystem::path host;
    std::string guest;
    std::shared_ptr<HostFile> host_file;  // none for a raw device
    MountRef mount;
    bool directory = false, delete_on_close = false;
    bool raw = false;  // the device itself (a null mount, or a volume opened as its partition)
    // Opened without FILE_SYNCHRONOUS_IO_*: NtReadFile / NtWriteFile complete at once but answer STATUS_PENDING, as
    // the reference does, so kernel32's overlapped ReadFile takes its pending path (Crackdown's save loader reads
    // the length back through GetOverlappedResult only on that path).
    bool asynchronous = false;
    uint32_t mode = 0;           // the create options FileModeInformation reports
    uint32_t port = 0, key = 0;  // the completion port (referenced) and the key of its packets
    uint64_t position = 0;
    std::vector<std::string> listing;  // directory entries, sorted, for the current search
    std::string pattern;
    size_t next = 0;
  };
  Open* Find(uint32_t handle);
  uint32_t SetBasic(Guest g, const Open& file, uint32_t info);
  // The creation, last access and last write times, the change time and the attributes word; 0 leaves each.
  uint32_t SetBasic(const Open& file, const std::array<uint64_t, 3>& times, uint64_t change, uint32_t attributes);
  // The position `distance` from the start (method 0), the end (2) or the current position (any other).
  static uint64_t Moved(const Open& file, uint64_t distance, uint32_t method);
  void LogUnapplied(const Open& file, const std::string& what);
  // A transfer's answer to NtReadFile / NtWriteFile: STATUS_PENDING for a completed one on an asynchronous file. A
  // completed transfer sets its event, if any, and the file object itself (a notification event's header): a title
  // that passed no event waits on the file's handle.
  uint32_t Pending(uint32_t handle, uint32_t status);
  MountRef MountOf(const std::string& device_path, std::string& rest) const;
  void AddMount(std::string_view device, const std::filesystem::path& host, bool read_only, bool null,
                std::shared_ptr<Mounted::Volume> volume = nullptr, std::shared_ptr<Mounted::Kept> kept = nullptr);
  bool KeptTransfer(Guest g, const Open& file, uint32_t buffer, uint32_t length, uint64_t offset, bool write);
  uint32_t VolumeTransfer(Guest g, const Open& file, uint32_t buffer, uint32_t length, uint64_t offset, bool write);
  std::string Canonical(const std::string& guest_path) const;
  // Canonical without allocating: in `buffer` when it fits, else in `spill`; empty for an unknown link.
  std::string_view CanonicalView(std::string_view guest_path, char (&buffer)[512], std::string& spill) const;
  // The entry `device_path` falls under (mounts_mutex_ held by the caller).
  const MountRef* FindMount(std::string_view device_path) const;
  std::string PathOf(Guest g, uint32_t attributes) const;
  uint32_t DeviceControl(Guest g, uint32_t code, uint32_t output, uint32_t output_length, uint32_t& written);
  // The file layer is about to resize, rename, remove or create host files: every handle lets go of the host file
  // it keeps open for its reads, which the host needs before it renames or removes one.
  void HostChanged();
  // Up to `length` bytes of a handle's host file from `offset`; `usable` is false when the host file cannot be
  // opened. The handle keeps the host file open for its next reads, another giving its own up where the handles
  // already keep as many as they may.
  uint32_t ReadHost(Open& file, uint64_t offset, uint8_t* to, uint32_t length, bool& usable);

 public:
  // Whether a handle keeps its host file open between its reads. Off: every read opens the host file, as before
  // the handles kept it; for telling whether a title's trouble comes from that.
  void SetKeepHostFiles(bool keep) { keep_host_files_ = keep; }
  // Directories listed (read whole from the host) to find a name that is not there as written.
  uint64_t listings_made() const { return listings_made_.load(std::memory_order_relaxed); }
  // Where the layer says what goes wrong on the host (a host file that does not open for a read: the title gets
  // nothing and no error) and how many files the title holds open at once. With `calls`, also every open and close
  // and every read that gives fewer bytes than asked, by guest path: what a title did with its files before it
  // went wrong.
  void SetLog(std::function<void(const std::string&)> log, bool calls = false) {
    log_ = std::move(log);
    log_calls_ = calls;
  }

 private:
  bool keep_host_files_ = true;
  std::function<void(const std::string&)> log_;
  bool log_calls_ = false;
  std::atomic<uint32_t> log_peak_{128};     // the next count of open files worth a line
  std::atomic<uint32_t> log_unopened_{0};   // lines written about host files that do not open
  std::atomic<uint32_t> log_unapplied_{0};  // lines written about what a title set that is not applied
  std::atomic<bool> log_gave_up_{false};    // the line about handles giving their host files up is written
  void LogOpen(const std::string& guest, uint32_t status, uint32_t handle, size_t open_now);
  void LogRead(const Open& file, uint64_t offset, uint32_t length, uint32_t done, bool usable);
  // `at`, when given, is the offset to use instead of `offset_ptr` or the file position.
  uint32_t Transfer(Guest g, uint32_t handle, uint32_t event, uint32_t io_status, uint32_t buffer, uint32_t length, uint32_t offset_ptr,
                    bool write, const uint64_t* at = nullptr);
  // Opens a guest path as NtCreateFile does: the handle (INVALID_HANDLE_VALUE on failure) and the action taken.
  uint32_t OpenPath(Guest g, const std::string& guest, uint32_t access, uint32_t disposition, uint32_t options, uint32_t& handle,
                    uint32_t& action);

  static constexpr size_t kParked = 16;
  std::vector<MountRef> mounts_;       // longest device path first
  std::vector<MountRef> parked_;       // unmounted entries, oldest first (under mounts_mutex_)
  mutable std::shared_mutex mounts_mutex_;  // the list: titles mount content on one thread while others open files
  using Links = std::map<std::string, std::string, std::less<>>;
  Links links_;  // lower-case DOS name -> device path
  std::vector<Links::node_type> parked_links_;  // removed links, oldest first (under links_mutex_)
  std::map<uint32_t, Open> open_;             // object -> open file
  // The table itself (a look-up, an insertion, a removal, a walk): titles open and close files on several threads
  // at once. An entry is its handle's, used without the lock by the calls on that handle. Never held across a call
  // into the object manager, which calls OnClose under its own lock.
  mutable std::mutex open_mutex_;
  std::map<uint32_t, std::string> link_objects_;  // object -> the target of the link it was opened on
  // links_ and link_objects_: a title links content (XamContentCreate) on one thread while others resolve paths.
  // Never held across a call into the object manager.
  mutable std::shared_mutex links_mutex_;
  // A part of a path that is not on the host as written is looked for, ignoring case, among its directory's names:
  // each directory's names kept (lower case -> as on the host) with the directory's last write time and the layer's
  // count of its own changes when they were listed, listed again when either moved.
  struct Listing {
    uint64_t stamp = 0, changes = 0;
    std::unordered_map<std::string, std::string> names;
  };
  bool FindIgnoringCase(const std::filesystem::path& directory, const std::string& part, std::string& name) const;
  mutable std::mutex listings_mutex_;
  mutable std::unordered_map<std::string, Listing> listings_;
  std::atomic<uint64_t> changes_{1};
  mutable std::atomic<uint64_t> listings_made_{0};

  // The overlapped reads (ReadFileOverlapped): a queue, the I/O threads, the reads in flight.
  struct Request;
  void IoThread();
  void Complete(Request& r, uint32_t status, uint32_t done);
  void CancelQueued(uint32_t object);
  std::atomic<bool> async_io_{true};
  std::deque<std::shared_ptr<Request>> io_queue_;
  mutable std::mutex io_mutex_;
  std::condition_variable io_work_, io_idle_;
  std::vector<std::thread> io_threads_;
  bool io_stop_ = false, io_hold_ = false;
  size_t io_in_flight_ = 0;
  std::atomic<uint64_t> reads_queued_{0};  // the layer's changes to host directories (creations, removals, renames)
};

inline FileSystem& Files() { return Instance<FileSystem>::Get(); }

}  // namespace any360::sys
