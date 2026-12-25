// The compute shader that resolves a k_16_16_16_16 colour target into a k_16_16_16_16 texture on the GPU, as the CPU
// path does texel by texel (VulkanRenderer::Copy, `fixed16`): the target is held at a 32nd of its -32...32 range
// (R16G16B16A16_SNORM); a destination texel is the average of its pixel's samples (summed as 16-bit integers, rounded
// half away from zero), times 32 and 2^bias, clamped to 0...1, written as 16-bit unorm (rounded half away from zero).
// Every product is NoContraction, in the CPU path's order, so the words are the same. Built as SPIR-V with the
// vendored glslang builder like the depth copy. In GLSL terms:
//
//   layout(local_size_x = 8, local_size_y = 8) in;
//   layout(set = 0, binding = 0) uniform texture2D source;           // the target, its samples as texels
//   layout(set = 0, binding = 1, rgba16) writeonly uniform image2D dest;
//   layout(push_constant) uniform Region {
//     ivec2 source; ivec2 dest; uvec2 size;  // host pixels: the first guest pixel's, the destination's, the extent
//     ivec2 pixel;                          // host pixels a guest pixel (samples x scale)
//     int scale; int samples; float bias;   // host pixels a sample, samples averaged, 2^bias
//   };
//   void main() {
//     uvec2 p = gl_GlobalInvocationID.xy;
//     if (p.x < size.x && p.y < size.y) {
//       ivec2 at = source + ivec2(p / uint(scale)) * pixel + ivec2(p % uint(scale));
//       ivec4 sum = ivec4(0);
//       for (int k = 0; k < samples; ++k)   // sample k: column k >> 1, row k & 1
//         sum += ivec4(floor(texelFetch(source, at + ivec2(k >> 1, k & 1) * scale, 0) * 32767.0 + 0.5));
//       vec4 average = vec4(sum) / float(samples);
//       vec4 word = sign(average) * floor(abs(average) + 0.5);
//       vec4 value = clamp(word * (32.0 / 32767.0) * bias, 0.0, 1.0);
//       imageStore(dest, dest + ivec2(p), floor(value * 65535.0 + 0.5) / 65535.0);
//     }
//   }
//
// `half_float`: the same pass for a half-float target into a half-float texture (dest rgba16f): a texel is the sum
// of its pixel's samples times 2^bias / samples, in one pass (a blit then a scaling pass over the destination before).
//
//   vec4 sum = vec4(0);
//   for (int k = 0; k < samples; ++k) sum += texelFetch(source, at + ivec2(k >> 1, k & 1) * scale, 0);
//   imageStore(dest, dest + ivec2(p), sum * (bias / float(samples)));
//
// A k_16_16_16_16 target into a k_16_16_16_16_FLOAT or k_8_8_8_8 texture, as the reference's resolve converts it:
// each sample's word times 32/32767, no lower than -1, the samples summed then times 2^bias / samples; written as
// half floats (dest rgba16f), or clamped to 0...1 and rounded to 8 bits (dest rgba8), red and blue swapped when the
// destination asks for it.
//
//   for (int k = 0; k < samples; ++k)
//     sum += max(floor(texelFetch(source, at + ivec2(k >> 1, k & 1) * scale, 0) * 32767.0 + 0.5) * (32.0 / 32767.0), -1.0);
//   vec4 value = sum * (bias / float(samples));
//   imageStore(dest, dest + ivec2(p), value);                                          // to half floats
//   imageStore(dest, dest + ivec2(p), floor(clamp(value, 0.0, 1.0) * 255.0 + 0.5) / 255.0);  // to 8 bits (.zyxw swapped)
//
// A half-float target into a k_8_8_8_8 texture, as the CPU path converts it: the pixel's samples summed, times
// 2^bias / samples, clamped to 0...1 and rounded to 8 bits as above (.zyxw swapped). Into a k_2_10_10_10 texture
// (dest rgb10_a2, red in the low bits): the same with vec4(1023.0, 1023.0, 1023.0, 3.0) in place of 255.0, the swap
// before the rounding.
//
// A k_8_8_8_8 target into a k_1_5_5_5 texture, as the CPU path converts it (resolve_cpu.cpp, the unorm conversion):
// each selected sample's bytes times 1/255 summed in order, times 2^bias / samples (pushed as the CPU computes it),
// clamped to 0...1, red and blue swapped when the destination asks for it, each component times 31 (alpha 1) rounded
// half up; written as the A1R5G5B5 word a k_1_5_5_5 texture's image holds (dest r16ui). One host texel of each guest
// texel is read, the first of its `scale` x `scale`, and every host texel of the guest texel takes its value.
//
//   layout(set = 0, binding = 1, r16ui) writeonly uniform uimage2D dest;
//   ivec2 at = source + ivec2(p / uint(scale)) * pixel;
//   vec4 sum = vec4(0);
//   for (int k = 0; k < samples; ++k) {
//     int s = first + k;                   // the push constants' last member (offset 44)
//     sum += floor(texelFetch(source, at + ivec2(s >> 1, s & 1) * scale, 0) * 255.0 + 0.5) * (1.0 / 255.0);
//   }
//   vec4 value = clamp(sum * bias, 0.0, 1.0);   // `bias` holds 2^bias / samples here; .zyxw when swapped
//   uvec4 q = uvec4(floor(value * vec4(31.0, 31.0, 31.0, 1.0) + 0.5));
//   imageStore(dest, dest + ivec2(p), uvec4(q.z | q.y << 5 | q.x << 10 | q.w << 15));
#include <cstdint>
#include <vector>

