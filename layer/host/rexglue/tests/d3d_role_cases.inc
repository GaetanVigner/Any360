// The cases of d3d_call_rows.inc's ROLE_ROW lines. Included in host_d3d_limit_bench.cpp's unnamed namespace after
// d3d_call_cases.inc, before their models: every function the title's code calls that reaches further into its runtime is a
// stand-in named by its part (tools/d3d_reference_models.py ROLES), and the native calls the same ones through
// draw::g_runtime. Both sides' notes hold the part, r1 and the registers that part reads.
enum class Role : uint32_t {
  kNone, kPendingSegment, kAllocate, kSegmentSubmit, kSegmentClose, kBlockOnFence, kMakeRoom, kRingSpace, kGpu, kWrong
};
#define ANY360_ROLE_OF(callee, part) \
  if (address == callee) return Role::part;
constexpr Role RoleOf(uint32_t address) {
  ANY360_D3D_ROLE_CALLEES(ANY360_ROLE_OF)
  return Role::kWrong;
}
#undef ANY360_ROLE_OF
#ifdef ANY360_D3D_ROLE_DEVICE_SLOT
constexpr uint32_t kRoleDeviceSlot = ANY360_D3D_ROLE_DEVICE_SLOT;
#else
constexpr uint32_t kRoleDeviceSlot = 0;
#endif
#ifdef ANY360_D3D_ROLE_KICK_SWITCH
constexpr uint32_t kRoleKickSwitch = ANY360_D3D_ROLE_KICK_SWITCH;
#else
constexpr uint32_t kRoleKickSwitch = 0;
#endif
// The title's kick leaves out the wait on a fence of 0, which returns at once.
#ifdef ANY360_D3D_ROLE_KICK_SKIPS_FENCE_0
constexpr bool kKickSkipsFence0 = true;
#else
constexpr bool kKickSkipsFence0 = false;
#endif

// What the stand-ins give back and where they write, set with a call's inputs from the title's own layout (the checks
// change hx::g_d3d_layout under the native).
struct RolePlan {
  uint32_t device, cursor_at, counter_at, pending_at;
  uint32_t pending_address, pending_dwords, allocated, close_cursor, room;
  uint32_t ring, ring_wrap, ring_write_at, position;
  uint32_t ring_words[3];
};
RolePlan g_plan{};
// The paths of the row's function the last inputs take (bits of the case's kPaths).
uint32_t g_paths = 0;
bool g_ring_space_asked = false;
bool g_segments_stay = false;  // the fence's stand-in leaves pending_segments as it is
std::atomic<bool> g_fence_waited = false;

