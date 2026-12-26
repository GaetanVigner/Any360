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

#include "SPIRV/GLSL.std.450.h"
#include "SPIRV/SpvBuilder.h"
#include "views_stencil.h"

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

std::vector<uint32_t> BuildDepthStencilCopyFragmentShader(bool layers) {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);
  if (layers) {
    b.addCapability(spv::CapabilityMultiView);
    b.addExtension("SPV_KHR_multiview");
  }
  b.addCapability(spv::CapabilityStencilExportEXT);
  b.addExtension("SPV_EXT_shader_stencil_export");

  const spv::Id t_int = b.makeIntType(32), t_uint = b.makeUintType(32), t_float = b.makeFloatType(32);
  const spv::Id t_vec4 = b.makeVectorType(t_float, 4), t_vec2 = b.makeVectorType(t_float, 2);
  const spv::Id t_ivec2 = b.makeVectorType(t_int, 2), t_ivec3 = b.makeVectorType(t_int, 3);
  const spv::Id t_uvec4 = b.makeVectorType(t_uint, 4);

  const spv::Id frag_coord = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_vec4, "gl_FragCoord");
  b.addDecoration(frag_coord, spv::DecorationBuiltIn, spv::BuiltInFragCoord);
  spv::Id view_index = 0;
  if (layers) {
    view_index = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_int, "gl_ViewIndex");
    b.addDecoration(view_index, spv::DecorationBuiltIn, spv::BuiltInViewIndex);
    b.addDecoration(view_index, spv::DecorationFlat);
  }
  const spv::Id frag_depth = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_float, "gl_FragDepth");
  b.addDecoration(frag_depth, spv::DecorationBuiltIn, spv::BuiltInFragDepth);
  const spv::Id frag_stencil = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_int, "gl_FragStencilRefARB");
  b.addDecoration(frag_stencil, spv::DecorationBuiltIn, spv::BuiltInFragStencilRefEXT);

  const spv::Id t_depth = b.makeImageType(t_float, spv::Dim2D, false, layers, false, 1, spv::ImageFormatUnknown);
  const spv::Id depth = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_depth, "depth");
  b.addDecoration(depth, spv::DecorationDescriptorSet, 0);
  b.addDecoration(depth, spv::DecorationBinding, 0);
  const spv::Id t_stencil = b.makeImageType(t_uint, spv::Dim2D, false, layers, false, 1, spv::ImageFormatUnknown);
  const spv::Id stencil = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_stencil, "stencil");
  b.addDecoration(stencil, spv::DecorationDescriptorSet, 0);
  b.addDecoration(stencil, spv::DecorationBinding, 1);
  const spv::Id t_offset = b.makeStructType({t_ivec2}, "Offset");
  b.addMemberDecoration(t_offset, 0, spv::DecorationOffset, 0);
  b.addDecoration(t_offset, spv::DecorationBlock);
  const spv::Id offset = b.createVariable(spv::NoPrecision, spv::StorageClassPushConstant, t_offset, "offset");

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelFragment, main, "main");
  for (spv::Id v : {frag_coord, frag_depth, frag_stencil}) entry->addIdOperand(v);
  if (layers) entry->addIdOperand(view_index);
  b.addExecutionMode(main, spv::ExecutionModeOriginUpperLeft);
  b.addExecutionMode(main, spv::ExecutionModeDepthReplacing);
  b.addExecutionMode(main, spv::ExecutionModeStencilRefReplacingEXT);

  const spv::Id coord = b.createLoad(frag_coord, spv::NoPrecision);
  const spv::Id xy = b.createOp(spv::OpVectorShuffle, t_vec2, std::vector<spv::IdImmediate>{{true, coord}, {true, coord}, {false, 0}, {false, 1}});
  const spv::Id pixel = b.createUnaryOp(spv::OpConvertFToS, t_ivec2, xy);
  const spv::Id shift = b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, offset, {b.makeIntConstant(0)}), spv::NoPrecision);
  const spv::Id source = b.createBinOp(spv::OpIAdd, t_ivec2, pixel, shift);
  const spv::Id at = !layers ? source
                             : b.createCompositeConstruct(t_ivec3, {b.createCompositeExtract(source, t_int, 0),
                                                                    b.createCompositeExtract(source, t_int, 1),
                                                                    b.createLoad(view_index, spv::NoPrecision)});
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

