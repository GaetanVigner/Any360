// The first title a window shows names no runtime (include/any360/sys/window_titles.h): the title Any360 shows in place
// of the runtime's, and on Windows real windows replaying both ways the runtime titles its window (the title given at
// creation, Win32; created untitled then titled, SDL), every title they hold recorded from creation on.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "any360/sys/version.h"
#include "any360/sys/window_titles.h"
#include "mini_png.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

int failures = 0;

void Check(bool ok, const std::string& what) {
  if (!ok) {
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    ++failures;
  }
}

bool NamesRexglue(std::string text) {
  for (char& c : text) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
  return text.find("rexglue") != std::string::npos;
}

const char* const kStamps[] = {"mirrorsedge [rexglue-v0.10.0-Release]", "tdu [rexglue-v0.8.0-Debug]",
                               "Simpsons [REXGLUE-v0.8.0-Release]", "codbo [ReXGlue v0.10.0]"};

#ifdef _WIN32

std::string Utf8(const std::wstring& text) {
  if (text.empty()) return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
  std::string out(size_t(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size, nullptr, nullptr);
  return out;
}

std::wstring Wide(const std::string& text) {
  if (text.empty()) return {};
  const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
  std::wstring out(size_t(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size);
  return out;
}

std::string TextOf(HWND hwnd) {
  wchar_t text[512] = {};
  GetWindowTextW(hwnd, text, 512);
  return Utf8(text);
}

// Every title the test's windows hold after each message that sets or shows one, from creation on, and the one each
// holds when it becomes visible.
struct Record {
  HWND window = nullptr;
  std::vector<std::string> titles;
  std::vector<std::string> shown;
  std::vector<HICON> icons_set;      // every WM_SETICON (big) from creation on
  std::vector<HICON> icon_at_show;   // the big icon each time the window became visible
};
Record g_record;

LRESULT CALLBACK Recorder(int code, WPARAM wparam, LPARAM lparam) {
  if (code == HC_ACTION) {
    const auto* m = reinterpret_cast<const CWPRETSTRUCT*>(lparam);
    if (m->message == WM_NCCREATE || m->message == WM_CREATE || m->message == WM_SETTEXT) {
      g_record.titles.push_back(TextOf(m->hwnd));
    } else if (m->message == WM_WINDOWPOSCHANGED &&
               (reinterpret_cast<const WINDOWPOS*>(m->lParam)->flags & SWP_SHOWWINDOW)) {
      g_record.shown.push_back(TextOf(m->hwnd));
      g_record.icon_at_show.push_back(reinterpret_cast<HICON>(SendMessageW(m->hwnd, WM_GETICON, ICON_BIG, 0)));
    } else if (m->message == WM_SETICON && m->wParam == ICON_BIG) {
      g_record.icons_set.push_back(reinterpret_cast<HICON>(m->lParam));
    }
  }
  return CallNextHookEx(nullptr, code, wparam, lparam);
}

std::vector<std::string> g_seen;
void Seen(const std::string& runtime_title) { g_seen.push_back(runtime_title); }

constexpr wchar_t kClass[] = L"Any360WindowTitlesTest";

// One window the way a runtime makes its own. `at_creation`: CreateWindowEx with the title (Win32); otherwise created
// untitled then titled with SetWindowText (SDL). `child_of`: a child window instead. The record covers it all.
struct Made {
  std::string after_create;  // the title as CreateWindowEx returned it
  std::string after_set;     // as SetWindowText returned it (SDL's way)
  std::string final_title;
  Record record;
};

Made MakeWindow(const std::string& title, bool at_creation, HWND child_of = nullptr) {
  g_record = {};
  HHOOK recorder = SetWindowsHookExW(WH_CALLWNDPROCRET, Recorder, nullptr, GetCurrentThreadId());
  const std::wstring wide = Wide(title);
  const DWORD style = child_of ? WS_CHILD : WS_OVERLAPPEDWINDOW;
  HWND hwnd = CreateWindowExW(WS_EX_NOACTIVATE | (child_of ? 0 : WS_EX_TOOLWINDOW), kClass,
                              at_creation ? wide.c_str() : L"", style, child_of ? 0 : -32000, child_of ? 0 : -32000,
                              64, 64, child_of, nullptr, GetModuleHandleW(nullptr), nullptr);
  Made made;
  if (!hwnd) {
    UnhookWindowsHookEx(recorder);
    Check(false, "CreateWindowExW");
    return made;
  }
  made.after_create = TextOf(hwnd);
  if (!at_creation) {
    SetWindowTextW(hwnd, wide.c_str());
    made.after_set = TextOf(hwnd);
  }
  ShowWindow(hwnd, SW_SHOWNOACTIVATE);
  made.final_title = TextOf(hwnd);
  UnhookWindowsHookEx(recorder);
  made.record = g_record;
  DestroyWindow(hwnd);
  return made;
}

void WindowsTests() {
  WNDCLASSW window_class = {};
  window_class.lpfnWndProc = DefWindowProcW;
  window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.lpszClassName = kClass;
  Check(RegisterClassW(&window_class) != 0, "RegisterClassW");

  // Without the watch the runtime's title is what the window shows: the record sees it, so it would see a miss.
  {
    Check(!any360::sys::WatchingWindowTitles(), "no watch before WatchWindowTitles");
    const Made made = MakeWindow(kStamps[0], true);
    Check(!made.record.shown.empty() && NamesRexglue(made.record.shown.front()),
          "control: without the watch the window shows the runtime's title");
  }

  Check(any360::sys::WatchWindowTitles(&Seen), "WatchWindowTitles");
  Check(any360::sys::WatchingWindowTitles(), "WatchingWindowTitles once on");
  Check(any360::sys::WatchWindowTitles(&Seen), "WatchWindowTitles twice: still one watch");
  for (const char* stamp : kStamps) {
    for (const bool at_creation : {true, false}) {
      const std::string way = std::string(at_creation ? "titled at creation (Win32): " : "titled after (SDL): ") + stamp;
      g_seen.clear();
      const Made made = MakeWindow(stamp, at_creation);
      Check(made.record.shown.size() == 1, way + ": shown once");
      for (const std::string& shown : made.record.shown) {
        Check(!NamesRexglue(shown), way + ": the first title the window shows names no runtime (\"" + shown + "\")");
      }
      Check(!NamesRexglue(made.after_create), way + ": no runtime title once CreateWindowEx returned");
      Check(!NamesRexglue(made.after_set), way + ": no runtime title once SetWindowText returned");
      Check(made.final_title == any360::sys::WindowTitle(stamp), way + ": \"<app id> | Any360 <version>\"");
      // Every title the window held from creation on: the runtime's only where the runtime itself set it, before any
      // look at the window could take place, and every title after it Any360's.
      const std::vector<std::string>& titles = made.record.titles;
      Check(!titles.empty() && !NamesRexglue(titles.back()), way + ": the last title recorded is Any360's");
      size_t runtime = 0;
      for (const std::string& title : titles) runtime += NamesRexglue(title) ? 1 : 0;
      Check(runtime <= 2, way + ": the runtime's title held only while the runtime set it");
      Check(g_seen.size() == 1 && g_seen.front() == stamp, way + ": the watch reports the runtime's title");
    }
  }

  // A title that names no runtime, a title Any360 already set and a child window's text stay as they are.
  {
    const std::string own = "Crackdown | 1280x720";
    Check(MakeWindow(own, true).final_title == own, "a title naming no runtime stays");
    const std::string tagged = any360::sys::WindowTitle("Mirror's Edge");
    Check(MakeWindow(tagged, false).final_title == tagged, "Any360's own title stays");
    HWND parent = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, kClass, L"parent", WS_OVERLAPPEDWINDOW, -32000,
                                  -32000, 64, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(MakeWindow(kStamps[0], true, parent).final_title == kStamps[0], "a child window's text stays");
    DestroyWindow(parent);
    const std::string utf8 = "Mirror\xE2\x80\x99s Edge\xE2\x84\xA2 [rexglue-v0.10.0-Release]";
    Check(MakeWindow(utf8, false).final_title == any360::sys::WindowTitle(utf8), "UTF-8 titles round-trip");
  }

  // The title's icon: given with the title the watch replaces, so the window has it before it is first shown, both ways.
  {
    const std::vector<uint8_t> png = any360::sys::test::MiniPng(16, 16, std::vector<uint32_t>(256, 0xFF2080F0u));
    Check(any360::sys::SetWatchedWindowIcon(png), "SetWatchedWindowIcon of a PNG file");
    for (const bool at_creation : {true, false}) {
      const std::string way = at_creation ? "icon, titled at creation (Win32)" : "icon, titled after (SDL)";
      const Made made = MakeWindow(kStamps[0], at_creation);
      Check(!made.record.icons_set.empty() && made.record.icons_set.front(), way + ": the icon is set");
      Check(made.record.icon_at_show.size() == 1 && made.record.icon_at_show.front() &&
                made.record.icon_at_show.front() == made.record.icons_set.back(),
            way + ": the window has the icon when it is first shown");
    }
    // A title that names no runtime is not the title's window: its icon stays the default.
    Check(MakeWindow("Notepad", true).record.icons_set.empty(), "icon: another window keeps its default");
    // No image, or not an image: no icon, the window keeps its default.
    Check(!any360::sys::SetWatchedWindowIcon({}), "SetWatchedWindowIcon of nothing: no icon");
    Check(!any360::sys::WatchedWindowIcon(), "no watched icon after an empty image");
    Made made = MakeWindow(kStamps[0], false);
    Check(made.record.icons_set.empty() && made.record.icon_at_show.size() == 1 && !made.record.icon_at_show.front(),
          "fallback: no image, the window shows its default icon");
    const std::vector<uint8_t> junk = {0x89, 'P', 'N', 'G', 1, 2, 3};
    Check(!any360::sys::SetWatchedWindowIcon(junk), "SetWatchedWindowIcon of a broken PNG: no icon");
    made = MakeWindow(kStamps[1], true);
    Check(made.record.icons_set.empty(), "fallback: a broken image, the window keeps its default icon");
    // The icon set later, when the executable is loaded (the first run): on the window at once.
    HWND later = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, kClass, L"later", WS_OVERLAPPEDWINDOW, -32000,
                                 -32000, 64, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    any360::sys::RgbaImage image;
    any360::sys::DecodePng(png, image);
    Check(any360::sys::SetNativeWindowIcon(later, image) && SendMessageW(later, WM_GETICON, ICON_BIG, 0) != 0,
          "SetNativeWindowIcon gives a window the icon");
    Check(!any360::sys::SetNativeWindowIcon(later, {}), "SetNativeWindowIcon of an empty image: nothing");
    Check(!any360::sys::SetNativeWindowIcon(nullptr, image), "SetNativeWindowIcon without a window: nothing");
    DestroyWindow(later);
  }

  any360::sys::StopWatchingWindowTitles();
  Check(!any360::sys::WatchingWindowTitles(), "StopWatchingWindowTitles");
  Check(NamesRexglue(MakeWindow(kStamps[0], false).final_title), "no watch after StopWatchingWindowTitles");
  any360::sys::StopWatchingWindowTitles();  // twice: nothing
  UnregisterClassW(kClass, GetModuleHandleW(nullptr));
}

#endif

}  // namespace

int main() {
  using namespace any360::sys;
  // The title Any360 shows in place of the runtime's: never the runtime's name, any case; its own result kept.
  for (const char* stamp : kStamps) {
    const std::string shown = WindowTitleShown(stamp);
    Check(WindowTitleNamesRuntime(stamp), std::string("names the runtime: ") + stamp);
    Check(!NamesRexglue(shown), std::string("WindowTitleShown names no runtime: ") + shown);
    Check(shown == WindowTitle(stamp), std::string("WindowTitleShown is WindowTitle: ") + stamp);
    Check(WindowTitleShown(shown) == shown, std::string("WindowTitleShown keeps its own result: ") + shown);
  }
  Check(WindowTitleShown("mirrorsedge [rexglue-v0.10.0-Release]") == "mirrorsedge | Any360 " + VersionText(),
        "the first title: \"<app id> | Any360 <version> (<commit>)\"");
  for (const char* own : {"Crackdown | 1280x720", "Any360 Bench", "", "Game | Any360 0.0.1 (0000000)"}) {
    Check(!WindowTitleNamesRuntime(own) && WindowTitleShown(own) == own, std::string("a title of its own stays: ") + own);
  }
  // Where an executable's icon is kept between runs: one file per executable path, named after it.
  {
    const std::filesystem::path a = WindowIconCachePath("C:/Games/Mirror's Edge/mirrorsedge.exe");
    const std::filesystem::path b = WindowIconCachePath("D:/Other/mirrorsedge.exe");
    if (!a.empty()) {
      Check(a.extension() == ".png" && a.parent_path().filename() == "window_icons", "the icon cache: window_icons/*.png");
      Check(a.stem().string().rfind("mirrorsedge-", 0) == 0, "the icon cache file is named after the executable");
      Check(a != b, "two executables of the same name keep two icons");
      Check(a == WindowIconCachePath("C:/Games/Mirror's Edge/mirrorsedge.exe"), "the icon cache path is stable");
    }
    Check(WindowIconCachePath("").empty(), "no executable, no icon cache");
    Check(!CurrentExecutablePath().empty(), "CurrentExecutablePath");
  }
  // The title bundle's icon (the image the launcher extracted from the disc): the bundle above the executable.
  {
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "any360_title_bundle_icon_test";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    const std::filesystem::path bundle = root / "titles" / "demo";
    const std::filesystem::path exe = bundle / "build" / "bin" / "demo.exe";
    std::filesystem::create_directories(exe.parent_path());
    std::filesystem::create_directories(bundle / "icons");
    auto touch = [](const std::filesystem::path& path) { std::ofstream(path, std::ios::binary) << "x"; };
    touch(exe);
    touch(bundle / "icons" / "title.png");
    Check(TitleBundleIconPath(exe).empty(), "no any360.game.json: not a bundle, no icon");
    touch(bundle / "any360.game.json");
    Check(TitleBundleIconPath(exe) == bundle / "icons" / "title.png", "the bundle's icons/title.png, two folders up");
    Check(TitleBundleIconPath(root / "elsewhere" / "demo.exe").empty(), "an executable outside a bundle: none");
    Check(TitleBundleIconPath(bundle / "a" / "b" / "c" / "d" / "e" / "demo.exe").empty(), "at most four folders up");
    touch(root / "given.png");
#ifdef _WIN32
    _putenv_s("ANY360_WINDOW_ICON", (root / "given.png").string().c_str());
#else
    setenv("ANY360_WINDOW_ICON", (root / "given.png").string().c_str(), 1);
#endif
    Check(TitleBundleIconPath(root / "elsewhere" / "demo.exe") == root / "given.png", "ANY360_WINDOW_ICON first");
#ifdef _WIN32
    _putenv_s("ANY360_WINDOW_ICON", (root / "missing.png").string().c_str());
#else
    setenv("ANY360_WINDOW_ICON", (root / "missing.png").string().c_str(), 1);
#endif
    Check(TitleBundleIconPath(exe) == bundle / "icons" / "title.png", "ANY360_WINDOW_ICON missing: the bundle's");
#ifdef _WIN32
    _putenv_s("ANY360_WINDOW_ICON", "");
#else
    unsetenv("ANY360_WINDOW_ICON");
#endif
    std::filesystem::remove_all(root, error);
  }
#ifdef _WIN32
  WindowsTests();
#else
  Check(!WatchWindowTitles(), "no thread watch off Windows (the host binding watches its toolkit)");
#endif
  if (failures) {
    std::fprintf(stderr, "%d failure(s)\n", failures);
    return 1;
  }
  std::puts("sys_window_titles_tests: ok");
  return 0;
}
