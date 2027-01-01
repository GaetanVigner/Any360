// The system binding driven by settings, the same for every ReXGlue title: the any360_sys_* settings (the groups to
// switch, the traces, calls kept on the runtime) read, any360::sys started with the mounts a console title expects,
// the audio hardware started when the audio group is asked for. A title's whole system binding is then one source
// file holding `#include "any360/host/system_exports.inc"` (the overrides must be defined in the executable) and one
// call to StartSystemFromSettings once the image is loaded (OnPostSetup).
//
// Settings: any360_sys_groups (comma-separated: stateless, files, objects, threads, memory, xam, input, audio; `all`:
// the eight; `none`: the binding stays off; empty: the title's default, SetDefaultSystemGroups, else off),
// any360_sys_trace, any360_sys_trace_all, any360_sys_trace_groups, any360_sys_trace_names,
// any360_sys_runtime_calls (see SystemOptions).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "any360/sys/fixed_steps.h"
#include "system.h"

namespace any360::host::rexglue {

// The groups switched when any360_sys_groups is left empty (same syntax: `all`, a list), for a title whose port runs on
// any360::sys by default; the player turns it off with `--any360_sys_groups=none`. Called before
// StartSystemFromSettings; without it, an empty setting leaves the binding off.
void SetDefaultSystemGroups(const std::string& groups);

// The groups a value of any360_sys_groups switches, in order and once each: `setting`, or `title_default` when it is
// empty; `all` stands for the eight, `none` for nothing (an unknown name is kept, to be reported).
std::vector<std::string> SystemGroupsNamed(const std::string& setting, const std::string& title_default);

// One player, for a title that reads user 0 only: with the input group on any360::sys, every pad and the keyboard feed
// user 0 and the other users have no controller (docs/GLYPHS.md section 1). Off by default; called before
// StartSystemFromSettings. The player's any360_input_one_player ("on", "off", empty: the title's) goes over it.
void SetDefaultOnePlayer(bool on);
// What the setting gives over the title's choice; `known` is false for a value it does not take, which leaves the title's.
bool OnePlayerSetting(bool& known);
// SetDefaultOnePlayer exists.
#define ANY360_REXGLUE_ONE_PLAYER 1

// The frame rate limit (any360_frame_rate), one setting for every title whose port drives its own frame wait from it.
// Such a title declares it with SetDefaultFrameRate(its original rate, in frames a second), before
// StartSystemFromSettings, and calls WaitForFrame() once a frame, after its present. A title declares it only when it
// runs at the right speed at any rate. A title with a setting of its own passes that setting's value.
// A title that cannot present without waiting for the vertical blank passes how many blanks a frame of it waits for: the
// player's any360_frame_rate then sets the blanks' rate (FrameRateVblankHz), and nothing is left to wire. A frame that
// misses its blank there waits for a later one: below the limit the title loses frames, which WaitForFrame does not.
void SetDefaultFrameRate(int32_t frames_a_second, int32_t vblanks_a_frame = 0);
// Frames a second the title's frame wait keeps to: the player's any360_frame_rate, else the title's own; 0 no limit.
int32_t FrameRate();
// Once a frame, after the title's present: waits until the next frame may start at FrameRate(); a frame that is late, or
// no limit, waits for nothing (any360/sys/frame_pacer.h). The nanoseconds waited.
int64_t WaitForFrame();
#define ANY360_REXGLUE_WAIT_FOR_FRAME 1
// Once a frame, before the title's simulation: how many of its fixed steps to run now, so that the game keeps to real
// time below its rate (any360/sys/fixed_steps.h; `steps` is the port's, one a simulation). A stall over the steps' cap
// drops game time: said in the log.
int32_t StepsDue(sys::FixedSteps& steps);
#define ANY360_REXGLUE_STEPS_DUE 1
// Whether the title declared a rate: without it any360_frame_rate changes nothing, and the log says so.
bool FrameRateDeclared();
inline constexpr int32_t kMaxFrameRate = 1000;
// What the setting gives over the title's choice (-1: the title's); `known` is false for a value it does not take,
// which leaves the title's.
inline int32_t FrameRateOver(int32_t setting, int32_t title, bool& known) {
  known = setting >= -1 && setting <= kMaxFrameRate;
  return known && setting >= 0 ? setting : title;
}
// Vertical blanks a second for `setting` in a title that waits for `vblanks_a_frame` of them a frame: 0 leaves the
// usual rate (the title's own frame rate, a setting it does not take, or a title that does not wait for them).
inline double FrameRateVblankHz(int32_t setting, int32_t vblanks_a_frame) {
  if (vblanks_a_frame <= 0 || setting < 0 || setting > kMaxFrameRate) return 0.0;
  return double(setting ? setting : kMaxFrameRate) * vblanks_a_frame;
}
double FrameRateVblankHz();  // the player's setting in this title; --any360_gpu_vblank_hz goes over it
// SetDefaultFrameRate and FrameRate exist.
#define ANY360_REXGLUE_FRAME_RATE 1

// Starts the system binding when any360_sys_groups (or the title's default) names groups: the title's files mounted
// as the runtime mounts them (\Device\Harddisk0\Partition1 as game: and d:, read-only unless
// allow_game_relative_writes), saves and profile settings where the runtime keeps them (user_data_root), plus
// `title_mounts` (devices the title registers on the runtime's file system itself). False when the binding is off or
// could not start (logged).
// Sets the title's window title (the runtime's display window) to any360::sys::WindowTitle of it and the title's
// display name, "<game> | Any360 <version> (<commit>)" without the runtime's build stamp, on its UI thread, and on
// Linux SDL's application name (audio mixers) to the game's name; nothing when the runtime has no window (tools,
// tests). <game> is the display name the executable's SPA carries (any360::sys::XexTitleName, "Test Drive
// Unlimited") in place of the name the runtime gave the window (the port's app id), or the app id when the executable
// has none. StartSystemFromSettings and the graphics binding call it. A title that sets its own window title builds
// it with any360::sys::WindowTitle and keeps its name.
// Before it, from the window's first title on, the window shows "<app id> | Any360 <version> (<commit>)": the binding
// watches the process's windows from its start (static initialisation, any360::sys::WatchWindowTitles on Windows, SDL's
// and GTK's windows elsewhere) and replaces a title naming the runtime before the window shows it. No title calls
// anything for it; this call ends the watch's Windows hook once the final title is set.
void ShowVersionInWindowTitle();

// The title's entry executable as ReXApp::OnLoadXexImage takes it: "game:\<name>" with default.xex's name in
// `game_data_root` in whatever case the folder holds it (a disc copied to Linux keeps DEFAULT.XEX, and the runtime
// looks for game:\default.xex as written). `xex_image` is left as it was when the folder holds no such file. A
// port's OnLoadXexImage calls it with game_data_root(); its OnConfigurePaths tests a folder with HoldsEntryXex.
void UseEntryXexName(const std::filesystem::path& game_data_root, std::string& xex_image);
bool HoldsEntryXex(const std::filesystem::path& folder);

bool StartSystemFromSettings(const std::filesystem::path& game_data_root, const std::filesystem::path& user_data_root,
                             const std::vector<SystemMount>& title_mounts = {});

// Calls the routines the title registered for its end (bounded in time, any360::sys::Xam), then stops the system
// binding's own threads (the audio pump, the XMA decoder) before the runtime shuts down
// (OnShutdown): a title that exits through the runtime's shutdown needs it, one that ends the process does not.
void StopSystemFromSettings();

// The hitch tracer's settings (any360/host/hitch_tracer.h): the frame time past which a frame's threads are sampled
// (any360_hitch_trace_ms, 0: off), the seconds after which it is armed whatever the frames before took
// (any360_hitch_trace_after, 0: after a run of fast frames) and the folder its reports go to (any360_hitch_trace_folder).
int HitchTraceMs();
int HitchTraceAfterSeconds();
// The report's slowest frames split by cause (any360_slow_frames).
bool SlowFramesSetting();
// The report's WAIT_UNTIL line (any360_count_waits).
bool CountWaitsSetting();
std::string HitchTraceFolder();
// The frame counter Any360 draws over every title's picture (any360_fps_overlay, gfx/frame_counter.h), on top of a
// title's own GraphicsOptions::show_fps.
bool FpsOverlay();
// How frames are scaled to a window larger than them, for every title (any360_upscale: "linear", "fsr1", or empty for
// the title's GraphicsOptions::upscale) and FSR 1's sharpness in stops (any360_fsr_sharpness, below 0 for the title's
// GraphicsOptions::fsr_sharpness). ANY360_UPSCALE and ANY360_FSR_SHARPNESS override both.
std::string UpscaleSetting();
double FsrSharpnessSetting();
// Host pixels a guest pixel along each axis (any360_render_scale: 1 to 4) and host MSAA samples a host pixel
// (any360_msaa_samples: 1, 2, 4 or 8), for every title; 0 for the title's GraphicsOptions::resolution_scale and
// GraphicsOptions::msaa_samples.
int32_t RenderScaleSetting();
int32_t MsaaSamplesSetting();
// What each gives over the title's choice; `known` is false for a value it does not take, which leaves the title's.
inline uint32_t RenderScaleOver(int32_t setting, uint32_t title, bool& known) {
  known = setting >= 0 && setting <= 4;
  return known && setting ? uint32_t(setting) : title;
}
inline uint32_t MsaaSamplesOver(int32_t setting, uint32_t title, bool& known) {
  known = setting == 0 || setting == 1 || setting == 2 || setting == 4 || setting == 8;
  return known && setting ? uint32_t(setting) : title;
}
// The title's own 2x MSAA drawn as one sample, its edges not smoothed (any360_guest_msaa_one_sample: "on", "off", or
// empty for the title's GraphicsOptions::guest_msaa_one_sample).
std::string GuestMsaaOneSampleSetting();
// The stream's waits for the 3D engine kept for small resolves (any360_wait_until_idle: "on", "off", or empty for the
// title's GraphicsOptions::wait_until_idle).
std::string WaitUntilIdleSetting();
// What a setting of "on", "off" or empty gives over the title's choice; `known` is false for anything else, which
// leaves the title's choice.
inline bool OnOffSetting(const std::string& setting, bool title, bool& known) {
  known = setting.empty() || setting == "on" || setting == "off";
  return setting == "on" || (setting != "off" && title);
}
// The function profiler's settings (any360/host/profiler.h): how long it samples (any360_profile_seconds, 0: off)
// and how long after the graphics start it begins (any360_profile_after); its reports go to the hitch tracer's folder.
int ProfileSeconds();
int ProfileAfterSeconds();

// A host folder over a guest folder on any360::sys's file system too (read-only), for the redirections a title sets
// up on the runtime's file system (a mod or language folder). Nothing while the binding is off.
void MountFolderIfStarted(const std::string& guest_folder, const std::filesystem::path& host);

}  // namespace any360::host::rexglue
