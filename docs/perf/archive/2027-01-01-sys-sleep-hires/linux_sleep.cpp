// A 1, 2, 5 and 16 ms sleep on Linux as the layer makes it with the option off: std::this_thread::sleep_for, and a
// condition variable's timed wait (an object wait's).
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

int main() {
  using Clock = std::chrono::steady_clock;
  constexpr int kSamples = 400;
  for (const int wait : {0, 1}) {
    for (const int ms : {1, 2, 5, 16}) {
      for (const int count : {1, 4, 16}) {
        std::vector<std::vector<double>> all(count);
        std::vector<int> early(count);
        std::vector<std::thread> threads;
        for (int t = 0; t < count; ++t) {
          threads.emplace_back([&, t] {
            std::mutex mutex;
            std::condition_variable_any ready;
            std::unique_lock lock(mutex);
            for (int i = 0; i < kSamples; ++i) {
              const auto start = Clock::now();
              if (wait) {
                const auto until = start + std::chrono::milliseconds(ms);
                while (Clock::now() < until) ready.wait_until(lock, until);
              } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(ms));
              }
              const auto elapsed = Clock::now() - start;
              early[t] += elapsed < std::chrono::milliseconds(ms);
              all[t].push_back(std::chrono::duration<double, std::milli>(elapsed).count());
            }
          });
        }
        for (auto& t : threads) t.join();
        std::vector<double> values;
        int ends = 0;
        for (int t = 0; t < count; ++t) values.insert(values.end(), all[t].begin(), all[t].end()), ends += early[t];
        std::sort(values.begin(), values.end());
        std::printf("linux | %-28s | %2d ms | %2d threads | median %7.3f ms | p99 %7.3f ms | early %d\n",
                    wait ? "condition variable time-out" : "sleep_for", ms, count, values[values.size() / 2],
                    values[values.size() * 99 / 100], ends);
      }
    }
  }
}