uint32_t Word(uint32_t a) {
  const uint8_t* p = Host(a);
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void Note(Role role, uint32_t r1, uint32_t r3, uint32_t r4 = 0, uint32_t r5 = 0, uint32_t r6 = 0, uint32_t r7 = 0,
          uint32_t r8 = 0) {
  if (g_noting) g_notes.push_back({r1, r3, r4, r5, r6, r7, r8, uint32_t(role)});
}

template <class Context>
void RoleStandIn(Context& ctx, Role role) {
  const uint32_t r1 = ctx.r1.u32, r3 = ctx.r3.u32, r4 = ctx.r4.u32, r5 = ctx.r5.u32;
  uint64_t result = 0xBAD0BAD0BAD0BAD0ull;
  switch (role) {
    case Role::kPendingSegment:
      Note(role, r1, r3, r4, r5);
      Put(r4, g_plan.pending_address), Put(r5, g_plan.pending_dwords);
      break;
    case Role::kAllocate:
      Note(role, r1, r3, r4, r5);
      result = g_plan.allocated;
      break;
    case Role::kSegmentSubmit:
      Note(role, r1, r3, r4, r5, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32);
      break;
    case Role::kSegmentClose:
      Note(role, r1, r3);
      Put(g_plan.cursor_at, g_plan.close_cursor), Put(g_plan.counter_at, Word(g_plan.counter_at) + 2);
      break;
    case Role::kBlockOnFence:
      if (r4 == 0 && kKickSkipsFence0) break;
      Note(role, r1, r3, r4, r5);
      if (r4 && !g_segments_stay) Put(g_plan.pending_at, 0);
      g_fence_waited = true;
      break;
    case Role::kMakeRoom:
      Note(role, r1, r3);
      Put(g_plan.cursor_at, g_plan.room);
      result = g_plan.room;
      break;
    case Role::kRingSpace:
      g_ring_space_asked = r3 == g_plan.device && r4 == g_plan.position && r5 == 3;
      break;
    default: Note(Role::kWrong, r1, r3); break;
  }
  if (g_noting) std::memset(Host(r1 - 256), 0xBD, 256);
  for (auto* r : {&ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10, &ctx.r11, &ctx.r12})
    r->u64 = 0xBAD0BAD0BAD0BAD0ull;
  ctx.r3.u64 = result;
}
template <Role kRole>
void NativeRole(PPCContext& ctx, uint8_t*) { RoleStandIn(ctx, kRole); }

// The title's store to CP_RB_WPTR: what the command processor then reads in the ring, noted as the buffer the native
// hands over (GpuStandIn), and the ring and its write index as they were, which the native leaves alone.
void RingKick(uint32_t address, uint32_t value) {
  constexpr uint32_t kWritePointer = 0x7FC80000u + 4 * 0x1C5;
  if (!g_noting) return;
  const uint32_t at = g_plan.position, wrap = g_plan.ring_wrap;
  const uint32_t words[3] = {Word(g_plan.ring + 4 * at), Word(g_plan.ring + 4 * ((at + 1) & wrap)),
                             Word(g_plan.ring + 4 * ((at + 2) & wrap))};
  const bool right = address == kWritePointer && value == ((at + 3) & wrap) && Word(g_plan.ring_write_at) == value &&
                     words[0] == 0xC0013F00u && g_ring_space_asked;
  g_ring_space_asked = false;
  Note(right ? Role::kGpu : Role::kWrong, 0, at, words[1], words[2]);
  for (uint32_t i = 0; i < 3; ++i) Put(g_plan.ring + 4 * ((at + i) & wrap), g_plan.ring_words[i]);
  Put(g_plan.ring_write_at, at);
}
struct GpuStandIn : any360::sys::GpuBackend {
  void InitializeRingBuffer(any360::sys::Guest, uint32_t, uint32_t) override {}
  void EnableReadPointerWriteBack(any360::sys::Guest, uint32_t, uint32_t) override {}
  bool SubmitIndirect(uint32_t position, uint32_t address, uint32_t dwords) override {
    Note(Role::kGpu, 0, position, address, dwords);
    return true;
  }
};
GpuStandIn g_gpu;

void SetRoles() {
  draw::Runtime& rt = draw::g_runtime;
  rt.pending_segment = &NativeRole<Role::kPendingSegment>;
  rt.allocate = &NativeRole<Role::kAllocate>;
  rt.segment_submit = &NativeRole<Role::kSegmentSubmit>;
  rt.segment_close = &NativeRole<Role::kSegmentClose>;
  rt.block_on_fence = &NativeRole<Role::kBlockOnFence>;
  rt.make_room = &NativeRole<Role::kMakeRoom>;
  rt.device_slot = kRoleDeviceSlot;
  rt.kick_wait_switch = kRoleKickSwitch;
  any360::sys::Graphics().SetBackend(&g_gpu);
}

struct RoleDefaults {
  static constexpr bool kKeepsR3 = false, kMustCall = false;
  static constexpr hx::D3dStateWrites kWrites = nullptr;
  static constexpr const char* kBut = nullptr;
  // kMoved, in each case: the field the control run gives the native 8 bytes off.
  // The layout's words the native asks for: a title that lacks one does not run the row.
  static d3d::CaseLayout Layout(d3d::CallSetup& s) { return d3d::LayoutOf(s); }
  template <class... Words>
  static void Needs(const Words&... words) {
    (void)(uint32_t(0) + ... + uint32_t(words));
  }
  // The device's command buffer in the scratch, room left before command_end or not; the stand-ins' answers.
  static bool Commands(d3d::CallSetup& s, bool full) {
    std::mt19937_64& rng = *s.rng;
    const auto l = Layout(s);
    const uint32_t cursor = s.scratch + 0x8000 + 4 * uint32_t(rng() % 0x1000);
    const uint32_t over = rng() % 2 ? 4 : 4 * (1 + uint32_t(rng() % 64)), left = rng() % 2 ? 0 : 4 * uint32_t(rng() % 1024);
    Put(s.device + l.command_cursor, cursor);
    Put(s.device + l.command_end, full ? cursor - over : cursor + left);
    Put(s.device + l.command_limit, s.scratch + 0x30000);
    g_plan = {};
    g_plan.device = s.device;
    g_plan.cursor_at = s.device + l.command_cursor;
    g_plan.room = s.scratch + 0x18000 + 4 * uint32_t(rng() % 0x1000);
    g_plan.close_cursor = s.scratch + 0x14000 + 4 * uint32_t(rng() % 0x1000);
    g_paths = 0;
    return full;
  }
  static void RingLayout(d3d::CallSetup& s) {
    const auto l = Layout(s);
    Needs(l.command_cursor, l.command_end, l.query_flags, l.tiling_flags, l.gpu_done_frame, l.segment_counter,
          l.segment_start, l.segment_word, l.segment_saved, l.tiled_recording, l.pending_segments, l.segment_chain,
          l.ring_write, l.capture_interface, l.ring_callback, l.segment_top, l.direct_scratch_mask, l.no_segment_mask,
          l.top_round_mask, l.segment_tag_mask, l.recording_mask);
    g_plan.counter_at = s.device + l.segment_counter;
    g_plan.pending_at = s.device + l.pending_segments;
  }
  static uint32_t Counter(std::mt19937_64& rng) {
    static constexpr uint32_t kCounters[] = {1u, 3u, 4u, 0x7FFFFFFFu, 0x80000001u, 0xFFFFFFFFu};
    return rng() % 4 ? uint32_t(rng()) | 1u : kCounters[rng() % 6];
  }
};

// D3D_RingMakeSpace.
struct Kick : RoleDefaults {
  static constexpr uint32_t D3dLayout::* kMoved = &D3dLayout::segment_chain;
  static constexpr bool kKeepsR3 = true, kMustCall = true;
  static constexpr const char* kPaths[] = {
      "tiled recording",     "command buffer recorded", "nothing pending", "no block for the pending segment",
      "segment submitted",   "wait switch off",         "waited before",   "waits on the fence before the last",
      "the fence is 0"};
  static void Hook(PPCContext& ctx, uint8_t* base) { draw::KickOrOriginal(ctx, base, &Declined); }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const auto l = Layout(s);
    Commands(s, rng() % 2);
    RingLayout(s);
    const bool tiled = rng() % 4 == 0, recorded = rng() % 4 == 0, pending = rng() % 4 != 0, block = rng() % 4 != 0;
    const bool on = rng() % 4 != 0, waited = rng() % 4 == 0, first = rng() % 8 == 0;
    Put(s.device + l.tiled_recording, tiled ? uint32_t(rng()) | 1u : 0);
    uint8_t& tiling = *Host(s.device + l.tiling_flags);
    tiling = uint8_t(recorded ? tiling | l.recording_mask : tiling & ~l.recording_mask);
    uint8_t& query = *Host(s.device + l.query_flags);
    query = uint8_t(waited ? query | l.direct_scratch_mask : query & ~l.direct_scratch_mask);
    Put(s.device + l.segment_counter, first ? 0 : Counter(rng));
    if (kRoleKickSwitch) Put(kRoleKickSwitch, on ? rng() % 2 ? 1 : uint32_t(rng()) | 1u : 0);
    g_plan.pending_address = uint32_t(rng());
    g_plan.pending_dwords = pending ? rng() % 8 ? 1 + uint32_t(rng() % 500) : uint32_t(rng()) | 1u : 0;
    g_plan.allocated = block ? s.scratch + 0x1C000 + 4 * uint32_t(rng() % 0x1000) : 0;
    const bool submits = !tiled && !recorded, waits = !recorded && on && !waited;
    g_paths = uint32_t(tiled) << 0 | uint32_t(recorded) << 1 | uint32_t(submits && !pending) << 2 |
              uint32_t(submits && pending && !block) << 3 | uint32_t(submits && pending && block) << 4 |
              uint32_t(!recorded && !on) << 5 | uint32_t(!recorded && on && waited) << 6 |
              uint32_t(waits && !first) << 7 | uint32_t(waits && first) << 8;
    ctx.r3.u64 = s.device;
  }
};

