#include "any360/gfx/vulkan/child_window.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <commctrl.h>

namespace any360::gfx::vk {

namespace {
constexpr wchar_t kClass[] = L"Any360PresentChild";

void Fit(HWND child, HWND parent) {
  RECT r{};
  if (!GetClientRect(parent, &r)) return;
  SetWindowPos(child, nullptr, 0, 0, r.right, r.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
}

LRESULT CALLBACK FollowParent(HWND parent, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR) {
  const LRESULT result = DefSubclassProc(parent, message, wparam, lparam);
  if (message == WM_WINDOWPOSCHANGED) Fit(reinterpret_cast<HWND>(id), parent);
  return result;
}

LRESULT CALLBACK ChildProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_NCDESTROY:
      RemoveWindowSubclass(reinterpret_cast<HWND>(GetWindowLongPtrW(window, GWLP_USERDATA)), FollowParent,
                           reinterpret_cast<UINT_PTR>(window));
      break;
  }
  return DefWindowProcW(window, message, wparam, lparam);
}

bool OwnedByThisThread(HWND window) { return GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId(); }
}  // namespace

bool ChildWindow::Create(void* parent_window) {
  Destroy();
  error_.clear();
  const HWND parent = static_cast<HWND>(parent_window);
  const auto fail = [this](const char* why) {
    error_ = std::string(why) + " (error " + std::to_string(GetLastError()) + ")";
    return false;
  };
  if (!parent || !IsWindow(parent)) return fail("no parent window");
  if (!OwnedByThisThread(parent)) return fail("not on the parent window's thread");
  const HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSW type{};
  type.lpfnWndProc = ChildProc;
  type.hInstance = instance;
  type.lpszClassName = kClass;
  if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return fail("RegisterClass failed");
  RECT r{};
  if (!GetClientRect(parent, &r)) return fail("GetClientRect failed");
  const HWND child = CreateWindowExW(WS_EX_NOPARENTNOTIFY | WS_EX_NOACTIVATE, kClass, L"", WS_CHILD | WS_CLIPSIBLINGS,
                                     0, 0, r.right, r.bottom, parent, nullptr, instance, nullptr);
  if (!child) return fail("CreateWindowEx failed");
  SetWindowLongPtrW(child, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(parent));
  if (!SetWindowSubclass(parent, FollowParent, reinterpret_cast<UINT_PTR>(child), 0)) {
    DestroyWindow(child);
    return fail("SetWindowSubclass failed");
  }
  window_ = child;
  return true;
}

void ChildWindow::Show(void* window) {
  const HWND child = static_cast<HWND>(window);
  if (!child || !IsWindow(child)) return;
  const HWND parent = GetAncestor(child, GA_PARENT);
  if (OwnedByThisThread(child)) {
    SetWindowLongPtrW(parent, GWL_STYLE, GetWindowLongPtrW(parent, GWL_STYLE) | WS_CLIPCHILDREN);
    ShowWindow(child, SW_SHOWNA);
  } else {
    ShowWindowAsync(child, SW_SHOWNA);
  }
}

void ChildWindow::Destroy() {
  const HWND child = static_cast<HWND>(window_);
  window_ = nullptr;
  if (!child || !IsWindow(child)) return;
  if (OwnedByThisThread(child)) {
    DestroyWindow(child);
  } else {
    PostMessageW(child, WM_CLOSE, 0, 0);
  }
}

}  // namespace any360::gfx::vk
