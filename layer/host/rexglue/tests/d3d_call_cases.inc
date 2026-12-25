// The cases of d3d_call_rows.inc: the handler a title binds, its inputs, and the stand-in for what the title's code
// calls. Included in host_d3d_limit_bench.cpp's unnamed namespace, before the models.
namespace draw = any360::host::rexglue::d3d_draw;

// A call into a stand-in: the registers its callee reads. Both sides' lists must be equal.
struct CallNote {
  uint32_t r1, r3, r4, r5, r6;
  uint32_t r7 = 0, r8 = 0, role = 0;  // a row with roles' (d3d_role_cases.inc)
  bool operator==(const CallNote&) const = default;
};
std::vector<CallNote> g_notes;
bool g_noting = false;
enum class StandIn { kRoom, kDestroy, kBegin };
StandIn g_stand_in = StandIn::kRoom;
// The thread check's: the times each of its resources was destroyed.
constexpr uint32_t kSharedResources = 1024, kSharedBytes = 32;
std::atomic<uint32_t> g_destroyed[kSharedResources];
bool g_in_threads = false;

// What a title's function calls, or the native through the runtime's pointers: the call noted; a destroyed resource
// marked in memory; the volatile registers left as garbage; r3 a place in the scratch, or BeginVertices' block (the
// scratch's first word).
template <class Context>
void CallStandIn(Context& ctx) {
  const uint32_t r3 = ctx.r3.u32;
  if (g_in_threads) {
    g_destroyed[(r3 - 0x40100000u) / kSharedBytes % kSharedResources].fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const bool begin = g_stand_in == StandIn::kBegin;
  if (g_noting)
    g_notes.push_back({ctx.r1.u32, r3, begin ? ctx.r4.u32 : 0, begin ? ctx.r5.u32 : 0, begin ? ctx.r6.u32 : 0});
  if (g_stand_in == StandIn::kDestroy) Put(r3 + 8, 0xDE570000u + uint32_t(g_notes.size()));
  for (auto* r : {&ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10, &ctx.r11, &ctx.r12})
    r->u64 = 0xBAD0BAD0BAD0BAD0ull;
  const uint8_t* block = Host(0x40100000u);
  ctx.r3.u64 = begin ? uint32_t(block[0]) << 24 | uint32_t(block[1]) << 16 | uint32_t(block[2]) << 8 | block[3]
                     : 0x40138000u;
}
void NativeCall(PPCContext& ctx, uint8_t*) { CallStandIn(ctx); }

void Declined(PPCContext&, uint8_t*);
struct CaseDefaults {
  static constexpr bool kKeepsR3 = true, kMustCall = false;
  static constexpr StandIn kStandIn = StandIn::kRoom;
  static constexpr hx::D3dStateWrites kWrites = nullptr;
  static constexpr void (*kNormalize)(d3d::CallSetup&, PPCContext&) = nullptr;
};

// A chain of resources, each holding the next or not: counts of 0, 1, a few and 0xFFFFFFFF, chains past the depth the
// native walks, a parent of 0 and, now and then, no resource at all (0).
template <bool kRelease>
struct RefCounts : CaseDefaults {
  static constexpr StandIn kStandIn = StandIn::kDestroy;
  static constexpr bool kMustCall = kRelease;
  static void Hook(PPCContext& ctx, uint8_t* base) {
    if constexpr (kRelease) draw::ResourceReleaseOrOriginal(ctx, base, &Declined);
    else draw::ResourceAddRefOrOriginal(ctx, base, &Declined);
  }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    static constexpr uint32_t kCounts[] = {0u, 1u, 1u, 1u, 2u, 3u, 0x80000000u, 0xFFFFFFFFu};
    const uint32_t length = rng() % 16 ? 1 + uint32_t(rng() % 4) : 10;
    uint32_t chain[10];
    for (uint32_t i = 0; i < length; ++i) chain[i] = s.scratch + 0x1000 * (i + 1) + 32 * uint32_t(rng() % 64);
    for (uint32_t i = 0; i < length; ++i) {
      const bool parent = i + 1 < length && (length == 10 || rng() % 4), none = !parent && rng() % 16 == 0;
      const uint32_t type = parent || none || rng() % 2 ? 4 : uint32_t(rng() % 16);
      Put(chain[i], (uint32_t(rng()) & ~0x4000000Fu) | type | (parent || none ? 0x40000000u : 0));
      Put(chain[i] + 4, kCounts[rng() % 8]);
      Put(chain[i] + 24, parent ? chain[i + 1] : none ? 0 : uint32_t(rng()));
    }
    ctx.r3.u64 = rng() % 32 ? chain[0] : 0;
  }
};

// The lock count's every value, the locked lines none or a range, cached and uncached.
struct Unlock : CaseDefaults {
  static constexpr bool kKeepsR3 = false;
  static constexpr hx::D3dStateWrites kWrites = &xs::VertexBufferUnlock::Writes;
  static void Hook(PPCContext& ctx, uint8_t* base) { hx::D3dState<xs::VertexBufferUnlock>(ctx, base, &Declined); }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) { cs::VertexBufferUnlocks::Setup(s, ctx); }
};

