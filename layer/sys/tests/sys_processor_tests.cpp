// The console's six hardware threads on few host processors (include/any360/sys/processors.h): simulated 4-, 2- and
// 1-processor hosts, a 6-processor one, the hint taken or refused, one log line, guest threads hinted at their start.
#include <atomic>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "any360/sys/processors.h"

namespace {

int failures = 0;

void Check(bool ok, const char* what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++failures;
  }
}

std::vector<uint32_t> Map(const std::vector<uint32_t>& allowed) {
  std::vector<uint32_t> map;
  for (uint32_t cpu = 0; cpu < any360::sys::kGuestHardwareThreads; ++cpu) map.push_back(any360::sys::HintedProcessor(cpu, allowed));
  return map;
}

uint64_t g_mask = 0;
bool g_take = true;
thread_local std::vector<uint32_t> t_applied;
std::atomic<uint32_t> g_applied_calls{0};

uint64_t Allowed() { return g_mask; }
bool Apply(uint32_t processor) {
  t_applied.push_back(processor);
  g_applied_calls.fetch_add(1);
  return g_take;
}

}  // namespace

int main() {
  using namespace any360::sys;

  Check(ProcessorsInMask(0x300) == std::vector<uint32_t>{8, 9}, "mask 0x300: processors 8, 9");
  Check(ProcessorsInMask(0xF) == std::vector<uint32_t>{0, 1, 2, 3}, "mask 0xF: processors 0-3");
  Check(ProcessorsInMask(0).empty(), "mask 0: none");
  Check(ProcessorsInMask(uint64_t(1) << 63) == std::vector<uint32_t>{63}, "mask bit 63");

  // 4 processors (the N100): the three pairs on the first three, the fourth left out.
  Check(Map({0, 1, 2, 3}) == std::vector<uint32_t>{0, 0, 1, 1, 2, 2}, "4 processors: pairs on 0, 1, 2");
  Check(Map({4, 5, 6, 7}) == std::vector<uint32_t>{4, 4, 5, 5, 6, 6}, "4 processors from 4: pairs on 4, 5, 6");
  Check(Map({0, 1, 2}) == std::vector<uint32_t>{0, 0, 1, 1, 2, 2}, "3 processors: one pair each");
  Check(Map({0, 1, 2, 3, 4}) == std::vector<uint32_t>{0, 0, 1, 1, 2, 2}, "5 processors: pairs on the first three");
  // 2 processors (mask 0x300): two pairs on the first, one on the second.
  Check(Map({8, 9}) == std::vector<uint32_t>{8, 8, 8, 8, 9, 9}, "2 processors: 2-1");
  Check(Map({3}) == std::vector<uint32_t>{3, 3, 3, 3, 3, 3}, "1 processor: all on it");
  Check(Map({0, 1, 2, 3, 4, 5}) == std::vector<uint32_t>{0, 1, 2, 3, 4, 5}, "6 processors: one each");
  Check(Map({8, 9, 10, 11, 12, 13, 14}) == std::vector<uint32_t>{8, 9, 10, 11, 12, 13}, "7 processors: the first six");
  Check(HintedProcessor(9, {0, 1, 2, 3}) == 2, "a hardware thread past 5 as 5");

  ProcessorHints hints;
  std::vector<std::string> lines;
  hints.SetHost(&Allowed, &Apply);
  hints.SetLog([&](const std::string& line) { lines.push_back(line); });

  // 6 or more allowed: nothing hinted, nothing logged.
  g_mask = 0x3F00;
  Check(hints.HintCurrentThread(3) == -1, "6 processors: no hint");
  Check(t_applied.empty() && lines.empty(), "6 processors: no call, no log");

  // 4 allowed, hint taken: each call hints, one line in all.
  g_mask = 0xF;
  hints.SetHost(&Allowed, &Apply);
  for (uint32_t cpu = 0; cpu < 6; ++cpu) Check(hints.HintCurrentThread(cpu) == int32_t(HintedProcessor(cpu, {0, 1, 2, 3})), "4 processors: hinted to the mapped processor");
  Check(t_applied == std::vector<uint32_t>{0, 1, 2}, "4 processors: the hints the host got, none repeated");
  Check(hints.hinted() == 3, "4 processors: three hints taken");
  Check(lines.size() == 1, "one log line");
  Check(!lines.empty() && lines[0].find("4 processor(s)") != std::string::npos &&
            lines[0].find("0->0, 1->0, 2->1, 3->1, 4->2, 5->2") != std::string::npos &&
            lines[0].find("hinted") != std::string::npos,
        "the log line: count, mapping, hinted");

  // 2 allowed, many threads at once: still one line, every thread hinted.
  g_mask = 0x300;
  hints.SetHost(&Allowed, &Apply);
  std::vector<std::thread> threads;
  for (uint32_t i = 0; i < 32; ++i) threads.emplace_back([&hints, i] { hints.HintCurrentThread(i % 6); });
  for (std::thread& t : threads) t.join();
  Check(hints.hinted() == 3 + 32, "2 processors: every thread hinted");
  Check(lines.size() == 1, "still one log line");

  // A system that takes no hint (Linux): -1, nothing counted, one line that says so.
  ProcessorHints refused;
  std::vector<std::string> refused_lines;
  g_take = false;
  g_mask = 0x300;
  refused.SetHost(&Allowed, &Apply);
  refused.SetLog([&](const std::string& line) { refused_lines.push_back(line); });
  Check(refused.HintCurrentThread(4) == -1 && refused.HintCurrentThread(0) == -1, "no hint taken: -1");
  Check(refused.hinted() == 0, "no hint taken: none counted");
  Check(refused_lines.size() == 1 && refused_lines[0].find("no hint") != std::string::npos &&
            refused_lines[0].find("4->9") != std::string::npos,
        "no hint taken: one line with the mapping");
  g_take = true;

  // The process's own mask and the system's hint.
  const uint64_t own = ProcessAffinityMask();
  Check(own != 0, "the process's affinity mask");
#ifdef _WIN32
  Check(HintCurrentThreadToProcessor(ProcessorsInMask(own).front()), "Windows takes the hint");
#else
  Check(!HintCurrentThreadToProcessor(0), "Linux: no hint");
#endif

  if (failures) {
    std::fprintf(stderr, "sys_processor_tests: %d failing checks\n", failures);
    return 1;
  }
  std::printf("sys_processor_tests: 0 failing checks\n");
  return 0;
}
