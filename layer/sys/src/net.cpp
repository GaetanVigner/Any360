#include "any360/sys/net.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"
#include "any360/sys/xam.h"
#include "any360/sys/xam_messages.h"
#include "host_sockets.h"

namespace any360::sys {

namespace {

// One component of a dotted address: decimal, 0x hexadecimal or 0 octal, as the BSD / Winsock parser reads it.
bool Component(const char*& p, uint32_t& value) {
  uint32_t base = 10;
  if (*p == '0') {
    ++p;
    if (*p == 'x' || *p == 'X') {
      base = 16;
      ++p;
    } else {
      base = 8;
    }
  }
  value = 0;
  bool digits = base != 10;  // "0" alone is a valid octal component
  for (;; ++p) {
    uint32_t d;
    if (*p >= '0' && *p <= '9') d = uint32_t(*p - '0');
    else if (base == 16 && *p >= 'a' && *p <= 'f') d = uint32_t(*p - 'a' + 10);
    else if (base == 16 && *p >= 'A' && *p <= 'F') d = uint32_t(*p - 'A' + 10);
    else break;
    if (d >= base) return false;
    value = value * base + d;
    digits = true;
  }
  return digits;
}

}  // namespace

uint32_t NetDll_inet_addr(Guest g, uint32_t string) {
  if (!string) return 0xFFFFFFFF;
  const char* p = reinterpret_cast<const char*>(g.host(string));
  if (!*p) return 0;
  uint32_t parts[4];
  int n = 0;
  for (;;) {
    if (n == 4 || !Component(p, parts[n])) return 0xFFFFFFFF;
    ++n;
    if (*p != '.') break;
    ++p;
  }
  // Trailing blanks are allowed; anything else is not.
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '\f' || *p == '\v') ++p;
  if (*p) return 0xFFFFFFFF;
  uint32_t address = parts[n - 1];
  const uint32_t limit = n == 1 ? 0xFFFFFFFF : n == 2 ? 0xFFFFFF : n == 3 ? 0xFFFF : 0xFF;
  if (address > limit) return 0xFFFFFFFF;
  for (int i = 0; i < n - 1; ++i) {
    if (parts[i] > 0xFF) return 0xFFFFFFFF;
    address |= parts[i] << (24 - 8 * i);
  }
  return address;
}

void NetDll_XNetInAddrToString(Guest g, uint32_t in_addr, uint32_t out, uint32_t size) {
  // Offline, the reference's placeholder; with the network, the dotted address (the register holds it big-endian).
  char text[16] = "666.666.666.666";
  uint32_t length = 15;
  if (Net().mode() != Network::Mode::kOff) {
    length = 0;
    for (int shift = 24; shift >= 0; shift -= 8) {
      const uint32_t octet = (in_addr >> shift) & 0xFF;
      if (octet >= 100) text[length++] = char('0' + octet / 100);
      if (octet >= 10) text[length++] = char('0' + octet / 10 % 10);
      text[length++] = char('0' + octet % 10);
      if (shift) text[length++] = '.';
    }
  }
  if (!size) return;
  const uint32_t n = std::min<uint32_t>(size - 1, length);
  std::memcpy(g.host(out), text, n);
  g.Store8(out + n, 0);
}

// --- sockets ------------------------------------------------------------------------------------------------------

namespace {

constexpr uint32_t kSocketError = 0xFFFFFFFF;  // SOCKET_ERROR, INVALID_SOCKET
constexpr uint32_t kWsaEInval = 10022, kWsaENotSock = 10038, kWsaEFault = 10014, kWsaENoProtoOpt = 10042,
                   kWsaESockTNoSupport = 10044, kWsaEAfNoSupport = 10047, kWsaENetDown = 10050, kWsaENotConn = 10057,
                   kWsaEInProgress = 10036,
                   kWsaENoBufs = 10055;
constexpr uint32_t kAfInet = 2, kSockStream = 1, kSockDgram = 2, kIpprotoTcp = 6, kIpprotoUdp = 17, kIpprotoVdp = 254;
constexpr uint32_t kSolSocket = 0xFFFF, kSoReuseAddr = 0x4, kSoKeepAlive = 0x8, kSoBroadcast = 0x20, kSoLinger = 0x80,
                   kSoDontLinger = 0xFFFFFF7F, kSoExclusiveAddrUse = 0xFFFFFFFB, kSoSndBuf = 0x1001, kSoRcvBuf = 0x1002,
                   kSoSndTimeo = 0x1005, kSoRcvTimeo = 0x1006, kSoError = 0x1007, kSoType = 0x1008,
                   kSoConsoleSecure1 = 0x5801, kSoConsoleSecure2 = 0x5802, kTcpNoDelay = 1;
constexpr uint32_t kFionbio = 0x8004667E, kFionread = 0x4004667F;
// 127.0.0.1 and 255.255.255.255 as the 32 bits of an address in network order, read as the host reads memory.
const uint32_t kLoopback = [] {
  const uint8_t bytes[4] = {127, 0, 0, 1};
  uint32_t v;
  std::memcpy(&v, bytes, 4);
  return v;
}();
constexpr uint32_t kBroadcast = 0xFFFFFFFF;

void SetError(uint32_t error) { XamState().WsaSetLastError(error); }

uint32_t Fail(uint32_t error) {
  SetError(error);
  return kSocketError;
}

// A port in network order (as the host's sockets take it) from a value, and back.
uint16_t NetworkOrder(uint16_t value) {
  const uint8_t bytes[2] = {uint8_t(value >> 8), uint8_t(value)};
  uint16_t port;
  std::memcpy(&port, bytes, 2);
  return port;
}
uint16_t PortValue(uint16_t network_order) {
  uint8_t bytes[2];
  std::memcpy(bytes, &network_order, 2);
  return uint16_t(bytes[0] << 8 | bytes[1]);
}

// A guest sockaddr_in: family (16 bits, big-endian), port and address in network order. The port comes out as the
// host's (SwapPrivilegedPort, net.h), in network order.
bool ReadAddress(Guest g, uint32_t name, uint32_t length, uint32_t& address, uint16_t& port) {
  if (!name || length < 8) return false;
  port = NetworkOrder(SwapPrivilegedPort(g.Load16(name + 2)));
  std::memcpy(&address, g.host(name + 4), 4);
  return g.Load16(name) == kAfInet;
}

// A host address (port in network order) as the guest's sockaddr_in: the port back to the guest's.
void WriteAddress(Guest g, uint32_t name, uint32_t length_ptr, uint32_t address, uint16_t port) {
  if (!name) return;
  if (length_ptr && g.Load32(length_ptr) < 16) return;
  g.Store16(name, kAfInet);
  g.Store16(name + 2, SwapPrivilegedPort(PortValue(port)));
  std::memcpy(g.host(name + 4), &address, 4);
  std::memset(g.host(name + 8), 0, 8);
  if (length_ptr) g.Store32(length_ptr, 16);
}

uint32_t ReadValue(Guest g, uint32_t value, uint32_t length) {
  if (!value || !length) return 0;
  return length == 1 ? g.Load8(value) : length == 2 ? g.Load16(value) : g.Load32(value);
}


}  // namespace


