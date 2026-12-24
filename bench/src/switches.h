// The runtime switches of any360::sys a run can set (--set name=value), under the names of the titles' options without
// their any360_ prefix (layer/host/rexglue/src/settings.cpp), so that one optimisation is measured on and off.
#pragma once

#include <map>
#include <string>
#include <vector>

namespace any360::bench {

struct Switch {
  const char* name;
  int bench_value;  // any360::sys's own default, which the bench runs with
  int title_value;  // the titles' options' default
};

class Switches {
 public:
  static const std::vector<Switch>& All();
  Switches();
  // "name=value"; false with the reason in `error` (unknown name, no value, a value out of range).
  bool Set(const std::string& assignment, std::string& error);
  // Every switch as a title runs with it.
  void AsTitles();
  // Every value, given to any360::sys.
  void Apply() const;
  const std::map<std::string, int>& values() const { return values_; }

 private:
  std::map<std::string, int> values_;
};

}  // namespace any360::bench
