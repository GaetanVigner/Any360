// The watch that keeps the runtime's name out of the host's window titles (any360/sys/window_titles.h).
#include "any360/sys/window_titles.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <atomic>

namespace any360::sys {

#ifdef _WIN32
namespace {

std::atomic<HHOOK> g_hook{nullptr};
std::atomic<RuntimeWindowTitleSeen> g_seen{nullptr};
thread_local bool g_retitling = false;

std::string Utf8(const std::wstring& text) {
  if (text.empty()) return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
  std::string out(size_t(size > 0 ? size : 0), '\0');
  if (size > 0) WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size, nullptr, nullptr);
  return out;
}

std::wstring Wide(const std::string& text) {
  if (text.empty()) return {};
  const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
  std::wstring out(size_t(size > 0 ? size : 0), L'\0');
  if (size > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size);
  return out;
}

// A top-level window whose title names the runtime gets WindowTitleShown of it.
void Retitle(HWND hwnd) {
  if (g_retitling || !hwnd || (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CHILD)) return;
  const int length = GetWindowTextLengthW(hwnd);
  if (length <= 0) return;
  std::wstring wide(size_t(length) + 1, L'\0');
  wide.resize(size_t(GetWindowTextW(hwnd, wide.data(), length + 1)));
  const std::string title = Utf8(wide);
  if (!WindowTitleNamesRuntime(title)) return;
  g_retitling = true;
  SetWindowTextW(hwnd, Wide(WindowTitleShown(title)).c_str());
  g_retitling = false;
  if (const RuntimeWindowTitleSeen seen = g_seen.load()) seen(title);
}

// After the window procedure handled a sent message: the title as created (WM_CREATE, Win32 windows take theirs from
// CreateWindowEx), as set later (WM_SETTEXT, SDL sets it after creating the window untitled), and as it is about to be
// shown (WM_SHOWWINDOW, sent before the window becomes visible).
LRESULT CALLBACK AfterMessage(int code, WPARAM wparam, LPARAM lparam) {
  if (code == HC_ACTION) {
    const auto* message = reinterpret_cast<const CWPRETSTRUCT*>(lparam);
    if (message->message == WM_CREATE || message->message == WM_SETTEXT ||
        (message->message == WM_SHOWWINDOW && message->wParam)) {
      Retitle(message->hwnd);
    }
  }
  return CallNextHookEx(nullptr, code, wparam, lparam);
}

}  // namespace

bool WatchWindowTitles(RuntimeWindowTitleSeen seen) {
  if (g_hook.load()) return true;
  g_seen.store(seen);
  HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROCRET, AfterMessage, nullptr, GetCurrentThreadId());
  if (!hook) return false;
  HHOOK expected = nullptr;
  if (!g_hook.compare_exchange_strong(expected, hook)) UnhookWindowsHookEx(hook);
  return true;
}

void StopWatchingWindowTitles() {
  if (HHOOK hook = g_hook.exchange(nullptr)) UnhookWindowsHookEx(hook);
}

bool WatchingWindowTitles() { return g_hook.load() != nullptr; }

#else

bool WatchWindowTitles(RuntimeWindowTitleSeen) { return false; }
void StopWatchingWindowTitles() {}
bool WatchingWindowTitles() { return false; }

#endif

}  // namespace any360::sys
