// The pass that copies depth and stencil between two surfaces' layers (2x MSAA drawn as views) by a draw, where the
// device exports stencil from a fragment shader (VK_EXT_shader_stencil_export): a triangle over the destination's
// rows, each fragment writing the source texel's depth and stencil, both layers at once (the pass's two views). Built
// as SPIR-V with the vendored glslang builder like the depth copy. In GLSL terms:
//
//   // vertex
//   void main() {
//     gl_Position = vec4(float((gl_VertexIndex << 1) & 2) * 2.0 - 1.0, float(gl_VertexIndex & 2) * 2.0 - 1.0, 0.0, 1.0);
//   }
//   // fragment
//   #extension GL_ARB_shader_stencil_export : require
//   #extension GL_EXT_multiview : require
//   layout(set = 0, binding = 0) uniform texture2DArray depth;     // the source's layers, depth aspect
//   layout(set = 0, binding = 1) uniform utexture2DArray stencil;  // the same, stencil aspect
//   layout(push_constant) uniform Offset { ivec2 offset; };          // source texel minus destination pixel
//   void main() {
//     ivec3 at = ivec3(ivec2(gl_FragCoord.xy) + offset, gl_ViewIndex);
//     gl_FragDepth = texelFetch(depth, at, 0).r;
//     gl_FragStencilRefARB = int(texelFetch(stencil, at, 0).r);
//   }
#include <cstdint>
#include <vector>

#include "SPIRV/SpvBuilder.h"

namespace any360::gfx::vk {

std::vector<uint32_t> BuildDepthStencilCopyVertexShader() {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);
  const spv::Id t_int = b.makeIntType(32), t_float = b.makeFloatType(32), t_vec4 = b.makeVectorType(t_float, 4);
  const spv::Id vertex_index = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_int, "gl_VertexIndex");
  b.addDecoration(vertex_index, spv::DecorationBuiltIn, spv::BuiltInVertexIndex);
  const spv::Id position = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_vec4, "gl_Position");
  b.addDecoration(position, spv::DecorationBuiltIn, spv::BuiltInPosition);
  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelVertex, main, "main");
  entry->addIdOperand(vertex_index);
  entry->addIdOperand(position);
  const spv::Id index = b.createLoad(vertex_index, spv::NoPrecision);
  const spv::Id two = b.makeIntConstant(2);
  auto coordinate = [&](spv::Id bits) {
    const spv::Id f = b.createUnaryOp(spv::OpConvertSToF, t_float, bits);
    return b.createBinOp(spv::OpFSub, t_float, b.createBinOp(spv::OpFMul, t_float, f, b.makeFloatConstant(2.0f)),
                         b.makeFloatConstant(1.0f));
  };
  const spv::Id x = coordinate(b.createBinOp(spv::OpBitwiseAnd, t_int,
                                             b.createBinOp(spv::OpShiftLeftLogical, t_int, index, b.makeIntConstant(1)), two));
  const spv::Id y = coordinate(b.createBinOp(spv::OpBitwiseAnd, t_int, index, two));
  b.createStore(b.createCompositeConstruct(t_vec4, {x, y, b.makeFloatConstant(0.0f), b.makeFloatConstant(1.0f)}), position);
  b.makeReturn(true);
  b.leaveFunction();
  std::vector<unsigned int> words;
  b.dump(words);
  return std::vector<uint32_t>(words.begin(), words.end());
}

