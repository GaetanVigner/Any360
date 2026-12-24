// One process-wide instance of a layer service (the XAM state, the file system, the object manager...), built on its
// first use like a function-local static, and reached afterwards through one load of a published pointer instead of
// the thread-safe static's guard (a thread-local epoch compare on every call).
#pragma once

#include <atomic>

namespace any360::sys {

template <class T>
class Instance {
 public:
  static T& Get() {
    if (T* p = published_.load(std::memory_order_acquire)) [[likely]] return *p;
    return Build();
  }

 private:
  [[gnu::noinline]] static T& Build() {
    static T instance;
    published_.store(&instance, std::memory_order_release);
    return instance;
  }
  static inline std::atomic<T*> published_{nullptr};
};

}  // namespace any360::sys
