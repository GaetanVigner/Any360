#include "any360/sys/unknown_calls.h"

#include "any360/sys/xam_messages.h"

namespace any360::sys {

uint32_t UnknownCall(std::string_view line, uint32_t code) {
  xmsg::LogLineOnce(line);
  return code;
}

}  // namespace any360::sys