#include "SPIRV/GLSL.std.450.h"
#include "SPIRV/SpvBuilder.h"

namespace any360::gfx::vk {

std::vector<uint32_t> BuildFixed16ResolveShader(uint32_t mode) {
  // Fixed16Mode (renderer.h): 0 k_16_16_16_16 to 16-bit unorm, 1 half floats, 2 k_16_16_16_16 to half floats,
  // 3 k_16_16_16_16 to 8-bit unorm, 4 the same with red and blue swapped, 5 k_8_8_8_8 to k_1_5_5_5, 6 the same with
  // red and blue swapped, 7 half floats to 8-bit unorm, 8 the same with red and blue swapped,
  // 9 half floats to 10:10:10:2 unorm, 10 the same with red and blue swapped.
  const bool to_1555 = mode == 5 || mode == 6;
  const bool half_float = mode == 1 || mode >= 7, fixed_float = mode >= 2 && mode <= 4, to_half = mode == 1 || mode == 2;
  const bool to_8 = mode == 3 || mode == 4 || mode == 7 || mode == 8;
  const bool to_10 = mode == 9 || mode == 10;
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);
  b.addCapability(spv::CapabilityStorageImageExtendedFormats);  // rgba16
  const spv::Id glsl = b.import("GLSL.std.450");

  const spv::Id t_bool = b.makeBoolType();
  const spv::Id t_uint = b.makeUintType(32), t_int = b.makeIntType(32), t_float = b.makeFloatType(32);
  const spv::Id t_uvec2 = b.makeVectorType(t_uint, 2), t_ivec2 = b.makeVectorType(t_int, 2);
  const spv::Id t_uvec3 = b.makeVectorType(t_uint, 3), t_vec4 = b.makeVectorType(t_float, 4);
  const spv::Id t_ivec4 = b.makeVectorType(t_int, 4);