// The pass that loads a depth surface's rows into its two layers (2x MSAA drawn as views) by a draw, where the device
// exports stencil: a triangle over the layers' rows, each fragment of layer v writing the depth and stencil of its
// sample's row in the rows image (a pixel row is 2 x scale host rows: sample 0's scale rows, then sample 1's). In GLSL
// terms:
//
//   layout(set = 0, binding = 0) uniform texture2D depth;     // the rows image, depth aspect
//   layout(set = 0, binding = 1) uniform utexture2D stencil;  // the same, stencil aspect
//   layout(push_constant) uniform Scale { int scale; };
//   void main() {
//     ivec2 p = ivec2(gl_FragCoord.xy);
//     ivec2 at = ivec2(p.x, (p.y / scale) * 2 * scale + gl_ViewIndex * scale + p.y % scale);
//     gl_FragDepth = texelFetch(depth, at, 0).r;
//     gl_FragStencilRefARB = int(texelFetch(stencil, at, 0).r);
//   }
std::vector<uint32_t> BuildDepthStencilViewsLoadFragmentShader(ViewsStencil out) {
  const bool exports = out == ViewsStencil::kExport, bit_pass = out == ViewsStencil::kBit;
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);
  b.addCapability(spv::CapabilityMultiView);
  if (exports) b.addCapability(spv::CapabilityStencilExportEXT);
  b.addExtension("SPV_KHR_multiview");
  if (exports) b.addExtension("SPV_EXT_shader_stencil_export");

  const spv::Id t_int = b.makeIntType(32), t_uint = b.makeUintType(32), t_float = b.makeFloatType(32);
  const spv::Id t_vec4 = b.makeVectorType(t_float, 4);
  const spv::Id t_ivec2 = b.makeVectorType(t_int, 2);
  const spv::Id t_uvec4 = b.makeVectorType(t_uint, 4);

  const spv::Id frag_coord = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_vec4, "gl_FragCoord");
  b.addDecoration(frag_coord, spv::DecorationBuiltIn, spv::BuiltInFragCoord);
  const spv::Id view_index = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_int, "gl_ViewIndex");
  b.addDecoration(view_index, spv::DecorationBuiltIn, spv::BuiltInViewIndex);
  b.addDecoration(view_index, spv::DecorationFlat);
  spv::Id frag_depth = 0, frag_stencil = 0;
  if (!bit_pass) {
    frag_depth = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_float, "gl_FragDepth");
    b.addDecoration(frag_depth, spv::DecorationBuiltIn, spv::BuiltInFragDepth);
  }
  if (exports) {
    frag_stencil = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_int, "gl_FragStencilRefARB");
    b.addDecoration(frag_stencil, spv::DecorationBuiltIn, spv::BuiltInFragStencilRefEXT);
  }

  const spv::Id t_depth = b.makeImageType(t_float, spv::Dim2D, false, false, false, 1, spv::ImageFormatUnknown);
  const spv::Id depth = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_depth, "depth");
  b.addDecoration(depth, spv::DecorationDescriptorSet, 0);
  b.addDecoration(depth, spv::DecorationBinding, 0);
  const spv::Id t_stencil = b.makeImageType(t_uint, spv::Dim2D, false, false, false, 1, spv::ImageFormatUnknown);
  const spv::Id stencil = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_stencil, "stencil");
  b.addDecoration(stencil, spv::DecorationDescriptorSet, 0);
  b.addDecoration(stencil, spv::DecorationBinding, 1);
  const spv::Id t_scale = b.makeStructType({t_int, t_int, t_int}, "Scale");
  for (unsigned i = 0; i < 3; ++i) b.addMemberDecoration(t_scale, i, spv::DecorationOffset, int(4 * i));
  b.addDecoration(t_scale, spv::DecorationBlock);
  const spv::Id scale_block = b.createVariable(spv::NoPrecision, spv::StorageClassPushConstant, t_scale, "scale");

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelFragment, main, "main");
  for (spv::Id v : {frag_coord, view_index, frag_depth, frag_stencil}) {
    if (v) entry->addIdOperand(v);
  }
  b.addExecutionMode(main, spv::ExecutionModeOriginUpperLeft);
  if (!bit_pass) b.addExecutionMode(main, spv::ExecutionModeDepthReplacing);
  if (exports) b.addExecutionMode(main, spv::ExecutionModeStencilRefReplacingEXT);

  auto op = [&](spv::Op o, spv::Id l, spv::Id r) { return b.createBinOp(o, t_int, l, r); };
  const spv::Id coord = b.createLoad(frag_coord, spv::NoPrecision);
  const spv::Id x = b.createUnaryOp(spv::OpConvertFToS, t_int, b.createCompositeExtract(coord, t_float, 0));
  const spv::Id y = b.createUnaryOp(spv::OpConvertFToS, t_int, b.createCompositeExtract(coord, t_float, 1));
  const spv::Id scale =
      b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, scale_block, {b.makeIntConstant(0)}), spv::NoPrecision);
  const spv::Id view = b.createLoad(view_index, spv::NoPrecision);
  const spv::Id pixel_row = op(spv::OpIMul, op(spv::OpIMul, op(spv::OpSDiv, y, scale), b.makeIntConstant(2)), scale);
  const spv::Id row = op(spv::OpIAdd, op(spv::OpIAdd, pixel_row, op(spv::OpIMul, view, scale)), op(spv::OpSMod, y, scale));
  const spv::Id at = b.createCompositeConstruct(t_ivec2, {x, row});
  const spv::Id zero = b.makeIntConstant(0);
  auto fetch = [&](spv::Id image, spv::Id type) {
    return b.createOp(spv::OpImageFetch, type,
                      std::vector<spv::IdImmediate>{{true, b.createLoad(image, spv::NoPrecision)}, {true, at},
                                                    {false, spv::ImageOperandsLodMask}, {true, zero}});
  };
  if (!bit_pass) b.createStore(b.createCompositeExtract(fetch(depth, t_vec4), t_float, 0), frag_depth);
  if (exports) {
    b.createStore(b.createUnaryOp(spv::OpBitcast, t_int, b.createCompositeExtract(fetch(stencil, t_uvec4), t_uint, 0)), frag_stencil);
  }
  if (bit_pass) {
    const spv::Id bit = b.createUnaryOp(
        spv::OpBitcast, t_uint,
        b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, scale_block, {b.makeIntConstant(2)}), spv::NoPrecision));
    const spv::Id set = b.createBinOp(spv::OpBitwiseAnd, t_uint, b.createCompositeExtract(fetch(stencil, t_uvec4), t_uint, 0), bit);
    spv::Builder::If if_clear(b.createBinOp(spv::OpIEqual, b.makeBoolType(), set, b.makeUintConstant(0)),
                              spv::SelectionControlMaskNone, b);
    b.makeDiscard();
    if_clear.makeEndIf();
  }
  b.makeReturn(true);
  b.leaveFunction();
  std::vector<unsigned int> words;
  b.dump(words);
  return std::vector<uint32_t>(words.begin(), words.end());
}

