// The compute shader that turns a depth surface's texels into the EDRAM words a colour surface over the same EDRAM
// reads (SyncDepthIntoColour): depth (24-bit unorm, or float24 for D24FS8) << 8 | stencil, as ResolveDepth composes
// them on the CPU. Its input is a copy of the depth aspect (4 bytes a texel: the host's D24 in the low 24 bits, or a
// float) and of the stencil aspect (a byte a texel), all in one storage buffer. Built as SPIR-V with the vendored
// glslang builder like the depth copy. In GLSL terms:
//
//   layout(local_size_x = 64) in;
//   layout(set = 0, binding = 0) buffer Data { uint data[]; };
//   layout(push_constant) uniform Region { uint count, mode, depth, stencil, words; };  // offsets in words
//   void main() {
//     uint i = gl_GlobalInvocationID.x;
//     if (i < count) {
//       uint raw = data[depth + i], d;
//       if (mode == 0) d = raw & 0xFFFFFF;                                  // D24 unorm as it is
//       else if (mode == 1) d = lround(clamp(uintBitsToFloat(raw), 0, 1) * 16777215);  // to unorm24 (DepthWord)
//       else if (mode == 2) d = FloatTo20e4(raw);                            // a float to float24 (textures.cpp)
//       else d = FloatTo20e4(floatBitsToUint(float(raw & 0xFFFFFF) / 16777215));  // D24 unorm to float24
//       uint s = (data[stencil + (i >> 2)] >> ((i & 3) * 8)) & 0xFF;
//       data[words + i] = d << 8 | s;
//     }
//   }
//
// Modes 4-7 go the other way (SyncColourIntoDepth): a colour surface's EDRAM words (data[words + i]) into depth for
// the host's depth aspect (data[depth + i]) and the stencil bytes, 4 to a word (written by every fourth invocation):
//   4: the depth's 24 bits as the host's D24 unorm; 5: unorm24 to a float; 6: float24 to a float (D24FS8 on a float
//   host); 7: float24 to the host's D24 unorm.
//
// Modes 8 and 9 are for colour (SyncFormatsIntoColour): k_2_10_10_10_FLOAT's host texels, four halves (two words at
// data[depth + 2i]), to its EDRAM words (data[words + i]: three 7e3 components, R in the low bits, and a 2-bit
// alpha), as the console's render backend packs them (8); and the words back to the halves, exactly (9).
#include <cstdint>
#include <vector>

#include "SPIRV/GLSL.std.450.h"
#include "SPIRV/SpvBuilder.h"

namespace any360::gfx::vk {

std::vector<uint32_t> BuildDepthWordShader() {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);
  const spv::Id glsl = b.import("GLSL.std.450");

  const spv::Id t_bool = b.makeBoolType();
  const spv::Id t_uint = b.makeUintType(32), t_int = b.makeIntType(32), t_float = b.makeFloatType(32);
  const spv::Id t_uvec3 = b.makeVectorType(t_uint, 3);