// D3D_BlockUntilIdle. The spin on pending_segments ends at once: the fence's stand-in clears it, as the runtime's
// interrupt would. CheckUntilIdle leaves the word set for a while.
struct UntilIdle : RoleDefaults {
  static constexpr uint32_t D3dLayout::* kMoved = &D3dLayout::command_end;
  static constexpr bool kMustCall = true;
  static constexpr const char* kPaths[] = {"room made", "room left", "segments pending", "none pending"};
  static void Hook(PPCContext& ctx, uint8_t* base) { draw::BlockUntilIdleOrOriginal(ctx, base, &Declined); }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const auto l = Layout(s);
    const bool full = Commands(s, rng() % 2), pending = rng() % 2;
    RingLayout(s);
    Put(s.device + l.segment_counter, Counter(rng));
    Put(s.device + l.pending_segments, pending ? 1 + uint32_t(rng() % 8) : 0);
    g_paths = uint32_t(full) << 0 | uint32_t(!full) << 1 | uint32_t(pending) << 2 | uint32_t(!pending) << 3;
    ctx.r3.u64 = s.device;
  }
};

// D3DResource_LockCpu.
struct LockCpu : RoleDefaults {
  static constexpr uint32_t D3dLayout::* kMoved = &D3dLayout::pending_range;
  static constexpr bool kKeepsR3 = true, kMustCall = true;
  static constexpr const char* kPaths[] = {
      "no fence",      "the read fence", "the write fence",   "the parent's fence", "no flush asked",
      "another thread: the range merged", "the device's thread, room left", "the device's thread, room made",
      "the lines of the base", "the lines of the mips", "no lines kept", "a cached resource, no lines", "the GPU's view"};
  static void Hook(PPCContext& ctx, uint8_t* base) { draw::ResourceLockOrOriginal(ctx, base, &Declined); }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const auto l = Layout(s);
    const bool full = Commands(s, rng() % 2);
    Needs(l.device_bytes, l.command_cursor, l.command_end, l.command_limit, l.owner_thread, l.pending_range);
    g_plan.pending_at = s.scratch;
    if (kRoleDeviceSlot) Put(kRoleDeviceSlot, s.scratch + 16), Put(s.scratch + 16, s.device);
    const uint32_t resource = s.scratch + 0x1000, holder = s.scratch + 0x2000;
    const bool child = rng() % 3 == 0, linked = rng() % 4 != 0, own = rng() % 2;
    const uint32_t word = uint32_t(rng());
    Put(resource, child ? (word & ~0x4000000Fu) | 0x40000004u : word);
    Put(resource + 24, linked ? holder : 0);
    if (!child && rng() % 2) Put(resource + 24, rng() % 3 ? 0xFFFF0000u : uint32_t(rng()));
    Put(resource + 20, rng() % 3 ? 0xFFFF0000u : uint32_t(rng()));
    for (uint32_t at : {resource + 8, resource + 12, holder + 8, holder + 12}) Put(at, rng() % 3 ? uint32_t(rng()) | 1u : 0);
    if (!child && (Word(resource) & 0x4000000Fu) == 0x40000004u) Put(resource, Word(resource) ^ 0x40000000u);
    Put(s.device + l.owner_thread, own ? kThreadNumber : rng() % 2 ? 0 : uint32_t(rng()));
    Put(s.device + l.pending_range, rng() % 3 ? uint32_t(rng()) & 0x1FFFFFFFu : 0);
    Put(s.device + l.pending_range + 4, rng() % 3 ? uint32_t(rng()) & 0x1FFFFFFFu : 0xFFFFFFFFu);
    static constexpr uint32_t kViews[] = {0x40000000u, 0xA0000000u, 0xC0000000u, 0xE0000000u, 0x00000000u};
    const uint32_t head = kViews[rng() % 5] + 0x1000u * uint32_t(rng() % 0x1000), tail = head + 0x100000u;
    const bool has_tail = rng() % 2, tail_base = rng() % 2;
    const uint32_t flags = rng() % 2 ? uint32_t(rng()) & 0x1013u : rng() % 2 ? 0 : 1u << (rng() % 13);
    ctx.r3.u64 = resource, ctx.r4.u64 = uint32_t(rng()), ctx.r5.u64 = has_tail ? 1 + rng() % 3 : 0;
    ctx.r6.u64 = head, ctx.r7.u64 = tail_base ? tail : 0;
    ctx.r8.u64 = (has_tail && tail_base ? tail : head) + (rng() % 4 ? uint32_t(rng() % 0x8000) : 0);
    if (rng() % 4 == 0) ctx.r8.u64 |= rng() << 32;
    ctx.r9.u64 = rng() % 8 ? uint32_t(rng() % 0x10000) : 0;
    ctx.r10.u64 = flags;
    Put(s.stack + 84, uint32_t(rng()));
    const uint32_t held = child && linked ? holder : resource;
    const bool write = flags & 0x1010, fence = Word(held + (write ? 12 : 8)) != 0, flush = !(flags & 0x12);
    const bool keeps = (flags & 0x10) || (Word(resource) & 0x00200000u);
    g_paths = uint32_t(!fence) << 0 | uint32_t(fence && !write) << 1 | uint32_t(fence && write) << 2 |
              uint32_t(fence && held == holder) << 3 | uint32_t(!flush) << 4 | uint32_t(flush && !own) << 5 |
              uint32_t(flush && own && !full) << 6 | uint32_t(flush && own && full) << 7 |
              uint32_t(keeps && !(flags & 1) && !(has_tail && tail_base)) << 8 |
              uint32_t(keeps && !(flags & 1) && has_tail && tail_base) << 9 | uint32_t(keeps && (flags & 1)) << 10 |
              uint32_t(!keeps) << 11 | uint32_t((flags & 0x10) != 0) << 12;
  }
};

