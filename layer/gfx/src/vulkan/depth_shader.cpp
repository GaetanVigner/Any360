// The compute shader that copies a depth resolve on the GPU: the depth of the surface's samples over the resolve
// rectangle (one sample a pixel: depth is never averaged) into an R32F image textures then copy from, built as SPIR-V
// with the vendored glslang builder like the gamma pass. At a resolution scale above 1 the destination keeps every
// host pixel of the sample (`host` of them a guest pixel along each axis). In GLSL terms:
//
//   layout(local_size_x = 8, local_size_y = 8) in;
//   layout(set = 0, binding = 0) uniform texture2D depth;           // the depth surface, depth aspect
//   layout(set = 0, binding = 1, r32f) writeonly uniform image2D dest;
//   layout(push_constant) uniform Region { ivec2 source; ivec2 dest; uvec2 size; ivec2 step; ivec2 host; };
//   void main() {
//     uvec2 p = gl_GlobalInvocationID.xy;
//     if (p.x < size.x && p.y < size.y) {
//       // The pixel's sample (samples as texels, `step` host texels a guest pixel), at the host pixel's place in it.
//       float d = texelFetch(depth, source + ivec2(p) / host * step + ivec2(p) % host, 0).r;
//       imageStore(dest, dest + ivec2(p), vec4(d));
//     }
//   }
#include <cstdint>
#include <vector>

#include "SPIRV/SpvBuilder.h"

namespace any360::gfx::vk {

std::vector<uint32_t> BuildDepthCopyShader() {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);

  const spv::Id t_bool = b.makeBoolType();
  const spv::Id t_uint = b.makeUintType(32), t_int = b.makeIntType(32), t_float = b.makeFloatType(32);
  const spv::Id t_uvec2 = b.makeVectorType(t_uint, 2), t_ivec2 = b.makeVectorType(t_int, 2);
  const spv::Id t_uvec3 = b.makeVectorType(t_uint, 3), t_vec4 = b.makeVectorType(t_float, 4);

  // Interface.
  const spv::Id global_id = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_uvec3, "gl_GlobalInvocationID");
  b.addDecoration(global_id, spv::DecorationBuiltIn, spv::BuiltInGlobalInvocationId);
  const spv::Id t_depth = b.makeImageType(t_float, spv::Dim2D, false, false, false, 1, spv::ImageFormatUnknown);
  const spv::Id depth = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_depth, "depth");
  b.addDecoration(depth, spv::DecorationDescriptorSet, 0);
  b.addDecoration(depth, spv::DecorationBinding, 0);
  const spv::Id t_dest = b.makeImageType(t_float, spv::Dim2D, false, false, false, 2, spv::ImageFormatR32f);
  const spv::Id dest = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_dest, "dest");
  b.addDecoration(dest, spv::DecorationDescriptorSet, 0);
  b.addDecoration(dest, spv::DecorationBinding, 1);
  b.addDecoration(dest, spv::DecorationNonReadable);
  const spv::Id t_region = b.makeStructType({t_ivec2, t_ivec2, t_uvec2, t_ivec2, t_ivec2}, "Region");
  for (unsigned i = 0; i < 5; ++i) b.addMemberDecoration(t_region, i, spv::DecorationOffset, int(8 * i));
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
    // The destination's host pixel p: its guest pixel's sample (p / host, `step` apart), and within the sample the
    // host pixel's own place (p % host).
    const spv::Id host = member(4);
    const spv::Id source = b.createBinOp(
        spv::OpIAdd, t_ivec2, member(0),
        b.createBinOp(spv::OpIAdd, t_ivec2,
                      b.createBinOp(spv::OpIMul, t_ivec2, b.createBinOp(spv::OpSDiv, t_ivec2, p_int, host), member(3)),
                      b.createBinOp(spv::OpSMod, t_ivec2, p_int, host)));
    const spv::Id texel = b.createOp(spv::OpImageFetch, t_vec4,
                                     std::vector<spv::IdImmediate>{{true, b.createLoad(depth, spv::NoPrecision)},
                                                                   {true, source},
                                                                   {false, spv::ImageOperandsLodMask},
                                                                   {true, b.makeIntConstant(0)}});
    const spv::Id d = b.createCompositeExtract(texel, t_float, 0);
    const spv::Id value = b.createCompositeConstruct(t_vec4, {d, d, d, d});
    const spv::Id at = b.createBinOp(spv::OpIAdd, t_ivec2, member(1), p_int);
    b.createNoResultOp(spv::OpImageWrite, {b.createLoad(dest, spv::NoPrecision), at, value});
  }
  if_inside.makeEndIf();
  b.makeReturn(true);
  b.leaveFunction();

  std::vector<unsigned int> words;
  b.dump(words);
  return std::vector<uint32_t>(words.begin(), words.end());
}

}  // namespace any360::gfx::vk
