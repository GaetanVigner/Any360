// any360/host/pointer_lock.h on the runtime's window.
#include "any360/host/pointer_lock.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/ui/imgui_drawer.h>
#include <rex/ui/window.h>
#include <rex/ui/windowed_app_context.h>

#ifndef _WIN32
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_video.h>
#endif

REXCVAR_DEFINE_BOOL(any360_pointer_lock, true, "Kernel",
                    "Any360 input group: the title's window holds the mouse pointer, hidden, while a controller is in use "
                    "(Steam Input moves the mouse with the right stick on a desktop); false: the pointer stays free");

namespace any360::host::rexglue {
namespace {

PointerLock g_lock;

// The UI thread's own.
struct Held {
  bool pointer = false;
  bool refused = false;
  bool started = false;
};
Held g_held;

// The runtimes titles build on differ here: ReXGlue 0.8 has neither the relative mouse nor the question about dialogs
// (The Simpsons Game's GTK window holds a captured pointer in its middle itself).
template <typename Drawer>
bool OverlayOpen(Drawer* drawer) {
  if constexpr (requires { drawer->HasDialogs(); }) return drawer && drawer->HasDialogs();
  return false;
}
// Linux: a point in the middle of the window the pointer stays in. SDL's relative mode on X11 only keeps the pointer in
// the window, and a full screen window has the screen's edges and corners, the desktop's own.
void FencePointer([[maybe_unused]] bool hold) {
#ifndef _WIN32
  int count = 0;
  SDL_Window** const windows = SDL_GetWindows(&count);
  for (int i = 0; windows && i < count; ++i) {
    SDL_Rect middle{0, 0, 1, 1};
    SDL_GetWindowSize(windows[i], &middle.x, &middle.y);
    middle.x /= 2, middle.y /= 2;
    SDL_SetWindowMouseRect(windows[i], hold ? &middle : nullptr);
  }
  SDL_free(windows);
#endif
}

template <typename Window>
bool HoldPointer(Window* window, bool hold) {
  if constexpr (requires(int32_t& at) { window->SetRelativeMouseMode(hold); window->WarpMouseToCenter(at, at); }) {
    using Cursor = typename Window::CursorVisibility;
    if (!hold) {
      FencePointer(false);
      window->SetRelativeMouseMode(false);
      window->SetCursorVisibility(Cursor::kAutoHidden);
      return false;
    }
    // Hidden first: Xwayland only locks the desktop's pointer for a warp made while it is hidden.
    int32_t x = 0, y = 0;
    window->SetCursorVisibility(Cursor::kHidden);
    window->WarpMouseToCenter(x, y);
    if (window->SetRelativeMouseMode(true)) {
      FencePointer(true);
      return true;
    }
    window->SetCursorVisibility(Cursor::kAutoHidden);
  } else if constexpr (requires { window->ReportsRelativeMouseMotion(); }) {
    using Cursor = typename Window::CursorVisibility;
    if (hold) {
      window->SetCursorVisibility(Cursor::kHidden);  // first: the grab takes the cursor as it is
      window->CaptureMouse();
      if (window->ReportsRelativeMouseMotion()) return true;
    }
    window->ReleaseMouse();
    window->SetCursorVisibility(Cursor::kAutoHidden);
  }
  return false;
}

void Update(rex::Runtime* runtime) {
  using Cursor = rex::ui::Window::CursorVisibility;
  rex::ui::Window* const window = runtime->display_window();
  if (!window) return;
  if (!g_held.started) {
    // The pointer the desktop left over the window goes away by itself, unless the title already decides about it.
    g_held.started = true;
    if (window->GetCursorVisibility() == Cursor::kVisible) window->SetCursorVisibility(Cursor::kAutoHidden);
  }
  PointerLock::Window state;
  state.focused = window->HasFocus();
  state.overlay_open = OverlayOpen(runtime->imgui_drawer());
  state.mouse_look = rex::cvar::GetFlagByName("mnk_mode") == "true" && rex::cvar::GetFlagByName("mnk_mouse") == "true";
  const bool wanted = REXCVAR_GET(any360_pointer_lock) && g_lock.Wanted(state, PointerLock::Clock::now());
  if (wanted == g_held.pointer || (wanted && g_held.refused)) return;
  if (!wanted) {
    // Mouse look took over meanwhile: the pointer is its to give back.
    if (!state.mouse_look) HoldPointer(window, false);
    g_held.pointer = false;
    return;
  }
  g_held.pointer = HoldPointer(window, true);
  g_held.refused = !g_held.pointer;
  if (g_held.refused) REXLOG_WARN("Any360: this runtime's window cannot hold the mouse pointer while a pad is in use");
}

}  // namespace

void PadPolled(rex::Runtime* runtime, const sys::GamepadState& pad) {
  if (!g_lock.Polled(PadHeld(pad), PointerLock::Clock::now())) return;
  rex::ui::Window* const window = runtime ? runtime->display_window() : nullptr;
  if (!window) return;
  window->app_context().CallInUIThreadDeferred([runtime] { Update(runtime); });
}

}  // namespace any360::host::rexglue
