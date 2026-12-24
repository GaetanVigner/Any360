#include "switches.h"

#include <algorithm>
#include <charconv>
#include <chrono>

#include "any360/sys/files.h"
#include "any360/sys/objects.h"
#include "any360/sys/scheduler.h"

namespace any360::bench {

const std::vector<Switch>& Switches::All() {
  static const std::vector<Switch> all = {
      {"sys_async_io", 1, 1},           {"sys_idle_backoff", 0, 1}, {"sys_keep_files", 1, 1},
      {"sys_spin_pacing", 0, 1},        {"sys_wait_first_look_ms", 1, 16}, {"sys_wait_look_ms", 1, 16},
      {"sys_yield_pacing", 0, 1},
  };
  return all;
}

Switches::Switches() {
  for (const Switch& s : All()) values_[s.name] = s.bench_value;
}

bool Switches::Set(const std::string& assignment, std::string& error) {
  const size_t equals = assignment.find('=');
  const std::string name = assignment.substr(0, equals);
  const auto it = values_.find(name);
  if (it == values_.end()) {
    error = "unknown switch " + name + " (";
    for (const Switch& s : All()) error += (&s == All().data() ? "" : ", ") + std::string(s.name);
    error += ")";
    return false;
  }
  const bool milliseconds = name.ends_with("_ms");
  const std::string text = equals == std::string::npos ? std::string() : assignment.substr(equals + 1);
  int value = -1;
  if (text == "true") value = 1;
  else if (text == "false") value = 0;
  else if (std::from_chars(text.data(), text.data() + text.size(), value).ptr != text.data() + text.size() || text.empty()) value = -1;
  if (value < (milliseconds ? 1 : 0) || value > (milliseconds ? 1000 : 1)) {
    error = name + " takes " + (milliseconds ? "1 to 1000 (milliseconds)" : "0 or 1") + ", not \"" + text + "\"";
    return false;
  }
  it->second = value;
  return true;
}

void Switches::AsTitles() {
  for (const Switch& s : All()) values_[s.name] = s.title_value;
}

void Switches::Apply() const {
  sys::Objects().SetWaitLook(std::chrono::milliseconds(values_.at("sys_wait_look_ms")),
                             std::chrono::milliseconds(values_.at("sys_wait_first_look_ms")));
  sys::Threads().SetIdleBackoff(values_.at("sys_idle_backoff") != 0);
  sys::Threads().SetYieldPacing(values_.at("sys_yield_pacing") != 0);
  sys::Threads().SetSpinPacing(values_.at("sys_spin_pacing") != 0);
  sys::Files().SetKeepHostFiles(values_.at("sys_keep_files") != 0);
  sys::Files().SetAsyncIo(values_.at("sys_async_io") != 0);
}

}  // namespace any360::bench
