// Declared prompt functions (any360/sys/input_prompts.h): the table, its declaration file, the Xbox place of every
// glyph answer, and ChoosePrompt over the glyph query (identity, swaps, families with and without the title's art, the
// keyboard, stick halves, a button bound as an axis, a player's own profile). --bench times ChoosePrompt.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/input_bindings.h"
#include "any360/sys/input_glyphs.h"
#include "any360/sys/input_prompts.h"

using namespace any360::sys;

namespace {

int g_failures = 0;
#define CHECK(c)                                                                 \
  do {                                                                           \
    if (!(c)) {                                                                  \
      std::printf("sys_input_prompts_tests: FAILED line %d: %s\n", __LINE__, #c); \
      ++g_failures;                                                              \
    }                                                                            \
  } while (0)

using F = ControllerFamily;
using X = XboxControl;
using Art = PromptChoice::Art;
using Clock = std::chrono::steady_clock;

constexpr const char* kDeclaration = R"({"version": 1,
  "controls": {"1": "a", "2": "b", "3": "x", "4": "y", "5": "rt", "6": "lt", "7": "lb", "8": "rb",
               "9": "up", "10": "down", "11": "left", "12": "right",
               "13": "left_x-", "14": "right_x-", "15": "left_x+", "16": "right_x+",
               "17": "left_y+", "18": "right_y+", "19": "left_y-", "20": "right_y-",
               "22": "rs", "23": "ls", "30": "start", "31": "back", "40": "left_y"},
  "art": {"xenon": ["xbox360", "xbox_one", "generic"], "ps3": ["ps3", "ps4", "ps5"]}})";

PromptTable Table() {
  std::vector<std::string> problems;
  PromptTable t = PromptTable::Parse(kDeclaration, &problems);
  CHECK(problems.empty());
  return t;
}

// The glyph query with one device of `family` for `user`, in use.
struct Players {
  GlyphQuery glyphs;
  Clock::time_point now = Clock::now();
  explicit Players(const char* bindings, F family, uint32_t user = 0) : glyphs(InputBindings::Parse(bindings)) {
    glyphs.user(user).Connected(1, family);
    glyphs.user(user).Input(1, now);
  }
  PromptChoice Choose(const PromptTable& t, uint32_t id, uint32_t user = 0) {
    return ChoosePrompt(t, id, glyphs.For(user, t.Control(id)->control, now));
  }
};

constexpr const char* kEmpty = R"({"version": 1, "profiles": {}})";
constexpr const char* kSwapAB = R"({"version": 1, "profiles": {"gamepad": {"xbox:a": ["east"], "xbox:b": ["south"]}}})";

