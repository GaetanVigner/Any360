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

// The pass that writes depth words into a depth surface's rows by a draw (CopyColourWords), where the device exports
// stencil. Its input is the depth word pass's buffer (depth_word_shader.cpp): 4 bytes a texel (the host's D24 in the
// low 24 bits, or a float) from word 0, a stencil byte a texel from word `stencil`, `width` texels a
// row from the surface's row `top`; each tile's halves swapped (a depth tile's layout, SwappedHalves). In GLSL terms:
//
//   layout(set = 0, binding = 0) buffer Data { uint data[]; };
//   layout(push_constant) uniform Region { uint width, top, half, stencil, unorm; };
//   void main() {
//     uint x = uint(gl_FragCoord.x), within = x % (2 * half);
//     uint from = x - within + (within < half ? within + half : within - half);
//     if (from >= width) from = x;
//     uint i = (uint(gl_FragCoord.y) - top) * width + from, raw = data[i];
//     float u = float(raw & 0xFFFFFF);
//     gl_FragDepth = unorm != 0 ? u * 0x1p-24 + u * 0x1p-48 : uintBitsToFloat(raw);  // u / 16777215, rounded once
//     gl_FragStencilRefARB = int((data[stencil + (i >> 2)] >> ((i & 3) * 8)) & 0xFF);
//   }
std::vector<uint32_t> BuildDepthWordsFragmentShader() {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);
  b.addCapability(spv::CapabilityStencilExportEXT);
  b.addExtension("SPV_EXT_shader_stencil_export");

  const spv::Id t_bool = b.makeBoolType();
  const spv::Id t_int = b.makeIntType(32), t_uint = b.makeUintType(32), t_float = b.makeFloatType(32);
  const spv::Id t_vec4 = b.makeVectorType(t_float, 4);

  const spv::Id frag_coord = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_vec4, "gl_FragCoord");
  b.addDecoration(frag_coord, spv::DecorationBuiltIn, spv::BuiltInFragCoord);
  const spv::Id frag_depth = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_float, "gl_FragDepth");
  b.addDecoration(frag_depth, spv::DecorationBuiltIn, spv::BuiltInFragDepth);
  const spv::Id frag_stencil = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_int, "gl_FragStencilRefARB");
  b.addDecoration(frag_stencil, spv::DecorationBuiltIn, spv::BuiltInFragStencilRefEXT);

  const spv::Id t_array = b.makeRuntimeArray(t_uint);
  b.addDecoration(t_array, spv::DecorationArrayStride, 4);
  const spv::Id t_data = b.makeStructType({t_array}, "Data");
  b.addMemberDecoration(t_data, 0, spv::DecorationOffset, 0);
  b.addMemberDecoration(t_data, 0, spv::DecorationNonWritable);
  b.addDecoration(t_data, spv::DecorationBufferBlock);
  const spv::Id data = b.createVariable(spv::NoPrecision, spv::StorageClassUniform, t_data, "data");
  b.addDecoration(data, spv::DecorationDescriptorSet, 0);
  b.addDecoration(data, spv::DecorationBinding, 0);
  const spv::Id t_region = b.makeStructType({t_uint, t_uint, t_uint, t_uint, t_uint}, "Region");
  for (uint32_t i = 0; i < 5; ++i) b.addMemberDecoration(t_region, i, spv::DecorationOffset, int(4 * i));
  b.addDecoration(t_region, spv::DecorationBlock);
  const spv::Id region = b.createVariable(spv::NoPrecision, spv::StorageClassPushConstant, t_region, "region");

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelFragment, main, "main");
  for (spv::Id v : {frag_coord, frag_depth, frag_stencil}) entry->addIdOperand(v);
  b.addExecutionMode(main, spv::ExecutionModeOriginUpperLeft);
  b.addExecutionMode(main, spv::ExecutionModeDepthReplacing);
  b.addExecutionMode(main, spv::ExecutionModeStencilRefReplacingEXT);

  auto member = [&](int i) {
    return b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, region, {b.makeIntConstant(i)}), spv::NoPrecision);
  };
  auto u = [&](uint32_t v) { return b.makeUintConstant(v); };
  auto op = [&](spv::Op o, spv::Id type, spv::Id l, spv::Id r) { return b.createBinOp(o, type, l, r); };
  auto word = [&](spv::Id index) {
    return b.createLoad(b.createAccessChain(spv::StorageClassUniform, data, {b.makeIntConstant(0), index}), spv::NoPrecision);
  };
  const spv::Id width = member(0), top = member(1), half = member(2), stencil = member(3), unorm = member(4);
  const spv::Id coord = b.createLoad(frag_coord, spv::NoPrecision);
  const spv::Id x = b.createUnaryOp(spv::OpConvertFToU, t_uint, b.createCompositeExtract(coord, t_float, 0));
  const spv::Id y = b.createUnaryOp(spv::OpConvertFToU, t_uint, b.createCompositeExtract(coord, t_float, 1));
  const spv::Id within = op(spv::OpUMod, t_uint, x, op(spv::OpIMul, t_uint, half, u(2)));
  const spv::Id swapped = b.createTriOp(spv::OpSelect, t_uint, op(spv::OpULessThan, t_bool, within, half),
                                        op(spv::OpIAdd, t_uint, within, half), op(spv::OpISub, t_uint, within, half));
  const spv::Id paired = op(spv::OpIAdd, t_uint, op(spv::OpISub, t_uint, x, within), swapped);
  const spv::Id from = b.createTriOp(spv::OpSelect, t_uint, op(spv::OpULessThan, t_bool, paired, width), paired, x);
  const spv::Id i = op(spv::OpIAdd, t_uint, op(spv::OpIMul, t_uint, op(spv::OpISub, t_uint, y, top), width), from);
  const spv::Id raw = word(i);
  const spv::Id value = b.createUnaryOp(spv::OpConvertUToF, t_float, op(spv::OpBitwiseAnd, t_uint, raw, u(0xFFFFFF)));
  const spv::Id high = op(spv::OpFMul, t_float, value, b.makeFloatConstant(0x1p-24f));
  const spv::Id low = op(spv::OpFMul, t_float, value, b.makeFloatConstant(0x1p-48f));
  const spv::Id sum = op(spv::OpFAdd, t_float, high, low);
  for (spv::Id id : {high, low, sum}) b.addDecoration(id, spv::DecorationNoContraction);
  const spv::Id depth = b.createTriOp(spv::OpSelect, t_float, op(spv::OpINotEqual, t_bool, unorm, u(0)), sum,
                                      b.createUnaryOp(spv::OpBitcast, t_float, raw));
  const spv::Id bytes = word(op(spv::OpIAdd, t_uint, stencil, op(spv::OpShiftRightLogical, t_uint, i, u(2))));
  const spv::Id shift = op(spv::OpIMul, t_uint, op(spv::OpBitwiseAnd, t_uint, i, u(3)), u(8));
  const spv::Id s = op(spv::OpBitwiseAnd, t_uint, op(spv::OpShiftRightLogical, t_uint, bytes, shift), u(0xFF));
  b.createStore(depth, frag_depth);
  b.createStore(b.createUnaryOp(spv::OpBitcast, t_int, s), frag_stencil);
  b.makeReturn(true);
  b.leaveFunction();
  std::vector<unsigned int> words;
  b.dump(words);
  return std::vector<uint32_t>(words.begin(), words.end());
}

}  // namespace any360::gfx::vk
