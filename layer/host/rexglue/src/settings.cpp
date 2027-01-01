#include "any360/host/settings.h"
#include "any360/host/players.h"
#include "any360/host/keyboard_binds.h"
#include "any360/host/usage.h"
#include "any360/host/xdk_natives.h"

#include <rex/chrono/clock.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>

#include "any360/sys/camera.h"
#include "any360/sys/config.h"
#include "any360/sys/files.h"
#include "any360/sys/frame_pacer.h"
#include "any360/sys/net.h"
#include "any360/sys/objects.h"
#include "any360/sys/precise_wait.h"
#include "any360/sys/scheduler.h"
#include "any360/sys/threading.h"
#include "any360/sys/stop_signals.h"
#include "any360/sys/time_base.h"
#include "any360/sys/timer_resolution.h"
#include "any360/sys/exit_trace.h"
#include "any360/sys/host_names.h"
#include "any360/sys/user_data_copy.h"
#include "any360/sys/version.h"
#include "any360/sys/processors.h"
#include "any360/sys/xam.h"

#include <rex/runtime.h>
#include <rex/system/kernel_state.h>
#include <rex/system/user_module.h>
#include <rex/system/xmemory.h>
#include <rex/ui/window.h>
#include <mutex>
#include "any360/sys/guest.h"
#include "any360/sys/net.h"
#include "any360/sys/title_name.h"
#include "any360/sys/window_titles.h"
#ifndef _WIN32
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_surface.h>
#include <SDL3/SDL_video.h>
#include <dlfcn.h>
#endif

namespace {

// The processors of --any360_cpu_affinity, held from the process's entry (static initialisation, before main and the
// runtime make any thread).
const uint64_t g_entry_affinity = [] {
  const uint64_t mask = any360::host::AffinityFromCommandLine();
  return mask && any360::host::ConfineProcessAffinity(mask) ? mask : uint64_t(0);
}();

}  // namespace

REXCVAR_DEFINE_STRING(any360_cpu_affinity, "", "Kernel",
                      "Any360: the logical processors the title runs on, as a mask (0xFF) or a list (0-7, 0,1): set when "
                      "the system binding starts, after the runtime's own processor setup, and set again by each frame "
                      "report that finds it changed (the report's usage says the mask); empty: the system's choice");
REXCVAR_DEFINE_STRING(any360_sys_groups, "", "Kernel",
                      "Any360: system call groups run on any360::sys, comma-separated (stateless, files, objects, threads, "
                      "memory, xam, input, audio), all (the eight) or none; empty: the title's default (none unless "
                      "the title sets one)");
REXCVAR_DEFINE_INT32(any360_stop_signal_seconds, 15, "Kernel",
                     "Any360: SIGTERM or SIGINT (Ctrl+C) closes the title's window, its normal exit; if the process still "
                     "runs this many seconds later it ends (any360/sys/stop_signals.h); a second signal ends it at once");
REXCVAR_DEFINE_INT32(any360_hitch_trace_ms, 0, "GPU",
                     "Any360: a frame of play longer than this many milliseconds has every thread's stack sampled until "
                     "it ends, and hitch_<n>.txt says what each thread did meanwhile (any360/host/hitch_tracer.h); 0: off");
REXCVAR_DEFINE_BOOL(any360_slow_frames, false, "GPU",
                    "Any360: each frame report also splits its three slowest frames by cause: the threads' work and waits, "
                    "the card's time for that frame, our own screenshots apart (any360/gfx/slow_frames.h)");
REXCVAR_DEFINE_BOOL(any360_count_waits, false, "GPU",
                    "Any360: each frame report also counts the waits the title asks of the GPU (WAIT_UNTIL, by value), those "
                    "with a small image drawn for the CPU not in memory yet, and the signals the CPU got before it was there");
REXCVAR_DEFINE_BOOL(any360_fps_overlay, false, "GPU",
                    "Any360: a frame counter drawn by Any360 over the title's picture, top left (frames per second, frame "
                    "time and its slowest, median and 10% / 1% lows, GPU time a frame, command processor idle share); "
                    "every title on any360::gfx, nothing done when off");
REXCVAR_DEFINE_INT32(any360_hitch_trace_after, 0, "GPU",
                     "Any360: with any360_hitch_trace_ms, slow frames are traced from this many seconds on, at most one "
                     "every 2 s, whatever the frames before took; 0: after 300 frames in a row under half that time "
                     "(never reached by a title whose steady frames are longer)");
REXCVAR_DEFINE_STRING(any360_hitch_trace_folder, "logs", "GPU", "Any360: the folder the hitch tracer's reports go to");
REXCVAR_DEFINE_STRING(any360_upscale, "", "GPU",
                      "Any360: how frames are scaled to a window larger than them: linear (a linear blit) or fsr1 (FSR 1: "
                      "EASU upsampling, then RCAS sharpening); empty: the title's choice (linear unless it sets one). "
                      "ANY360_UPSCALE overrides it");
REXCVAR_DEFINE_DOUBLE(any360_fsr_sharpness, -1.0, "GPU",
                      "Any360: FSR 1's sharpening, in stops of reduction (0 the sharpest, 0.2 by default); below 0: the "
                      "title's choice. ANY360_FSR_SHARPNESS overrides it");
REXCVAR_DEFINE_INT32(any360_render_scale, 0, "GPU",
                     "Any360: host pixels a guest pixel along each axis, for every title: 1 to 4; 0 for the title's choice");
REXCVAR_DEFINE_INT32(any360_msaa_samples, 0, "GPU",
                     "Any360: host MSAA for every title, in samples a host pixel: 1, 2, 4 or 8 (the most the GPU has up to "
                     "it); 0 for the title's choice. The passes of a title's own 2x MSAA keep their two samples");
REXCVAR_DEFINE_INT32(any360_frame_rate, -1, "GPU",
                     "Any360: the title's frame rate limit, in frames a second, up to 1000; 0 for no limit; -1 for the "
                     "title's own. Only the titles whose port drives its frame wait from it; the display's vsync limits too");
REXCVAR_DEFINE_STRING(any360_guest_msaa_one_sample, "", "GPU",
                      "Any360: the title's own 2x MSAA drawn as one sample: faster on a small GPU, but the edges are no "
                      "longer smoothed; on, off, or empty for the title's choice (off unless it sets one). "
                      "ANY360_GUEST_MSAA_ONE_SAMPLE=1 turns it on over this");
REXCVAR_DEFINE_STRING(any360_wait_until_idle, "", "GPU",
                      "Any360: the CPU told of the GPU's progress only once the small images drawn for it are in memory, where "
                      "the title waits for the GPU before telling it; on, off, or empty for the title's choice (off unless it "
                      "sets one)");
REXCVAR_DEFINE_INT32(any360_profile_seconds, 0, "GPU",
                     "Any360: samples where every thread spends its processor time for this many seconds and writes "
                     "profile.txt and profile.csv, function by function (any360/host/profiler.h); 0: off");
REXCVAR_DEFINE_INT32(any360_profile_after, 60, "GPU",
                     "Any360: the seconds after the graphics start the profiler waits before it samples");