bool Network::Off() {
  if (mode_ != Mode::kOff) return false;
  SetError(kWsaENetDown);
  return true;
}

Network::Entry* Network::Find(uint32_t s) {
  std::lock_guard lock(mutex_);
  auto it = sockets_.find(s);
  if (it == sockets_.end()) {
    SetError(kWsaENotSock);
    return nullptr;
  }
  return &it->second;
}

void Network::Reset() {
  StopWatch();
  std::lock_guard lock(mutex_);
  operations_.clear();
  for (auto& [s, entry] : sockets_) host_net::Close(entry.host);
  sockets_.clear();
  key_count_ = connected_count_ = 0;
}

void Network::XNetForget() {
  std::lock_guard lock(mutex_);
  key_count_ = connected_count_ = 0;
}

uint32_t Network::XNetRegisterKey(Guest g, uint32_t key_id, uint32_t key) {
  if (!key_id || !key) return kWsaEInval;
  std::lock_guard lock(mutex_);
  uint32_t i = 0;
  while (i < key_count_ && std::memcmp(keys_[i].id.data(), g.host(key_id), 8) != 0) ++i;
  if (i == keys_.size()) return kWsaENoBufs;
  std::memcpy(keys_[i].id.data(), g.host(key_id), 8);
  std::memcpy(keys_[i].key.data(), g.host(key), 16);
  if (i == key_count_) ++key_count_;
  return 0;
}

uint32_t Network::XNetUnregisterKey(Guest g, uint32_t key_id) {
  return key_id ? ForgetKey(g.host(key_id)) : kWsaEInval;
}

uint32_t Network::ForgetKey(const uint8_t* key_id) {
  std::lock_guard lock(mutex_);
  for (uint32_t i = 0; i < key_count_; ++i) {
    if (std::memcmp(keys_[i].id.data(), key_id, 8) != 0) continue;
    keys_[i] = keys_[--key_count_];
    return 0;
  }
  return kWsaEInval;
}

uint32_t Network::Socket(uint32_t af, uint32_t type, uint32_t protocol) {
  if (Off()) return kSocketError;
  if (af != kAfInet) return Fail(kWsaEAfNoSupport);
  if (type != kSockStream && type != kSockDgram) return Fail(kWsaESockTNoSupport);
  const int host_protocol = protocol == kIpprotoTcp ? host_net::kTcp
                            : protocol == kIpprotoUdp || protocol == kIpprotoVdp ? host_net::kUdp  // VDP rides on UDP
                                                                                 : 0;
  uint32_t error = 0;
  const int64_t host = host_net::Open(type == kSockStream ? host_net::kStream : host_net::kDatagram, host_protocol, error);
  if (host < 0) return Fail(error);
  std::lock_guard lock(mutex_);
  const uint32_t s = next_;
  next_ += 4;
  Entry& entry = sockets_[s];
  entry.host = host, entry.type = type;
  return s;
}

uint32_t Network::CloseSocket(uint32_t s) {
  int64_t host = -1;
  {
    std::lock_guard lock(mutex_);
    auto it = sockets_.find(s);
    if (it == sockets_.end()) return Fail(kWsaENotSock);
    host = it->second.host;
    Abort(Objects().guest(), s);
    sockets_.erase(it);
    Wake();
  }
  host_net::Close(host);
  return 0;
}

uint32_t Network::Shutdown(uint32_t s, uint32_t how) {
  Entry* e = Find(s);
  if (!e) return kSocketError;
  uint32_t error = 0;
  return host_net::Shutdown(e->host, int(how), error) < 0 ? Fail(error) : 0;
}

uint32_t Network::Bind(Guest g, uint32_t s, uint32_t name, uint32_t length) {
  Entry* e = Find(s);
  if (!e) return kSocketError;
  uint32_t address = 0, error = 0;
  uint16_t port = 0;
  if (!ReadAddress(g, name, length, address, port)) return Fail(name ? kWsaEAfNoSupport : kWsaEFault);
  if (address == 0) address = kLoopback;  // any address: the console's only one
  return host_net::Bind(e->host, address, port, error) < 0 ? Fail(error) : 0;
}

