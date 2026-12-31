// vk::ChildWindow over hidden windows (nothing is ever shown on screen): its parent, styles and client area, the area
// followed (an empty one included), the mouse let through, the focus left alone, destruction from its thread, from
// another and with its parent, and a parent owned by another thread refused.
#include <cstdio>
#include <thread>

#include "any360/gfx/vulkan/child_window.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

using any360::gfx::vk::ChildWindow;

namespace {
int g_checks = 0, g_failures = 0;
#define CHECK(condition)                                                                                  \
  do {                                                                                                    \
    ++g_checks;                                                                                           \
    if (!(condition) && ++g_failures <= 20) std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
  } while (0)

HWND MakeParent() {
  return CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, -20000, -20000, 640, 360,
                         nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}
void Size(HWND window, int width, int height) {
  SetWindowPos(window, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}
bool SameClient(HWND a, HWND b) {
  RECT x{}, y{};
  return GetClientRect(a, &x) && GetClientRect(b, &y) && x.right == y.right && x.bottom == y.bottom;
}
// A window procedure that keeps WM_WINDOWPOSCHANGED to itself: no WM_SIZE is sent for its window.
LRESULT CALLBACK KeepsPosition(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  return message == WM_WINDOWPOSCHANGED ? 0 : DefWindowProcW(window, message, wparam, lparam);
}
void Pump() {
  MSG message;
  while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
}
}  // namespace

int main() {
  const HWND parent = MakeParent();
  CHECK(parent != nullptr);
  const HWND focus = GetFocus();
  {
    ChildWindow child;
    CHECK(!child.Create(nullptr) && !child.handle() && !child.error().empty());
    CHECK(child.Create(parent) && child.error().empty());
    const HWND window = static_cast<HWND>(child.handle());
    CHECK(window && GetAncestor(window, GA_PARENT) == parent);
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE), extended = GetWindowLongPtrW(window, GWL_EXSTYLE);
    CHECK((style & WS_CHILD) && !(style & WS_VISIBLE));
    CHECK((extended & WS_EX_NOACTIVATE) && (extended & WS_EX_NOPARENTNOTIFY));
    CHECK(SameClient(window, parent));
    POINT origin{0, 0};
    ClientToScreen(window, &origin);
    POINT parent_origin{0, 0};
    ClientToScreen(parent, &parent_origin);
    CHECK(origin.x == parent_origin.x && origin.y == parent_origin.y);
    for (const auto [w, h] : {std::pair{1280, 720}, {321, 1001}, {0, 0}, {800, 600}}) {
      Size(parent, w, h);
      CHECK(SameClient(window, parent));
      RECT r{};
      GetClientRect(window, &r);
      CHECK(r.right == w && r.bottom == h);
    }
    CHECK(SendMessageW(window, WM_NCHITTEST, 0, 0) == HTTRANSPARENT);
    CHECK(SendMessageW(window, WM_MOUSEACTIVATE, 0, 0) == MA_NOACTIVATE);
    CHECK(GetForegroundWindow() != window && GetForegroundWindow() != parent && GetFocus() == focus);
    CHECK(!IsWindowVisible(window) && !IsWindowVisible(parent));

    // Shown under a hidden parent: the styles change, nothing reaches the screen.
    ChildWindow::Show(window);
    CHECK(GetWindowLongPtrW(window, GWL_STYLE) & WS_VISIBLE);
    CHECK(GetWindowLongPtrW(parent, GWL_STYLE) & WS_CLIPCHILDREN);
    CHECK(!IsWindowVisible(window) && !IsWindowVisible(parent));
    CHECK(GetForegroundWindow() != window && GetForegroundWindow() != parent && GetFocus() == focus);
    ChildWindow::Show(nullptr);

    child.Destroy();
    CHECK(!child.handle() && !IsWindow(window));
    Size(parent, 500, 400);  // the parent no longer follows for a gone child
    CHECK(child.Create(parent) && SameClient(static_cast<HWND>(child.handle()), parent));
  }

  // A parent that never gets WM_SIZE is followed all the same.
  {
    const HWND quiet = MakeParent();
    SetWindowLongPtrW(quiet, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(KeepsPosition));
    ChildWindow child;
    CHECK(child.Create(quiet));
    const HWND window = static_cast<HWND>(child.handle());
    for (const auto [w, h] : {std::pair{1024, 576}, {0, 0}, {400, 300}}) {
      Size(quiet, w, h);
      CHECK(SameClient(window, quiet));
    }
    child.Destroy();
    DestroyWindow(quiet);
  }

  // Destroyed by another thread: posted, done when the owner pumps.
  {
    ChildWindow child;
    CHECK(child.Create(parent));
    const HWND window = static_cast<HWND>(child.handle());
    std::thread([&] { child.Destroy(); }).join();
    CHECK(IsWindow(window));
    Pump();
    CHECK(!IsWindow(window));
    Size(parent, 320, 200);
    CHECK(IsWindow(parent));
  }

  // Another thread than the parent's: refused at once, the owner not pumping.
  std::thread([&] {
    ChildWindow child;
    CHECK(!child.Create(parent) && !child.handle() && !child.error().empty());
  }).join();

  // The parent destroyed first.
  {
    ChildWindow child;
    CHECK(child.Create(parent));
    const HWND window = static_cast<HWND>(child.handle());
    DestroyWindow(parent);
    CHECK(!IsWindow(window));
    CHECK(!child.Create(parent) && !child.handle());
  }

  std::printf("gfx_child_window_tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
