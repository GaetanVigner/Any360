#include "any360/sys/online_search.h"

#include "any360/sys/xam_messages.h"

namespace any360::sys::online {
namespace {

constexpr uint32_t kHeaderBytes = 8;  // XSESSION_SEARCHRESULT_HEADER

// Where a message's buffer holds the results' size and address.
struct Results {
  uint32_t length, size_at, address_at;
};
constexpr Results kById{20, 12, 16}, kEx{36, 24, 28};

uint32_t Empty(Guest g, uint32_t buffer, uint32_t length, const Results& at) {
  const uint32_t results = buffer && length == at.length ? g.Load32(buffer + at.address_at) : 0;
  if (!results || g.Load32(buffer + at.size_at) < kHeaderBytes) return xmsg::kHrSuccess;
  g.Store32(results, 0);
  g.Store32(results + 4, 0);
  return xmsg::kHrSuccess;
}

}  // namespace

uint32_t EmptySearchById(Guest g, uint32_t buffer, uint32_t length) { return Empty(g, buffer, length, kById); }
uint32_t EmptySearchEx(Guest g, uint32_t buffer, uint32_t length) { return Empty(g, buffer, length, kEx); }

}  // namespace any360::sys::online