uint32_t Network::Connect(Guest g, uint32_t s, uint32_t name, uint32_t length) {
  Entry* e = Find(s);
  if (!e) return kSocketError;
  uint32_t address = 0, error = 0;
  uint16_t port = 0;
  if (!ReadAddress(g, name, length, address, port)) return Fail(name ? kWsaEAfNoSupport : kWsaEFault);
  if (address == 0 || address == kBroadcast) address = kLoopback;
  const bool refused = host_net::Connect(e->host, address, port, error) < 0;
  if (!refused || error == host_net::kWouldBlock || error == kWsaEInProgress) {
    std::lock_guard lock(mutex_);
    e->connected = true, e->connect_seen = e->send_seen = false;
    // A new attempt: what the one before signalled is not signalled again.
    e->receive_seen = e->close_seen = false, e->latched = 0;
    if (e->events) Wake();
  }
  return refused ? Fail(error) : 0;
}

uint32_t Network::Listen(uint32_t s, uint32_t backlog) {
  Entry* e = Find(s);
  if (!e) return kSocketError;
  uint32_t error = 0;
  if (host_net::Listen(e->host, int(backlog), error) < 0) return Fail(error);
  std::lock_guard lock(mutex_);
  e->listening = true;
  if (e->events) Wake();
  return 0;
}

uint32_t Network::Accept(Guest g, uint32_t s, uint32_t name, uint32_t length_ptr) {
  Entry* e = Find(s);
  if (!e) return kSocketError;
  const int64_t listening = e->host;
  const uint32_t type = e->type;
  uint32_t address = 0, error = 0;
  uint16_t port = 0;
  const uint32_t event = e->event, events = e->events;
  const int64_t host = host_net::Accept(listening, address, port, error);
  if (events) Rearm(s, false);
  if (host < 0) return Fail(error);
  if (events) host_net::SetNonBlocking(host, true, error);
  WriteAddress(g, name, length_ptr, address, port);
  std::lock_guard lock(mutex_);
  const uint32_t accepted = next_;
  next_ += 4;
  Entry& entry = sockets_[accepted];
  entry.host = host, entry.type = type, entry.connected = true;
  entry.event = event, entry.events = events, entry.connect_seen = true;
  if (events) Wake();
  return accepted;
}

uint32_t Network::Send(Guest g, uint32_t s, uint32_t buffer, uint32_t length, uint32_t flags) {
  Entry* e = Find(s);
  if (!e) return kSocketError;
  uint32_t error = 0;
  const bool selected = e->events != 0;
  const int n = host_net::Send(e->host, g.host(buffer), length, int(flags & 3), error);
  if (n < 0 && selected && error == host_net::kWouldBlock) Rearm(s, true);
  return n < 0 ? Fail(error) : uint32_t(n);
}

uint32_t Network::SendTo(Guest g, uint32_t s, uint32_t buffer, uint32_t length, uint32_t flags, uint32_t to,
                         uint32_t to_length) {
  Entry* e = Find(s);
  if (!e) return kSocketError;
  uint32_t error = 0;
  if (!to) return Send(g, s, buffer, length, flags);
  const bool selected = e->events != 0;
  uint32_t address = 0;
  uint16_t port = 0;
  if (!ReadAddress(g, to, to_length, address, port)) return Fail(kWsaEAfNoSupport);
  // A broadcast reaches every console on the network: this one alone.
  if (address == kBroadcast || address == 0) address = kLoopback;
  const int n = host_net::SendTo(e->host, g.host(buffer), length, int(flags & 3), address, port, error);
  if (n < 0 && selected && error == host_net::kWouldBlock) Rearm(s, true);
  return n < 0 ? Fail(error) : uint32_t(n);
}

uint32_t Network::Recv(Guest g, uint32_t s, uint32_t buffer, uint32_t length, uint32_t flags) {
  Entry* e = Find(s);
  if (!e) return kSocketError;
  uint32_t error = 0;
  const bool selected = e->events != 0;
  const int n = host_net::Recv(e->host, g.host(buffer), length, int(flags & 3), error);
  if (selected) Rearm(s, false);
  return n < 0 ? Fail(error) : uint32_t(n);
}

uint32_t Network::RecvFrom(Guest g, uint32_t s, uint32_t buffer, uint32_t length, uint32_t flags, uint32_t from,
                           uint32_t from_length_ptr) {
  Entry* e = Find(s);
  if (!e) return kSocketError;
  uint32_t address = 0, error = 0;
  uint16_t port = 0;
  const bool selected = e->events != 0;
  const int n = host_net::RecvFrom(e->host, g.host(buffer), length, int(flags & 3), address, port, error);
  if (selected) Rearm(s, false);
  if (n < 0) return Fail(error);
  WriteAddress(g, from, from_length_ptr, address, port);
  return uint32_t(n);
}

// --- overlapped operations and events -----------------------------------------------------------------------------