// D3DVertexBuffer_Lock: the resource lock, the title's too, on the whole buffer.
struct VertexLock : RoleDefaults {
  static constexpr uint32_t D3dLayout::* kMoved = &D3dLayout::pending_range;
  static constexpr bool kKeepsR3 = true, kMustCall = true;
  static constexpr const char* kPaths[] = {
      "no fence", "the read fence", "the write fence", "no flush asked", "another thread: the range merged",
      "the device's thread, room left", "the device's thread, room made", "the lines", "no lines", "the GPU's view"};
  static void Hook(PPCContext& ctx, uint8_t* base) { draw::VertexBufferLockOrOriginal(ctx, base, &Declined); }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) {
    LockCpu::Setup(s, ctx);
    std::mt19937_64& rng = *s.rng;
    const auto l = Layout(s);
    const uint32_t buffer = ctx.r3.u32, flags = ctx.r10.u32;
    Put(buffer, (Word(buffer) & ~0xFu) | 1u);
    Put(buffer + 24, ctx.r8.u32 | uint32_t(rng() % 4)), Put(buffer + 28, uint32_t(rng()) & 0xFC01FFFFu);
    ctx.r4.u64 = rng(), ctx.r5.u64 = rng(), ctx.r6.u64 = (rng() << 32) | flags;
    ctx.r7.u64 = rng(), ctx.r8.u64 = rng(), ctx.r9.u64 = rng(), ctx.r10.u64 = rng();
    const bool own = Word(s.device + l.owner_thread) == kThreadNumber;
    const bool full = Word(s.device + l.command_cursor) > Word(s.device + l.command_end);
    const bool write = flags & 0x1010, fence = Word(buffer + (write ? 12 : 8)) != 0, flush = !(flags & 0x12);
    const bool lines = ((flags & 0x10) || (Word(buffer) & 0x00200000u)) && !(flags & 1);
    g_paths = uint32_t(!fence) << 0 | uint32_t(fence && !write) << 1 | uint32_t(fence && write) << 2 |
              uint32_t(!flush) << 3 | uint32_t(flush && !own) << 4 | uint32_t(flush && own && !full) << 5 |
              uint32_t(flush && own && full) << 6 | uint32_t(lines) << 7 | uint32_t(!lines) << 8 |
              uint32_t((flags & 0x10) != 0) << 9;
  }
};