// The pass that copies a depth surface's two layers back into its rows (2x MSAA drawn as views) by a draw, where the
// device exports stencil: a triangle over the rows, each fragment writing the depth and stencil of its sample's layer
// (`layer_mask` 0 when both samples read layer 0). In GLSL terms:
//
//   layout(set = 0, binding = 0) uniform texture2DArray depth;     // the layers, depth aspect
//   layout(set = 0, binding = 1) uniform utexture2DArray stencil;  // the same, stencil aspect
//   layout(push_constant) uniform Scale { int scale, layer_mask; };
//   void main() {
//     ivec2 p = ivec2(gl_FragCoord.xy);
//     int within = p.y % (2 * scale);
//     ivec3 at = ivec3(p.x, p.y / (2 * scale) * scale + within % scale, (within / scale) & layer_mask);
//     gl_FragDepth = texelFetch(depth, at, 0).r;
//     gl_FragStencilRefARB = int(texelFetch(stencil, at, 0).r);
//   }
std::vector<uint32_t> BuildDepthStencilViewsBackFragmentShader(ViewsStencil out) {
  const bool exports = out == ViewsStencil::kExport, bit_pass = out == ViewsStencil::kBit;
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);
  if (exports) b.addCapability(spv::CapabilityStencilExportEXT);
  if (exports) b.addExtension("SPV_EXT_shader_stencil_export");

  const spv::Id t_int = b.makeIntType(32), t_uint = b.makeUintType(32), t_float = b.makeFloatType(32);
  const spv::Id t_vec4 = b.makeVectorType(t_float, 4);
  const spv::Id t_ivec3 = b.makeVectorType(t_int, 3);
  const spv::Id t_uvec4 = b.makeVectorType(t_uint, 4);

  const spv::Id frag_coord = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_vec4, "gl_FragCoord");
  b.addDecoration(frag_coord, spv::DecorationBuiltIn, spv::BuiltInFragCoord);
  spv::Id frag_depth = 0, frag_stencil = 0;
  if (!bit_pass) {
    frag_depth = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_float, "gl_FragDepth");
    b.addDecoration(frag_depth, spv::DecorationBuiltIn, spv::BuiltInFragDepth);
  }
  if (exports) {
    frag_stencil = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_int, "gl_FragStencilRefARB");
    b.addDecoration(frag_stencil, spv::DecorationBuiltIn, spv::BuiltInFragStencilRefEXT);
  }

  const spv::Id t_depth = b.makeImageType(t_float, spv::Dim2D, false, true, false, 1, spv::ImageFormatUnknown);
  const spv::Id depth = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_depth, "depth");
  b.addDecoration(depth, spv::DecorationDescriptorSet, 0);
  b.addDecoration(depth, spv::DecorationBinding, 0);
  const spv::Id t_stencil = b.makeImageType(t_uint, spv::Dim2D, false, true, false, 1, spv::ImageFormatUnknown);
  const spv::Id stencil = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_stencil, "stencil");
  b.addDecoration(stencil, spv::DecorationDescriptorSet, 0);
  b.addDecoration(stencil, spv::DecorationBinding, 1);
  const spv::Id t_scale = b.makeStructType({t_int, t_int, t_int}, "Scale");
  for (unsigned i = 0; i < 3; ++i) b.addMemberDecoration(t_scale, i, spv::DecorationOffset, int(4 * i));
  b.addDecoration(t_scale, spv::DecorationBlock);
  const spv::Id scale_block = b.createVariable(spv::NoPrecision, spv::StorageClassPushConstant, t_scale, "scale");

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelFragment, main, "main");
  for (spv::Id v : {frag_coord, frag_depth, frag_stencil}) {
    if (v) entry->addIdOperand(v);
  }
  b.addExecutionMode(main, spv::ExecutionModeOriginUpperLeft);
  if (!bit_pass) b.addExecutionMode(main, spv::ExecutionModeDepthReplacing);
  if (exports) b.addExecutionMode(main, spv::ExecutionModeStencilRefReplacingEXT);

  auto op = [&](spv::Op o, spv::Id l, spv::Id r) { return b.createBinOp(o, t_int, l, r); };
  auto member = [&](int i) {
    return b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, scale_block, {b.makeIntConstant(i)}), spv::NoPrecision);
  };
  const spv::Id coord = b.createLoad(frag_coord, spv::NoPrecision);
  const spv::Id x = b.createUnaryOp(spv::OpConvertFToS, t_int, b.createCompositeExtract(coord, t_float, 0));
  const spv::Id y = b.createUnaryOp(spv::OpConvertFToS, t_int, b.createCompositeExtract(coord, t_float, 1));
  const spv::Id scale = member(0), layer_mask = member(1);
  const spv::Id pixel_rows = op(spv::OpIMul, scale, b.makeIntConstant(2));
  const spv::Id within = op(spv::OpSMod, y, pixel_rows);
  const spv::Id row = op(spv::OpIAdd, op(spv::OpIMul, op(spv::OpSDiv, y, pixel_rows), scale), op(spv::OpSMod, within, scale));
  const spv::Id layer = op(spv::OpBitwiseAnd, op(spv::OpSDiv, within, scale), layer_mask);
  const spv::Id at = b.createCompositeConstruct(t_ivec3, {x, row, layer});
  const spv::Id zero = b.makeIntConstant(0);
  auto fetch = [&](spv::Id image, spv::Id type) {
    return b.createOp(spv::OpImageFetch, type,
                      std::vector<spv::IdImmediate>{{true, b.createLoad(image, spv::NoPrecision)}, {true, at},
                                                    {false, spv::ImageOperandsLodMask}, {true, zero}});
  };
  if (!bit_pass) b.createStore(b.createCompositeExtract(fetch(depth, t_vec4), t_float, 0), frag_depth);
  if (exports) {
    b.createStore(b.createUnaryOp(spv::OpBitcast, t_int, b.createCompositeExtract(fetch(stencil, t_uvec4), t_uint, 0)), frag_stencil);
  }
  if (bit_pass) {
    const spv::Id bit = b.createUnaryOp(
        spv::OpBitcast, t_uint,
        b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, scale_block, {b.makeIntConstant(2)}), spv::NoPrecision));
    const spv::Id set = b.createBinOp(spv::OpBitwiseAnd, t_uint, b.createCompositeExtract(fetch(stencil, t_uvec4), t_uint, 0), bit);
    spv::Builder::If if_clear(b.createBinOp(spv::OpIEqual, b.makeBoolType(), set, b.makeUintConstant(0)),
                              spv::SelectionControlMaskNone, b);
    b.makeDiscard();
    if_clear.makeEndIf();
  }
  b.makeReturn(true);
  b.leaveFunction();
  std::vector<unsigned int> words;
  b.dump(words);
  return std::vector<uint32_t>(words.begin(), words.end());
}

