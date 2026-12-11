import pathlib, sys

gen = pathlib.Path(sys.argv[1])
h = gen / 'simpsons_init.h'
c = gen / 'simpsons_init.cpp'

old_macros = '''#define REX_LOOKUP_FUNC(x, y) \\
  (*(PPCFunc**)(x + REX_IMAGE_BASE + REX_IMAGE_SIZE + (u64(u32(y) - REX_CODE_BASE) * 2)))

#define REX_CALL_INDIRECT_FUNC(x)                                                          \\
  do {                                                                                     \\
    REX_PROFILE_INDIRECT_DISPATCH();                                                       \\
    uint32_t rex_indirect_target_ = (uint32_t)(x);                                         \\
    PPCFunc* rex_indirect_func_;                                                           \\
    if ((uint32_t)(rex_indirect_target_ - REX_CODE_BASE) <                                 \\
        REX_CODE_SIZE + REX_THUNK_RESERVE_SIZE) [[likely]] {                               \\
      rex_indirect_func_ = REX_LOOKUP_FUNC(base, rex_indirect_target_);                    \\
    } else {                                                                               \\
      rex_indirect_func_ = nullptr;                                                        \\
    }                                                                                      \\
    if (!rex_indirect_func_) [[unlikely]] {                                                \\
      ctx.last_indirect_target = rex_indirect_target_;                                     \\
      rex_indirect_func_ = rex::runtime::ResolveIndirectFunction(rex_indirect_target_);    \\
    }                                                                                      \\
    rex_indirect_func_(ctx, base);                                                         \\
  } while (0)
'''

new_macros = '''#define REX_COMPACT_DISPATCH 1

#if defined(_WIN32)
PPCFunc PPCDispatchAnchor;
#else
__attribute__((visibility("hidden"))) PPCFunc PPCDispatchAnchor;
#endif

#define REX_COMPACT_ENTRY(x, y) \\
  (*(const int32_t*)(x + REX_IMAGE_BASE + REX_IMAGE_SIZE + u64(u32(y) - REX_CODE_BASE)))

#define REX_LOOKUP_FUNC(x, y)                                                                   \\
  (REX_COMPACT_ENTRY(x, y) ? (PPCFunc*)((intptr_t)&PPCDispatchAnchor + REX_COMPACT_ENTRY(x, y)) \\
                           : (PPCFunc*)nullptr)

#define REX_CALL_INDIRECT_FUNC(x)                                                          \\
  do {                                                                                     \\
    REX_PROFILE_INDIRECT_DISPATCH();                                                       \\
    uint32_t rex_indirect_target_ = (uint32_t)(x);                                         \\
    int32_t rex_indirect_entry_;                                                           \\
    if ((uint32_t)(rex_indirect_target_ - REX_CODE_BASE) <                                 \\
        REX_CODE_SIZE + REX_THUNK_RESERVE_SIZE) [[likely]] {                               \\
      rex_indirect_entry_ = REX_COMPACT_ENTRY(base, rex_indirect_target_);                 \\
    } else {                                                                               \\
      rex_indirect_entry_ = 0;                                                             \\
    }                                                                                      \\
    PPCFunc* rex_indirect_func_ =                                                          \\
        (PPCFunc*)((intptr_t)&PPCDispatchAnchor + rex_indirect_entry_);                    \\
    if (!rex_indirect_entry_) [[unlikely]] {                                               \\
      ctx.last_indirect_target = rex_indirect_target_;                                     \\
      rex_indirect_func_ = rex::runtime::ResolveIndirectFunction(rex_indirect_target_);    \\
    }                                                                                      \\
    rex_indirect_func_(ctx, base);                                                         \\
  } while (0)
'''

anchor = '''
#include <rex/system/xmemory.h>

__attribute__((noinline)) void PPCDispatchAnchor(PPCContext&, uint8_t*) {}
[[maybe_unused]] static const bool kPPCCompactDispatchDeclared = (rex::memory::DeclareCompactFunctionTable(
    uint32_t(REX_CODE_BASE), reinterpret_cast<const void*>(&PPCDispatchAnchor)), true);
'''

ht = h.read_text(encoding='utf-8').replace('\r\n', '\n')
if ht.count(old_macros) != 1:
    sys.exit('init.h: stock macro block not found exactly once')
open(h, 'w', encoding='utf-8', newline='\n').write(ht.replace(old_macros, new_macros))

ct = c.read_text(encoding='utf-8').replace('\r\n', '\n')
inc = '#include "simpsons_init.h"\n'
if ct.count(inc) != 1:
    sys.exit('init.cpp: include line not found exactly once')
open(c, 'w', encoding='utf-8', newline='\n').write(ct.replace(inc, inc + anchor, 1))
print('compact transform applied')
