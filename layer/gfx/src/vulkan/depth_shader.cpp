// The compute shader that copies a depth resolve on the GPU: the depth of the surface's samples over the resolve
// rectangle (one sample a pixel: depth is never averaged) into an R32F image textures then copy from, built as SPIR-V
// with the vendored glslang builder like the gamma pass. In GLSL terms:
//
//   layout(local_size_x = 8, local_size_y = 8) in;
//   layout(set = 0, binding = 0) uniform texture2D depth;           // the depth surface, depth aspect
//   layout(set = 0, binding = 1, r32f) writeonly uniform image2D dest;
//   layout(push_constant) uniform Region { ivec2 source; ivec2 dest; uvec2 size; ivec2 scale; };
//   void main() {
//     uvec2 p = gl_GlobalInvocationID.xy;
//     if (p.x < size.x && p.y < size.y) {
//       float d = texelFetch(depth, source + ivec2(p) * scale, 0).r;   // the pixel's sample (samples as texels)
//       imageStore(dest, dest + ivec2(p), vec4(d));
//     }
//   }
//
// Fused (a texture sampled from this resolve's rows): a second image the same texels are stored into at `dest2`,
// those within [0, limit2) only (the texture's own image, at the rows and layer the resolve lands on in it):
//
//   layout(set = 0, binding = 2, r32f) writeonly uniform image2D dest2;  // + ivec2 dest2, limit2, limit; in Region
//       ivec2 q = dest2 + ivec2(p);
//       if (all(greaterThanEqual(q, ivec2(0))) && all(lessThan(q, limit2))) imageStore(dest2, q, vec4(d));
//
// with the store into `dest` clipped to [0, limit) the same way: a further texture sampling the resolve takes a
// dispatch of its own with that texture as `dest` (and `limit2` 0).
//
// With the stencil (either kind): the surface's stencil aspect into an R8UI image at the guest's resolution, in the
// same dispatch (the resolve's stencil, which the guest's depth word holds in its low byte). Region always holds the
// fused members (unused when not fused), then the stencil's:
//
//   layout(set = 0, binding = 3) uniform utexture2D stencil;
//   layout(set = 0, binding = 4, r8ui) writeonly uniform uimage2D stencil_dest;
//   // + ivec2 stencil_offset, stencil_at, stencil_step in Region (stencil_step.x 0: no stencil store)
//       if (stencil_step.x > 0 && all(equal(p % stencil_step, uvec2(0))))
//         imageStore(stencil_dest, stencil_at + ivec2(p / stencil_step),
//                    uvec4(texelFetch(stencil, source + ivec2(p) * scale + stencil_offset, 0).r));
#include <cstdint>
#include <vector>

#include "SPIRV/SpvBuilder.h"

namespace any360::gfx::vk {

std::vector<uint32_t> BuildDepthCopyShader(bool fused, bool stencil) {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);
  if (stencil) b.addCapability(spv::CapabilityStorageImageExtendedFormats);  // r8ui

  const spv::Id t_bool = b.makeBoolType();
  const spv::Id t_uint = b.makeUintType(32), t_int = b.makeIntType(32), t_float = b.makeFloatType(32);
  const spv::Id t_uvec2 = b.makeVectorType(t_uint, 2), t_ivec2 = b.makeVectorType(t_int, 2);
  const spv::Id t_uvec3 = b.makeVectorType(t_uint, 3), t_vec4 = b.makeVectorType(t_float, 4);
  const spv::Id t_uvec4 = b.makeVectorType(t_uint, 4);
  const spv::Id t_texel = t_float, t_texel4 = t_vec4;

