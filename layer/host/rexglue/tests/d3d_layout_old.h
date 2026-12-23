// A title's d3d_layout.h as the tool wrote it before the flag bytes' bits.
#pragma once

#include "any360/xdk/d3d_state.h"

namespace title_d3d {

inline const any360::xdk::D3dLayout kLayout = [] {
  any360::xdk::D3dLayout l;
  l.device_bytes = 22784;
  return l;
}();

}  // namespace title_d3d
