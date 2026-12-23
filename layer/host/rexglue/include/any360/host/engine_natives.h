// The native replacements of a studio's engine functions (layer/engines/<engine>/), bound into a title the way the
// library functions are (xdk_natives.h): `sub_<address>` runs the native, the function's own code when the native
// declines a call. The modes follow the same settings: any360_xdk_natives off runs every function's own code,
// any360_xdk_skip names the ones left to it, any360_xdk_verify runs both sides on every call and compares the bytes
// written and the registers the callers read. Calls and declines are counted for the frame report (TakeReport).
//
//   #include "any360/host/engine_natives.h"
//   constexpr any360::host::rexglue::engines::LionheadHuffmanBuild kHuffman{
//       {0x83491BCC, 0x834BEA44, 0x83491F10, 0x83491E10, 0x83491F70, 0x834BE188, 0x83316898, 0x833162E0},
//       {0x82B8E744, 0x82B8E94C, 0x82B8E988, 0x82B8EAE0}, 308, 0x3D8};
//   ANY360_ENGINE_BIND_LIONHEAD_HUFFMAN_DXT1(82B8C1C8, kHuffman)
//   ANY360_ENGINE_BIND_LIONHEAD_HUFFMAN_ALPHA(82B8D010, kHuffman)
//   constexpr any360::engines::lionhead::NoiseShapingBuild kNoiseShaping{
//       0x82000DE0, 0x82000CB0, 0x82000CA8, 0x82000D30, 0x82000D28, 0x8200DD98, 0x82000C0C};
//   ANY360_ENGINE_BIND_LIONHEAD_NOISE_SHAPE_BLOCK(82C60180, kNoiseShaping)
//   constexpr any360::engines::lionhead::DynamicsBuild kDynamics{0x8200DE18, 0x82000C0C, 0x82000CB0};
//   ANY360_ENGINE_BIND_LIONHEAD_ENVELOPE(82C613D0, kDynamics)
//   ANY360_ENGINE_BIND_LIONHEAD_CLAMP(82C5F2D8)
#pragma once

#include <cstdint>
#include <string>

#include "any360/engines/lionhead/dynamics.h"
#include "any360/engines/lionhead/huffman_image.h"
#include "any360/engines/lionhead/noise_shaping.h"
#include "rexglue.h"

namespace any360::host::rexglue::engines {

enum class Function : uint32_t {
  kLionheadHuffmanDxt1Image, kLionheadHuffmanAlphaImage, kLionheadNoiseShapeBlock, kLionheadEnvelope, kLionheadClamp,
  kCount
};

// Lionhead's Huffman block image decoders as a title builds them: its globals, and its one caller's return addresses
// with what that caller reads after the call. After a call in its loop's first pass (r20 0), with a format of 1 to 3
// (the caller's r1 + format_offset) and a second entry (r19 + 12) whose type less one is in r5_types, the caller
// switches on r5 as the decoder left it: such a call is left to the decoder's own code. A call from any other return
// address is left to it too.
struct LionheadHuffmanBuild {
  any360::engines::lionhead::HuffmanImageBuild image;
  uint32_t returns[4];
  uint32_t format_offset;
  uint32_t r5_types;  // bit t: entry type t + 1
};

void LionheadHuffmanDxt1Image(PPCContext& ctx, uint8_t* base, GuestFunction original, const LionheadHuffmanBuild& build);
void LionheadHuffmanAlphaImage(PPCContext& ctx, uint8_t* base, GuestFunction original, const LionheadHuffmanBuild& build);

// Lionhead's dither and noise-shaping block (lhaudio): the native leaves every register and byte as the function's
// own code does (volatile registers included), so verify compares them all.
void LionheadNoiseShapeBlock(PPCContext& ctx, uint8_t* base, GuestFunction original,
                             const any360::engines::lionhead::NoiseShapingBuild& build);

// lhaudio's dynamics processor's envelope follower and clamp: as the noise-shaping block, every register and byte as
// the function's own code leaves them.
void LionheadEnvelope(PPCContext& ctx, uint8_t* base, GuestFunction original,
                      const any360::engines::lionhead::DynamicsBuild& build);
void LionheadClamp(PPCContext& ctx, uint8_t* base, GuestFunction original);

// Reads the settings (the first call does it) and the guest memory's views; again for a test that changes them.
void Resolve(uint8_t* base);

// Whether the caller would read the r5 the decoder leaves (see LionheadHuffmanBuild).
bool LionheadHuffmanCallerReadsR5(const any360::xdk::Memory& m, const PPCContext& ctx, const LionheadHuffmanBuild& build);

// Calls, calls left to the functions' own code (the caller reading r5 or unknown, the native declining) and calls
// verified and different (verify), by function, since the last call; empty when there were none.
std::string TakeReport();

// The counts so far, for the tests.
struct Counts {
  uint64_t calls, declined, verified, different;
};
Counts GetCounts(Function f);

}  // namespace any360::host::rexglue::engines

#define ANY360_ENGINE_BIND_LIONHEAD_HUFFMAN_DXT1(address, build)                                           \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                         \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                               \
    ::any360::host::rexglue::engines::LionheadHuffmanDxt1Image(ctx, base, &__imp__sub_##address, build);   \
  }
#define ANY360_ENGINE_BIND_LIONHEAD_HUFFMAN_ALPHA(address, build)                                          \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                         \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                               \
    ::any360::host::rexglue::engines::LionheadHuffmanAlphaImage(ctx, base, &__imp__sub_##address, build);  \
  }
#define ANY360_ENGINE_BIND_LIONHEAD_NOISE_SHAPE_BLOCK(address, build)                                     \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                         \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                               \
    ::any360::host::rexglue::engines::LionheadNoiseShapeBlock(ctx, base, &__imp__sub_##address, build);    \
  }
#define ANY360_ENGINE_BIND_LIONHEAD_ENVELOPE(address, build)                                               \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                         \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                               \
    ::any360::host::rexglue::engines::LionheadEnvelope(ctx, base, &__imp__sub_##address, build);           \
  }
#define ANY360_ENGINE_BIND_LIONHEAD_CLAMP(address)                                                         \
  extern "C" void __imp__sub_##address(PPCContext& __restrict ctx, uint8_t* base);                         \
  extern "C" void sub_##address(PPCContext& __restrict ctx, uint8_t* base) {                               \
    ::any360::host::rexglue::engines::LionheadClamp(ctx, base, &__imp__sub_##address);                     \
  }