REXCVAR_DEFINE_UINT32(any360_language, 0, "Kernel",
                      "Any360: the console's language the title sees (XC_LANGUAGE: 1 English, 2 Japanese, 3 German, "
                      "4 French, 5 Spanish, 6 Italian, 7 Korean, 8 Traditional Chinese, 9 Portuguese, 10 Simplified "
                      "Chinese, 11 Polish, 12 Russian, up to 17); 0: English. The runtime's user_language follows it");
REXCVAR_DEFINE_BOOL(any360_time_base_49875, false, "Kernel",
                    "Any360: the title's time base (mftb), KeQueryPerformanceFrequency and the clocks they agree with run "
                    "at 49.875 MHz instead of 50 MHz; read once at the start");
REXCVAR_DEFINE_BOOL(any360_time_base_processor, false, "Kernel",
                    "Any360: the title's time base (mftb) and the clocks it agrees with read the processor's counter; false: "
                    "the host's clock, as the runtime's guest clock counts it; read once at the start");
REXCVAR_DECLARE(bool, any360_xdk_verify);
REXCVAR_DEFINE_BOOL(any360_sys_trace, false, "Kernel",
                    "Any360: log the first call of each system call that goes to any360::sys, and to the runtime");
REXCVAR_DEFINE_BOOL(any360_sys_trace_all, false, "Kernel",
                    "Any360: log every system call that goes to any360::sys, with its arguments and result (slow)");
REXCVAR_DEFINE_STRING(any360_sys_trace_groups, "", "Kernel",
                      "Any360: the groups any360_sys_trace_all reports, comma-separated; empty: all");
REXCVAR_DEFINE_STRING(any360_sys_trace_names, "", "Kernel",
                      "Any360: the calls any360_sys_trace_all reports, comma-separated; empty: all");
REXCVAR_DEFINE_STRING(any360_sys_runtime_calls, "", "Kernel",
                      "Any360: system calls left to the runtime though their group is on, comma-separated (debugging)");
REXCVAR_DEFINE_INT32(any360_input_sample_us, 1000, "Kernel",
                     "Any360 input group: the controllers sampled on their own thread every this many microseconds, every "
                     "change queued for the title's polls; 0: sampled at each poll");
REXCVAR_DEFINE_BOOL(any360_sys_keep_files, true, "Kernel",
                    "Any360: an open file keeps its host file open between its reads; off: every read opens it "
                    "(to tell whether a title's trouble comes from that)");
REXCVAR_DEFINE_BOOL(any360_sys_title_version, false, "Kernel",
                    "Any360: XamGetSystemVersion answers the minimum version the title's XEX asks for instead of 0, so the "
                    "title takes its paths for newer systems (not yet checked in game)");
REXCVAR_DEFINE_STRING(any360_sys_network, "loopback", "Kernel",
                      "Any360: the console's network with the xam group: loopback (the console alone at 127.0.0.1, its "
                      "sockets the host's, nothing leaves the machine) or off (no connection: every socket call fails)");
REXCVAR_DEFINE_INT32(any360_sys_default_stack_kb, 0, "Kernel",
                     "Any360 threads group: the stack of a thread the title creates with no size, in KB; 0: the title's "
                     "default (its XEX header's, as the console). Smaller values reproduce a stack overflow sooner");
REXCVAR_DEFINE_BOOL(any360_sys_log_threads, false, "Kernel",
                    "Any360 threads group: each thread the title creates (start address, stack) in the log. Threads "
                    "that use more than 3/4 of their stack or run past its end are logged either way");
REXCVAR_DEFINE_BOOL(any360_sys_spin_pacing, true, "Kernel",
                    "Any360 threads group: a thread whose Sleep(0) loop waits at a steady cadence (a frame limiter) "
                    "sleeps until shortly before its wait's predicted end instead of spinning a processor all through "
                    "it (any360/sys/spin_pacer.h); off: every Sleep(0) yields");
REXCVAR_DEFINE_BOOL(any360_sys_idle_backoff, true, "Kernel",
                    "Any360 threads group, with any360_sys_spin_pacing: a thread whose Sleep(0) waits have no cadence "
                    "(polling memory for work, as a render thread waits for its commands) sleeps in slices once a wait "
                    "has gone on for 2 ms (1/8 of what it has waited, 100-500 us asked: 0.5-1 ms with Windows' timer) "
                    "instead of yielding; the work is seen at most a slice later");
REXCVAR_DEFINE_BOOL(any360_sys_hires_sleep, false, "Kernel",
                    "Any360 threads group: delays and object waits with a time-out sleep on a high-resolution waitable "
                    "timer, one a thread (Windows; a 1 ms sleep ends near 1.5 ms instead of 2), never before their "
                    "time; off: the C++ runtime's sleeps");
REXCVAR_DEFINE_BOOL(any360_sys_yield_pacing, true, "Kernel",
                    "Any360 threads group, with any360_sys_spin_pacing: NtYieldExecution (XAPI SwitchToThread, a "
                    "lock's spin) goes through the same pacer as Sleep(0), so a thread that keeps yielding with nothing "
                    "else ready sleeps in slices like the idle back-off; off: it yields");
REXCVAR_DEFINE_BOOL(any360_sys_async_io, true, "Kernel",
                    "Any360: an NtReadFile on a handle opened for overlapped reads, given its offset, completes on the "
                    "layer's I/O thread, in the order asked (STATUS_PENDING at once, then the status block, event, "
                    "completion port and APC); off: every read completes inside its call");
REXCVAR_DEFINE_BOOL(any360_sys_log_files, false, "Kernel",
                    "Any360: every file the title opens and closes and every read that gives fewer bytes than asked, by "
                    "guest path, in the log");
REXCVAR_DEFINE_INT32(any360_sys_wait_look_ms, 16, "Kernel",
                     "Any360: the longest a sleeping wait goes without looking at its objects again, in milliseconds. "
                     "A wait is woken by signals, timers and APCs; looking only finds a signal state written straight "
                     "into guest memory, which no title at hand does. 1 (with any360_sys_wait_first_look_ms=1): a look "
                     "every millisecond, as the layer first did");
REXCVAR_DEFINE_INT32(any360_sys_wait_first_look_ms, 16, "Kernel",
                     "Any360: how long a sleeping wait goes before its first look at its objects (each next one twice "
                     "as late, up to any360_sys_wait_look_ms)");
REXCVAR_DEFINE_STRING(any360_input_script, "", "Kernel",
                      "Any360: button presses played on the first controller, for tests without a player: "
                      "\"20:start,24:a/500,30:a+x,40:rt/20000\" (seconds:buttons[/ms held], from the start; lt and rt pull a "
                      "trigger all the way)");
REXCVAR_DEFINE_STRING(any360_input_record, "", "Kernel",
                      "Any360 input group: records the first controller (buttons, triggers, sticks, every change) to this "
                      "file from any360_input_record_from seconds after the start, for any360_input_record_seconds (0: "
                      "until the title ends); written as it goes (any360/sys/input.h, InputRecording)");
REXCVAR_DEFINE_STRING(any360_input_replay, "", "Kernel",
                      "Any360 input group: plays a recording (any360_input_record) back on the first controller from "
                      "any360_input_record_from seconds after the start, the controller itself left out; with the same "
                      "input script both runs reach the same point first: an A/B on a player's route without a player");