namespace {

constexpr uint32_t kInternal = 0, kInternalHigh = 4, kOverlappedEvent = 0x10;
constexpr uint32_t kPending = 0x103;                                 // STATUS_PENDING
constexpr uint32_t kWsaIoPending = 997, kWsaIoIncomplete = 996, kWsaOperationAborted = 995;
constexpr uint32_t kFdRead = 1, kFdWrite = 2, kFdAccept = 8, kFdConnect = 0x10, kFdClose = 0x20;

// A Winsock error as the NT status of a finished operation, and back: Windows' statuses for the errors that have one,
// NTSTATUS_FROM_WIN32 (0xC007xxxx) for the others.
constexpr std::pair<uint32_t, uint32_t> kStatuses[] = {
    {0, 0},
    {kWsaOperationAborted, 0xC0000120},  // STATUS_CANCELLED
    {10040, 0x80000005},                 // WSAEMSGSIZE, STATUS_BUFFER_OVERFLOW
    {10053, 0xC0000241},                 // WSAECONNABORTED, STATUS_CONNECTION_ABORTED
    {10054, 0xC000020D},                 // WSAECONNRESET, STATUS_CONNECTION_RESET
};
uint32_t StatusOf(uint32_t error) {
  for (const auto& [code, status] : kStatuses) {
    if (code == error) return status;
  }
  return 0xC0070000 | (error & 0xFFFF);
}
uint32_t ErrorOf(uint32_t status) {
  for (const auto& [code, known] : kStatuses) {
    if (known == status) return code;
  }
  return status & 0xFFFF;
}

}  // namespace

bool Network::Attempt(Guest g, const Entry& entry, Operation& operation, uint32_t& bytes, uint32_t& error) {
  bytes = 0, error = 0;
  if (entry.type == kSockStream && !entry.connected) {
    error = kWsaENotConn;
    return true;
  }
  const int ready =
      host_net::Ready(entry.host, operation.send ? host_net::Readiness::kSend : host_net::Readiness::kReceive, error);
  if (ready <= 0) return ready < 0;
  uint32_t length = 0;
  for (const auto& buffer : operation.buffers) length += buffer.second;
  const bool one = operation.buffers.size() == 1;
  if (!one) gathered_.resize(std::max<uint32_t>(length, 1));
  uint8_t* const data = one ? g.host(operation.buffers[0].first) : gathered_.data();
  const int flags = operation.flags | host_net::kDontWait;
  if (operation.send) {
    if (!one) {
      uint32_t at = 0;
      for (const auto& [address, size] : operation.buffers) {
        std::memcpy(data + at, g.host(address), size);
        at += size;
      }
    }
    const int n = operation.addressed
                      ? host_net::SendTo(entry.host, data, length, flags, operation.address, operation.port, error)
                      : host_net::Send(entry.host, data + operation.sent, length - operation.sent, flags, error);
    if (n < 0) return error != host_net::kWouldBlock;
    operation.sent += uint32_t(n);
    bytes = operation.sent;
    return entry.type != kSockStream || operation.sent >= length;
  }
  uint32_t address = 0;
  uint16_t port = 0;
  const int n = operation.from ? host_net::RecvFrom(entry.host, data, length, flags, address, port, error)
                               : host_net::Recv(entry.host, data, length, flags, error);
  if (n < 0) return error != host_net::kWouldBlock;
  bytes = uint32_t(n);
  if (!one) {
    uint32_t at = 0;
    for (const auto& [to, size] : operation.buffers) {
      const uint32_t part = std::min(size, bytes - at);
      std::memcpy(g.host(to), data + at, part);
      at += part;
    }
  }
  if (operation.from) WriteAddress(g, operation.from, operation.from_length, address, port);
  return true;
}

void Network::Finish(Guest g, const Operation& operation, uint32_t bytes, uint32_t error) {
  g.Store32(operation.overlapped + kInternalHigh, bytes);
  std::atomic_thread_fence(std::memory_order_release);
  g.Store32(operation.overlapped + kInternal, StatusOf(error));
  if (operation.event) Objects().NtSetEvent(g, operation.event, 0);
  if (operation.routine) Threads().QueueApcTo(operation.thread, operation.routine, error, bytes, operation.overlapped);
  finished_.notify_all();
}

void Network::Abort(Guest g, uint32_t s) {
  for (auto it = operations_.begin(); it != operations_.end();) {
    if (it->socket != s) {
      ++it;
      continue;
    }
    const Operation operation = std::move(*it);
    it = operations_.erase(it);
    Finish(g, operation, operation.sent, kWsaOperationAborted);
  }
}

uint32_t Network::Start(Guest g, Operation& operation, uint32_t done) {
  std::unique_lock lock(mutex_);
  const auto it = sockets_.find(operation.socket);
  if (it == sockets_.end()) return Fail(kWsaENotSock);
  operation.event = operation.routine ? 0 : g.Load32(operation.overlapped + kOverlappedEvent);
  if (operation.event) Objects().NtClearEvent(g, operation.event);
  g.Store32(operation.overlapped + kInternalHigh, 0);
  g.Store32(operation.overlapped + kInternal, kPending);
  const bool queued = std::any_of(operations_.begin(), operations_.end(), [&](const Operation& o) {
    return o.socket == operation.socket && o.send == operation.send;
  });
  uint32_t bytes = 0, error = 0;
  if (!queued && Attempt(g, it->second, operation, bytes, error)) {
    if (!operation.send) it->second.receive_seen = false;
    if (it->second.events) Wake();
    if (error) {
      g.Store32(operation.overlapped + kInternal, StatusOf(error));
      return Fail(error);
    }
    if (done) g.Store32(done, bytes);
    Finish(g, operation, bytes, 0);
    return 0;
  }
  operations_.push_back(std::move(operation));
  lock.unlock();
  StartWatch();
  lock.lock();
  Wake();
  return Fail(kWsaIoPending);
}