  // Interface.
  const spv::Id global_id = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_uvec3, "gl_GlobalInvocationID");
  b.addDecoration(global_id, spv::DecorationBuiltIn, spv::BuiltInGlobalInvocationId);
  const spv::Id t_depth = b.makeImageType(t_texel, spv::Dim2D, false, false, false, 1, spv::ImageFormatUnknown);
  const spv::Id depth = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_depth, "depth");
  b.addDecoration(depth, spv::DecorationDescriptorSet, 0);
  b.addDecoration(depth, spv::DecorationBinding, 0);
  const spv::Id t_dest = b.makeImageType(t_texel, spv::Dim2D, false, false, false, 2, spv::ImageFormatR32f);
  const spv::Id dest = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_dest, "dest");
  b.addDecoration(dest, spv::DecorationDescriptorSet, 0);
  b.addDecoration(dest, spv::DecorationBinding, 1);
  b.addDecoration(dest, spv::DecorationNonReadable);
  spv::Id dest2 = 0;
  if (fused) {
    dest2 = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_dest, "dest2");
    b.addDecoration(dest2, spv::DecorationDescriptorSet, 0);
    b.addDecoration(dest2, spv::DecorationBinding, 2);
    b.addDecoration(dest2, spv::DecorationNonReadable);
  }
  spv::Id stencil_source = 0, stencil_dest = 0;
  if (stencil) {
    const spv::Id t_stencil = b.makeImageType(t_uint, spv::Dim2D, false, false, false, 1, spv::ImageFormatUnknown);
    stencil_source = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_stencil, "stencil");
    b.addDecoration(stencil_source, spv::DecorationDescriptorSet, 0);
    b.addDecoration(stencil_source, spv::DecorationBinding, 3);
    const spv::Id t_stencil_dest = b.makeImageType(t_uint, spv::Dim2D, false, false, false, 2, spv::ImageFormatR8ui);
    stencil_dest = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_stencil_dest, "stencil_dest");
    b.addDecoration(stencil_dest, spv::DecorationDescriptorSet, 0);
    b.addDecoration(stencil_dest, spv::DecorationBinding, 4);
    b.addDecoration(stencil_dest, spv::DecorationNonReadable);
  }
  std::vector<spv::Id> members = {t_ivec2, t_ivec2, t_uvec2, t_ivec2};
  if (fused || stencil) members.insert(members.end(), {t_ivec2, t_ivec2, t_ivec2});
  if (stencil) members.insert(members.end(), {t_ivec2, t_ivec2, t_ivec2});
  const spv::Id t_region = b.makeStructType(members, "Region");
  for (unsigned i = 0; i < members.size(); ++i) b.addMemberDecoration(t_region, i, spv::DecorationOffset, int(8 * i));
  b.addDecoration(t_region, spv::DecorationBlock);
  const spv::Id region = b.createVariable(spv::NoPrecision, spv::StorageClassPushConstant, t_region, "region");

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelGLCompute, main, "main");
  entry->addIdOperand(global_id);
  b.addExecutionMode(main, spv::ExecutionModeLocalSize, 8, 8, 1);

  auto member = [&](int index) {
    return b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, region, {b.makeIntConstant(index)}), spv::NoPrecision);
  };
  const spv::Id gid = b.createLoad(global_id, spv::NoPrecision);
  const spv::Id p = b.createOp(spv::OpVectorShuffle, t_uvec2, std::vector<spv::IdImmediate>{{true, gid}, {true, gid}, {false, 0}, {false, 1}});
  const spv::Id size = member(2);
  const spv::Id inside = b.createBinOp(
      spv::OpLogicalAnd, t_bool,
      b.createBinOp(spv::OpULessThan, t_bool, b.createCompositeExtract(p, t_uint, 0), b.createCompositeExtract(size, t_uint, 0)),
      b.createBinOp(spv::OpULessThan, t_bool, b.createCompositeExtract(p, t_uint, 1), b.createCompositeExtract(size, t_uint, 1)));
  spv::Builder::If if_inside(inside, spv::SelectionControlMaskNone, b);
  {
    const spv::Id p_int = b.createUnaryOp(spv::OpBitcast, t_ivec2, p);
    const spv::Id source = b.createBinOp(spv::OpIAdd, t_ivec2, member(0), b.createBinOp(spv::OpIMul, t_ivec2, p_int, member(3)));
    const spv::Id texel = b.createOp(spv::OpImageFetch, t_texel4,
                                     std::vector<spv::IdImmediate>{{true, b.createLoad(depth, spv::NoPrecision)},
                                                                   {true, source},
                                                                   {false, spv::ImageOperandsLodMask},
                                                                   {true, b.makeIntConstant(0)}});
    const spv::Id d = b.createCompositeExtract(texel, t_texel, 0);
    const spv::Id value = b.createCompositeConstruct(t_texel4, {d, d, d, d});
    const spv::Id at = b.createBinOp(spv::OpIAdd, t_ivec2, member(1), p_int);
    // The store at `q` into `image` when within [0, limit).
    auto clipped = [&](spv::Id image, spv::Id q, spv::Id limit) {
      const spv::Id zero = b.makeIntConstant(0);
      const spv::Id qx = b.createCompositeExtract(q, t_int, 0), qy = b.createCompositeExtract(q, t_int, 1);
      const spv::Id within = b.createBinOp(
          spv::OpLogicalAnd, t_bool,
          b.createBinOp(spv::OpLogicalAnd, t_bool, b.createBinOp(spv::OpSGreaterThanEqual, t_bool, qx, zero),
                        b.createBinOp(spv::OpSGreaterThanEqual, t_bool, qy, zero)),
          b.createBinOp(spv::OpLogicalAnd, t_bool,
                        b.createBinOp(spv::OpSLessThan, t_bool, qx, b.createCompositeExtract(limit, t_int, 0)),
                        b.createBinOp(spv::OpSLessThan, t_bool, qy, b.createCompositeExtract(limit, t_int, 1))));
      spv::Builder::If if_within(within, spv::SelectionControlMaskNone, b);
      b.createNoResultOp(spv::OpImageWrite, {b.createLoad(image, spv::NoPrecision), q, value});
      if_within.makeEndIf();
    };
    if (fused) {
      clipped(dest, at, member(6));
      clipped(dest2, b.createBinOp(spv::OpIAdd, t_ivec2, member(4), p_int), member(5));
    } else {
      b.createNoResultOp(spv::OpImageWrite, {b.createLoad(dest, spv::NoPrecision), at, value});
    }
    if (stencil) {
      // One texel a guest texel: the invocations at a multiple of the step (host pixels a guest pixel). At step 1 (no
      // resolution scale, the common case) every invocation, without the integer division (emulated on AMD).
      const spv::Id step = member(9);
      const spv::Id step_x = b.createCompositeExtract(step, t_int, 0);
      auto store_stencil = [&](spv::Id g) {
        const spv::Id from = b.createBinOp(spv::OpIAdd, t_ivec2, source, member(7));
        const spv::Id st = b.createOp(spv::OpImageFetch, t_uvec4,
                                      std::vector<spv::IdImmediate>{{true, b.createLoad(stencil_source, spv::NoPrecision)},
                                                                    {true, from},
                                                                    {false, spv::ImageOperandsLodMask},
                                                                    {true, b.makeIntConstant(0)}});
        const spv::Id sv = b.createCompositeExtract(st, t_uint, 0);
        b.createNoResultOp(spv::OpImageWrite, {b.createLoad(stencil_dest, spv::NoPrecision),
                                               b.createBinOp(spv::OpIAdd, t_ivec2, member(8), g),
                                               b.createCompositeConstruct(t_uvec4, {sv, sv, sv, sv})});
      };
      const spv::Id one = b.createBinOp(spv::OpIEqual, t_bool, step_x, b.makeIntConstant(1));
      spv::Builder::If if_one(one, spv::SelectionControlMaskNone, b);
      store_stencil(p_int);
      if_one.makeBeginElse();
      {
        const spv::Id on = b.createBinOp(spv::OpSGreaterThan, t_bool, step_x, b.makeIntConstant(0));
        spv::Builder::If if_on(on, spv::SelectionControlMaskNone, b);
        {
          const spv::Id ustep = b.createUnaryOp(spv::OpBitcast, t_uvec2, step);
          const spv::Id rem = b.createBinOp(spv::OpUMod, t_uvec2, p, ustep);
          const spv::Id zero = b.makeUintConstant(0);
          const spv::Id aligned = b.createBinOp(
              spv::OpLogicalAnd, t_bool, b.createBinOp(spv::OpIEqual, t_bool, b.createCompositeExtract(rem, t_uint, 0), zero),
              b.createBinOp(spv::OpIEqual, t_bool, b.createCompositeExtract(rem, t_uint, 1), zero));
          spv::Builder::If if_aligned(aligned, spv::SelectionControlMaskNone, b);
          store_stencil(b.createUnaryOp(spv::OpBitcast, t_ivec2, b.createBinOp(spv::OpUDiv, t_uvec2, p, ustep)));
          if_aligned.makeEndIf();
        }
        if_on.makeEndIf();
      }
      if_one.makeEndIf();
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