REXCVAR_DEFINE_DOUBLE(any360_input_record_from, 0.0, "Kernel",
                      "Any360: the seconds after the start a recording or a replay begins (the input script's clock)");
REXCVAR_DEFINE_INT32(any360_input_frame_cap_ms, 0, "Kernel",
                     "Any360 input group: the input script, a replay and a recording run on the title's presented "
                     "frames, each counting its time up to this many milliseconds, so a slow frame, a stall or a load "
                     "adds at most this much (a slow machine reaches the same menu with the same presses); 0: the wall "
                     "clock");
REXCVAR_DEFINE_INT32(any360_input_frame_step_ms, 0, "Kernel",
                     "Any360 input group: the input script, a replay and a recording advance exactly this many "
                     "milliseconds each frame the title presents, whatever the frame's real time (the same press on the "
                     "same frame at any speed); over any360_input_frame_cap_ms; 0: off");
REXCVAR_DEFINE_DOUBLE(any360_input_record_seconds, 0.0, "Kernel",
                      "Any360: how long a recording lasts (a neutral state closes it); 0: until the title ends");
REXCVAR_DEFINE_BOOL(any360_input_players, true, "Kernel",
                   "Any360 input group: Any360 decides which device is which player (stable split-screen slots, each "
                   "pad's family for its bindings profile and glyphs); false: the runtime's own assignment");
REXCVAR_DEFINE_STRING(any360_input_one_player, "", "Kernel",
                      "Any360 input group: \"on\": every controller and the keyboard play the first player, the others have "
                      "none; \"off\": one controller a player; empty: the title's choice (off unless it asks)");
REXCVAR_DEFINE_STRING(any360_input_bindings, "", "Kernel",
                      "Any360 input group: the bindings file Any360Launcher writes (docs/GLYPHS.md, section 2); its "
                      "\"gamepad\" profile maps every controller before the title reads it. Empty: no remapping");
REXCVAR_DEFINE_INT32(any360_keyboard_player, -1, "Kernel",
                     "Any360 input group: the player the keyboard and mouse play (1 to 4; 0: no keyboard player, the "
                     "runtime's keyboard driver off); -1: the runtime's own setting (mnk_mode), on the first player");
REXCVAR_DEFINE_STRING(any360_glyph_family, "", "Kernel",
                      "Any360 input group, for tests and captures: every player's button prompts shown as this family's, "
                      "whatever device plays: xbox360, xbox_one, ps3, ps4, ps5, switch, steam_controller, steam_deck, "
                      "generic or keyboard; the input itself does not change. Empty: the player's own device");
REXCVAR_DEFINE_INT32(any360_input_step_us, 16683, "Kernel",
                     "Any360 input group: polls step through the queued changes at most this often (one console frame), so "
                     "each stays visible for a frame; 0: every poll steps");

REXCVAR_DEFINE_STRING(any360_camera, "", "Kernel",
                      "Any360: the host camera titles see as their Xbox Live Vision camera (a part of its name, as "
                      "any360_list_devices lists them); empty: no camera");
REXCVAR_DEFINE_STRING(any360_list_devices, "", "Kernel",
                      "Any360: writes the host's capture devices to this file as JSON ({\"cameras\": [names]}) and "
                      "ends the process before the title starts");