  // Interface.
  const spv::Id global_id = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_uvec3, "gl_GlobalInvocationID");
  b.addDecoration(global_id, spv::DecorationBuiltIn, spv::BuiltInGlobalInvocationId);
  const spv::Id t_array = b.makeRuntimeArray(t_uint);
  b.addDecoration(t_array, spv::DecorationArrayStride, 4);
  const spv::Id t_data = b.makeStructType({t_array}, "Data");
  b.addMemberDecoration(t_data, 0, spv::DecorationOffset, 0);
  b.addDecoration(t_data, spv::DecorationBufferBlock);
  const spv::Id data = b.createVariable(spv::NoPrecision, spv::StorageClassUniform, t_data, "data");
  b.addDecoration(data, spv::DecorationDescriptorSet, 0);
  b.addDecoration(data, spv::DecorationBinding, 0);
  const spv::Id t_region = b.makeStructType({t_uint, t_uint, t_uint, t_uint, t_uint}, "Region");
  for (unsigned i = 0; i < 5; ++i) b.addMemberDecoration(t_region, i, spv::DecorationOffset, int(4 * i));
  b.addDecoration(t_region, spv::DecorationBlock);
  const spv::Id region = b.createVariable(spv::NoPrecision, spv::StorageClassPushConstant, t_region, "region");

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelGLCompute, main, "main");
  entry->addIdOperand(global_id);
  b.addExecutionMode(main, spv::ExecutionModeLocalSize, 64, 1, 1);

  const spv::Id int0 = b.makeIntConstant(0);
  auto member = [&](int index) {
    return b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, region, {b.makeIntConstant(index)}),
                        spv::NoPrecision);
  };
  auto u = [&](uint32_t value) { return b.makeUintConstant(value); };
  auto op = [&](spv::Op o, spv::Id x, spv::Id y) { return b.createBinOp(o, t_uint, x, y); };
  auto select = [&](spv::Id condition, spv::Id x, spv::Id y) { return b.createTriOp(spv::OpSelect, t_uint, condition, x, y); };
  auto load = [&](spv::Id index) {
    return b.createLoad(b.createAccessChain(spv::StorageClassUniform, data, {int0, index}), spv::NoPrecision);
  };

  const spv::Id i = b.createCompositeExtract(b.createLoad(global_id, spv::NoPrecision), t_uint, 0);
  spv::Builder::If if_inside(b.createBinOp(spv::OpULessThan, t_bool, i, member(0)), spv::SelectionControlMaskNone, b);
  spv::Builder::If if_depth(b.createBinOp(spv::OpULessThan, t_bool, member(1), u(8)), spv::SelectionControlMaskNone, b);
  spv::Builder::If if_forward(b.createBinOp(spv::OpULessThan, t_bool, member(1), u(4)), spv::SelectionControlMaskNone, b);
  {
    const spv::Id mode = member(1);
    const spv::Id raw = load(op(spv::OpIAdd, member(2), i));
    // Mode 0: the host's D24 unorm, in the low 24 bits.
    const spv::Id unorm24 = op(spv::OpBitwiseAnd, raw, u(0xFFFFFF));
    // Mode 1: a float, to 24-bit unorm rounded to nearest.
    const spv::Id value = b.createUnaryOp(spv::OpBitcast, t_float, raw);
    const spv::Id clamped = b.createBuiltinCall(t_float, glsl, GLSLstd450FClamp,
                                                {value, b.makeFloatConstant(0.0f), b.makeFloatConstant(1.0f)});
    // Scaled in float (not fused with the add: the product rounded as the CPU rounds it), then rounded half away from
    // zero as the write-back's lround is (DepthWord): 0.5 added only from 0.5 to 2^23, where the add is exact (below,
    // 0.5 - 2^-25 plus 0.5 rounds up to 1 in float; from 2^23 the value is already whole, and adding 0.5 rounded a
    // tie to even: 0.75 gave 0xC00000 where memory holds 0xBFFFFF).
    const spv::Id scaled = b.createBinOp(spv::OpFMul, t_float, clamped, b.makeFloatConstant(16777215.0f));
    b.addDecoration(scaled, spv::DecorationNoContraction);
    const spv::Id half_up = b.createBinOp(spv::OpLogicalAnd, t_bool,
                                          b.createBinOp(spv::OpFOrdGreaterThanEqual, t_bool, scaled, b.makeFloatConstant(0.5f)),
                                          b.createBinOp(spv::OpFOrdLessThan, t_bool, scaled, b.makeFloatConstant(8388608.0f)));
    const spv::Id unorm_rounded = b.createBinOp(
        spv::OpFAdd, t_float, scaled,
        b.createTriOp(spv::OpSelect, t_float, half_up, b.makeFloatConstant(0.5f), b.makeFloatConstant(0.0f)));
    b.addDecoration(unorm_rounded, spv::DecorationNoContraction);
    const spv::Id from_float =
        b.createBuiltinCall(t_uint, glsl, GLSLstd450UMin, {b.createUnaryOp(spv::OpConvertFToU, t_uint, unorm_rounded), u(0xFFFFFF)});
    // Mode 2: a float, to float24 (FloatTo20e4: 4 exponent bits, bias 15, 20 mantissa bits, to nearest even); mode 3:
    // the host's D24 unorm as a float first (a D24FS8 surface on a D24 host).
    const spv::Id unorm_as_float = b.createBinOp(spv::OpFDiv, t_float, b.createUnaryOp(spv::OpConvertUToF, t_float, unorm24),
                                                 b.makeFloatConstant(16777215.0f));
    const spv::Id bits = select(b.createBinOp(spv::OpIEqual, t_bool, mode, u(3)),
                                b.createUnaryOp(spv::OpBitcast, t_uint, unorm_as_float), raw);
    const spv::Id f = b.createBuiltinCall(t_uint, glsl, GLSLstd450UMin, {bits, u(0x3FFFFFF8u)});
    const spv::Id shift = b.createBuiltinCall(t_uint, glsl, GLSLstd450UMin,
                                              {op(spv::OpISub, u(113), op(spv::OpShiftRightLogical, f, u(23))), u(24)});
    const spv::Id denormal = op(spv::OpShiftRightLogical, op(spv::OpBitwiseOr, u(0x800000), op(spv::OpBitwiseAnd, f, u(0x7FFFFF))), shift);
    const spv::Id normal = op(spv::OpIAdd, f, u(0xC8000000u));
    const spv::Id biased = select(b.createBinOp(spv::OpULessThan, t_bool, f, u(0x38800000u)), denormal, normal);
    const spv::Id rounded = op(spv::OpIAdd, biased, op(spv::OpIAdd, u(3), op(spv::OpBitwiseAnd, op(spv::OpShiftRightLogical, biased, u(3)), u(1))));
    const spv::Id positive = b.createBinOp(
        spv::OpLogicalAnd, t_bool, b.createBinOp(spv::OpSGreaterThan, t_bool, b.createUnaryOp(spv::OpBitcast, t_int, bits), b.makeIntConstant(0)),
        b.createBinOp(spv::OpULessThanEqual, t_bool, bits, u(0x7F800000u)));
    const spv::Id float24 = select(positive, op(spv::OpBitwiseAnd, op(spv::OpShiftRightLogical, rounded, u(3)), u(0xFFFFFF)), u(0));
    const spv::Id depth = select(b.createBinOp(spv::OpIEqual, t_bool, mode, u(0)), unorm24,
                                 select(b.createBinOp(spv::OpIEqual, t_bool, mode, u(1)), from_float, float24));
    // The stencil byte of texel i, 4 to a word.
    const spv::Id stencil_word = load(op(spv::OpIAdd, member(3), op(spv::OpShiftRightLogical, i, u(2))));
    const spv::Id stencil = op(spv::OpBitwiseAnd,
                               op(spv::OpShiftRightLogical, stencil_word, op(spv::OpShiftLeftLogical, op(spv::OpBitwiseAnd, i, u(3)), u(3))),
                               u(0xFF));
    const spv::Id word = op(spv::OpBitwiseOr, op(spv::OpShiftLeftLogical, depth, u(8)), stencil);
    b.createStore(word, b.createAccessChain(spv::StorageClassUniform, data, {int0, op(spv::OpIAdd, member(4), i)}));
  }
  if_forward.makeBeginElse();
  {
    const spv::Id mode = member(1);
    const spv::Id word = load(op(spv::OpIAdd, member(4), i));
    const spv::Id d24 = op(spv::OpShiftRightLogical, word, u(8));
    // float24 (4 exponent bits, bias 15, 20 mantissa bits) as a float: normal values rebiased, denormals scaled.
    const spv::Id exponent = op(spv::OpShiftRightLogical, d24, u(20));
    const spv::Id f24_normal = op(spv::OpIAdd, op(spv::OpShiftLeftLogical, d24, u(3)), u(0x38000000u));
    const spv::Id f24_denormal = b.createUnaryOp(
        spv::OpBitcast, t_uint,
        b.createBinOp(spv::OpFMul, t_float, b.createUnaryOp(spv::OpConvertUToF, t_float, op(spv::OpBitwiseAnd, d24, u(0xFFFFF))),
                      b.makeFloatConstant(5.820766091346741e-11f)));  // 2^-34
    const spv::Id f24 = select(b.createBinOp(spv::OpIEqual, t_bool, exponent, u(0)), f24_denormal, f24_normal);
    const spv::Id unorm_as_float =
        b.createBinOp(spv::OpFDiv, t_float, b.createUnaryOp(spv::OpConvertUToF, t_float, d24), b.makeFloatConstant(16777215.0f));
    const spv::Id f24_scaled = b.createBinOp(spv::OpFAdd, t_float,
                                             b.createBinOp(spv::OpFMul, t_float, b.createUnaryOp(spv::OpBitcast, t_float, f24),
                                                           b.makeFloatConstant(16777215.0f)),
                                             b.makeFloatConstant(0.5f));
    const spv::Id f24_unorm =
        b.createBuiltinCall(t_uint, glsl, GLSLstd450UMin, {b.createUnaryOp(spv::OpConvertFToU, t_uint, f24_scaled), u(0xFFFFFF)});
    const spv::Id out = select(b.createBinOp(spv::OpIEqual, t_bool, mode, u(4)), d24,
                               select(b.createBinOp(spv::OpIEqual, t_bool, mode, u(5)),
                                      b.createUnaryOp(spv::OpBitcast, t_uint, unorm_as_float),
                                      select(b.createBinOp(spv::OpIEqual, t_bool, mode, u(6)), f24, f24_unorm)));
    b.createStore(out, b.createAccessChain(spv::StorageClassUniform, data, {int0, op(spv::OpIAdd, member(2), i)}));
    // Every fourth texel's invocation: the stencil bytes of texels i to i + 3 (those past the count zero).
    spv::Builder::If if_fourth(b.createBinOp(spv::OpIEqual, t_bool, op(spv::OpBitwiseAnd, i, u(3)), u(0)),
                               spv::SelectionControlMaskNone, b);
    {
      spv::Id stencils = op(spv::OpBitwiseAnd, word, u(0xFF));
      for (uint32_t k = 1; k < 4; ++k) {
        const spv::Id index = op(spv::OpIAdd, i, u(k));
        const spv::Id inside = b.createBinOp(spv::OpULessThan, t_bool, index, member(0));
        // The index clamped into the words so the load stays inside the buffer.
        const spv::Id safe = select(inside, index, i);
        const spv::Id other = op(spv::OpBitwiseAnd, load(op(spv::OpIAdd, member(4), safe)), u(0xFF));
        stencils = op(spv::OpBitwiseOr, stencils, op(spv::OpShiftLeftLogical, select(inside, other, u(0)), u(8 * k)));
      }
      b.createStore(stencils, b.createAccessChain(spv::StorageClassUniform, data,
                                                  {int0, op(spv::OpIAdd, member(3), op(spv::OpShiftRightLogical, i, u(2)))}));
    }
    if_fourth.makeEndIf();
  }
  if_forward.makeEndIf();
  if_depth.makeBeginElse();
  {
    const spv::Id t_vec2 = b.makeVectorType(t_float, 2);
    const spv::Id mode = member(1);
    const spv::Id half0 = op(spv::OpIAdd, member(2), op(spv::OpShiftLeftLogical, i, u(1)));
    const spv::Id half1 = op(spv::OpIAdd, half0, u(1));
    const spv::Id word_index = op(spv::OpIAdd, member(4), i);
    spv::Builder::If if_pack(b.createBinOp(spv::OpIEqual, t_bool, mode, u(8)), spv::SelectionControlMaskNone, b);
    {
      // A float to 7e3 (xenos::Float32To7e3): negative, zero and NaN to 0, clamped to 31.875, to nearest even.
      auto to_7e3 = [&](spv::Id value) {
        const spv::Id bits = b.createUnaryOp(spv::OpBitcast, t_uint, value);
        const spv::Id positive = b.createBinOp(
            spv::OpLogicalAnd, t_bool,
            b.createBinOp(spv::OpSGreaterThan, t_bool, b.createUnaryOp(spv::OpBitcast, t_int, bits), b.makeIntConstant(0)),
            b.createBinOp(spv::OpULessThanEqual, t_bool, bits, u(0x7F800000u)));
        const spv::Id f = b.createBuiltinCall(t_uint, glsl, GLSLstd450UMin, {bits, u(0x41FF7FFFu)});
        // Below 2^-2: a denormal 7e3 (the shift's operand wraps for normal values, whose result is not used).
        const spv::Id shift = b.createBuiltinCall(t_uint, glsl, GLSLstd450UMin,
                                                  {op(spv::OpISub, u(125), op(spv::OpShiftRightLogical, f, u(23))), u(24)});
        const spv::Id denormal =
            op(spv::OpShiftRightLogical, op(spv::OpBitwiseOr, u(0x800000), op(spv::OpBitwiseAnd, f, u(0x7FFFFF))), shift);
        const spv::Id normal = op(spv::OpIAdd, f, u(0xC2000000u));  // the exponent bias from 127 to 3
        const spv::Id biased = select(b.createBinOp(spv::OpULessThan, t_bool, f, u(0x3E800000u)), denormal, normal);
        const spv::Id rounded =
            op(spv::OpIAdd, biased, op(spv::OpIAdd, u(0x7FFF), op(spv::OpBitwiseAnd, op(spv::OpShiftRightLogical, biased, u(16)), u(1))));
        return select(positive, op(spv::OpBitwiseAnd, op(spv::OpShiftRightLogical, rounded, u(16)), u(0x3FF)), u(0));
      };
      const spv::Id rg = b.createBuiltinCall(t_vec2, glsl, GLSLstd450UnpackHalf2x16, {load(half0)});
      const spv::Id ba = b.createBuiltinCall(t_vec2, glsl, GLSLstd450UnpackHalf2x16, {load(half1)});
      const spv::Id alpha = b.createBuiltinCall(
          t_float, glsl, GLSLstd450FClamp,
          {b.createCompositeExtract(ba, t_float, 1), b.makeFloatConstant(0.0f), b.makeFloatConstant(1.0f)});
      // The 2-bit alpha as unorm, to nearest (NaN clamps to 0).
      const spv::Id alpha2 = b.createUnaryOp(
          spv::OpConvertFToU, t_uint,
          b.createBinOp(spv::OpFAdd, t_float, b.createBinOp(spv::OpFMul, t_float, alpha, b.makeFloatConstant(3.0f)),
                        b.makeFloatConstant(0.5f)));
      spv::Id word = to_7e3(b.createCompositeExtract(rg, t_float, 0));
      word = op(spv::OpBitwiseOr, word, op(spv::OpShiftLeftLogical, to_7e3(b.createCompositeExtract(rg, t_float, 1)), u(10)));
      word = op(spv::OpBitwiseOr, word, op(spv::OpShiftLeftLogical, to_7e3(b.createCompositeExtract(ba, t_float, 0)), u(20)));
      word = op(spv::OpBitwiseOr, word, op(spv::OpShiftLeftLogical, alpha2, u(30)));
      b.createStore(word, b.createAccessChain(spv::StorageClassUniform, data, {int0, word_index}));
    }
    if_pack.makeBeginElse();
    {
      // 7e3 to a float (Float7e3ToFloat): normal values rebiased, denormals scaled; all exact in a half.
      const spv::Id word = load(word_index);
      auto from_7e3 = [&](uint32_t shift) {
        const spv::Id code = op(spv::OpBitwiseAnd, op(spv::OpShiftRightLogical, word, u(shift)), u(0x3FF));
        const spv::Id mantissa = op(spv::OpBitwiseAnd, code, u(0x7F)), exponent = op(spv::OpShiftRightLogical, code, u(7));
        const spv::Id normal = b.createUnaryOp(
            spv::OpBitcast, t_float,
            op(spv::OpBitwiseOr, op(spv::OpShiftLeftLogical, op(spv::OpIAdd, exponent, u(124)), u(23)),
               op(spv::OpShiftLeftLogical, mantissa, u(16))));
        const spv::Id denormal = b.createBinOp(spv::OpFMul, t_float, b.createUnaryOp(spv::OpConvertUToF, t_float, mantissa),
                                               b.makeFloatConstant(1.0f / 512.0f));
        return b.createTriOp(spv::OpSelect, t_float, b.createBinOp(spv::OpIEqual, t_bool, exponent, u(0)), denormal, normal);
      };
      const spv::Id alpha = b.createBinOp(spv::OpFDiv, t_float,
                                          b.createUnaryOp(spv::OpConvertUToF, t_float, op(spv::OpShiftRightLogical, word, u(30))),
                                          b.makeFloatConstant(3.0f));
      const spv::Id rg = b.createCompositeConstruct(t_vec2, {from_7e3(0), from_7e3(10)});
      const spv::Id ba = b.createCompositeConstruct(t_vec2, {from_7e3(20), alpha});
      b.createStore(b.createBuiltinCall(t_uint, glsl, GLSLstd450PackHalf2x16, {rg}),
                    b.createAccessChain(spv::StorageClassUniform, data, {int0, half0}));
      b.createStore(b.createBuiltinCall(t_uint, glsl, GLSLstd450PackHalf2x16, {ba}),
                    b.createAccessChain(spv::StorageClassUniform, data, {int0, half1}));
    }
    if_pack.makeEndIf();
  }
  if_depth.makeEndIf();
  if_inside.makeEndIf();
  b.makeReturn(true);
  b.leaveFunction();

  std::vector<unsigned int> words;
  b.dump(words);
  return std::vector<uint32_t>(words.begin(), words.end());
}

}  // namespace any360::gfx::vk