// The window scissor's packets, PM4. Where they do not fit the title makes room and the native declines.
struct ScissorPackets : RoleDefaults {
  static constexpr uint32_t D3dLayout::* kMoved = &D3dLayout::tile_offsets;
  static constexpr const char* kPaths[] = {"not tiled", "no tile", "tiles", "15 tiles", "the whole rect too"};
  static void Hook(PPCContext& ctx, uint8_t* base) { draw::WindowScissorPacketsOrOriginal(ctx, base, &Declined); }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const auto l = Layout(s);
    Commands(s, false);
    Needs(l.command_cursor, l.command_end, l.surfaces, l.tiled_surfaces, l.tiling_flags, l.tiling_options, l.tile_count,
          l.tile_rects, l.tile_offsets, l.tile_bins, l.tiled_mask, l.tiled_match_mask, l.tiling_options_mask,
          l.tiling_whole_mask);
    const auto coordinate = [&] {
      return rng() % 8 == 0 ? uint32_t(rng()) : rng() % 4 == 0 ? uint32_t(int32_t(rng() % 512) - 256) : uint32_t(rng() % 2048);
    };
    ctx.r3.u64 = s.device, ctx.r4.u64 = coordinate(), ctx.r5.u64 = coordinate(), ctx.r6.u64 = coordinate(), ctx.r7.u64 = coordinate();
    for (uint32_t k = 0; k < 5; ++k) {
      const uint32_t bound = rng() % 4 ? s.scratch + 64 * k : 0;
      Put(s.device + l.surfaces + 4 * k, bound);
      Put(s.device + l.tiled_surfaces + 4 * k, rng() % 32 ? bound : uint32_t(rng()));
    }
    const uint32_t count = rng() % 16 == 0 ? 16 + uint32_t(rng() % 4) : rng() % 8 == 0 ? 15 : uint32_t(rng() % 6);
    Put(s.device + l.tile_count, count);
    for (uint32_t k = 0; k < std::min(count, 15u); ++k)
      for (uint32_t i = 0; i < 4; ++i) Put(s.device + l.tile_rects + 16 * k + 4 * i, coordinate());
    for (uint32_t k = 0; k < 2 * std::min(count, 15u); ++k) Put(s.device + l.tile_offsets + 4 * k, coordinate());
    Host(s.device + l.tiling_flags)[0] = uint8_t(rng());
    Host(s.device + l.tiling_options)[0] = uint8_t(rng());
    const uint32_t left = rng() % 8 ? 0x1000 : 4 * uint32_t(rng() % 80) - 8;
    Put(s.device + l.command_end, Word(s.device + l.command_cursor) + left);
    if (s.missing.Any()) return;
    const uint8_t* d = Host(s.device);
    const bool tiled = any360::xdk::detail::SurfacesTiled(d, l.Layout());
    const uint32_t tiles = Word(s.device + l.tile_count);
    const bool whole = (d[l.tiling_options] & l.tiling_options_mask) && (d[l.tiling_flags] & l.tiling_whole_mask);
    g_paths = uint32_t(!tiled) << 0 | uint32_t(tiled && tiles == 0) << 1 | uint32_t(tiled && tiles) << 2 |
              uint32_t(tiled && tiles == 15) << 3 | uint32_t(tiled && whole) << 4;
  }
};