void TableTests() {
  const PromptTable t = Table();
  CHECK(t.controls().size() == 25 && t.art().size() == 2);
  CHECK(t.Control(1)->control == X::kA && t.Control(1)->direction == 0);
  CHECK(t.Control(13)->control == X::kLeftX && t.Control(13)->direction == -1);
  CHECK(t.Control(17)->control == X::kLeftY && t.Control(17)->direction == 1);
  CHECK(t.Control(40)->control == X::kLeftY && t.Control(40)->direction == 0);
  CHECK(!t.Control(21) && !t.Control(0));
  CHECK(*t.Id({X::kB, 0}) == 2 && *t.Id({X::kRightY, -1}) == 20 && *t.Id({X::kLeftY, 0}) == 40);
  CHECK(!t.Id({X::kRightY, 0}) && !t.Id({X::kLs, 1}));
  CHECK(t.art()[0].name == "xenon" && t.art()[1].name == "ps3");
  CHECK(t.ArtFor(F::kXbox360) == 0 && t.ArtFor(F::kGeneric) == 0 && t.ArtFor(F::kPs5) == 1);
  CHECK(t.ArtFor(F::kSwitch) == -1 && t.ArtFor(F::kSteamDeck) == -1 && t.ArtFor(F::kKeyboardMouse) == -1);
  CHECK(t.ArtFor(F::kCount) == -1);
  CHECK(PromptTable().ArtFor(F::kXbox360) == -1 && !PromptTable().Control(1));

  // A family listed in two sets belongs to the first.
  const PromptTable twice({{1, X::kA}}, {{"one", {F::kPs4}}, {"two", {F::kPs4, F::kPs5}}});
  CHECK(twice.ArtFor(F::kPs4) == 0 && twice.ArtFor(F::kPs5) == 1);

  // Bad entries are skipped and named; a file of another version is refused.
  std::vector<std::string> problems;
  const PromptTable bad = PromptTable::Parse(R"({"version": 1,
    "controls": {"1": "a", "x": "b", "2": "nothing", "3": "a+", "4": 7, "5": "right_x-"},
    "art": {"s": ["ps5", "toaster"], "t": "ps3"}})", &problems);
  CHECK(bad.controls().size() == 2 && bad.Control(1) && bad.Control(5) && bad.Control(5)->direction == -1);
  CHECK(bad.art().size() == 1 && bad.art()[0].families.size() == 1);
  CHECK(problems.size() == 6);
  problems.clear();
  CHECK(PromptTable::Parse(R"({"version": 2, "controls": {"1": "a"}})", &problems).controls().empty() && problems.size() == 1);
  problems.clear();
  CHECK(PromptTable::Parse("not json", &problems).controls().empty() && problems.size() == 1);
  problems.clear();
  CHECK(PromptTable::Parse(R"({"version": 1})", &problems).controls().empty() && problems.size() == 1);
}

void PlaceTests() {
  auto is = [](std::string_view name, X c, int8_t d) {
    const auto p = XboxPlaceOf(name);
    return p && p->control == c && p->direction == d;
  };
  CHECK(is("south", X::kA, 0) && is("east", X::kB, 0) && is("west", X::kX, 0) && is("north", X::kY, 0));
  CHECK(is("left_shoulder", X::kLb, 0) && is("right_trigger", X::kRt, 0) && is("left_stick", X::kLs, 0));
  CHECK(is("dpad_left", X::kLeft, 0) && is("start", X::kStart, 0) && is("back", X::kBack, 0));
  CHECK(is("left_x", X::kLeftX, 0) && is("right_y", X::kRightY, 0));
  CHECK(is("left_x+", X::kLeftX, 1) && is("left_y-", X::kLeftY, -1) && is("right_x-", X::kRightX, -1));
  CHECK(!XboxPlaceOf("guide") && !XboxPlaceOf("touchpad"));
  CHECK(!XboxPlaceOf("key:space") && !XboxPlaceOf("mouse:left") && !XboxPlaceOf("") && !XboxPlaceOf("key:wasd"));
}