// The same copies between a colour surface's rows and its layers, for unsigned normalized formats (a texel read as
// floats and written back is the same texel): into the layers (multiview, as BuildDepthStencilViewsLoadFragmentShader
// maps rows) or back into the rows (as BuildDepthStencilViewsBackFragmentShader). In GLSL terms:
//
//   layout(set = 0, binding = 0) uniform texture2D rows;      // into the layers
//   layout(set = 0, binding = 0) uniform texture2DArray layers;  // back into the rows
//   layout(push_constant) uniform Scale { int scale, layer_mask; };
//   layout(location = 0) out vec4 colour;
//   void main() { colour = texelFetch(<source>, <the texel as the depth passes map it>, 0); }
std::vector<uint32_t> BuildColourViewsCopyFragmentShader(bool into_views) {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);
  if (into_views) {
    b.addCapability(spv::CapabilityMultiView);
    b.addExtension("SPV_KHR_multiview");
  }
  const spv::Id t_int = b.makeIntType(32), t_float = b.makeFloatType(32);
  const spv::Id t_vec4 = b.makeVectorType(t_float, 4);
  const spv::Id t_ivec2 = b.makeVectorType(t_int, 2), t_ivec3 = b.makeVectorType(t_int, 3);

  const spv::Id frag_coord = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_vec4, "gl_FragCoord");
  b.addDecoration(frag_coord, spv::DecorationBuiltIn, spv::BuiltInFragCoord);
  spv::Id view_index = 0;
  if (into_views) {
    view_index = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_int, "gl_ViewIndex");
    b.addDecoration(view_index, spv::DecorationBuiltIn, spv::BuiltInViewIndex);
    b.addDecoration(view_index, spv::DecorationFlat);
  }
  const spv::Id colour = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_vec4, "colour");
  b.addDecoration(colour, spv::DecorationLocation, 0);
  const spv::Id t_image = b.makeImageType(t_float, spv::Dim2D, false, !into_views, false, 1, spv::ImageFormatUnknown);
  const spv::Id source = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_image, "source");
  b.addDecoration(source, spv::DecorationDescriptorSet, 0);
  b.addDecoration(source, spv::DecorationBinding, 0);
  const spv::Id t_scale = b.makeStructType({t_int, t_int}, "Scale");
  b.addMemberDecoration(t_scale, 0, spv::DecorationOffset, 0);
  b.addMemberDecoration(t_scale, 1, spv::DecorationOffset, 4);
  b.addDecoration(t_scale, spv::DecorationBlock);
  const spv::Id scale_block = b.createVariable(spv::NoPrecision, spv::StorageClassPushConstant, t_scale, "scale");

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelFragment, main, "main");
  entry->addIdOperand(frag_coord);
  if (into_views) entry->addIdOperand(view_index);
  entry->addIdOperand(colour);
  b.addExecutionMode(main, spv::ExecutionModeOriginUpperLeft);

  auto op = [&](spv::Op o, spv::Id l, spv::Id r) { return b.createBinOp(o, t_int, l, r); };
  auto member = [&](int i) {
    return b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, scale_block, {b.makeIntConstant(i)}), spv::NoPrecision);
  };
  const spv::Id coord = b.createLoad(frag_coord, spv::NoPrecision);
  const spv::Id x = b.createUnaryOp(spv::OpConvertFToS, t_int, b.createCompositeExtract(coord, t_float, 0));
  const spv::Id y = b.createUnaryOp(spv::OpConvertFToS, t_int, b.createCompositeExtract(coord, t_float, 1));
  const spv::Id scale = member(0);
  spv::Id at;
  if (into_views) {
    const spv::Id view = b.createLoad(view_index, spv::NoPrecision);
    const spv::Id pixel_row = op(spv::OpIMul, op(spv::OpIMul, op(spv::OpSDiv, y, scale), b.makeIntConstant(2)), scale);
    const spv::Id row = op(spv::OpIAdd, op(spv::OpIAdd, pixel_row, op(spv::OpIMul, view, scale)), op(spv::OpSMod, y, scale));
    at = b.createCompositeConstruct(t_ivec2, {x, row});
  } else {
    const spv::Id pixel_rows = op(spv::OpIMul, scale, b.makeIntConstant(2));
    const spv::Id within = op(spv::OpSMod, y, pixel_rows);
    const spv::Id row = op(spv::OpIAdd, op(spv::OpIMul, op(spv::OpSDiv, y, pixel_rows), scale), op(spv::OpSMod, within, scale));
    const spv::Id layer = op(spv::OpBitwiseAnd, op(spv::OpSDiv, within, scale), member(1));
    at = b.createCompositeConstruct(t_ivec3, {x, row, layer});
  }
  const spv::Id texel = b.createOp(spv::OpImageFetch, t_vec4,
                                   std::vector<spv::IdImmediate>{{true, b.createLoad(source, spv::NoPrecision)}, {true, at},
                                                                 {false, spv::ImageOperandsLodMask}, {true, b.makeIntConstant(0)}});
  b.createStore(texel, colour);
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

