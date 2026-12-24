// Declared prompt functions on the host (docs/GLYPHS.md section 4, mechanism C; any360/sys/input_prompts.h): a title
// function that takes one of the title's prompt ids in an argument register runs with the id the player's bindings and
// device call for, from the glyph query the host owns (PlayerGlyph, players.h). The title's adapter declares the table
// and binds the function:
//
//   static const any360::sys::PromptTable kPrompts = any360::sys::PromptTable::Parse(kPromptsJson);
//   static const any360::host::rexglue::PromptIdBinding kPrompt{&kPrompts, 4, 0};
//   ANY360_PROMPT_BIND(82345678, kPrompt)
//
// The id register is replaced only when the answer is the title's art (PromptChoice::Art::kTitle) in the art set the
// function draws from (PromptIdBinding::art_set); otherwise the function runs with its own arguments and the title's
// glyph pages (mechanism A) show the bound control. A function whose ids come in another shape (a record, a string) calls
// ChoosePromptFor from the title's own wrapper.
//
// Executable code only: a guest DLL module built as its own host library is not supported yet (the glyph query, the
// active device and the bindings live in the executable; a module form goes through module_imports.h and calls
// PromptId).
#pragma once

#include <cstdint>

#include "any360/host/players.h"
#include "any360/host/rexglue.h"
#include "any360/sys/input_prompts.h"

namespace any360::host::rexglue {

// The glyph query the binding asks: PlayerGlyph by default.
using PromptGlyphSource = sys::Glyph (*)(uint32_t user, sys::XboxControl control);

struct PromptIdBinding {
  const sys::PromptTable* table = nullptr;
  uint8_t id_register = 3;  // r3..r10
  uint32_t user = 0;
  PromptGlyphSource glyphs = nullptr;
  // The title's art set (PromptTable::art()) the function draws from; -1 when the title's adapter switches the
  // function's art to each choice's art_set itself.
  int8_t art_set = 0;
};

inline PPCRegister* PromptArgument(PPCContext& ctx, uint8_t n) {
  switch (n) {
    case 3: return &ctx.r3;
    case 4: return &ctx.r4;
    case 5: return &ctx.r5;
    case 6: return &ctx.r6;
    case 7: return &ctx.r7;
    case 8: return &ctx.r8;
    case 9: return &ctx.r9;
    case 10: return &ctx.r10;
    default: return nullptr;
  }
}

// The choice for `asked`, for `user`, from `glyphs` (PlayerGlyph when null).
inline sys::PromptChoice ChoosePromptFor(const sys::PromptTable& table, uint32_t user, uint32_t asked,
                                         PromptGlyphSource glyphs = nullptr) {
  const std::optional<sys::PromptControl> control = table.Control(asked);
  if (!control) return sys::ChoosePrompt(table, asked, sys::Glyph{});
  return sys::ChoosePrompt(table, asked, (glyphs ? glyphs : &PlayerGlyph)(user, control->control));
}

// The id `b`'s function is called with for `asked`: the choice's id when it is the title's art in the set the function
// draws from, else `asked`.
inline uint32_t PromptId(const PromptIdBinding& b, uint32_t asked) {
  if (!b.table || !b.table->Control(asked)) return asked;
  const sys::PromptChoice c = ChoosePromptFor(*b.table, b.user, asked, b.glyphs);
  const bool drawn = b.art_set < 0 || c.art_set == b.art_set;
  return c.art == sys::PromptChoice::Art::kTitle && drawn ? c.id : asked;
}

inline void PromptIdCall(PPCContext& ctx, uint8_t* base, GuestFunction original, const PromptIdBinding* b) {
  if (PPCRegister* r = PromptArgument(ctx, b->id_register)) {
    const uint32_t asked = r->u32;
    const uint32_t id = PromptId(*b, asked);
    if (id != asked) r->u64 = id;
  }
  original(ctx, base);
}

}  // namespace any360::host::rexglue

// `sub_<address>` runs `binding` (a PromptIdBinding) around its own code (`__imp__sub_<address>`).
#define ANY360_PROMPT_BIND(address, binding)                                                                \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                          \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                                \
    ::any360::host::rexglue::PromptIdCall(ctx, base, &__imp__sub_##address, &(binding));                    \
  }