std::vector<uint32_t> BuildDepthStencilCopyFragmentShader() {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);
  b.addCapability(spv::CapabilityMultiView);
  b.addCapability(spv::CapabilityStencilExportEXT);
  b.addExtension("SPV_KHR_multiview");
  b.addExtension("SPV_EXT_shader_stencil_export");

  const spv::Id t_int = b.makeIntType(32), t_uint = b.makeUintType(32), t_float = b.makeFloatType(32);
  const spv::Id t_vec4 = b.makeVectorType(t_float, 4), t_vec2 = b.makeVectorType(t_float, 2);
  const spv::Id t_ivec2 = b.makeVectorType(t_int, 2), t_ivec3 = b.makeVectorType(t_int, 3);
  const spv::Id t_uvec4 = b.makeVectorType(t_uint, 4);

  const spv::Id frag_coord = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_vec4, "gl_FragCoord");
  b.addDecoration(frag_coord, spv::DecorationBuiltIn, spv::BuiltInFragCoord);
  const spv::Id view_index = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_int, "gl_ViewIndex");
  b.addDecoration(view_index, spv::DecorationBuiltIn, spv::BuiltInViewIndex);
  b.addDecoration(view_index, spv::DecorationFlat);
  const spv::Id frag_depth = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_float, "gl_FragDepth");
  b.addDecoration(frag_depth, spv::DecorationBuiltIn, spv::BuiltInFragDepth);
  const spv::Id frag_stencil = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_int, "gl_FragStencilRefARB");
  b.addDecoration(frag_stencil, spv::DecorationBuiltIn, spv::BuiltInFragStencilRefEXT);

  const spv::Id t_depth = b.makeImageType(t_float, spv::Dim2D, false, true, false, 1, spv::ImageFormatUnknown);
  const spv::Id depth = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_depth, "depth");
  b.addDecoration(depth, spv::DecorationDescriptorSet, 0);
  b.addDecoration(depth, spv::DecorationBinding, 0);
  const spv::Id t_stencil = b.makeImageType(t_uint, spv::Dim2D, false, true, false, 1, spv::ImageFormatUnknown);
  const spv::Id stencil = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_stencil, "stencil");
  b.addDecoration(stencil, spv::DecorationDescriptorSet, 0);
  b.addDecoration(stencil, spv::DecorationBinding, 1);
  const spv::Id t_offset = b.makeStructType({t_ivec2}, "Offset");
  b.addMemberDecoration(t_offset, 0, spv::DecorationOffset, 0);
  b.addDecoration(t_offset, spv::DecorationBlock);
  const spv::Id offset = b.createVariable(spv::NoPrecision, spv::StorageClassPushConstant, t_offset, "offset");

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelFragment, main, "main");
  for (spv::Id v : {frag_coord, view_index, frag_depth, frag_stencil}) entry->addIdOperand(v);
  b.addExecutionMode(main, spv::ExecutionModeOriginUpperLeft);
  b.addExecutionMode(main, spv::ExecutionModeDepthReplacing);
  b.addExecutionMode(main, spv::ExecutionModeStencilRefReplacingEXT);

  const spv::Id coord = b.createLoad(frag_coord, spv::NoPrecision);
  const spv::Id xy = b.createOp(spv::OpVectorShuffle, t_vec2, std::vector<spv::IdImmediate>{{true, coord}, {true, coord}, {false, 0}, {false, 1}});
  const spv::Id pixel = b.createUnaryOp(spv::OpConvertFToS, t_ivec2, xy);
  const spv::Id shift = b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, offset, {b.makeIntConstant(0)}), spv::NoPrecision);
  const spv::Id source = b.createBinOp(spv::OpIAdd, t_ivec2, pixel, shift);
  const spv::Id at = b.createCompositeConstruct(
      t_ivec3, {b.createCompositeExtract(source, t_int, 0), b.createCompositeExtract(source, t_int, 1), b.createLoad(view_index, spv::NoPrecision)});
  const spv::Id zero = b.makeIntConstant(0);
  const spv::Id d = b.createOp(spv::OpImageFetch, t_vec4,
                               std::vector<spv::IdImmediate>{{true, b.createLoad(depth, spv::NoPrecision)}, {true, at},
                                                             {false, spv::ImageOperandsLodMask}, {true, zero}});
  const spv::Id st = b.createOp(spv::OpImageFetch, t_uvec4,
                                std::vector<spv::IdImmediate>{{true, b.createLoad(stencil, spv::NoPrecision)}, {true, at},
                                                              {false, spv::ImageOperandsLodMask}, {true, zero}});
  b.createStore(b.createCompositeExtract(d, t_float, 0), frag_depth);
  b.createStore(b.createUnaryOp(spv::OpBitcast, t_int, b.createCompositeExtract(st, t_uint, 0)), frag_stencil);
  b.makeReturn(true);
  b.leaveFunction();
  std::vector<unsigned int> words;
  b.dump(words);
  return std::vector<uint32_t>(words.begin(), words.end());
}

}  // namespace any360::gfx::vk