// The pass that writes a colour surface's EDRAM words into a depth surface by a draw (CopyColourWords in one pass),
// where the device exports stencil: each fragment reads the colour texel of its row (`shift` rows away) with the
// tile's halves swapped as BuildDepthWordsFragmentShader swaps them, rebuilds the word from the unorm channels
// (k_8_8_8_8: R in the low byte; k_2_10_10_10 when mode & 4: R in the low 10 bits), and converts depth << 8 | stencil
// as depth_word_shader.cpp's modes 4-7 and BuildDepthWordsFragmentShader do, op for op. `layers`: into a 2x surface's
// layers (multiview), a layer's row read from the rows image's row of its sample. In GLSL terms:
//
//   layout(set = 0, binding = 0) uniform texture2D colour;
//   layout(push_constant) uniform Region { uint width, half; int shift; uint mode, scale; };  // mode: 1 float24, 2 unorm host, 4 ten-bit
//   void main() {
//     uint x = uint(gl_FragCoord.x), y = uint(gl_FragCoord.y);
//     if (layers) y = y / scale * 2 * scale + uint(gl_ViewIndex) * scale + y % scale;
//     uint within = x % (2 * half), from = x - within + (within < half ? within + half : within - half);
//     if (from >= width) from = x;
//     vec4 c = texelFetch(colour, ivec2(from, int(y) + shift), 0);
//     bool ten = (mode & 4) != 0;
//     uvec4 q = uvec4(c * (ten ? vec4(1023, 1023, 1023, 3) : vec4(255)) + 0.5);
//     uint word = ten ? q.x | q.y << 10 | q.z << 20 | q.w << 30 : q.x | q.y << 8 | q.z << 16 | q.w << 24;
//     uint d24 = word >> 8;
//     uint f24 = (d24 >> 20) == 0 ? floatBitsToUint(float(d24 & 0xFFFFF) * 0x1p-34) : (d24 << 3) + 0x38000000;
//     uint raw = (mode & 2) != 0 ? ((mode & 1) != 0 ? min(uint(uintBitsToFloat(f24) * 16777215 + 0.5), 0xFFFFFF) : d24)
//                                : ((mode & 1) != 0 ? f24 : floatBitsToUint(float(d24) / 16777215));
//     float u = float(raw & 0xFFFFFF);
//     gl_FragDepth = (mode & 2) != 0 ? u * 0x1p-24 + u * 0x1p-48 : uintBitsToFloat(raw);
//     gl_FragStencilRefARB = int(word & 0xFF);
//   }
std::vector<uint32_t> BuildColourWordsFragmentShader(bool layers) {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);
  if (layers) {
    b.addCapability(spv::CapabilityMultiView);
    b.addExtension("SPV_KHR_multiview");
  }
  b.addCapability(spv::CapabilityStencilExportEXT);
  b.addExtension("SPV_EXT_shader_stencil_export");
  const spv::Id glsl = b.import("GLSL.std.450");

  const spv::Id t_bool = b.makeBoolType();
  const spv::Id t_int = b.makeIntType(32), t_uint = b.makeUintType(32), t_float = b.makeFloatType(32);
  const spv::Id t_vec4 = b.makeVectorType(t_float, 4), t_ivec2 = b.makeVectorType(t_int, 2);

  const spv::Id frag_coord = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_vec4, "gl_FragCoord");
  b.addDecoration(frag_coord, spv::DecorationBuiltIn, spv::BuiltInFragCoord);
  spv::Id view_index = 0;
  if (layers) {
    view_index = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_int, "gl_ViewIndex");
    b.addDecoration(view_index, spv::DecorationBuiltIn, spv::BuiltInViewIndex);
    b.addDecoration(view_index, spv::DecorationFlat);
  }
  const spv::Id frag_depth = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_float, "gl_FragDepth");
  b.addDecoration(frag_depth, spv::DecorationBuiltIn, spv::BuiltInFragDepth);
  const spv::Id frag_stencil = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_int, "gl_FragStencilRefARB");
  b.addDecoration(frag_stencil, spv::DecorationBuiltIn, spv::BuiltInFragStencilRefEXT);

  const spv::Id t_image = b.makeImageType(t_float, spv::Dim2D, false, false, false, 1, spv::ImageFormatUnknown);
  const spv::Id colour = b.createVariable(spv::NoPrecision, spv::StorageClassUniformConstant, t_image, "colour");
  b.addDecoration(colour, spv::DecorationDescriptorSet, 0);
  b.addDecoration(colour, spv::DecorationBinding, 0);
  const spv::Id t_region = b.makeStructType({t_uint, t_uint, t_int, t_uint, t_uint}, "Region");
  for (uint32_t i = 0; i < 5; ++i) b.addMemberDecoration(t_region, i, spv::DecorationOffset, int(4 * i));
  b.addDecoration(t_region, spv::DecorationBlock);
  const spv::Id region = b.createVariable(spv::NoPrecision, spv::StorageClassPushConstant, t_region, "region");

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelFragment, main, "main");
  for (spv::Id v : {frag_coord, frag_depth, frag_stencil}) entry->addIdOperand(v);
  if (layers) entry->addIdOperand(view_index);
  b.addExecutionMode(main, spv::ExecutionModeOriginUpperLeft);
  b.addExecutionMode(main, spv::ExecutionModeDepthReplacing);
  b.addExecutionMode(main, spv::ExecutionModeStencilRefReplacingEXT);

  auto member = [&](int i) {
    return b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, region, {b.makeIntConstant(i)}), spv::NoPrecision);
  };
  auto u = [&](uint32_t v) { return b.makeUintConstant(v); };
  auto op = [&](spv::Op o, spv::Id type, spv::Id l, spv::Id r) { return b.createBinOp(o, type, l, r); };
  auto uop = [&](spv::Op o, spv::Id l, spv::Id r) { return b.createBinOp(o, t_uint, l, r); };
  auto select = [&](spv::Id type, spv::Id condition, spv::Id x, spv::Id y) { return b.createTriOp(spv::OpSelect, type, condition, x, y); };
  auto flag = [&](spv::Id mode, uint32_t bit) { return op(spv::OpINotEqual, t_bool, uop(spv::OpBitwiseAnd, mode, u(bit)), u(0)); };

  const spv::Id width = member(0), half = member(1), shift = member(2), mode = member(3);
  const spv::Id coord = b.createLoad(frag_coord, spv::NoPrecision);
  const spv::Id x = b.createUnaryOp(spv::OpConvertFToU, t_uint, b.createCompositeExtract(coord, t_float, 0));
  spv::Id y = b.createUnaryOp(spv::OpConvertFToU, t_uint, b.createCompositeExtract(coord, t_float, 1));
  if (layers) {
    const spv::Id scale = member(4);
    const spv::Id view = b.createUnaryOp(spv::OpBitcast, t_uint, b.createLoad(view_index, spv::NoPrecision));
    const spv::Id pixel_row = uop(spv::OpIMul, uop(spv::OpIMul, uop(spv::OpUDiv, y, scale), u(2)), scale);
    y = uop(spv::OpIAdd, uop(spv::OpIAdd, pixel_row, uop(spv::OpIMul, view, scale)), uop(spv::OpUMod, y, scale));
  }
  const spv::Id within = uop(spv::OpUMod, x, uop(spv::OpIMul, half, u(2)));
  const spv::Id swapped = select(t_uint, op(spv::OpULessThan, t_bool, within, half), uop(spv::OpIAdd, within, half),
                                 uop(spv::OpISub, within, half));
  const spv::Id paired = uop(spv::OpIAdd, uop(spv::OpISub, x, within), swapped);
  const spv::Id from = select(t_uint, op(spv::OpULessThan, t_bool, paired, width), paired, x);
  const spv::Id at = b.createCompositeConstruct(
      t_ivec2, {b.createUnaryOp(spv::OpBitcast, t_int, from), op(spv::OpIAdd, t_int, b.createUnaryOp(spv::OpBitcast, t_int, y), shift)});
  const spv::Id texel = b.createOp(spv::OpImageFetch, t_vec4,
                                   std::vector<spv::IdImmediate>{{true, b.createLoad(colour, spv::NoPrecision)}, {true, at},
                                                                 {false, spv::ImageOperandsLodMask}, {true, b.makeIntConstant(0)}});
  // The word from the unorm channels, each rounded to its integer.
  const spv::Id ten = flag(mode, 4);
  const spv::Id ten_bits = select(t_float, ten, b.makeFloatConstant(1023.0f), b.makeFloatConstant(255.0f));
  const spv::Id alpha_bits = select(t_float, ten, b.makeFloatConstant(3.0f), b.makeFloatConstant(255.0f));
  const spv::Id channel_shift = select(t_uint, ten, u(10), u(8));
  spv::Id word = u(0);
  for (uint32_t c = 0; c < 4; ++c) {
    const spv::Id value = b.createCompositeExtract(texel, t_float, c);
    const spv::Id scaled = op(spv::OpFAdd, t_float, op(spv::OpFMul, t_float, value, c == 3 ? alpha_bits : ten_bits),
                              b.makeFloatConstant(0.5f));
    const spv::Id q = b.createUnaryOp(spv::OpConvertFToU, t_uint, scaled);
    word = uop(spv::OpBitwiseOr, word, c ? uop(spv::OpShiftLeftLogical, q, uop(spv::OpIMul, channel_shift, u(c))) : q);
  }
  // depth_word_shader.cpp's modes 4-7.
  const spv::Id d24 = uop(spv::OpShiftRightLogical, word, u(8));
  const spv::Id exponent = uop(spv::OpShiftRightLogical, d24, u(20));
  const spv::Id f24_normal = uop(spv::OpIAdd, uop(spv::OpShiftLeftLogical, d24, u(3)), u(0x38000000u));
  const spv::Id f24_denormal = b.createUnaryOp(
      spv::OpBitcast, t_uint,
      op(spv::OpFMul, t_float, b.createUnaryOp(spv::OpConvertUToF, t_float, uop(spv::OpBitwiseAnd, d24, u(0xFFFFF))),
         b.makeFloatConstant(5.820766091346741e-11f)));  // 2^-34
  const spv::Id f24 = select(t_uint, op(spv::OpIEqual, t_bool, exponent, u(0)), f24_denormal, f24_normal);
  const spv::Id unorm_as_float =
      op(spv::OpFDiv, t_float, b.createUnaryOp(spv::OpConvertUToF, t_float, d24), b.makeFloatConstant(16777215.0f));
  const spv::Id f24_scaled = op(spv::OpFAdd, t_float,
                                op(spv::OpFMul, t_float, b.createUnaryOp(spv::OpBitcast, t_float, f24), b.makeFloatConstant(16777215.0f)),
                                b.makeFloatConstant(0.5f));
  const spv::Id f24_unorm =
      b.createBuiltinCall(t_uint, glsl, GLSLstd450UMin, {b.createUnaryOp(spv::OpConvertFToU, t_uint, f24_scaled), u(0xFFFFFF)});
  const spv::Id float24 = flag(mode, 1), unorm = flag(mode, 2);
  const spv::Id raw = select(t_uint, unorm, select(t_uint, float24, f24_unorm, d24),
                             select(t_uint, float24, f24, b.createUnaryOp(spv::OpBitcast, t_uint, unorm_as_float)));
  // BuildDepthWordsFragmentShader's depth.
  const spv::Id value = b.createUnaryOp(spv::OpConvertUToF, t_float, uop(spv::OpBitwiseAnd, raw, u(0xFFFFFF)));
  const spv::Id high = op(spv::OpFMul, t_float, value, b.makeFloatConstant(0x1p-24f));
  const spv::Id low = op(spv::OpFMul, t_float, value, b.makeFloatConstant(0x1p-48f));
  const spv::Id sum = op(spv::OpFAdd, t_float, high, low);
  for (spv::Id id : {high, low, sum}) b.addDecoration(id, spv::DecorationNoContraction);
  b.createStore(select(t_float, unorm, sum, b.createUnaryOp(spv::OpBitcast, t_float, raw)), frag_depth);
  b.createStore(b.createUnaryOp(spv::OpBitcast, t_int, uop(spv::OpBitwiseAnd, word, u(0xFF))), frag_stencil);
  b.makeReturn(true);
  b.leaveFunction();
  std::vector<unsigned int> words;
  b.dump(words);
  return std::vector<uint32_t>(words.begin(), words.end());
}

std::vector<uint32_t> BuildClearFragmentShader(bool depth) {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);
  const spv::Id t_float = b.makeFloatType(32), t_vec4 = b.makeVectorType(t_float, 4);
  const spv::Id t_value = b.makeStructType({t_vec4}, "Value");
  b.addMemberDecoration(t_value, 0, spv::DecorationOffset, 0);
  b.addDecoration(t_value, spv::DecorationBlock);
  const spv::Id value_block = b.createVariable(spv::NoPrecision, spv::StorageClassPushConstant, t_value, "value");
  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelFragment, main, "main");
  b.addExecutionMode(main, spv::ExecutionModeOriginUpperLeft);
  if (!depth) {
    const spv::Id out = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_vec4, "colour");
    b.addDecoration(out, spv::DecorationLocation, 0);
    entry->addIdOperand(out);
    b.createStore(
        b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, value_block, {b.makeIntConstant(0)}), spv::NoPrecision),
        out);
  }
  b.makeReturn(true);
  b.leaveFunction();
  std::vector<unsigned int> words;
  b.dump(words);
  return std::vector<uint32_t>(words.begin(), words.end());
}

}  // namespace any360::gfx::vk