// The halves of the four axes in the query's answers.
void HalfTests() {
  constexpr X kAxes[] = {X::kLeftX, X::kLeftY, X::kRightX, X::kRightY};
  const auto now = Clock::now();
  const auto query = [&](const char* file, F family) {
    GlyphQuery q{InputBindings::Parse(file)};
    q.user(0).Connected(1, family);
    q.user(0).Input(1, now);
    return q;
  };
  for (F family : {F::kXbox360, F::kXboxOne, F::kPs3, F::kPs4, F::kPs5, F::kSwitch, F::kSteamController, F::kSteamDeck}) {
    GlyphQuery q = query(kEmpty, family);
    for (X axis : kAxes) {
      const Glyph g = q.For(0, axis, now);
      CHECK(g.plus == std::string(Name(axis)) + "+" && g.minus == std::string(Name(axis)) + "-" && g.Half(1) == g.plus &&
            g.Half(-1) == g.minus && g.control == Name(axis));
    }
    CHECK(q.For(0, X::kA, now).plus.empty() && q.For(0, X::kA, now).minus.empty());
  }
  // Swapped sticks, one axis inverted: the same half of the axis bound.
  GlyphQuery swapped = query(R"({"version": 1, "profiles": {"gamepad": {"xbox:left_x": ["right_x"],
      "xbox:left_y": [{"control": "right_y", "invert": true}], "xbox:right_x": ["left_x"]}}})", F::kXbox360);
  CHECK(swapped.For(0, X::kLeftX, now).plus == "right_x+" && swapped.For(0, X::kLeftX, now).minus == "right_x-");
  CHECK(swapped.For(0, X::kLeftY, now).plus == "right_y+" && swapped.For(0, X::kLeftY, now).minus == "right_y-");
  CHECK(swapped.For(0, X::kRightX, now).plus == "left_x+" && swapped.For(0, X::kRightY, now).minus == "right_y-");
  // Buttons on an axis; one direction only.
  GlyphQuery buttons = query(R"({"version": 1, "profiles": {"gamepad": {
      "xbox:left_y": ["dpad_up", {"control": "dpad_down", "value": -1}], "xbox:left_x": ["east"]}}})", F::kSwitch);
  CHECK(buttons.For(0, X::kLeftY, now).plus == "dpad_up" && buttons.For(0, X::kLeftY, now).minus == "dpad_down");
  CHECK(buttons.For(0, X::kLeftX, now).plus == "east" && buttons.For(0, X::kLeftX, now).minus.empty());
  // The keyboard: Any360's keys, then a player's; no layout, nothing.
  GlyphQuery keys{InputBindings::Parse(kEmpty).WithDefaultKeyboard()};
  keys.user(0).Connected(1, F::kKeyboardMouse);
  keys.user(0).Input(1, now);
  CHECK(keys.For(0, X::kLeftY, now).plus == "key:w" && keys.For(0, X::kLeftY, now).minus == "key:s");
  CHECK(keys.For(0, X::kLeftX, now).plus == "key:d" && keys.For(0, X::kLeftX, now).minus == "key:a");
  CHECK(keys.For(0, X::kRightX, now).plus == "mouse:x" && keys.For(0, X::kRightY, now).minus == "mouse:y");
  GlyphQuery own = query(R"({"version": 1, "profiles": {"keyboard_mouse": {
      "xbox:left_x": ["key:l", {"control": "key:j", "value": -1}]}}})", F::kKeyboardMouse);
  CHECK(own.For(0, X::kLeftX, now).plus == "key:l" && own.For(0, X::kLeftX, now).minus == "key:j");
  CHECK(own.For(0, X::kLeftY, now).plus.empty() && own.For(0, X::kLeftY, now).minus.empty());
}

