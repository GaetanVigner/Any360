// Declared prompt functions (docs/GLYPHS.md section 4, mechanism C): a title draws "button N" from its own art, N one
// of its own ids for the controls of its controller. The title's adapter declares the ids (a PromptTable) and which
// device families its own art covers; ChoosePrompt turns an id the title asks for and the glyph query's answer for that
// control (GlyphQuery::For, PlayerGlyph) into the id to draw instead: the one at the place the bound physical control
// has on an Xbox pad. Plain data and pure functions, no host types, no allocation after the table is built.
//
//   PromptTable table({{1, XboxControl::kA}, {2, XboxControl::kB}, {13, XboxControl::kLeftX, -1}},
//                     {{"xenon", {ControllerFamily::kXbox360, ControllerFamily::kXboxOne}},
//                      {"ps3", {ControllerFamily::kPs3, ControllerFamily::kPs4, ControllerFamily::kPs5}}});
//   const PromptChoice c = ChoosePrompt(table, 1, glyphs.For(0, XboxControl::kA, now));
//   // A bound to east on a DualSense: {id 2, kTitle, art set 1 ("ps3")}; on a Switch pad: {id 1, kGlyphs}
//
// An answer holds until the glyph generation moves (GlyphQuery::Generation, PlayerGlyphGeneration): a title that keeps
// a prompt it built (a string, a texture path) builds it again when the generation moves, so its prompts follow a
// change of device or bindings.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "any360/sys/input_bindings.h"
#include "any360/sys/input_glyphs.h"

namespace any360::sys {

// One of the title's ids and the control of its controller it names. `direction` names one half of a stick axis
// (+1 right or up, -1 left or down); 0 is the whole control.
struct PromptControl {
  uint32_t id = 0;
  XboxControl control = XboxControl::kA;
  int8_t direction = 0;
};

// The title's own art for some device families (its name for the adapter: a texture folder, a font).
struct PromptArtSet {
  std::string name;
  std::vector<ControllerFamily> families;
};

// A place on an Xbox pad: a control, and for a stick axis the half (0: the whole axis).
struct PromptPlace {
  XboxControl control = XboxControl::kA;
  int8_t direction = 0;
  bool operator==(const PromptPlace&) const = default;
};

class PromptTable {
 public:
  PromptTable() : PromptTable({}, {}) {}
  PromptTable(std::vector<PromptControl> controls, std::vector<PromptArtSet> art);
  // Reads a declaration (see docs/GLYPHS.md, "Declared prompt functions"):
  //   {"version": 1, "controls": {"1": "a", "13": "left_x-", "21": "left_x"},
  //    "art": {"xenon": ["xbox360", "xbox_one"], "ps3": ["ps3", "ps4", "ps5"]}}
  // Entries it cannot read are skipped and described in `problems`.
  static PromptTable Parse(std::string_view text, std::vector<std::string>* problems = nullptr);

  // The control an id names; nullopt for an id the table does not have.
  std::optional<PromptControl> Control(uint32_t id) const;
  // The first id naming a place; nullopt when the title has none for it.
  std::optional<uint32_t> Id(PromptPlace place) const;
  // The art set covering a family (an index into art()), or -1.
  int ArtFor(ControllerFamily family) const;
  const std::vector<PromptControl>& controls() const { return controls_; }
  const std::vector<PromptArtSet>& art() const { return art_; }

 private:
  std::vector<PromptControl> controls_;
  std::vector<PromptArtSet> art_;
  int8_t art_for_[size_t(ControllerFamily::kCount)] = {};
};

// The place a glyph's control has on an Xbox pad: a pad control by position (`east` -> B, `left_y+` -> the left stick
// up); nullopt for a key, a mouse control, a pad control an Xbox pad lacks (guide, touchpad) or an empty answer.
std::optional<PromptPlace> XboxPlaceOf(std::string_view glyph_control);

struct PromptChoice {
  // kTitle: draw `id` from the title's art set `art_set`. kGlyphs: the title has no art for the family shown or for the
  // bound control's place; it draws the id it asked for and Any360's glyphs replace its art (mechanism A, glyph
  // pages). kUnbound: nothing of the shown family's kind is bound to the control (a keyboard with no key for it);
  // `id` is the id asked for.
  enum class Art : uint8_t { kTitle, kGlyphs, kUnbound };
  uint32_t id = 0;
  Art art = Art::kTitle;
  int8_t art_set = -1;
  ControllerFamily family = ControllerFamily::kXbox360;
};

// The id to draw for `asked` given the glyph query's answer for its control (`answer`: For(user, Control(asked))).
// An id the table does not have is drawn as it is (kTitle, the title's own art). The asked half of a stick moves with
// it when the answer is a whole axis.
PromptChoice ChoosePrompt(const PromptTable& table, uint32_t asked, const Glyph& answer);

}  // namespace any360::sys