namespace any360::host::rexglue {

void InstallCrashReport();  // crash_report.cpp

namespace {

bool g_started_from_settings = false;
std::string g_default_groups;
bool g_default_one_player = false;  // SetDefaultOnePlayer
std::atomic<int32_t> g_default_frame_rate{-1};  // SetDefaultFrameRate; -1: not declared
std::atomic<int32_t> g_vblanks_a_frame{0};       // SetDefaultFrameRate; 0: the title does not wait for them

constexpr const char* kAllGroups = "stateless,files,objects,threads,memory,xam,input,audio";

std::vector<std::string> SplitList(const std::string& text) {
  std::vector<std::string> items;
  std::stringstream list(text);
  std::string item;
  while (std::getline(list, item, ',')) {
    while (!item.empty() && item.front() == ' ') item.erase(item.begin());
    while (!item.empty() && item.back() == ' ') item.pop_back();
    if (!item.empty()) items.push_back(item);
  }
  return items;
}

}  // namespace

void SetDefaultSystemGroups(const std::string& groups) { g_default_groups = groups; }

void SetDefaultOnePlayer(bool on) { g_default_one_player = on; }

bool OnePlayerSetting(bool& known) { return OnOffSetting(REXCVAR_GET(any360_input_one_player), g_default_one_player, known); }

void SetDefaultFrameRate(int32_t frames_a_second, int32_t vblanks_a_frame) {
  g_vblanks_a_frame.store(std::clamp(vblanks_a_frame, 0, 4), std::memory_order_relaxed);
  g_default_frame_rate.store(std::clamp(frames_a_second, 0, kMaxFrameRate), std::memory_order_relaxed);
}

double FrameRateVblankHz() {
  return FrameRateVblankHz(REXCVAR_GET(any360_frame_rate), g_vblanks_a_frame.load(std::memory_order_relaxed));
}

bool FrameRateDeclared() { return g_default_frame_rate.load(std::memory_order_relaxed) >= 0; }

int32_t FrameRate() {
  bool known;
  return FrameRateOver(REXCVAR_GET(any360_frame_rate), std::max(0, g_default_frame_rate.load(std::memory_order_relaxed)), known);
}

int64_t WaitForFrame() { return sys::WaitForFrame(FrameRate()); }

int32_t StepsDue(sys::FixedSteps& steps) {
  const int32_t due = steps.Due(sys::FixedSteps::Clock::now());
  if (const auto dropped = steps.LastDropped(); dropped.count() > 0) {
    const sys::FixedSteps::Totals& t = steps.totals();
    REXLOG_WARN("Any360: a stall: {} simulation steps run to catch up, {:.0f} ms of game time dropped ({} stalls, {} steps dropped so far)",
                due, std::chrono::duration<double, std::milli>(dropped).count(), t.stalls, t.dropped);
  }
  return due;
}

std::vector<std::string> SystemGroupsNamed(const std::string& setting, const std::string& title_default) {
  std::vector<std::string> groups;
  for (const std::string& name : SplitList(setting.empty() ? title_default : setting)) {
    if (name == "none") continue;
    if (name == "all") {
      for (const std::string& each : SplitList(kAllGroups)) groups.push_back(each);
      continue;
    }
    groups.push_back(name);
  }
  std::vector<std::string> unique;
  for (const std::string& name : groups) {
    if (std::find(unique.begin(), unique.end(), name) == unique.end()) unique.push_back(name);
  }
  return unique;
}

// The title's display name from its executable's SPA (any360/sys/title_name.h), read once the runtime has loaded it;
// empty when it has none (the window then keeps the runtime's name for it).
static std::string TitleDisplayName(rex::Runtime* runtime) {
  static std::once_flag once;
  static std::string name;
  rex::system::KernelState* const kernel = runtime->kernel_state();
  if (!kernel || !kernel->memory()) return {};
  auto module = kernel->GetExecutableModule();
  if (!module) return {};
  std::call_once(once, [&] {
    const any360::sys::Guest g{kernel->memory()->virtual_membase()};
    name = any360::sys::WindowDisplayName(any360::sys::XexTitleName(g, module->guest_xex_header(), module->title_id()));
    REXLOG_INFO("Any360: the title's display name: \"{}\"{}", name, name.empty() ? " (none in its executable)" : "");
  });
  return name;
}

// The title image of its executable's SPA (a PNG file, any360/sys/title_name.h), read once the runtime has loaded it:
// nothing while it has not, empty when the executable has none.
static std::optional<std::vector<uint8_t>> TitleImage(rex::Runtime* runtime) {
  static std::once_flag once;
  static std::vector<uint8_t> image;
  rex::system::KernelState* const kernel = runtime->kernel_state();
  if (!kernel || !kernel->memory()) return std::nullopt;
  auto module = kernel->GetExecutableModule();
  if (!module) return std::nullopt;
  std::call_once(once, [&] {
    const any360::sys::Guest g{kernel->memory()->virtual_membase()};
    image = any360::sys::XexTitleImage(g, module->guest_xex_header(), module->title_id());
    REXLOG_INFO("Any360: the title's image: {}", image.empty() ? std::string("none in its executable (default icon)")
                                                               : std::to_string(image.size()) + " bytes of PNG");
  });
  return image;
}

static std::vector<uint8_t> ReadWholeFile(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

// The name the runtime gave the title's window (its app id), as the window title watch saw it when it replaced the
// runtime's title: ShowVersionInWindowTitle() puts the display name in its place.
static std::mutex runtime_window_name_lock;
static std::string runtime_window_name;

static std::string RuntimeWindowName() {
  std::lock_guard<std::mutex> lock(runtime_window_name_lock);
  return runtime_window_name;
}

static void RememberRuntimeWindowName(const std::string& runtime_title) {
  std::lock_guard<std::mutex> lock(runtime_window_name_lock);
  if (runtime_window_name.empty()) runtime_window_name = any360::sys::WindowGameName(runtime_title);
}

#ifndef _WIN32
// SDL's windows: SDL_CreateWindow sets the first title on the window while it is hidden, and the window events SDL
// sends from there on (its first pixel size, inside SDL_CreateWindow, before SDL_ShowWindow) reach an event watch at
// once, on the UI thread.
static void GiveSdlIcon(SDL_Window* window, const any360::sys::RgbaImage* image) {
  if (!window || !image || !image->width) return;
  SDL_Surface* const surface = SDL_CreateSurfaceFrom(int(image->width), int(image->height), SDL_PIXELFORMAT_RGBA32,
                                                     const_cast<uint32_t*>(image->pixels.data()), int(image->width * 4));
  if (!surface) return;
  SDL_SetWindowIcon(window, surface);  // SDL copies it
  SDL_DestroySurface(surface);
}

static bool SDLCALL RetitleSdlWindow(void*, SDL_Event* event) {
  if (event->type < SDL_EVENT_WINDOW_FIRST || event->type > SDL_EVENT_WINDOW_LAST) return true;
  SDL_Window* const window = SDL_GetWindowFromID(event->window.windowID);
  const char* const title = window ? SDL_GetWindowTitle(window) : nullptr;
  if (!title || !any360::sys::WindowTitleNamesRuntime(title)) return true;
  const std::string runtime_title = title;
  SDL_SetWindowTitle(window, any360::sys::WindowTitleShown(runtime_title).c_str());
  GiveSdlIcon(window, any360::sys::WatchedWindowIcon().get());
  RememberRuntimeWindowName(runtime_title);
  return true;
}

// GTK's windows: the title set before gtk_widget_show_all is replaced when the window is realized, before it is
// mapped (an emission hook on GtkWidget::realize). GTK is the runtime's, already in the process: its functions are
// looked up, nothing is linked.
namespace gtk {
using GType = size_t;
struct Api {
  void* (*value_get_object)(const void*) = nullptr;
  int (*is_a)(void*, GType) = nullptr;
  const char* (*get_title)(void*) = nullptr;
  void (*set_title)(void*, const char*) = nullptr;
  void* (*pixbuf_from_data)(const uint8_t*, int, int, int, int, int, int, void (*)(uint8_t*, void*), void*) = nullptr;
  void (*set_icon)(void*, void*) = nullptr;
  void (*unref)(void*) = nullptr;
  void* (*list_toplevels)() = nullptr;
  void (*list_free)(void*) = nullptr;
  GType window_type = 0;
};
static Api api;
struct GList {
  void* data;
  GList* next;
  GList* prev;
};

// `window` (a GtkWindow) gets `image`, its pixels kept alive as long as the pixbuf that shows them.
static void GiveIcon(void* window, const std::shared_ptr<const any360::sys::RgbaImage>& image) {
  if (!window || !image || !image->width || !api.pixbuf_from_data || !api.set_icon) return;
  auto* const kept = new std::shared_ptr<const any360::sys::RgbaImage>(image);
  void* const pixbuf = api.pixbuf_from_data(reinterpret_cast<const uint8_t*>(image->pixels.data()), 0 /* RGB */, 1, 8,
                                            int(image->width), int(image->height), int(image->width * 4),
                                            [](uint8_t*, void* held) {
                                              delete static_cast<std::shared_ptr<const any360::sys::RgbaImage>*>(held);
                                            },
                                            kept);
  if (!pixbuf) {
    delete kept;
    return;
  }
  api.set_icon(window, pixbuf);  // the window holds a reference
  api.unref(pixbuf);
}

static void GiveIconToWindows(const std::shared_ptr<const any360::sys::RgbaImage>& image) {
  if (!api.list_toplevels || !api.list_free) return;
  void* const list = api.list_toplevels();
  for (auto* at = static_cast<GList*>(list); at; at = at->next) GiveIcon(at->data, image);
  api.list_free(list);
}

static int RetitleWindow(void*, unsigned count, const void* params, void*) {
  void* const object = count ? api.value_get_object(params) : nullptr;  // params[0]: the widget
  if (!object || !api.is_a(object, api.window_type)) return 1;
  const char* const title = api.get_title(object);
  if (!title || !any360::sys::WindowTitleNamesRuntime(title)) return 1;
  const std::string runtime_title = title;
  api.set_title(object, any360::sys::WindowTitleShown(runtime_title).c_str());
  GiveIcon(object, any360::sys::WatchedWindowIcon());
  RememberRuntimeWindowName(runtime_title);
  return 1;  // stays
}

template <typename F>
static bool Find(F& f, const char* name) {
  f = reinterpret_cast<F>(dlsym(RTLD_DEFAULT, name));
  return f != nullptr;
}

static bool Watch() {
  GType (*window_type)() = nullptr;
  GType (*widget_type)() = nullptr;
  void* (*class_ref)(GType) = nullptr;
  unsigned (*lookup)(const char*, GType) = nullptr;
  unsigned long (*add_hook)(unsigned, uint32_t, int (*)(void*, unsigned, const void*, void*), void*, void (*)(void*)) =
      nullptr;
  if (!Find(window_type, "gtk_window_get_type") || !Find(widget_type, "gtk_widget_get_type") ||
      !Find(class_ref, "g_type_class_ref") || !Find(lookup, "g_signal_lookup") ||
      !Find(add_hook, "g_signal_add_emission_hook") || !Find(api.value_get_object, "g_value_get_object") ||
      !Find(api.is_a, "g_type_check_instance_is_a") || !Find(api.get_title, "gtk_window_get_title") ||
      !Find(api.set_title, "gtk_window_set_title")) {
    return false;  // no GTK in the process
  }
  Find(api.pixbuf_from_data, "gdk_pixbuf_new_from_data"), Find(api.set_icon, "gtk_window_set_icon");
  Find(api.unref, "g_object_unref"), Find(api.list_toplevels, "gtk_window_list_toplevels");
  Find(api.list_free, "g_list_free");
  api.window_type = window_type();
  class_ref(api.window_type);  // GtkWindow's class and its parents' (GtkWidget's signals among them)
  const unsigned realize = lookup("realize", widget_type());
  return realize && add_hook(realize, 0, RetitleWindow, nullptr, nullptr) != 0;
}
}  // namespace gtk
#endif

// The title's window shows no runtime name from its first title on, whatever the port: the watch starts with the
// process (static initialisation, on its first thread, which is the UI thread), before the runtime makes its window
// and titles it "<app id> [rexglue-v<version>-<config>]". Windows: any360::sys::WatchWindowTitles (Win32 and SDL
// windows alike); elsewhere SDL's and GTK's windows. The window shows "<app id> | Any360 <version> (<commit>)" until
// ShowVersionInWindowTitle() puts the display name in place of the app id. The window has the title's icon from its
// creation too: the title image the launcher extracted from the player's disc into the title bundle
// (any360::sys::TitleBundleIconPath), else the one an earlier run of the same executable kept
// (any360::sys::WindowIconCachePath); otherwise from ShowVersionInWindowTitle(), once the runtime loaded the
// executable, and its default icon until then.
static bool WatchTitleWindowsFromEntry() {
  const std::filesystem::path executable = any360::sys::CurrentExecutablePath();
  bool icon = false;
  if (const std::filesystem::path bundled = any360::sys::TitleBundleIconPath(executable); !bundled.empty()) {
    icon = any360::sys::SetWatchedWindowIcon(ReadWholeFile(bundled));
  }
  const std::filesystem::path cached = any360::sys::WindowIconCachePath(executable);
  if (!icon && !cached.empty()) {
    any360::sys::SetWatchedWindowIcon(ReadWholeFile(cached));
  }
#ifdef _WIN32
  return any360::sys::WatchWindowTitles(&RememberRuntimeWindowName);
#else
  const bool sdl = SDL_AddEventWatch(RetitleSdlWindow, nullptr);
  const bool gtk = gtk::Watch();
  return sdl || gtk;
#endif
}
[[maybe_unused]] static const bool g_title_windows_watched = WatchTitleWindowsFromEntry();

void ShowVersionInWindowTitle() {
  rex::Runtime* const runtime = rex::Runtime::instance();
  rex::ui::Window* const window = runtime ? runtime->display_window() : nullptr;
  if (!window) return;
  const std::string display_name = TitleDisplayName(runtime);
  const std::string runtime_name = RuntimeWindowName();
#ifndef _WIN32
  const std::string game =
      any360::sys::WindowGameName(any360::sys::WindowTitle(window->GetTitle(), display_name, runtime_name));
  SDL_SetHint(SDL_HINT_APP_NAME, game.empty() ? "Any360" : game.c_str());
#endif
  // The title image, now that the executable is loaded: on the window, and kept for the next run's window from its
  // creation. No image: the window keeps its default icon, and so does the next run.
  std::shared_ptr<const any360::sys::RgbaImage> icon;
  if (const std::optional<std::vector<uint8_t>> image = TitleImage(runtime)) {
    any360::sys::SetWatchedWindowIcon(*image);
    icon = any360::sys::WatchedWindowIcon();
    const std::filesystem::path cached = any360::sys::WindowIconCachePath(any360::sys::CurrentExecutablePath());
    if (!cached.empty()) {
      std::error_code error;
      if (!icon) {
        std::filesystem::remove(cached, error);
      } else if (ReadWholeFile(cached) != *image) {
        std::filesystem::create_directories(cached.parent_path(), error);
        std::ofstream(cached, std::ios::binary | std::ios::trunc)
            .write(reinterpret_cast<const char*>(image->data()), std::streamsize(image->size()));
      }
    }
  }
  window->app_context().CallInUIThread([window, display_name, runtime_name, icon] {
    window->SetTitle(any360::sys::WindowTitle(window->GetTitle(), display_name, runtime_name));
    if (icon) {
#ifdef _WIN32
      any360::sys::SetNativeWindowIcon(window->GetNativeWindowHandle(), *icon);
#else
      int count = 0;
      if (SDL_Window** const windows = SDL_GetWindows(&count)) {
        for (int i = 0; i < count; ++i) GiveSdlIcon(windows[i], icon.get());
        SDL_free(windows);
      }
      gtk::GiveIconToWindows(icon);
#endif
    }
    // The final title is set: the thread hook, which costs every message the UI thread is sent, has done its part.
    any360::sys::StopWatchingWindowTitles();
  });
}

// SIGTERM and SIGINT close the title's window, as its close button does (the runtime then stops the title, under its
// own shutdown watchdog); the process ends at the deadline whatever happens. Without this, SDL (started for audio and
// input) took the signal as a quit event no one read, and a Linux title outlived its timeout.
static void InstallStopSignalsForTitle() {
  any360::sys::StopSignalOptions options;
  options.deadline = std::chrono::seconds(std::max(1, REXCVAR_GET(any360_stop_signal_seconds)));
  options.log = [](const std::string& line) { REXLOG_WARN("Any360: {}", line); };
  options.on_stop = [](int) {
    rex::Runtime* const runtime = rex::Runtime::instance();
    rex::ui::Window* const window = runtime ? runtime->display_window() : nullptr;
    if (!window) return;  // no window to close: the deadline ends the process
    window->app_context().CallInUIThread([window] { window->RequestClose(); });
  };
  any360::sys::InstallStopSignals(std::move(options));
}

namespace {

std::string JsonString(const std::string& text) {
  std::string out = "\"";
  for (const char c : text) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (uint8_t(c) < 0x20) {
      char escaped[8];
      std::snprintf(escaped, sizeof(escaped), "\\u%04x", unsigned(uint8_t(c)));
      out += escaped;
    } else {
      out += c;
    }
  }
  return out + "\"";
}

void ListDevicesAndExit(const std::string& path) {
  std::string text = "{\"cameras\": [";
  const std::vector<std::string> cameras = any360::sys::ListCameraDevices();
  for (size_t i = 0; i < cameras.size(); ++i) text += (i ? ", " : "") + JsonString(cameras[i]);
  text += "]}\n";
  std::ofstream(path, std::ios::binary) << text;
  std::fflush(nullptr);
  std::_Exit(0);
}

std::unique_ptr<any360::sys::CameraDevice> g_camera;

void ChooseCamera() {
  const std::string name = REXCVAR_GET(any360_camera);
  if (name.empty()) return;
  g_camera = any360::sys::OpenCameraDevice(name);
  if (!g_camera) {
    REXLOG_WARN("Any360: no host camera named like \"{}\": the titles see no camera", name);
    return;
  }
  any360::sys::Usbcam().SetDevice(g_camera.get());
  any360::sys::Usbcam().SetLog([](const std::string& line) { REXLOG_INFO("Any360 {}", line); });
  REXLOG_INFO("Any360: the host camera \"{}\" is the titles' Vision camera", name);
}

}  // namespace

// Every exit from inside the process leaves a line in the title's log and in <hitch trace folder>/any360_exit.txt,
// both flushed before the process goes on ending (any360/sys/exit_trace.h).
static void InstallExitTraceForTitle() {
  any360::sys::ExitTraceOptions options;
  const std::filesystem::path folder = HitchTraceFolder();
  std::error_code ec;
  std::filesystem::create_directories(folder, ec);
  options.path = (folder / "any360_exit.txt").string();
  options.log = [](const std::string& line) {
    REXLOG_ERROR("Any360 {}", line);
    spdlog::apply_all([](const std::shared_ptr<spdlog::logger>& logger) { logger->flush(); });
  };
  any360::sys::InstallExitTrace(std::move(options));
  REXLOG_INFO("Any360: exit trace to {}", (folder / "any360_exit.txt").string());
}

void UseEntryXexName(const std::filesystem::path& game_data_root, std::string& xex_image) {
  const std::string name = any360::sys::EntryXexName(game_data_root);
  if (name.empty() || name == "default.xex") return;
  REXLOG_INFO("Any360: the entry executable is {} in {}", name, game_data_root.string());
  xex_image = "game:\\" + name;
}

bool HoldsEntryXex(const std::filesystem::path& folder) { return !any360::sys::EntryXexName(folder).empty(); }

static void CopyLegacyUserDataOnce(const std::filesystem::path& user_data_root) {
  const auto legacy = any360::sys::LegacyUserDataFolder(user_data_root);
  if (!legacy) return;
  const any360::sys::LegacyUserDataCopy copy = any360::sys::CopyLegacyUserData(*legacy, user_data_root);
  if (copy.already_done || copy.no_legacy) return;
  for (const std::string& name : copy.copied) REXLOG_INFO("Any360: user data copied from {}: {}", legacy->string(), name);
  for (const std::string& name : copy.failed) REXLOG_ERROR("Any360: user data not copied from {}: {}", legacy->string(), name);
  REXLOG_INFO("Any360: user data from {} into {}: {} files copied ({} bytes), {} already there kept, {} failed{}",
              legacy->string(), user_data_root.string(), copy.copied.size(), copy.bytes, copy.kept.size(),
              copy.failed.size(), copy.failed.empty() ? "; the legacy folder is left as it was" : "; retried at the next start");
}

namespace {
void LogFrameRate() {
  const int32_t setting = REXCVAR_GET(any360_frame_rate);
  bool known;
  FrameRateOver(setting, 0, known);
  if (!known) REXLOG_WARN("Any360: any360_frame_rate={} is not -1 to {}: the title's own rate", setting, kMaxFrameRate);
  if (!FrameRateDeclared()) {
    if (known && setting >= 0) {
      REXLOG_WARN("Any360: any360_frame_rate={} changes nothing: this title's frame wait does not read it", setting);
    }
    return;
  }
  const int32_t rate = FrameRate();
  REXLOG_INFO("Any360: frame rate limit: {}{}", rate ? std::to_string(rate) + " FPS" : std::string("none"),
              known && setting >= 0 ? "" : " (the title's own)");
  if (const double hz = FrameRateVblankHz(); hz > 0.0) {
    REXLOG_INFO("Any360: the title waits for the vertical blank: {:.0f} a second for this limit, unless any360_gpu_vblank_hz is set", hz);
  }
}
}  // namespace

bool StartSystemFromSettings(const std::filesystem::path& game_data_root, const std::filesystem::path& user_data_root,
                             const std::vector<SystemMount>& title_mounts) {
  if (const std::string path = REXCVAR_GET(any360_list_devices); !path.empty()) ListDevicesAndExit(path);
  REXLOG_INFO("Any360 {}", any360::sys::VersionText());
  InstallExitTraceForTitle();
  if (REXCVAR_GET(any360_time_base_49875)) {
    if (any360::sys::SetTimeBaseHz(any360::sys::kTimeBaseHzInTitles)) {
      rex::chrono::Clock::set_guest_tick_frequency(any360::sys::kTimeBaseHzInTitles);
    } else {
      REXLOG_ERROR("Any360: any360_time_base_49875 came after the first read of the time base: it stays at {} Hz",
                   any360::sys::TimeBaseHz());
    }
  }
  any360::sys::OnFrequencyAsked([](uint32_t rate) {
    REXLOG_INFO("Any360: KeQueryPerformanceFrequency answers {} Hz, the rate mftb runs at; the console's own value is "
                "unconfirmed (any360_time_base_49875)", rate);
  });
  const std::string time_base = StartGuestTimeBase(REXCVAR_GET(any360_time_base_processor), REXCVAR_GET(any360_xdk_verify));
  REXLOG_INFO("Any360: the guest's time base: {}, at {} Hz", time_base, any360::sys::TimeBaseHz());
  REXLOG_INFO("Any360: {}", any360::sys::KeepTimerResolution());
  ChooseCamera();
  LogFrameRate();
  ShowVersionInWindowTitle();
  InstallStopSignalsForTitle();
  if (const std::string affinity = REXCVAR_GET(any360_cpu_affinity); !affinity.empty()) {
    const uint64_t mask = ParseAffinityMask(affinity), before = ProcessAffinity();
    if (!mask) {
      REXLOG_ERROR("Any360: any360_cpu_affinity \"{}\" is not a processor mask or list", affinity);
    } else if (KeepProcessAffinity(mask)) {
      REXLOG_INFO("Any360: the title runs on processors mask 0x{:X} (0x{:X} before; held from the process's entry: 0x{:X})",
                  ProcessAffinity(), before, g_entry_affinity);
    } else {
      REXLOG_ERROR("Any360: the system refused processors mask 0x{:X}", mask);
    }
  }
  // The player's language, the same on both sides: any360::sys's console settings and the runtime's calls not switched.
  if (const uint32_t language = REXCVAR_GET(any360_language); language) {
    if (any360::sys::SetConsoleLanguage(language) &&
        rex::cvar::SetFlagByName("user_language", std::to_string(language))) {
      REXLOG_INFO("Any360: the console's language is {}", language);
    } else {
      REXLOG_ERROR("Any360: any360_language={} is not a console language (1-{}): English", language,
                   any360::sys::kMaxConsoleLanguage);
    }
  }
  const std::vector<std::string> groups = SystemGroupsNamed(REXCVAR_GET(any360_sys_groups), g_default_groups);
  if (groups.empty()) return false;
  SystemOptions options;
  options.trace_calls = REXCVAR_GET(any360_sys_trace);
  options.title_system_version = REXCVAR_GET(any360_sys_title_version);
  options.player_slots = REXCVAR_GET(any360_input_players);
  bool one_player_known = false;
  options.one_player = OnePlayerSetting(one_player_known);
  if (!one_player_known) {
    REXLOG_WARN("Any360 system: any360_input_one_player={} is not on or off: the title's choice ({})",
                REXCVAR_GET(any360_input_one_player), options.one_player ? "on" : "off");
  }
  if (options.one_player && !options.player_slots) {
    REXLOG_WARN("Any360 system: one player needs Any360's own players: any360_input_players=false keeps the runtime's");
    options.one_player = false;
  }
  options.trace_every_call = REXCVAR_GET(any360_sys_trace_all);
  options.log = [](const std::string& line) { REXLOG_INFO("Any360 system: {}", line); };
  for (const std::string& name : SplitList(REXCVAR_GET(any360_sys_trace_groups))) {
    SysGroup group;
    if (ParseSysGroup(name, group)) options.trace_groups.push_back(group);
  }
  options.trace_names = SplitList(REXCVAR_GET(any360_sys_trace_names));
  options.runtime_calls = SplitList(REXCVAR_GET(any360_sys_runtime_calls));
  // The title's files as the runtime mounts them (Runtime::SetupVfs), then the title's own devices.
  const bool game_writes = rex::cvar::GetFlagByName("allow_game_relative_writes") == "true";
  options.mounts.push_back({"\\Device\\Harddisk0\\Partition1", std::filesystem::absolute(game_data_root).string(),
                            !game_writes, {"game:", "d:"}});
  options.mounts.insert(options.mounts.end(), title_mounts.begin(), title_mounts.end());
  options.user_data_root = std::filesystem::absolute(user_data_root).string();
  CopyLegacyUserDataOnce(options.user_data_root);
  std::string error;
  InstallCrashReport();  // a crash of a title without its own reporter still says where
  if (!StartSystem(options, error)) {
    REXLOG_ERROR("Any360 system: {} (every system call stays on the runtime)", error);
    return false;
  }
  std::string switched;
  for (const std::string& name : groups) {
    SysGroup group;
    if (!ParseSysGroup(name, group)) {
      REXLOG_WARN("Any360 system: no group named '{}'", name);
      continue;
    }
    if (group == SysGroup::kAudio) {
#ifdef ANY360_REXGLUE_AUDIO
      // The decoder and the output first: the audio calls need them.
      if (!StartAudio(error)) {
        REXLOG_ERROR("Any360 system: audio stays on the runtime: {}", error);
        continue;
      }
#else
      REXLOG_ERROR("Any360 system: audio stays on the runtime: built without the XMA decoder (FFmpeg's headers)");
      continue;
#endif
    }
    EnableSystemGroup(group, true);
    if (group == SysGroup::kObjects) {
      any360::sys::Objects().SetWaitLook(std::chrono::milliseconds(std::max(1, REXCVAR_GET(any360_sys_wait_look_ms))),
                                         std::chrono::milliseconds(std::max(1, REXCVAR_GET(any360_sys_wait_first_look_ms))));
      any360::sys::Objects().SetWaitLog([](const std::string& line) { REXLOG_INFO("Any360 system: {}", line); });
    }
    if (group == SysGroup::kThreads) {
      any360::sys::Threads().SetDefaultStackSize(uint32_t(std::max(0, REXCVAR_GET(any360_sys_default_stack_kb))) * 1024);
      any360::sys::SetSectionLog([](const std::string& line) { REXLOG_WARN("Any360 system: {}", line); });
      any360::sys::Threads().SetIdleBackoff(REXCVAR_GET(any360_sys_idle_backoff));
      any360::sys::SetHiresSleep(REXCVAR_GET(any360_sys_hires_sleep));
      any360::sys::Threads().SetYieldPacing(REXCVAR_GET(any360_sys_yield_pacing));
      any360::sys::Threads().SetSpinPacing(REXCVAR_GET(any360_sys_spin_pacing),
                                           [](const std::string& line) { REXLOG_INFO("Any360 system: {}", line); });
      any360::sys::Threads().SetStackLog([](const std::string& line) { REXLOG_WARN("Any360 system: {}", line); },
                                         std::chrono::seconds(2), REXCVAR_GET(any360_sys_log_threads));
      REXLOG_INFO("Any360 system: threads created with no stack size get {} KB",
                  any360::sys::Threads().default_stack_size() / 1024);
      any360::sys::Processors().SetLog([](const std::string& line) { REXLOG_INFO("Any360 system: {}", line); });
    }
    if (group == SysGroup::kFiles) {
      any360::sys::Files().SetKeepHostFiles(REXCVAR_GET(any360_sys_keep_files));
      any360::sys::Files().SetAsyncIo(REXCVAR_GET(any360_sys_async_io));
      any360::sys::Files().SetLog([](const std::string& line) { REXLOG_INFO("Any360 system: {}", line); },
                                  REXCVAR_GET(any360_sys_log_files));
    }
    if (group == SysGroup::kXam) {
      const std::string network = REXCVAR_GET(any360_sys_network);
      any360::sys::Net().SetMode(network == "off" ? any360::sys::Network::Mode::kOff : any360::sys::Network::Mode::kLoopback);
      if (network != "off" && network != "loopback") REXLOG_WARN("Any360 system: no network mode '{}': loopback", network);
    }
    if (group == SysGroup::kInput) {
      any360::sys::XamState().SetInputStep(std::chrono::microseconds(std::max(0, REXCVAR_GET(any360_input_step_us))));
      if (const std::string text = REXCVAR_GET(any360_input_script); !text.empty()) {
        std::string error;
        any360::sys::InputScript script = any360::sys::InputScript::Parse(text, &error);
        if (!error.empty()) REXLOG_WARN("Any360 system: input script entries not understood: {}", error);
        REXLOG_INFO("Any360 system: input script of {} presses on the first controller", script.presses().size());
        any360::sys::XamState().SetInputScript(std::move(script));
      }
      any360::sys::XamState().SetInputClock(std::chrono::milliseconds(std::max(0, REXCVAR_GET(any360_input_frame_cap_ms))),
                                            std::chrono::milliseconds(std::max(0, REXCVAR_GET(any360_input_frame_step_ms))));
      if (REXCVAR_GET(any360_input_frame_step_ms) > 0) {
        REXLOG_INFO("Any360 system: input script, replay and recording on the title's frames, exactly {} ms a frame",
                    REXCVAR_GET(any360_input_frame_step_ms));
      } else if (REXCVAR_GET(any360_input_frame_cap_ms) > 0) {
        REXLOG_INFO("Any360 system: input script, replay and recording on the title's frames, {} ms a frame at most",
                    REXCVAR_GET(any360_input_frame_cap_ms));
      }
      const auto from = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
          std::chrono::duration<double>(std::max(0.0, REXCVAR_GET(any360_input_record_from))));
      if (const std::string path = REXCVAR_GET(any360_input_replay); !path.empty()) {
        std::ifstream in(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        any360::sys::InputRecording recording;
        std::string error;
        if (!any360::sys::InputRecording::Parse(text, recording, &error)) {
          REXLOG_WARN("Any360 system: input replay {} not read: {}", path, error);
        } else {
          REXLOG_INFO("Any360 system: input replay of {} changes ({:.1f} s) on the first controller from {:.1f} s",
                      recording.events().size(), std::chrono::duration<double>(recording.length()).count(),
                      REXCVAR_GET(any360_input_record_from));
          any360::sys::XamState().SetInputReplay(std::move(recording), from);
        }
      }
      if (const std::string path = REXCVAR_GET(any360_input_record); !path.empty()) {
        const auto length = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(std::max(0.0, REXCVAR_GET(any360_input_record_seconds))));
        if (any360::sys::XamState().SetInputRecorder(path, from, length)) {
          REXLOG_INFO("Any360 system: recording the first controller to {} from {:.1f} s", path,
                      REXCVAR_GET(any360_input_record_from));
        } else {
          REXLOG_WARN("Any360 system: input recording {} cannot be written", path);
        }
      }
      // The bindings: the launcher's file if any, over Any360's own keyboard and mouse layout (kDefaultKeyboard), so
      // the keyboard plays and shows its glyphs with Any360's keys where the file names none.
      any360::sys::InputBindings file;
      const std::string path = REXCVAR_GET(any360_input_bindings);
      if (!path.empty()) {
        std::ifstream in(path, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!in && text.empty()) {
          REXLOG_WARN("Any360 system: no input bindings file at {}", path);
        } else {
          std::vector<std::string> problems;
          file = any360::sys::InputBindings::Parse(text, &problems);
          for (const std::string& p : problems) REXLOG_WARN("Any360 system: input bindings: {}", p);
          const any360::sys::BindingProfile* pad = file.Find("gamepad");
          REXLOG_INFO("Any360 system: input bindings from {}: {} profiles, the controller's {} targets", path,
                      file.profiles().size(), pad ? pad->bindings.size() : 0);
        }
      }
      {
        const any360::sys::InputBindings bindings = file.WithDefaultKeyboard();
        any360::sys::XamState().SetInputBindings(bindings);
        SetPlayerBindings(bindings);
        if (const std::string family = REXCVAR_GET(any360_glyph_family); !family.empty()) {
          const any360::sys::ControllerFamily forced = any360::sys::FamilyNamed(family);
          if (forced == any360::sys::ControllerFamily::kCount) {
            REXLOG_WARN("Any360 system: any360_glyph_family: no controller family is named {}", family);
          } else {
            ForcePlayerGlyphs(forced);
            REXLOG_INFO("Any360 system: button prompts forced to {}", any360::sys::Name(forced));
          }
        }
        // The keyboard and mouse player's layout, through the runtime's keyboard driver until Any360 reads the keys
        // itself (keyboard_binds.h): every control named, so the driver follows Any360's layout alone.
        std::vector<std::string> key_problems;
        const std::vector<RuntimeSetting> keys = RuntimeKeybinds(bindings, &key_problems);
        for (const std::string& p : key_problems) REXLOG_WARN("Any360 system: keyboard bindings: {}", p);
        size_t applied = 0;
        for (const RuntimeSetting& s : keys) {
          if (rex::cvar::SetFlagByName(s.name, s.value)) {
            ++applied;
          } else {
            REXLOG_WARN("Any360 system: keyboard bindings: the runtime has no setting {}", s.name);
          }
        }
        REXLOG_INFO("Any360 system: keyboard and mouse layout: {} settings{}", applied,
                    file.Find("keyboard_mouse") ? " (the file's over Any360's)" : " (Any360's)");
      }
      if (const int player = REXCVAR_GET(any360_keyboard_player); player >= 0) {
        const bool on = player >= 1 && player <= 4;
        if (!rex::cvar::SetFlagByName("mnk_mode", on ? "true" : "false")) {
          REXLOG_WARN("Any360 system: the runtime has no keyboard driver setting (mnk_mode)");
        }
        if (on) SetKeyboardPlayer(uint32_t(player - 1));
        REXLOG_INFO("Any360 system: keyboard and mouse {}",
                    on ? "on player " + std::to_string(options.one_player ? 1 : player) : std::string("off"));
      }
      if (REXCVAR_GET(any360_input_sample_us) > 0) {
        any360::sys::XamState().StartInputSampling(std::chrono::microseconds(REXCVAR_GET(any360_input_sample_us)));
      }
    }
    switched += (switched.empty() ? "" : ", ") + name;
  }
  const uint32_t variables = BindVariables();
  REXLOG_INFO("Any360 system: {} on any360::sys ({} variable imports)", switched.empty() ? "no group" : switched, variables);
  g_started_from_settings = true;
  return true;
}