void ChooseTests() {
  const PromptTable t = Table();
  auto is = [](const PromptChoice& c, uint32_t id, Art art, int art_set) {
    return c.id == id && c.art == art && c.art_set == art_set;
  };

  // No bindings, an Xbox pad: every id is drawn as asked, from the Xbox art.
  {
    Players p(kEmpty, F::kXbox360);
    for (const PromptControl& c : t.controls()) CHECK(is(p.Choose(t, c.id), c.id, Art::kTitle, 0));
  }
  // Before any device the title's own family shows: the same.
  {
    GlyphQuery glyphs{InputBindings::Parse(kEmpty)};
    CHECK(is(ChoosePrompt(t, 2, glyphs.For(0, X::kB, Clock::now())), 2, Art::kTitle, 0));
  }
  // A and B swapped: A's prompt shows B's place, B's shows A's; the others stay.
  {
    Players p(kSwapAB, F::kXbox360);
    CHECK(is(p.Choose(t, 1), 2, Art::kTitle, 0) && is(p.Choose(t, 2), 1, Art::kTitle, 0));
    CHECK(is(p.Choose(t, 3), 3, Art::kTitle, 0) && is(p.Choose(t, 7), 7, Art::kTitle, 0));
  }
  // A DualSense: the title's PlayStation art, with the swap (the playstation profile falls back to gamepad).
  {
    Players p(kSwapAB, F::kPs5);
    const PromptChoice c = p.Choose(t, 1);
    CHECK(is(c, 2, Art::kTitle, 1) && c.family == F::kPs5);
  }
  // A Switch pad and the Steam Deck: no art of the title's, Any360's glyphs for the id asked.
  {
    Players s(kSwapAB, F::kSwitch);
    CHECK(is(s.Choose(t, 1), 1, Art::kGlyphs, -1));
    Players d(kEmpty, F::kSteamDeck);
    CHECK(is(d.Choose(t, 9), 9, Art::kGlyphs, -1));
  }
  // The keyboard: a key is Any360's glyph; a control with no key is unbound.
  {
    Players k(R"({"version": 1, "profiles": {"keyboard_mouse": {"xbox:a": ["key:space"]}}})", F::kKeyboardMouse);
    CHECK(is(k.Choose(t, 1), 1, Art::kGlyphs, -1));
    CHECK(is(k.Choose(t, 30), 30, Art::kUnbound, -1));
  }
  // A control bound to a place an Xbox pad lacks (the touchpad): Any360's glyph, even with the title's art.
  {
    Players p(R"({"version": 1, "profiles": {"gamepad": {"xbox:back": ["touchpad"]}}})", F::kPs4);
    CHECK(is(p.Choose(t, 31), 31, Art::kGlyphs, 1));
  }
  // Stick halves: the half asked follows its axis to the axis it is bound to; the whole axis stays whole.
  {
    Players p(R"({"version": 1, "profiles": {"gamepad": {"xbox:left_x": ["right_x"], "xbox:left_y": ["right_y"]}}})",
              F::kXbox360);
    CHECK(is(p.Choose(t, 13), 14, Art::kTitle, 0) && is(p.Choose(t, 15), 16, Art::kTitle, 0));
    CHECK(is(p.Choose(t, 17), 18, Art::kTitle, 0) && is(p.Choose(t, 19), 20, Art::kTitle, 0));
    CHECK(is(p.Choose(t, 40), 40, Art::kGlyphs, 0));  // no id for the whole right_y
  }
  // An inverted axis keeps the half asked (the answer names the axis, not its sign).
  {
    Players p(R"({"version": 1, "profiles": {"gamepad": {"xbox:left_y": [{"control": "left_y", "invert": true}]}}})",
              F::kXbox360);
    CHECK(is(p.Choose(t, 17), 17, Art::kTitle, 0));
  }
  // Buttons driving an axis: each half shows its own.
  {
    Players p(R"({"version": 1, "profiles": {"gamepad": {"xbox:left_y": ["north", {"control": "south", "value": -1}]}}})",
              F::kXbox360);
    CHECK(is(p.Choose(t, 17), 4, Art::kTitle, 0) && is(p.Choose(t, 19), 1, Art::kTitle, 0));
  }
  // A button bound to a stick's half: the title's prompt for that half; to a place the title has no id for: glyphs.
  {
    Players p(R"({"version": 1, "profiles": {"gamepad": {"xbox:a": ["left_y+"], "xbox:x": ["guide"]}}})", F::kXbox360);
    CHECK(is(p.Choose(t, 1), 17, Art::kTitle, 0));
    CHECK(is(p.Choose(t, 3), 3, Art::kGlyphs, 0));
  }
  // A player's own profile: the second player's swap shows for the second player only.
  {
    GlyphQuery glyphs{InputBindings::Parse(
        R"({"version": 1, "profiles": {"player2": {"xbox:a": ["east"], "xbox:b": ["south"]}}})")};
    const auto now = Clock::now();
    glyphs.user(0).Connected(1, F::kXbox360);
    glyphs.user(0).Input(1, now);
    glyphs.user(1).Connected(2, F::kXbox360);
    glyphs.user(1).Input(2, now);
    CHECK(is(ChoosePrompt(t, 1, glyphs.For(0, X::kA, now)), 1, Art::kTitle, 0));
    CHECK(is(ChoosePrompt(t, 1, glyphs.For(1, X::kA, now)), 2, Art::kTitle, 0));
  }
  // An id the table does not have is drawn as it is.
  {
    Players p(kSwapAB, F::kPs5);
    CHECK(is(ChoosePrompt(t, 21, p.glyphs.For(0, X::kA, p.now)), 21, Art::kTitle, 1));
    CHECK(is(ChoosePrompt(t, 99, Glyph{}), 99, Art::kTitle, 0));
  }
  // An empty answer for a known id: unbound.
  CHECK(is(ChoosePrompt(t, 1, Glyph{F::kXbox360, "xbox360", ""}), 1, Art::kUnbound, 0));
  // A family change moves the generation: a title rebuilds its prompts.
  {
    Players p(kEmpty, F::kXbox360);
    const uint32_t before = p.glyphs.Generation(p.now);
    p.glyphs.user(0).Connected(2, F::kPs5);
    p.glyphs.user(0).Input(2, p.now + ActiveDevice::kDebounce * 2);
    const auto later = p.now + ActiveDevice::kDebounce * 4;
    CHECK(p.glyphs.Generation(later) != before);
    CHECK(is(ChoosePrompt(t, 1, p.glyphs.For(0, X::kA, later)), 1, Art::kTitle, 1));
  }
}