uint32_t Network::SendOverlapped(Guest g, uint32_t s, uint32_t buffers, uint32_t count, uint32_t done, uint32_t flags,
                                 uint32_t to, uint32_t to_length, uint32_t overlapped, uint32_t routine, uint32_t thread) {
  if (!Find(s)) return kSocketError;
  if (!buffers || !count) return Fail(buffers ? kWsaEInval : kWsaEFault);
  Operation operation;
  operation.socket = s, operation.send = true, operation.flags = int(flags & 3);
  if (to) {
    if (!ReadAddress(g, to, to_length, operation.address, operation.port)) return Fail(kWsaEAfNoSupport);
    if (operation.address == kBroadcast || operation.address == 0) operation.address = kLoopback;
    operation.addressed = true;
  }
  if (!overlapped) {
    std::vector<uint8_t> data;
    for (uint32_t i = 0; i < count; ++i) {
      const uint8_t* const from = g.host(g.Load32(buffers + 8 * i + 4));
      data.insert(data.end(), from, from + g.Load32(buffers + 8 * i));
    }
    Entry* e = Find(s);
    if (!e) return kSocketError;
    uint32_t error = 0;
    const int n = operation.addressed ? host_net::SendTo(e->host, data.data(), uint32_t(data.size()), operation.flags,
                                                         operation.address, operation.port, error)
                                      : host_net::Send(e->host, data.data(), uint32_t(data.size()), operation.flags, error);
    if (n < 0) {
      if (error == host_net::kWouldBlock) Rearm(s, true);
      return Fail(error);
    }
    if (done) g.Store32(done, uint32_t(n));
    return 0;
  }
  for (uint32_t i = 0; i < count; ++i) {
    operation.buffers.push_back({g.Load32(buffers + 8 * i + 4), g.Load32(buffers + 8 * i)});
  }
  operation.overlapped = overlapped, operation.routine = routine, operation.thread = thread;
  return Start(g, operation, done);
}

uint32_t Network::RecvOverlapped(Guest g, uint32_t s, uint32_t buffers, uint32_t count, uint32_t done, uint32_t flags_ptr,
                                 uint32_t from, uint32_t from_length_ptr, uint32_t overlapped, uint32_t routine,
                                 uint32_t thread) {
  if (!Find(s)) return kSocketError;
  if (!buffers || !count) return Fail(buffers ? kWsaEInval : kWsaEFault);
  Operation operation;
  operation.socket = s, operation.flags = flags_ptr ? int(g.Load32(flags_ptr) & 3) : 0;
  operation.from = from, operation.from_length = from_length_ptr;
  for (uint32_t i = 0; i < count; ++i) {
    operation.buffers.push_back({g.Load32(buffers + 8 * i + 4), g.Load32(buffers + 8 * i)});
  }
  if (!overlapped) {
    uint32_t length = 0;
    for (const auto& buffer : operation.buffers) length += buffer.second;
    std::vector<uint8_t> data(std::max<uint32_t>(length, 1));
    Entry* e = Find(s);
    if (!e) return kSocketError;
    uint32_t address = 0, error = 0;
    uint16_t port = 0;
    const int n = host_net::RecvFrom(e->host, data.data(), length, operation.flags, address, port, error);
    Rearm(s, false);
    if (n < 0) return Fail(error);
    uint32_t at = 0;
    for (const auto& [to, size] : operation.buffers) {
      const uint32_t part = std::min(size, uint32_t(n) - at);
      std::memcpy(g.host(to), data.data() + at, part);
      at += part;
    }
    WriteAddress(g, from, from_length_ptr, address, port);
    if (done) g.Store32(done, uint32_t(n));
    if (flags_ptr) g.Store32(flags_ptr, 0);
    return 0;
  }
  operation.overlapped = overlapped, operation.routine = routine, operation.thread = thread;
  const uint32_t result = Start(g, operation, done);
  if (result == 0 && flags_ptr) g.Store32(flags_ptr, 0);
  return result;
}

uint32_t Network::OverlappedResult(Guest g, uint32_t s, uint32_t overlapped, uint32_t transferred, uint32_t wait,
                                   uint32_t flags) {
  const auto failed = [](uint32_t error) {
    SetError(error);
    return 0u;
  };
  std::unique_lock lock(mutex_);
  if (sockets_.find(s) == sockets_.end()) return failed(kWsaENotSock);
  if (!overlapped || !transferred) return failed(kWsaEFault);
  while (g.Load32(overlapped + kInternal) == kPending) {
    if (!wait) return failed(kWsaIoIncomplete);
    finished_.wait_for(lock, std::chrono::milliseconds(100));
    if (ShuttingDown()) {
      lock.unlock();
      ParkIfShuttingDown();
    }
  }
  if (const uint32_t error = ErrorOf(g.Load32(overlapped + kInternal))) return failed(error);
  g.Store32(transferred, g.Load32(overlapped + kInternalHigh));
  if (flags) g.Store32(flags, 0);
  return 1;
}

uint32_t Network::CancelOverlapped(Guest g, uint32_t s) {
  std::lock_guard lock(mutex_);
  if (sockets_.find(s) == sockets_.end()) return Fail(kWsaENotSock);
  Abort(g, s);
  return 0;
}

