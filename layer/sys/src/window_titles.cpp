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
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace any360::sys {

namespace {

std::mutex g_icon_lock;
std::shared_ptr<const RgbaImage> g_icon_image;

}  // namespace

std::shared_ptr<const RgbaImage> WatchedWindowIcon() {
  std::lock_guard<std::mutex> lock(g_icon_lock);
  return g_icon_image;
}

std::filesystem::path WindowIconCachePath(const std::filesystem::path& executable) {
  std::filesystem::path root;
#ifdef _WIN32
  if (const char* local = std::getenv("LOCALAPPDATA"); local && *local) root = std::filesystem::path(local) / "Any360";
#else
  if (const char* cache = std::getenv("XDG_CACHE_HOME"); cache && *cache) {
    root = std::filesystem::path(cache) / "any360";
  } else if (const char* home = std::getenv("HOME"); home && *home) {
    root = std::filesystem::path(home) / ".cache" / "any360";
  }
#endif
  if (root.empty() || executable.empty()) return {};
  uint64_t hash = 0xCBF29CE484222325ull;  // FNV-1a 64 of the path as UTF-8
  for (const char c : executable.generic_u8string()) hash = (hash ^ uint8_t(c)) * 0x100000001B3ull;
  char suffix[24];
  std::snprintf(suffix, sizeof suffix, "-%016llx.png", static_cast<unsigned long long>(hash));
  return root / "window_icons" / (executable.stem().u8string() + reinterpret_cast<const char8_t*>(suffix));
}

std::filesystem::path TitleBundleIconPath(const std::filesystem::path& executable) {
  std::error_code error;
  if (const char* given = std::getenv("ANY360_WINDOW_ICON"); given && *given) {
    const std::filesystem::path path = std::filesystem::u8path(given);
    if (std::filesystem::is_regular_file(path, error)) return path;
  }
  if (executable.empty()) return {};
  std::filesystem::path folder = executable.parent_path();
  for (int up = 0; up <= 4 && !folder.empty(); ++up) {
    const std::filesystem::path icon = folder / "icons" / "title.png";
    if (std::filesystem::is_regular_file(folder / "any360.game.json", error) &&
        std::filesystem::is_regular_file(icon, error)) {
      return icon;
    }
    if (folder == folder.parent_path()) break;
    folder = folder.parent_path();
  }
  return {};
}

std::filesystem::path CurrentExecutablePath() {
#ifdef _WIN32
  std::wstring path(32768, L'\0');
  path.resize(GetModuleFileNameW(nullptr, path.data(), DWORD(path.size())));
  return std::filesystem::path(path);
#else
  std::error_code error;
  return std::filesystem::read_symlink("/proc/self/exe", error);
#endif
}

#ifdef _WIN32
namespace {

std::atomic<HHOOK> g_hook{nullptr};
std::atomic<HWND> g_title_window{nullptr};  // the window whose runtime title the watch replaced
std::mutex g_hicon_lock;
HICON g_hicon = nullptr;  // the icon made of g_icon_image, kept while a window may show it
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

HICON MakeIcon(const RgbaImage& image) {
  if (!image.width || !image.height || image.pixels.size() != size_t(image.width) * image.height) return nullptr;
  BITMAPV5HEADER header = {};
  header.bV5Size = sizeof header;
  header.bV5Width = LONG(image.width);
  header.bV5Height = -LONG(image.height);  // rows from the top
  header.bV5Planes = 1;
  header.bV5BitCount = 32;
  header.bV5Compression = BI_BITFIELDS;
  header.bV5RedMask = 0x00FF0000, header.bV5GreenMask = 0x0000FF00, header.bV5BlueMask = 0x000000FF;
  header.bV5AlphaMask = 0xFF000000;
  void* bits = nullptr;
  HDC screen = GetDC(nullptr);
  HBITMAP color = CreateDIBSection(screen, reinterpret_cast<const BITMAPINFO*>(&header), DIB_RGB_COLORS, &bits, nullptr, 0);
  ReleaseDC(nullptr, screen);
  if (!color || !bits) return nullptr;
  auto* out = static_cast<uint32_t*>(bits);
  for (size_t i = 0; i < image.pixels.size(); ++i) {  // RGBA (R low) to BGRA (B low)
    const uint32_t p = image.pixels[i];
    out[i] = (p & 0xFF00FF00u) | ((p & 0xFF) << 16) | ((p >> 16) & 0xFF);
  }
  const std::vector<uint8_t> zero(((size_t(image.width) + 15) / 16) * 2 * image.height, 0);
  HBITMAP mask = CreateBitmap(int(image.width), int(image.height), 1, 1, zero.data());
  ICONINFO info = {TRUE, 0, 0, mask, color};
  HICON icon = mask ? CreateIconIndirect(&info) : nullptr;
  DeleteObject(color);
  if (mask) DeleteObject(mask);
  return icon;
}

// The watched icon as an HICON, made once per image.
HICON WatchedHicon() {
  static std::shared_ptr<const RgbaImage> made_from;
  const std::shared_ptr<const RgbaImage> image = WatchedWindowIcon();
  std::lock_guard<std::mutex> lock(g_hicon_lock);
  if (image != made_from) {
    made_from = image;
    g_hicon = image ? MakeIcon(*image) : nullptr;  // an earlier icon stays alive: a window may still show it
  }
  return g_hicon;
}

void GiveIcon(HWND hwnd, HICON icon) {
  SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
  SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
}

// The title's window as it is about to be shown: the watched icon, unless it has it already.
void IconBeforeShow(HWND hwnd) {
  if (hwnd != g_title_window.load()) return;
  HICON icon = WatchedHicon();
  if (icon && reinterpret_cast<HICON>(SendMessageW(hwnd, WM_GETICON, ICON_BIG, 0)) != icon) GiveIcon(hwnd, icon);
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
  g_title_window.store(hwnd);
  if (HICON icon = WatchedHicon()) GiveIcon(hwnd, icon);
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
      if (message->message == WM_SHOWWINDOW) IconBeforeShow(message->hwnd);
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

bool SetNativeWindowIcon(void* native_window, const RgbaImage& image) {
  HWND hwnd = static_cast<HWND>(native_window);
  if (!hwnd || !IsWindow(hwnd)) return false;
  HICON icon = MakeIcon(image);  // kept: the window shows it until it is given another
  if (!icon) return false;
  GiveIcon(hwnd, icon);
  return true;
}

#else

bool SetNativeWindowIcon(void*, const RgbaImage&) { return false; }

bool WatchWindowTitles(RuntimeWindowTitleSeen) { return false; }
void StopWatchingWindowTitles() {}
bool WatchingWindowTitles() { return false; }

#endif

bool SetWatchedWindowIcon(std::span<const uint8_t> png) {
  std::shared_ptr<RgbaImage> image;
  if (!png.empty()) {
    image = std::make_shared<RgbaImage>();
    if (!DecodePng(png, *image) || !image->width || !image->height) image.reset();
  }
  std::lock_guard<std::mutex> lock(g_icon_lock);
  g_icon_image = image;
  return image != nullptr;
}

}  // namespace any360::sys