// The resource unlock: as the buffer's, its base and its mips' in registers, each with its lines or none.
struct ResourceUnlock : CaseDefaults {
  static constexpr bool kKeepsR3 = false;
  static void Hook(PPCContext& ctx, uint8_t* base) { draw::ResourceUnlockOrOriginal(ctx, base, &Declined); }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) {
    cs::VertexBufferUnlocks::Setup(s, ctx);
    std::mt19937_64& rng = *s.rng;
    const uint32_t resource = ctx.r3.u32, first = uint32_t(rng() % 32);
    Put(resource + 24, rng() % 4 ? first << 16 | (first + 1 + uint32_t(rng() % 32)) : 0xFFFF0000u);
    ctx.r4.u64 = s.scratch + 0x4000;
    ctx.r5.u64 = rng() % 2 ? s.scratch + 0x8000 : 0;
  }
};

struct FlushRange : CaseDefaults {
  static constexpr hx::D3dStateWrites kWrites = &xs::FlushCpuRange::Writes;
  static void Hook(PPCContext& ctx, uint8_t* base) { hx::D3dState<xs::FlushCpuRange>(ctx, base, &Declined); }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) { cs::FlushRange::Setup(s, ctx); }
};

// The self-test's shaders and releases, the release list full now and then (the title opens its next block).
template <bool kVertex>
struct SetShader : CaseDefaults {
  static constexpr bool kKeepsR3 = false;
  static constexpr hx::D3dStateWrites kWrites = &xs::SetShader<kVertex>::Writes;
  static void Hook(PPCContext& ctx, uint8_t* base) { hx::D3dState<xs::SetShader<kVertex>>(ctx, base, &Declined); }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) {
    cs::Shader<kVertex>::Setup(s, ctx);
    const D3dLayout& l = hx::g_d3d_layout;
    if ((*s.rng)() % 8 == 0) Put(s.device + l.release_end, s.scratch + 0x28000);
  }
};

// The self-test's masks and cursors, the command buffer's room short now and then: the title then makes room or uploads
// through its slow path.
template <bool kWait>
struct Group : CaseDefaults {
  static constexpr bool kKeepsR3 = false;
  static void Hook(PPCContext& ctx, uint8_t* base) {
    if constexpr (kWait) draw::FlushWaitGroupOrOriginal(ctx, base, &Declined);
    else draw::FlushFetchConstantsOrOriginal(ctx, base, &Declined);
  }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) {
    cs::GroupHelper<false, kWait>::Setup(s, ctx);
    std::mt19937_64& rng = *s.rng;
    const D3dLayout& l = hx::g_d3d_layout;
    const uint32_t cursor = cs::Get32(s, s.device + l.command_cursor);
    if (rng() % 4 == 0) Put(s.device + l.command_limit, cursor + 4 * uint32_t(rng() % 512));
    if (rng() % 8 == 0) Put(s.device + l.command_end, cursor + 4 * uint32_t(rng() % 4) - 8);
  }
};
template <bool kWait>
struct GroupRecords : Group<kWait> {
  static constexpr void (*kNormalize)(d3d::CallSetup&, PPCContext&) = &cs::GroupHelper<true, kWait>::Normalize;
  static void Hook(PPCContext& ctx, uint8_t* base) {
    if (!(kWait ? draw::FlushWaitGroup(ctx, hx::g_memory, true) : draw::FlushFetchConstants(ctx, hx::g_memory, true)))
      Declined(ctx, base);
  }
};

// BeginVertices gives a block or none; what follows it: the vertices copied there, the cursor moved.
struct DrawUp : CaseDefaults {
  static constexpr bool kKeepsR3 = false, kMustCall = true;
  static constexpr StandIn kStandIn = StandIn::kBegin;
  static void Hook(PPCContext& ctx, uint8_t* base) { hx::D3dState<xs::DrawVerticesUp>(ctx, base, &Declined); }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    Put(s.scratch, rng() % 6 ? s.scratch + 0x20000 + 4 * uint32_t(rng() % 256) : 0);
    ctx.r3.u64 = s.device;
    ctx.r4.u64 = rng() % 14;
    ctx.r5.u64 = rng() % 5 ? rng() % 200 : 0;
    ctx.r6.u64 = s.scratch + 0x8000 + uint32_t(rng() % 256) * (rng() % 4 ? 4 : 1);
    ctx.r7.u64 = 4 * (rng() % 24);
  }
};

// The self-test's inputs, with room for every call: neither side calls what makes room.
struct RingAlloc : CaseDefaults {
  static constexpr hx::D3dStateWrites kWrites = &xs::Reserve::Writes;
  static void Hook(PPCContext& ctx, uint8_t* base) { hx::D3dState<xs::Reserve>(ctx, base, &Declined); }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) { cs::ReserveInputs::Setup(s, ctx); }
};
struct ShaderConstantF4 : CaseDefaults {
  static constexpr hx::D3dStateWrites kWrites = &xs::GpuBeginShaderConstantF4::Writes;
  static void Hook(PPCContext& ctx, uint8_t* base) { hx::D3dState<xs::GpuBeginShaderConstantF4>(ctx, base, &Declined); }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) { cs::ShaderConstantF4Inputs::Setup(s, ctx); }
};