uint32_t Network::EventSelect(uint32_t s, uint32_t event, uint32_t events) {
  bool watch_more = false;
  {
    std::lock_guard lock(mutex_);
    const auto it = sockets_.find(s);
    if (it == sockets_.end()) return Fail(kWsaENotSock);
    Entry& entry = it->second;
    if (events && !event) return Fail(kWsaEInval);
    uint32_t error = 0;
    if (!entry.events && host_net::SetNonBlocking(entry.host, true, error) < 0) return Fail(error);
    const bool selected_before = entry.events != 0, fresh = entry.event != event || entry.events != events;
    entry.event = events ? event : 0, entry.events = events;
    if (!events) {
      entry.receive_seen = entry.send_seen = false;
      return 0;
    }
    // The event starts over from what its sockets hold now. A direction no event asks for counts as reported; a socket
    // the watch thread still waits on is left to it, without a host call.
    const Guest g = Objects().guest();
    Objects().NtClearEvent(g, event);
    for (auto& [other, selected] : sockets_) {
      if (selected.events == 0 || selected.event != event) continue;
      const bool received = selected.receive_seen;
      const bool own = &selected == &entry;
      if (selected.latched & selected.events) Objects().NtSetEvent(g, event, 0);
      selected.receive_seen = !(selected.events & (kFdRead | kFdAccept | kFdClose));
      if (own) selected.send_seen = !(selected.events & (kFdWrite | kFdConnect));
      if (!received && selected.send_seen && !(own && fresh)) {
        selected.receive_seen = false;
        continue;
      }
      Report(g, selected);
      watch_more |= received && !selected.receive_seen;
    }
    watch_more |= !selected_before || !entry.send_seen;
  }
  StartWatch();
  if (watch_more) {
    std::lock_guard lock(mutex_);
    Wake();
  }
  return 0;
}

void Network::Rearm(uint32_t s, bool send) {
  std::lock_guard lock(mutex_);
  const auto it = sockets_.find(s);
  if (it == sockets_.end() || !it->second.events) return;
  (send ? it->second.send_seen : it->second.receive_seen) = false;
  Wake();
}

void Network::Report(Guest g, Entry& entry) {
  uint32_t happened = 0, error = 0, bytes = 0;
  const bool stream = entry.type == kSockStream;
  if (!entry.receive_seen && (!stream || entry.listening || entry.connected) &&
      host_net::Ready(entry.host, host_net::Readiness::kReceive, error) != 0) {
    entry.receive_seen = true;
    if (entry.listening) {
      happened |= kFdAccept;
    } else if (stream && (host_net::Available(entry.host, bytes, error) < 0 || !bytes)) {
      if (!entry.close_seen) happened |= kFdClose;
      entry.close_seen = true;
    } else {
      happened |= kFdRead;
    }
  }
  if (!entry.send_seen && !entry.listening && (!stream || entry.connected)) {
    const bool failed = stream && host_net::Ready(entry.host, host_net::Readiness::kFailed, error) != 0;
    if (failed || host_net::Ready(entry.host, host_net::Readiness::kSend, error) != 0) {
      entry.send_seen = true;
      if (!failed) happened |= kFdWrite;
      if (stream && !entry.connect_seen) happened |= kFdConnect;
      entry.connect_seen = true;
    }
  }
  entry.latched |= happened & entry.events & (kFdConnect | kFdClose);
  if (happened & entry.events) Objects().NtSetEvent(g, entry.event, 0);
}

void Network::StartWatch() {
  std::lock_guard lock(watch_mutex_);
  if (watch_.joinable()) return;
  {
    std::lock_guard sockets(mutex_);
    watch_stop_ = false;
    uint32_t error = 0, address = 0;
    wake_ = host_net::Open(host_net::kDatagram, host_net::kUdp, error);
    if (wake_ >= 0 && (host_net::Bind(wake_, kLoopback, 0, error) < 0 ||
                       host_net::Name(wake_, false, address, wake_port_, error) < 0 ||
                       host_net::SetNonBlocking(wake_, true, error) < 0)) {
      host_net::Close(wake_);
      wake_ = -1;
    }
    woken_ = false;
  }
  watch_ = std::thread([this] { Watch(); });
}

void Network::StopWatch() {
  std::lock_guard lock(watch_mutex_);
  if (!watch_.joinable()) return;
  {
    std::lock_guard sockets(mutex_);
    watch_stop_ = true;
    woken_ = false;
    Wake();
  }
  watch_.join();
  std::lock_guard sockets(mutex_);
  if (wake_ >= 0) host_net::Close(wake_);
  wake_ = -1;
}

void Network::Wake() {
  if (wake_ < 0 || woken_.exchange(true)) return;
  const uint8_t byte = 0;
  uint32_t error = 0;
  host_net::SendTo(wake_, &byte, 1, 0, kLoopback, wake_port_, error);
}

void Network::Watch() {
  constexpr int64_t kNoWakeUs = 5000;
  std::vector<int64_t> receive, send, failed;
  for (;;) {
    int64_t wake = -1;
    {
      std::lock_guard lock(mutex_);
      if (watch_stop_) return;
      const Guest g = Objects().guest();
      std::vector<std::pair<uint32_t, bool>> waiting;
      for (auto it = operations_.begin(); it != operations_.end();) {
        const std::pair<uint32_t, bool> key{it->socket, it->send};
        uint32_t bytes = 0, error = 0;
        Entry& entry = sockets_.at(it->socket);
        if (std::find(waiting.begin(), waiting.end(), key) != waiting.end() || !Attempt(g, entry, *it, bytes, error)) {
          waiting.push_back(key);
          ++it;
          continue;
        }
        const Operation operation = std::move(*it);
        it = operations_.erase(it);
        if (!operation.send) entry.receive_seen = false;
        Finish(g, operation, bytes, error);
      }
      receive.clear(), send.clear(), failed.clear();
      for (const auto& [s, sends] : waiting) {
        std::vector<int64_t>& list = sends ? send : receive;
        const int64_t host = sockets_.at(s).host;
        if (std::find(list.begin(), list.end(), host) == list.end()) list.push_back(host);
      }
      for (auto& [s, entry] : sockets_) {
        if (!entry.events) continue;
        Report(g, entry);
        const bool stream = entry.type == kSockStream;
        if (!entry.receive_seen && (!stream || entry.listening || entry.connected) &&
            std::find(receive.begin(), receive.end(), entry.host) == receive.end()) {
          receive.push_back(entry.host);
        }
        if (!entry.send_seen && !entry.listening && (!stream || entry.connected)) {
          if (std::find(send.begin(), send.end(), entry.host) == send.end()) send.push_back(entry.host);
          failed.push_back(entry.host);
        }
      }
      wake = wake_;
      if (wake >= 0) receive.push_back(wake);
    }
    uint32_t error = 0;
    if (host_net::Select(receive, send, failed, wake >= 0 ? -1 : kNoWakeUs, error) < 0) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (wake >= 0) {
      uint8_t bytes[16];
      while (host_net::Recv(wake, bytes, sizeof bytes, 0, error) >= 0) {}
      woken_ = false;
    }
  }
}

