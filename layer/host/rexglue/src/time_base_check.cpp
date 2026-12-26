// The time base check's line, apart from the runtime's bindings: programs without graphics link it.
#include "any360/host/rexglue.h"
#include "any360/sys/time_base_check.h"

#include <rex/logging.h>

namespace any360::host::rexglue {

std::string TimeBaseCheckLine() {
  const any360::sys::TimeBaseChecked r = any360::sys::TimeBaseCheckResult();
  if (!r.compared) return {};
  return fmt::format("the counter's clock against the host's: {} reads compared (1 of {} a thread), at most {} ticks ahead and "
                     "{} behind (one step of the host's clock is {} ticks), {} went back; the title's own reads that went back: {}",
                     r.compared, any360::sys::kTimeBaseCheckEvery, r.ahead, r.behind, r.step, r.back, r.title_back);
}

}  // namespace any360::host::rexglue
