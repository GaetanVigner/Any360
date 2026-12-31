// xam.xex networking exports (NetDll_*): address parsing, fd_set tests, and the console's sockets on the host's.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "guest.h"
#include "instance.h"

namespace any360::sys {

// Winsock inet_addr on a NUL-terminated string: the address in host order (a.b.c.d -> 0xAABBCCDD), 0xFFFFFFFF when
// it does not parse, 0 for the empty string.
uint32_t NetDll_inet_addr(Guest g, uint32_t string);
// Writes a dotted string for the address into `out` (`size` bytes including the NUL).
void NetDll_XNetInAddrToString(Guest g, uint32_t in_addr, uint32_t out, uint32_t size);
// 1 when `socket` is one of the first min(fd_count, 64) handles of the fd_set.
// The 6 bytes of the console's Ethernet address in its XNADDR: a locally administered one, never 0 (titles built
// on RakNet make their ids from it and refuse 0).
inline constexpr uint8_t kEthernet[6] = {0x02, 0x00, 0x00, 0xA3, 0x60, 0x01};

inline uint32_t NetDll___WSAFDIsSet(Guest g, uint32_t socket, uint32_t fd_set) {
  const uint32_t count = std::min<uint32_t>(g.Load32(fd_set), 64);
  for (uint32_t i = 0; i < count; ++i) {
    if (g.Load32(fd_set + 4 + 4 * i) == socket) return 1;
  }
  return 0;
}

// The console's sockets (the NetDll_* Winsock calls), on the host's: IPv4, TCP and UDP (VDP, the console's voice and
// data protocol, as UDP), every Xbox constant mapped explicitly so any host runs them. Two modes:
//   loopback (the default): the console is alone at 127.0.0.1. Its XNADDR is that address; a socket bound to any
//     address is bound to 127.0.0.1, and a datagram sent to a broadcast address goes to 127.0.0.1: what a title
//     sends reaches itself (Call of Duty: Black Ops runs a local server over sockets even in solo play), nothing
//     leaves the machine and no firewall asks.
//   off: a console with no connection: no XNADDR, every socket call fails with WSAENETDOWN or WSAENOTSOCK.
// Errors go to the calling thread's WSAGetLastError, as Winsock codes.
//
// Overlapped Winsock (WSASend, WSASendTo, WSARecv, WSARecvFrom) and WSAEventSelect: an operation the socket can do at
// once is done by the call (0 returned); otherwise the call fails with WSA_IO_PENDING and one thread, asleep while no
// socket it watches is ready, finishes it, in the order asked. A WSAOVERLAPPED is Internal (the NT status,
// STATUS_PENDING until the end), InternalHigh (the bytes), two offsets and the event at +0x10, cleared when the
// operation starts and set when it ends; a completion routine is queued to the calling thread as an APC (error, bytes,
// overlapped) and leaves the event alone. Closing the socket or cancelling ends what is pending with
// WSA_OPERATION_ABORTED.
//
// Ports: the console's services sit below 1024 (VDP's 1000 above all), which a host reserves to privileged processes
// (Linux: EACCES without root). Every guest port below 1024 is therefore kHostPortShift + port on the host, and the
// host ports kHostPortShift + 1..1023 are those guest ports back: one mapping, its own inverse, applied wherever an
// address crosses (bind, connect, sendto one way; accept, recvfrom, getsockname, getpeername the other), on every
// system, so a title sees its own port numbers and its sockets still meet each other. Nothing leaves the machine
// (loopback), so no one outside sees the host's numbers. kHostPortShift + 1..1023 is below the ranges hosts hand out
// on their own (Linux 32768+, Windows 49152+); the guest ports that land on the host's 1..1023 in exchange (30001 to
// 31023) are the ones a title cannot bind on Linux.
constexpr uint16_t kHostPortShift = 30000;
constexpr uint16_t SwapPrivilegedPort(uint16_t port) {
  if (port == 0) return 0;  // any port: the host picks
  if (port < 1024) return uint16_t(port + kHostPortShift);
  if (port > kHostPortShift && port < kHostPortShift + 1024) return uint16_t(port - kHostPortShift);
  return port;
}

class Network {
 public:
  ~Network() { StopWatch(); }
  enum class Mode { kOff, kLoopback };
  void SetMode(Mode mode) { mode_ = mode; }
  Mode mode() const { return mode_; }
  // Closes every socket (a title's end; the tests).
  void Reset();