uint32_t Network::Name(Guest g, uint32_t s, bool peer, uint32_t name, uint32_t length_ptr) {
  Entry* e = Find(s);
  if (!e) return kSocketError;
  if (!name || !length_ptr || g.Load32(length_ptr) < 16) return Fail(kWsaEFault);
  uint32_t address = 0, error = 0;
  uint16_t port = 0;
  if (host_net::Name(e->host, peer, address, port, error) < 0) return Fail(error);
  WriteAddress(g, name, length_ptr, address, port);
  return 0;
}

uint32_t Network::IoctlSocket(Guest g, uint32_t s, uint32_t command, uint32_t argument) {
  Entry* e = Find(s);
  if (!e) return kSocketError;
  if (!argument) return Fail(kWsaEFault);
  uint32_t error = 0;
  if (command == kFionbio) {
    return host_net::SetNonBlocking(e->host, g.Load32(argument) != 0, error) < 0 ? Fail(error) : 0;
  }
  if (command == kFionread) {
    uint32_t bytes = 0;
    if (host_net::Available(e->host, bytes, error) < 0) return Fail(error);
    g.Store32(argument, bytes);
    return 0;
  }
  return Fail(kWsaEInval);
}

uint32_t Network::SetSockOpt(Guest g, uint32_t s, uint32_t level, uint32_t name, uint32_t value, uint32_t length) {
  Entry* e = Find(s);
  if (!e) return kSocketError;
  if (!value && name != kSoDontLinger) return Fail(kWsaEFault);
  using host_net::Option;
  const int v = int(ReadValue(g, value, length));
  int v2 = 0;
  Option option;
  if (level == kSolSocket) {
    switch (name) {
      case kSoReuseAddr: option = Option::kReuseAddress; break;
      case kSoKeepAlive: option = Option::kKeepAlive; break;
      case kSoBroadcast: option = Option::kBroadcast; break;
      case kSoSndBuf: option = Option::kSendBuffer; break;
      case kSoRcvBuf: option = Option::kReceiveBuffer; break;
      case kSoSndTimeo: option = Option::kSendTimeout; break;
      case kSoRcvTimeo: option = Option::kReceiveTimeout; break;
      case kSoLinger: {  // struct linger: two 16-bit fields, on/off and seconds
        uint32_t error = 0;
        return host_net::SetOption(e->host, Option::kLinger, int(g.Load16(value)), int(g.Load16(value + 2)), error) < 0
                   ? Fail(error)
                   : 0;
      }
      case kSoDontLinger: {
        uint32_t error = 0;
        return host_net::SetOption(e->host, Option::kLinger, v ? 0 : 1, 0, error) < 0 ? Fail(error) : 0;
      }
      case kSoExclusiveAddrUse:
      case kSoConsoleSecure1:
      case kSoConsoleSecure2:
        return 0;  // the console's own; nothing on the host to set
      default: return Fail(kWsaENoProtoOpt);
    }
  } else if (level == kIpprotoTcp && name == kTcpNoDelay) {
    option = Option::kNoDelay;
  } else {
    return Fail(kWsaENoProtoOpt);
  }
  uint32_t error = 0;
  return host_net::SetOption(e->host, option, v, v2, error) < 0 ? Fail(error) : 0;
}

uint32_t Network::GetSockOpt(Guest g, uint32_t s, uint32_t level, uint32_t name, uint32_t value, uint32_t length_ptr) {
  Entry* e = Find(s);
  if (!e) return kSocketError;
  if (!value || !length_ptr || g.Load32(length_ptr) < 4) return Fail(kWsaEFault);
  using host_net::Option;
  int v = 0;
  uint32_t error = 0;
  if (level == kSolSocket && name == kSoType) {
    v = int(e->type);
  } else {
    Option option;
    if (level == kSolSocket) {
      switch (name) {
        case kSoReuseAddr: option = Option::kReuseAddress; break;
        case kSoKeepAlive: option = Option::kKeepAlive; break;
        case kSoBroadcast: option = Option::kBroadcast; break;
        case kSoSndBuf: option = Option::kSendBuffer; break;
        case kSoRcvBuf: option = Option::kReceiveBuffer; break;
        case kSoError: option = Option::kError; break;
        default: return Fail(kWsaENoProtoOpt);
      }
    } else if (level == kIpprotoTcp && name == kTcpNoDelay) {
      option = Option::kNoDelay;
    } else {
      return Fail(kWsaENoProtoOpt);
    }
    if (host_net::GetOption(e->host, option, v, error) < 0) return Fail(error);
    if (option != Option::kSendBuffer && option != Option::kReceiveBuffer && option != Option::kError) v = v ? 1 : 0;
  }
  g.Store32(value, uint32_t(v));
  g.Store32(length_ptr, 4);
  return 0;
}