void StopSystemFromSettings() {
  xdk::ReportVerifyByAddress();
  if (const std::string line = TimeBaseCheckLine(); !line.empty()) REXLOG_INFO("Any360 time base check: {}", line);
  if (!g_started_from_settings) return;
  any360::sys::XamState().RunTitleTerminateNotifications();
#ifdef ANY360_REXGLUE_AUDIO
  StopAudio();
#endif
  any360::sys::XamState().StopInputSampling();
  any360::sys::Net().StopWatch();
  any360::sys::Usbcam().Shutdown();
  // The title's threads park in their next system call or wait: the runtime frees the guest memory next.
  any360::sys::BeginShutdown();
}

void MountFolderIfStarted(const std::string& guest_folder, const std::filesystem::path& host) {
  if (!g_started_from_settings) return;
  // The longest mounted prefix wins, so this folder shadows the title's own under the partition's mount.
  any360::sys::Files().Mount(guest_folder, host, /*read_only=*/true);
  REXLOG_INFO("Any360 system: {} mounted at {}", guest_folder, host.string());
}

}  // namespace any360::host::rexglue

namespace any360::host::rexglue {
bool FpsOverlay() { return REXCVAR_GET(any360_fps_overlay); }
std::string UpscaleSetting() { return REXCVAR_GET(any360_upscale); }
double FsrSharpnessSetting() { return REXCVAR_GET(any360_fsr_sharpness); }
int32_t RenderScaleSetting() { return REXCVAR_GET(any360_render_scale); }

int32_t MsaaSamplesSetting() { return REXCVAR_GET(any360_msaa_samples); }

std::string GuestMsaaOneSampleSetting() { return REXCVAR_GET(any360_guest_msaa_one_sample); }
std::string WaitUntilIdleSetting() { return REXCVAR_GET(any360_wait_until_idle); }
bool SlowFramesSetting() { return REXCVAR_GET(any360_slow_frames); }
bool CountWaitsSetting() { return REXCVAR_GET(any360_count_waits); }
int HitchTraceMs() { return REXCVAR_GET(any360_hitch_trace_ms); }
int HitchTraceAfterSeconds() { return REXCVAR_GET(any360_hitch_trace_after); }
std::string HitchTraceFolder() { return REXCVAR_GET(any360_hitch_trace_folder); }
int ProfileSeconds() { return REXCVAR_GET(any360_profile_seconds); }
int ProfileAfterSeconds() { return REXCVAR_GET(any360_profile_after); }
}  // namespace any360::host::rexglue
