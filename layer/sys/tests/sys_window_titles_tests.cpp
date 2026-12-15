// The first title a window shows names no runtime (include/any360/sys/window_titles.h): the title Any360 shows in place
// of the runtime's, and on Windows real windows replaying both ways the runtime titles its window (the title given at
// creation, Win32; created untitled then titled, SDL), every title they hold recorded from creation on.
#include <cstdio>
#include <string>
#include <vector>

#include "any360/sys/version.h"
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