uint32_t Network::Select(Guest g, uint32_t read, uint32_t write, uint32_t except, uint32_t timeout) {
  if (Off()) return kSocketError;
  // Each set: the guest's sockets and the host's, in step.
  struct Set {
    uint32_t address = 0;
    std::vector<uint32_t> guest;
    std::vector<int64_t> host;
  } sets[3];
  const uint32_t addresses[3] = {read, write, except};
  for (int i = 0; i < 3; ++i) {
    sets[i].address = addresses[i];
    if (!addresses[i]) continue;
    const uint32_t count = std::min<uint32_t>(g.Load32(addresses[i]), 64);
    for (uint32_t k = 0; k < count; ++k) {
      const uint32_t s = g.Load32(addresses[i] + 4 + 4 * k);
      Entry* e = Find(s);
      if (!e) return kSocketError;
      sets[i].guest.push_back(s);
      sets[i].host.push_back(e->host);
    }
  }
  int64_t timeout_us = -1;
  if (timeout) timeout_us = int64_t(int32_t(g.Load32(timeout))) * 1000000 + int32_t(g.Load32(timeout + 4));
  std::vector<int64_t> ready[3] = {sets[0].host, sets[1].host, sets[2].host};
  uint32_t error = 0;
  const int n = host_net::Select(ready[0], ready[1], ready[2], timeout_us, error);
  if (n < 0) return Fail(error);
  for (int i = 0; i < 3; ++i) {
    if (!sets[i].address) continue;
    uint32_t kept = 0;
    for (size_t k = 0; k < sets[i].host.size(); ++k) {
      if (std::find(ready[i].begin(), ready[i].end(), sets[i].host[k]) != ready[i].end()) {
        g.Store32(sets[i].address + 4 + 4 * kept++, sets[i].guest[k]);
      }
    }
    g.Store32(sets[i].address, kept);
  }
  return uint32_t(n);
}

uint32_t Network::XNetXnAddrToInAddr(Guest g, uint32_t xnaddr, uint32_t in_addr) {
  if (mode_ == Mode::kOff) return 1;  // as the reference: no address
  if (!xnaddr || !in_addr) return kWsaEInval;
  std::memcpy(g.host(in_addr), g.host(xnaddr), 4);
  return 0;
}

uint32_t Network::XNetInAddrToXnAddr(Guest g, uint32_t in_addr, uint32_t xnaddr, uint32_t xnkid) {
  if (mode_ == Mode::kOff) return 1;
  if (!xnaddr) return kWsaEInval;
  std::memset(g.host(xnaddr), 0, 36);
  const uint32_t address = __builtin_bswap32(in_addr);  // the register holds it big-endian; memory wants its bytes
  std::memcpy(g.host(xnaddr), &address, 4);
  std::memcpy(g.host(xnaddr + 10), kEthernet, 6);
  if (xnkid) std::memset(g.host(xnkid), 0, 8);
  return 0;
}

uint32_t Network::XNetConnect(uint32_t address) {
  if (mode_ == Mode::kOff) return kWsaENetDown;
  std::lock_guard lock(mutex_);
  const auto end = connected_.begin() + connected_count_;
  if (std::find(connected_.begin(), end, address) != end) return 0;
  if (connected_count_ == connected_.size()) return kWsaENoBufs;
  connected_[connected_count_++] = address;
  return 0;
}

uint32_t Network::XNetGetConnectStatus(uint32_t address) {
  constexpr uint32_t kIdle = 0, kConnected = 2, kLost = 3, kOwnAddress = 0x7F000001;
  if (mode_ == Mode::kOff) return kLost;
  {
    std::lock_guard lock(mutex_);
    const auto end = connected_.begin() + connected_count_;
    if (std::find(connected_.begin(), end, address) != end) return address == kOwnAddress ? kConnected : kLost;
  }
  xmsg::LogLineOnce("XNetGetConnectStatus: asked for an address never connected to; idle (0)");
  return kIdle;
}

uint32_t Network::XNetUnregisterInAddr(uint32_t address) {
  std::lock_guard lock(mutex_);
  const auto end = connected_.begin() + connected_count_;
  const auto it = std::find(connected_.begin(), end, address);
  if (it == end) return kWsaEInval;
  *it = connected_[--connected_count_];
  return 0;
}

uint32_t Network::XNetQosLookup(Guest g, uint32_t addresses, uint32_t in_addresses, uint32_t event, uint32_t qos_ptr) {
  if (mode_ == Mode::kOff) return kWsaENetDown;
  // XNQOS: count, pending count, then one 24-byte XNQOSINFO an address (flags first: XNET_XNQOSINFO_COMPLETE).
  const uint32_t count = addresses + in_addresses;
  if (qos_ptr) {
    const uint32_t qos = XamState().AllocatePool(g, 8 + 24 * std::max<uint32_t>(count, 1));
    if (qos) {
      std::memset(g.host(qos), 0, 8 + 24 * std::max<uint32_t>(count, 1));
      g.Store32(qos, count);
      for (uint32_t i = 0; i < count; ++i) g.Store8(qos + 8 + 24 * i, 0x01);
    }
    g.Store32(qos_ptr, qos);
  }
  if (event) Objects().NtSetEvent(g, event, 0);
  return 0;
}

}  // namespace any360::sys