// D3D_AddCallsToPrimaryBuffer with one segment and nothing recording or watching the ring: the one form the native takes.
struct RingSubmit : RoleDefaults {
  static constexpr uint32_t D3dLayout::* kMoved = &D3dLayout::ring_write;
  static constexpr bool kMustCall = true;
  static constexpr const char* kBut = "but for the ring";
  static constexpr const char* kPaths[] = {"in the ring's middle", "the ring's end inside the packet", "at the ring's start"};
  static void Hook(PPCContext& ctx, uint8_t* base) { draw::RingSubmitOrOriginal(ctx, base, &Declined); }
  static void Setup(d3d::CallSetup& s, PPCContext& ctx) {
    std::mt19937_64& rng = *s.rng;
    const auto l = Layout(s);
    Commands(s, false);
    RingLayout(s);
    Needs(l.ring_base, l.ring_wrap);
    g_plan.ring = s.scratch + 0x4000, g_plan.ring_wrap = 0x3FF;
    g_plan.ring_write_at = s.device + l.ring_write;
    const uint32_t kind = uint32_t(rng() % 4);
    g_plan.position = kind == 0 ? 0x3FD + uint32_t(rng() % 3) : kind == 1 ? 0 : uint32_t(rng() % 0x3FD);
    for (uint32_t i = 0; i < 3; ++i) g_plan.ring_words[i] = Word(g_plan.ring + 4 * ((g_plan.position + i) & 0x3FF));
    g_ring_space_asked = false;
    Put(s.device + l.ring_base, g_plan.ring), Put(s.device + l.ring_wrap, g_plan.ring_wrap);
    Put(g_plan.ring_write_at, g_plan.position);
    uint8_t& query = *Host(s.device + l.query_flags);
    query = uint8_t(rng() % 16 ? query & ~l.direct_scratch_mask : query | l.direct_scratch_mask);
    Put(s.device + l.capture_interface, rng() % 16 ? 0 : s.scratch);
    Put(s.device + l.ring_callback, rng() % 16 ? 0 : uint32_t(rng()) | 1u);
    const uint32_t segment = s.scratch + 0x3000 + 4 * uint32_t(rng() % 64);
    const uint32_t dwords = rng() % 4 ? uint32_t(rng() % 0x4000) : uint32_t(rng()) & 0x00FFFFFFu;
    Put(segment, dwords | l.segment_tag_mask), Put(segment + 4, uint32_t(rng()));
    ctx.r3.u64 = s.device, ctx.r4.u64 = segment, ctx.r5.u64 = 1;
    g_paths = uint32_t(g_plan.position && g_plan.position < 0x3FE) << 0 | uint32_t(g_plan.position >= 0x3FE) << 1 |
              uint32_t(!g_plan.position) << 2;
  }
};