  // Interface.
  const spv::Id global_id = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_uvec3, "gl_GlobalInvocationID");
  b.addDecoration(global_id, spv::DecorationBuiltIn, spv::BuiltInGlobalInvocationId);
  const spv::Id t_source = b.makeImageType(t_float, spv::Dim2D, false, false, false, 1, spv::ImageFormatUnknown);
  const spv::Id source = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_source, "source");
  b.addDecoration(source, spv::DecorationDescriptorSet, 0);
  b.addDecoration(source, spv::DecorationBinding, 0);
  const spv::Id t_uvec4 = b.makeVectorType(t_uint, 4);
  const spv::Id t_dest = to_1555 ? b.makeImageType(t_uint, spv::Dim2D, false, false, false, 2, spv::ImageFormatR16ui)
                                 : b.makeImageType(t_float, spv::Dim2D, false, false, false, 2,
                                                   to_half ? spv::ImageFormatRgba16f
                                                   : to_8  ? spv::ImageFormatRgba8
                                                   : to_10 ? spv::ImageFormatRgb10A2
                                                           : spv::ImageFormatRgba16);
  const spv::Id dest = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_dest, "dest");
  b.addDecoration(dest, spv::DecorationDescriptorSet, 0);
  b.addDecoration(dest, spv::DecorationBinding, 1);
  b.addDecoration(dest, spv::DecorationNonReadable);
  const spv::Id t_region = b.makeStructType({t_ivec2, t_ivec2, t_uvec2, t_ivec2, t_int, t_int, t_float, t_int}, "Region");
  const int offsets[8] = {0, 8, 16, 24, 32, 36, 40, 44};
  for (unsigned i = 0; i < 8; ++i) b.addMemberDecoration(t_region, i, spv::DecorationOffset, offsets[i]);
  b.addDecoration(t_region, spv::DecorationBlock);
  const spv::Id region = b.createVariable(spv::NoPrecision, spv::StorageClassPushConstant, t_region, "region");

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelGLCompute, main, "main");
  entry->addIdOperand(global_id);
  b.addExecutionMode(main, spv::ExecutionModeLocalSize, 8, 8, 1);

  auto member = [&](int index) {
    return b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, region, {b.makeIntConstant(index)}), spv::NoPrecision);
  };
  // Products and sums kept as written (no fused multiply-add the CPU path does not do).
  auto exact = [&](spv::Op op, spv::Id type, spv::Id a, spv::Id c) {
    const spv::Id r = b.createBinOp(op, type, a, c);
    b.addDecoration(r, spv::DecorationNoContraction);
    return r;
  };
  auto splat = [&](float v) {
    const spv::Id c = b.makeFloatConstant(v);
    return b.makeCompositeConstant(t_vec4, {c, c, c, c});
  };
  auto call = [&](int op, std::vector<spv::Id> args) { return b.createBuiltinCall(t_vec4, glsl, op, args); };

  const spv::Id sum = b.createVariable(spv::NoPrecision, spv::StorageClassFunction, t_ivec4, "sum");
  const spv::Id sum_f = b.createVariable(spv::NoPrecision, spv::StorageClassFunction, t_vec4, "sum_f");
  const spv::Id gid = b.createLoad(global_id, spv::NoPrecision);
  const spv::Id p = b.createOp(spv::OpVectorShuffle, t_uvec2, std::vector<spv::IdImmediate>{{true, gid}, {true, gid}, {false, 0}, {false, 1}});
  const spv::Id size = member(2);
  const spv::Id inside = b.createBinOp(
      spv::OpLogicalAnd, t_bool,
      b.createBinOp(spv::OpULessThan, t_bool, b.createCompositeExtract(p, t_uint, 0), b.createCompositeExtract(size, t_uint, 0)),
      b.createBinOp(spv::OpULessThan, t_bool, b.createCompositeExtract(p, t_uint, 1), b.createCompositeExtract(size, t_uint, 1)));
  spv::Builder::If if_inside(inside, spv::SelectionControlMaskNone, b);
  {
    const spv::Id scale = member(4), samples = member(5);
    const spv::Id scale_u = b.createUnaryOp(spv::OpBitcast, t_uint, scale);
    const spv::Id scale_uvec = b.createCompositeConstruct(t_uvec2, {scale_u, scale_u});
    const spv::Id pixel = b.createUnaryOp(spv::OpBitcast, t_ivec2, b.createBinOp(spv::OpUDiv, t_uvec2, p, scale_uvec));
    const spv::Id within = b.createUnaryOp(spv::OpBitcast, t_ivec2, b.createBinOp(spv::OpUMod, t_uvec2, p, scale_uvec));
    const spv::Id first_pixel = b.createBinOp(spv::OpIAdd, t_ivec2, member(0), b.createBinOp(spv::OpIMul, t_ivec2, pixel, member(3)));
    const spv::Id at = to_1555 ? first_pixel : b.createBinOp(spv::OpIAdd, t_ivec2, first_pixel, within);
    const spv::Id zero = b.makeIntConstant(0);
    b.createStore(b.makeCompositeConstant(t_ivec4, {zero, zero, zero, zero}), sum);
    b.createStore(splat(0.0f), sum_f);
    for (int k = 0; k < 4; ++k) {  // at most four samples a pixel
      spv::Builder::If if_sample(b.createBinOp(spv::OpSLessThan, t_bool, b.makeIntConstant(k), samples),
                                 spv::SelectionControlMaskNone, b);
      const spv::Id sample = to_1555 ? b.createBinOp(spv::OpIAdd, t_int, member(7), b.makeIntConstant(k)) : b.makeIntConstant(k);
      const spv::Id offset = b.createCompositeConstruct(
          t_ivec2, {b.createBinOp(spv::OpIMul, t_int, b.createBinOp(spv::OpShiftRightArithmetic, t_int, sample, b.makeIntConstant(1)), scale),
                    b.createBinOp(spv::OpIMul, t_int, b.createBinOp(spv::OpBitwiseAnd, t_int, sample, b.makeIntConstant(1)), scale)});
      const spv::Id texel = b.createOp(
          spv::OpImageFetch, t_vec4,
          std::vector<spv::IdImmediate>{{true, b.createLoad(source, spv::NoPrecision)},
                                        {true, b.createBinOp(spv::OpIAdd, t_ivec2, at, offset)},
                                        {false, spv::ImageOperandsLodMask},
                                        {true, zero}});
      if (half_float) {
        b.createStore(exact(spv::OpFAdd, t_vec4, b.createLoad(sum_f, spv::NoPrecision), texel), sum_f);
      } else if (to_1555) {
        const spv::Id byte =
            call(GLSLstd450Floor, {exact(spv::OpFAdd, t_vec4, exact(spv::OpFMul, t_vec4, texel, splat(255.0f)), splat(0.5f))});
        b.createStore(exact(spv::OpFAdd, t_vec4, b.createLoad(sum_f, spv::NoPrecision),
                            exact(spv::OpFMul, t_vec4, byte, splat(1.0f / 255.0f))),
                      sum_f);
      } else if (fixed_float) {
        const spv::Id word =
            call(GLSLstd450Floor, {exact(spv::OpFAdd, t_vec4, exact(spv::OpFMul, t_vec4, texel, splat(32767.0f)), splat(0.5f))});
        const spv::Id value = call(GLSLstd450FMax, {exact(spv::OpFMul, t_vec4, word, splat(32.0f / 32767.0f)), splat(-1.0f)});
        b.createStore(exact(spv::OpFAdd, t_vec4, b.createLoad(sum_f, spv::NoPrecision), value), sum_f);
      } else {
        const spv::Id word = b.createUnaryOp(
            spv::OpConvertFToS, t_ivec4,
            call(GLSLstd450Floor, {exact(spv::OpFAdd, t_vec4, exact(spv::OpFMul, t_vec4, texel, splat(32767.0f)), splat(0.5f))}));
        b.createStore(b.createBinOp(spv::OpIAdd, t_ivec4, b.createLoad(sum, spv::NoPrecision), word), sum);
      }
      if_sample.makeEndIf();
    }
    if (to_1555) {
      const spv::Id factor = member(6);
      spv::Id value = call(GLSLstd450FClamp, {exact(spv::OpFMul, t_vec4, b.createLoad(sum_f, spv::NoPrecision),
                                                    b.createCompositeConstruct(t_vec4, {factor, factor, factor, factor})),
                                              splat(0.0f), splat(1.0f)});
      if (mode == 6) {
        value = b.createOp(spv::OpVectorShuffle, t_vec4,
                           std::vector<spv::IdImmediate>{{true, value}, {true, value}, {false, 2}, {false, 1}, {false, 0}, {false, 3}});
      }
      const spv::Id c31 = b.makeFloatConstant(31.0f), c1 = b.makeFloatConstant(1.0f);
      const spv::Id q = b.createUnaryOp(
          spv::OpConvertFToU, t_uvec4,
          call(GLSLstd450Floor, {exact(spv::OpFAdd, t_vec4,
                                       exact(spv::OpFMul, t_vec4, value, b.makeCompositeConstant(t_vec4, {c31, c31, c31, c1})),
                                       splat(0.5f))}));
      const auto field = [&](unsigned c, unsigned shift) {
        const spv::Id v = b.createCompositeExtract(q, t_uint, c);
        return shift ? b.createBinOp(spv::OpShiftLeftLogical, t_uint, v, b.makeUintConstant(shift)) : v;
      };
      const spv::Id word = b.createBinOp(
          spv::OpBitwiseOr, t_uint, b.createBinOp(spv::OpBitwiseOr, t_uint, field(2, 0), field(1, 5)),
          b.createBinOp(spv::OpBitwiseOr, t_uint, field(0, 10), field(3, 15)));
      const spv::Id u0 = b.makeUintConstant(0);
      const spv::Id to = b.createBinOp(spv::OpIAdd, t_ivec2, member(1), b.createUnaryOp(spv::OpBitcast, t_ivec2, p));
      b.createNoResultOp(spv::OpImageWrite, {b.createLoad(dest, spv::NoPrecision), to,
                                             b.createCompositeConstruct(t_uvec4, {word, u0, u0, u0})});
    } else if (half_float || fixed_float) {
      const spv::Id count = b.createUnaryOp(spv::OpConvertSToF, t_float, samples);
      const spv::Id factor = exact(spv::OpFDiv, t_float, member(6), count);
      spv::Id value = exact(spv::OpFMul, t_vec4, b.createLoad(sum_f, spv::NoPrecision),
                            b.createCompositeConstruct(t_vec4, {factor, factor, factor, factor}));
      if (to_10) {
        value = call(GLSLstd450FClamp, {value, splat(0.0f), splat(1.0f)});
        if (mode == 10) {
          value = b.createOp(spv::OpVectorShuffle, t_vec4,
                             std::vector<spv::IdImmediate>{{true, value}, {true, value}, {false, 2}, {false, 1}, {false, 0}, {false, 3}});
        }
        const spv::Id c1023 = b.makeFloatConstant(1023.0f), c3 = b.makeFloatConstant(3.0f);
        const spv::Id most = b.makeCompositeConstant(t_vec4, {c1023, c1023, c1023, c3});
        value = exact(spv::OpFDiv, t_vec4,
                      call(GLSLstd450Floor, {exact(spv::OpFAdd, t_vec4, exact(spv::OpFMul, t_vec4, value, most), splat(0.5f))}),
                      most);
      } else if (to_8) {
        value = exact(spv::OpFDiv, t_vec4,
                      call(GLSLstd450Floor,
                           {exact(spv::OpFAdd, t_vec4,
                                  exact(spv::OpFMul, t_vec4, call(GLSLstd450FClamp, {value, splat(0.0f), splat(1.0f)}),
                                        splat(255.0f)),
                                  splat(0.5f))}),
                      splat(255.0f));
        if (mode == 4 || mode == 8) {
          value = b.createOp(spv::OpVectorShuffle, t_vec4,
                             std::vector<spv::IdImmediate>{{true, value}, {true, value}, {false, 2}, {false, 1}, {false, 0}, {false, 3}});
        }
      }
      const spv::Id to = b.createBinOp(spv::OpIAdd, t_ivec2, member(1), b.createUnaryOp(spv::OpBitcast, t_ivec2, p));
      b.createNoResultOp(spv::OpImageWrite, {b.createLoad(dest, spv::NoPrecision), to, value});
    } else {
    const spv::Id count = b.createUnaryOp(spv::OpConvertSToF, t_float, samples);
    const spv::Id average = exact(spv::OpFDiv, t_vec4, b.createUnaryOp(spv::OpConvertSToF, t_vec4, b.createLoad(sum, spv::NoPrecision)),
                                  b.createCompositeConstruct(t_vec4, {count, count, count, count}));
    const spv::Id rounded = exact(spv::OpFMul, t_vec4, call(GLSLstd450FSign, {average}),
                                  call(GLSLstd450Floor, {exact(spv::OpFAdd, t_vec4, call(GLSLstd450FAbs, {average}), splat(0.5f))}));
    const spv::Id bias = member(6);
    const spv::Id value = call(GLSLstd450FClamp,
                               {exact(spv::OpFMul, t_vec4, exact(spv::OpFMul, t_vec4, rounded, splat(32.0f / 32767.0f)),
                                      b.createCompositeConstruct(t_vec4, {bias, bias, bias, bias})),
                                splat(0.0f), splat(1.0f)});
    const spv::Id unorm = exact(spv::OpFDiv, t_vec4,
                                call(GLSLstd450Floor, {exact(spv::OpFAdd, t_vec4, exact(spv::OpFMul, t_vec4, value, splat(65535.0f)),
                                                             splat(0.5f))}),
                                splat(65535.0f));
    const spv::Id to = b.createBinOp(spv::OpIAdd, t_ivec2, member(1), b.createUnaryOp(spv::OpBitcast, t_ivec2, p));
    b.createNoResultOp(spv::OpImageWrite, {b.createLoad(dest, spv::NoPrecision), to, unorm});
    }
  }
  if_inside.makeEndIf();
  b.makeReturn(true);
  b.leaveFunction();

  std::vector<unsigned int> words;
  b.dump(words);
  return std::vector<uint32_t>(words.begin(), words.end());
}

}  // namespace any360::gfx::vk