  // Socket values a title gets: small, never 0 or -1.
  uint32_t Socket(uint32_t af, uint32_t type, uint32_t protocol);
  uint32_t CloseSocket(uint32_t s);
  uint32_t Shutdown(uint32_t s, uint32_t how);
  uint32_t Bind(Guest g, uint32_t s, uint32_t name, uint32_t length);
  uint32_t Connect(Guest g, uint32_t s, uint32_t name, uint32_t length);
  uint32_t Listen(uint32_t s, uint32_t backlog);
  uint32_t Accept(Guest g, uint32_t s, uint32_t name, uint32_t length_ptr);
  uint32_t Send(Guest g, uint32_t s, uint32_t buffer, uint32_t length, uint32_t flags);
  uint32_t SendTo(Guest g, uint32_t s, uint32_t buffer, uint32_t length, uint32_t flags, uint32_t to, uint32_t to_length);
  uint32_t Recv(Guest g, uint32_t s, uint32_t buffer, uint32_t length, uint32_t flags);
  uint32_t RecvFrom(Guest g, uint32_t s, uint32_t buffer, uint32_t length, uint32_t flags, uint32_t from,
                    uint32_t from_length_ptr);
  // WSASend / WSASendTo (`to` null: WSASend) and WSARecv / WSARecvFrom. `buffers` is `count` WSABUFs {length, address};
  // `done` gets the bytes of an operation done by the call. With no overlapped structure they act as SendTo and
  // RecvFrom over all the buffers. `thread` is the KTHREAD a completion routine is queued to.
  uint32_t SendOverlapped(Guest g, uint32_t s, uint32_t buffers, uint32_t count, uint32_t done, uint32_t flags, uint32_t to,
                          uint32_t to_length, uint32_t overlapped, uint32_t routine, uint32_t thread);
  uint32_t RecvOverlapped(Guest g, uint32_t s, uint32_t buffers, uint32_t count, uint32_t done, uint32_t flags_ptr,
                          uint32_t from, uint32_t from_length_ptr, uint32_t overlapped, uint32_t routine, uint32_t thread);
  // WSAGetOverlappedResult: 1 with the bytes and flags; 0 with WSA_IO_INCOMPLETE while it is pending (unless `wait`), or
  // with the operation's error.
  uint32_t OverlappedResult(Guest g, uint32_t s, uint32_t overlapped, uint32_t transferred, uint32_t wait, uint32_t flags);
  uint32_t CancelOverlapped(Guest g, uint32_t s);
  // WSAEventSelect: the socket turns non-blocking and `event` is set when one of `events` (FD_READ 1, FD_WRITE 2,
  // FD_ACCEPT 8, FD_CONNECT 0x10, FD_CLOSE 0x20) happens, once until the call that takes it (a receive, an accept, a
  // send that would block, a connect). The call clears the event and sets it again at once for what its sockets hold,
  // so a title that re-selects before each wait needs no reset of its own. An accepted socket has its listener's.
  uint32_t EventSelect(uint32_t s, uint32_t event, uint32_t events);
  // Ends the thread behind the pending operations and events: the guest memory is about to go.
  void StopWatch();
  // getsockname (peer false) and getpeername.
  uint32_t Name(Guest g, uint32_t s, bool peer, uint32_t name, uint32_t length_ptr);
  // FIONBIO (the argument a 32-bit flag) and FIONREAD (the bytes a receive would return, written to the argument).
  uint32_t IoctlSocket(Guest g, uint32_t s, uint32_t command, uint32_t argument);
  // SOL_SOCKET (0xFFFF): SO_REUSEADDR, SO_KEEPALIVE, SO_BROADCAST, SO_LINGER, SO_DONTLINGER, SO_SNDBUF, SO_RCVBUF,
  // SO_SNDTIMEO, SO_RCVTIMEO; SO_EXCLUSIVEADDRUSE and the console's own socket encryption switches (0x5801, 0x5802)
  // accepted with no effect. IPPROTO_TCP: TCP_NODELAY. Anything else: WSAENOPROTOOPT.
  uint32_t SetSockOpt(Guest g, uint32_t s, uint32_t level, uint32_t name, uint32_t value, uint32_t length);
  // As SetSockOpt, plus SO_ERROR and SO_TYPE.
  uint32_t GetSockOpt(Guest g, uint32_t s, uint32_t level, uint32_t name, uint32_t value, uint32_t length_ptr);
  // fd_sets of up to 64 sockets, kept to the ready ones; `timeout` a timeval (null: for ever). The ready count.
  uint32_t Select(Guest g, uint32_t read, uint32_t write, uint32_t except, uint32_t timeout);