void AllocationTests() {
  const PromptTable t = Table();
  Players p(kSwapAB, F::kPs5);
  const Glyph g = p.glyphs.For(0, X::kA, p.now);
  const AllocCounts before = ThreadAllocations();
  uint32_t sink = 0;
  for (int i = 0; i < 1000; ++i) sink += ChoosePrompt(t, 1 + uint32_t(i % 23), g).id;
  const AllocCounts spent = ThreadAllocations() - before;
  CHECK(spent.count == 0 && spent.bytes == 0);
  CHECK(sink != 0);
}

void Bench() {
  const PromptTable t = Table();
  Players p(kSwapAB, F::kPs5);
  const Glyph answers[] = {p.glyphs.For(0, X::kA, p.now), p.glyphs.For(0, X::kLeftY, p.now),
                           p.glyphs.For(0, X::kStart, p.now)};
  const uint32_t ids[] = {1, 17, 30};
  constexpr int kCalls = 10'000'000;
  for (int k = 0; k < 3; ++k) {
    uint32_t sink = 0;
    const AllocCounts before = ThreadAllocations();
    const auto start = Clock::now();
    for (int i = 0; i < kCalls; ++i) sink += ChoosePrompt(t, ids[k], answers[k]).id;
    const double ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count() / kCalls;
    const AllocCounts spent = ThreadAllocations() - before;
    std::printf("sys_input_prompts_tests: ChoosePrompt, id %u: %.2f ns a call, %.3f allocations and %.1f bytes a call (%u)\n",
                ids[k], ns, double(spent.count) / kCalls, double(spent.bytes) / kCalls, sink & 1);
  }
  // The host's own answer for the same control (GlyphQuery::For), the work a title adapter does without C.
  const X controls[] = {X::kA, X::kLeftY, X::kStart};
  for (int k = 0; k < 3; ++k) {
    size_t sink = 0;
    const AllocCounts before = ThreadAllocations();
    const auto start = Clock::now();
    for (int i = 0; i < kCalls; ++i) sink += p.glyphs.For(0, controls[k], p.now).control.size();
    const double ns = std::chrono::duration<double, std::nano>(Clock::now() - start).count() / kCalls;
    const AllocCounts spent = ThreadAllocations() - before;
    std::printf("sys_input_prompts_tests: GlyphQuery::For, id %u: %.2f ns a call, %.3f allocations and %.1f bytes a call (%zu)\n",
                ids[k], ns, double(spent.count) / kCalls, double(spent.bytes) / kCalls, sink & 1);
  }
}

}  // namespace

int main(int argc, char** argv) {
  TableTests();
  PlaceTests();
  ChooseTests();
  AllocationTests();
  if (argc > 1 && std::strcmp(argv[1], "--bench") == 0) Bench();
  std::printf("sys_input_prompts_tests: %d failing checks\n", g_failures);
  return g_failures ? 1 : 0;
}
