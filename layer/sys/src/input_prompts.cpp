#include "any360/sys/input_prompts.h"

#include <charconv>

#include "any360/sys/json.h"

namespace any360::sys {

namespace {

void Problem(std::vector<std::string>* problems, std::string text) {
  if (problems) problems->push_back(std::move(text));
}

bool IsAxis(XboxControl c) {
  return c == XboxControl::kLeftX || c == XboxControl::kLeftY || c == XboxControl::kRightX || c == XboxControl::kRightY;
}

// "a", "left_y", "left_y+", "left_y-".
std::optional<PromptPlace> ParsePlace(std::string_view name) {
  int8_t direction = 0;
  if (!name.empty() && (name.back() == '+' || name.back() == '-')) {
    direction = name.back() == '+' ? 1 : -1;
    name.remove_suffix(1);
  }
  const std::optional<XboxControl> c = ParseXboxControl(name);
  if (!c || (direction && !IsAxis(*c))) return std::nullopt;
  return PromptPlace{*c, direction};
}

std::optional<ControllerFamily> ParseFamily(std::string_view name) {
  for (size_t f = 0; f < size_t(ControllerFamily::kCount); ++f)
    if (Name(ControllerFamily(f)) == name) return ControllerFamily(f);
  return std::nullopt;
}

}  // namespace

PromptTable::PromptTable(std::vector<PromptControl> controls, std::vector<PromptArtSet> art)
    : controls_(std::move(controls)), art_(std::move(art)) {
  for (int8_t& a : art_for_) a = -1;
  for (size_t i = 0; i < art_.size(); ++i)
    for (ControllerFamily f : art_[i].families)
      if (f < ControllerFamily::kCount && art_for_[size_t(f)] < 0) art_for_[size_t(f)] = int8_t(i);
}

PromptTable PromptTable::Parse(std::string_view text, std::vector<std::string>* problems) {
  json::Value root;
  std::string error;
  if (!json::Parse(text, root, &error)) {
    Problem(problems, "not JSON: " + error);
    return {};
  }
  const json::Value* version = root.Find("version");
  if (!version || !version->is(json::Value::Type::kNumber) || version->number != 1) {
    Problem(problems, "not a version 1 prompt declaration");
    return {};
  }
  std::vector<PromptControl> controls;
  if (const json::Value* c = root.Find("controls"); c && c->is(json::Value::Type::kObject)) {
    for (const json::Member& m : c->object) {
      uint32_t id = 0;
      const auto [end, ec] = std::from_chars(m.first.data(), m.first.data() + m.first.size(), id);
      if (ec != std::errc() || end != m.first.data() + m.first.size()) {
        Problem(problems, "control id '" + m.first + "' is not a number");
        continue;
      }
      const std::optional<PromptPlace> place =
          m.second.is(json::Value::Type::kString) ? ParsePlace(m.second.string) : std::nullopt;
      if (!place) {
        Problem(problems, "control " + m.first + ": not an Xbox control");
        continue;
      }
      controls.push_back({id, place->control, place->direction});
    }
  } else {
    Problem(problems, "no \"controls\" object");
  }
  std::vector<PromptArtSet> art;
  if (const json::Value* a = root.Find("art"); a && a->is(json::Value::Type::kObject)) {
    for (const json::Member& m : a->object) {
      PromptArtSet set{m.first, {}};
      if (!m.second.is(json::Value::Type::kArray)) {
        Problem(problems, "art '" + m.first + "': not a list of families");
        continue;
      }
      for (const json::Value& v : m.second.array) {
        const std::optional<ControllerFamily> f = v.is(json::Value::Type::kString) ? ParseFamily(v.string) : std::nullopt;
        if (f) set.families.push_back(*f);
        else Problem(problems, "art '" + m.first + "': unknown family");
      }
      art.push_back(std::move(set));
    }
  }
  return PromptTable(std::move(controls), std::move(art));
}

std::optional<PromptControl> PromptTable::Control(uint32_t id) const {
  for (const PromptControl& c : controls_)
    if (c.id == id) return c;
  return std::nullopt;
}

std::optional<uint32_t> PromptTable::Id(PromptPlace place) const {
  for (const PromptControl& c : controls_)
    if (c.control == place.control && c.direction == place.direction) return c.id;
  return std::nullopt;
}

int PromptTable::ArtFor(ControllerFamily family) const {
  return family < ControllerFamily::kCount ? art_for_[size_t(family)] : -1;
}

std::optional<PromptPlace> XboxPlaceOf(std::string_view glyph_control) {
  const std::optional<PadControl> p = ParsePadControl(glyph_control);
  if (!p) return std::nullopt;
  switch (*p) {
    case PadControl::kLeftXPlus: return PromptPlace{XboxControl::kLeftX, 1};
    case PadControl::kLeftXMinus: return PromptPlace{XboxControl::kLeftX, -1};
    case PadControl::kLeftYPlus: return PromptPlace{XboxControl::kLeftY, 1};
    case PadControl::kLeftYMinus: return PromptPlace{XboxControl::kLeftY, -1};
    case PadControl::kRightXPlus: return PromptPlace{XboxControl::kRightX, 1};
    case PadControl::kRightXMinus: return PromptPlace{XboxControl::kRightX, -1};
    case PadControl::kRightYPlus: return PromptPlace{XboxControl::kRightY, 1};
    case PadControl::kRightYMinus: return PromptPlace{XboxControl::kRightY, -1};
    default: break;
  }
  for (size_t x = 0; x < size_t(XboxControl::kCount); ++x)
    if (OwnPlace(XboxControl(x)) == *p) return PromptPlace{XboxControl(x), 0};
  return std::nullopt;
}

PromptChoice ChoosePrompt(const PromptTable& table, uint32_t asked, const Glyph& answer) {
  PromptChoice c;
  c.id = asked;
  c.family = answer.family;
  c.art_set = int8_t(table.ArtFor(answer.family));
  const std::optional<PromptControl> control = table.Control(asked);
  if (!control) {
    c.art = PromptChoice::Art::kTitle;
    return c;
  }
  if (answer.control.empty()) {
    c.art = PromptChoice::Art::kUnbound;
    return c;
  }
  std::optional<PromptPlace> place = c.art_set >= 0 ? XboxPlaceOf(answer.control) : std::nullopt;
  if (place && place->direction == 0 && IsAxis(place->control)) place->direction = control->direction;
  const std::optional<uint32_t> id = place ? table.Id(*place) : std::nullopt;
  if (!id) {
    c.art = PromptChoice::Art::kGlyphs;
    return c;
  }
  c.id = *id;
  c.art = PromptChoice::Art::kTitle;
  return c;
}

}  // namespace any360::sys