  // XNet: the console's XNADDR (XNET_GET_XNADDR_STATIC, 127.0.0.1, in loopback; XNET_GET_XNADDR_NONE when off), and
  // the conversions between it and the IN_ADDR sockets use (the address itself: there is no other console).
  uint32_t XNetGetTitleXnAddr(Guest g, uint32_t xnaddr) {
    if (xnaddr) std::memset(g.host(xnaddr), 0, 36);
    if (mode_ == Mode::kOff) return 1;  // XNET_GET_XNADDR_NONE
    if (xnaddr) {
      // XNADDR: ina, inaOnline, wPortOnline, abEnet[6], abOnline[20].
      constexpr uint8_t kAddress[4] = {127, 0, 0, 1};
      std::memcpy(g.host(xnaddr), kAddress, 4);
      std::memcpy(g.host(xnaddr + 10), kEthernet, 6);
    }
    return 4;  // XNET_GET_XNADDR_STATIC, as the reference
  }
  uint32_t XNetXnAddrToInAddr(Guest g, uint32_t xnaddr, uint32_t in_addr);
  uint32_t XNetInAddrToXnAddr(Guest g, uint32_t in_addr, uint32_t xnaddr, uint32_t xnkid);
  // XNetRegisterKey / XNetUnregisterKey: the XNKID (8 bytes) and XNKEY (16) pairs of a title's sessions, up to 64. A
  // key id registered again takes the new key. 0; WSAEINVAL for a null pointer or a key id not registered; WSAENOBUFS
  // for a 65th.
  uint32_t XNetRegisterKey(Guest g, uint32_t key_id, uint32_t key);
  uint32_t XNetUnregisterKey(Guest g, uint32_t key_id);
  // The same for a key id the host holds (8 bytes).
  uint32_t ForgetKey(const uint8_t* key_id);
  // XNetConnect (`address` the IN_ADDR's value) and XNetGetConnectStatus: idle (0) before a connect, then connected (2)
  // for the console's own address and lost (3) for any other: no other console answers. Off: WSAENETDOWN, lost (3).
  uint32_t XNetConnect(uint32_t address);
  uint32_t XNetGetConnectStatus(uint32_t address);
  // XNetUnregisterInAddr: the connection to `address` forgotten (0); WSAEINVAL for an address not connected to.
  uint32_t XNetUnregisterInAddr(uint32_t address);
  // XNetCleanup: the keys and the connections forgotten.
  void XNetForget();
  // XNetQosLookup: an XNQOS with one complete entry per address asked about (none was contacted: no other console
  // answers), from the kernel pool (XNetQosRelease gives it back), the event set. Off: WSAENETDOWN.
  uint32_t XNetQosLookup(Guest g, uint32_t addresses, uint32_t in_addresses, uint32_t event, uint32_t qos_ptr);

 private:
  struct Entry {
    int64_t host = -1;
    uint32_t type = 0;
    bool listening = false, connected = false;
    uint32_t event = 0, events = 0;                 // WSAEventSelect's
    bool receive_seen = false, send_seen = false;   // reported, until the call that takes it
    bool connect_seen = false, close_seen = false;  // reported
    uint32_t latched = 0;                           // FD_CONNECT, FD_CLOSE signalled: a re-select signals them again
  };
  struct Operation {
    uint32_t socket = 0;
    bool send = false, addressed = false;
    int flags = 0;
    std::vector<std::pair<uint32_t, uint32_t>> buffers;  // address, length
    uint32_t address = 0;                                // a send's destination
    uint16_t port = 0;
    uint32_t from = 0, from_length = 0;
    uint32_t overlapped = 0, event = 0, routine = 0, thread = 0;
    uint32_t sent = 0;
  };
  Entry* Find(uint32_t s);
  bool Off();
  // With mutex_ held. Attempt: whether the operation is over (`bytes`, `error`), false when it has to wait.
  bool Attempt(Guest g, const Entry& entry, Operation& operation, uint32_t& bytes, uint32_t& error);
  uint32_t Start(Guest g, Operation& operation, uint32_t done);
  void Finish(Guest g, const Operation& operation, uint32_t bytes, uint32_t error);
  void Abort(Guest g, uint32_t s);
  void Report(Guest g, Entry& entry);
  void StartWatch();
  void Wake();
  void Watch();
  // A call that took what WSAEventSelect reported.
  void Rearm(uint32_t s, bool send);
  std::deque<Operation> operations_;
  std::condition_variable finished_;
  std::vector<uint8_t> gathered_;
  std::thread watch_;
  std::mutex watch_mutex_;  // starting and stopping it
  bool watch_stop_ = false;
  std::atomic<bool> woken_{false};
  int64_t wake_ = -1;
  uint16_t wake_port_ = 0;
  Mode mode_ = Mode::kLoopback;
  std::mutex mutex_;
  std::map<uint32_t, Entry> sockets_;
  uint32_t next_ = 0x100;
  struct Key {
    std::array<uint8_t, 8> id;
    std::array<uint8_t, 16> key;
  };
  std::array<Key, 64> keys_{};
  std::array<uint32_t, 64> connected_{};  // the addresses connected to
  uint32_t key_count_ = 0, connected_count_ = 0;
};

inline Network& Net() { return Instance<Network>::Get(); }

}  // namespace any360::sys
