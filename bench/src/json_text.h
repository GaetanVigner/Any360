// The pieces of the report's JSON made of names and tables.
#pragma once

#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "call_table.h"

namespace any360::bench {

inline std::string JsonString(std::string_view text) {
  std::string out = "\"";
  for (const char c : text) {
    if (c == '"' || c == '\\') {
      out += '\\', out += c;
    } else if (uint8_t(c) < 0x20) {
      char escape[8];
      std::snprintf(escape, sizeof(escape), "\\u%04x", unsigned(uint8_t(c)));
      out += escape;
    } else {
      out += c;
    }
  }
  return out + "\"";
}

template <class Value>
std::string JsonMap(const std::map<std::string, Value>& values) {
  std::string out = "{";
  for (const auto& [name, value] : values) {
    out += (out.size() > 1 ? ", " : "") + JsonString(name) + ": ";
    if constexpr (std::is_convertible_v<Value, std::string_view>) out += JsonString(value);
    else out += std::to_string(value);
  }
  return out + "}";
}

// Calls and their totals; `frames`: the frames (or rounds) they were made in.
inline std::string JsonCalls(const std::vector<CallFigures>& calls, uint64_t frames) {
  std::string out = "{\"frames\": " + std::to_string(frames) + ", \"calls\": [";
  for (size_t i = 0; i < calls.size(); ++i) {
    const CallFigures& c = calls[i];
    out += (i ? ",\n    " : "\n    ") + ("{\"name\": " + JsonString(c.name)) + ", \"count\": " + std::to_string(c.count) +
           ", \"ns\": " + std::to_string(c.ns) + ", \"bytes\": " + std::to_string(c.bytes) +
           ", \"allocations\": " + std::to_string(c.allocations) + "}";
  }
  return out + "]}";
}

}  // namespace any360::bench
