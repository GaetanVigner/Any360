// The helper stages of a tessellated draw, built as SPIR-V with the vendored glslang builder like the depth copy: a
// vertex shader that turns each index (or adaptive edge factor) into one float for the control shader, and the control
// shader that sets the tessellation levels and hands the patch's control point indices (or patch index) to the
// translated guest vertex shader running as the evaluation stage. In GLSL terms:
//
//   // Vertex shader, control point or patch indices:
//   layout(location = 0) out float value;
//   void main() {
//     uint i = (uint(gl_VertexIndex + vertex_base_index)) & 0xFFFFFF;
//     value = float(clamp(i, vertex_index_min, vertex_index_max));
//   }
//   // Vertex shader, adaptive edge factors (32-bit floats in the index buffer):
//   void main() {
//     value = clamp(uintBitsToFloat(uint(gl_VertexIndex)) + 1.0, tessellation_factor_range_min,
//                   tessellation_factor_range_max);
//   }
//   // Control shader:
//   layout(vertices = N) out;
//   layout(location = 0) in float value[];
//   layout(location = 0) patch out vec4 indices;
//   void main() {
//     if (gl_InvocationID == 0) {
//       adaptive:      indices.x = clamp((gl_PrimitiveID + vertex_base_index) & 0xFFFFFF, min, max);
//                      triangles: outer = (value[1], value[2], value[0]), inner = min of the three;
//                      quads: outer = (value[3], value[0], value[1], value[2]),
//                             inner = (min(value[2], value[0]), min(value[1], value[3]));
//       otherwise:     indices = the inputs (one patch index, or 3 / 4 control point indices);
//                      every level tessellation_factor_range_max.
//     }
//   }
#include <algorithm>
#include <cstdint>
#include <vector>

#include "SPIRV/SpvBuilder.h"

namespace any360::gfx::vk {

struct TessellationConstants {
  uint32_t set, binding;  // the system constants' uniform buffer
  uint32_t vertex_base_index, vertex_index_min, vertex_index_max, factor_min, factor_max;  // member offsets
};

namespace {

struct ConstantsBlock {
  spv::Id variable = spv::NoResult;
  int base = -1, index_min = -1, index_max = -1, factor_min = -1, factor_max = -1;  // member numbers
};

ConstantsBlock DeclareConstants(spv::Builder& b, const TessellationConstants& c) {
  const spv::Id t_int = b.makeIntType(32), t_uint = b.makeUintType(32), t_float = b.makeFloatType(32);
  struct Member {
    uint32_t offset;
    spv::Id type;
    int ConstantsBlock::*slot;
  };
  Member members[5] = {{c.vertex_base_index, t_int, &ConstantsBlock::base},
                       {c.vertex_index_min, t_uint, &ConstantsBlock::index_min},
                       {c.vertex_index_max, t_uint, &ConstantsBlock::index_max},
                       {c.factor_min, t_float, &ConstantsBlock::factor_min},
                       {c.factor_max, t_float, &ConstantsBlock::factor_max}};
  std::sort(std::begin(members), std::end(members), [](const Member& a, const Member& m) { return a.offset < m.offset; });
  std::vector<spv::Id> types;
  for (const Member& m : members) types.push_back(m.type);
  const spv::Id t_block = b.makeStructType(types, "XeSystemConstants");
  ConstantsBlock block;
  for (int i = 0; i < 5; ++i) {
    b.addMemberDecoration(t_block, unsigned(i), spv::DecorationOffset, int(members[i].offset));
    block.*members[i].slot = i;
  }
  b.addDecoration(t_block, spv::DecorationBlock);
  block.variable = b.createVariable(spv::NoPrecision, spv::StorageClassUniform, t_block, "xe_system_cbuffer");
  b.addDecoration(block.variable, spv::DecorationDescriptorSet, int(c.set));
  b.addDecoration(block.variable, spv::DecorationBinding, int(c.binding));
  return block;
}

spv::Id LoadMember(spv::Builder& b, const ConstantsBlock& block, int member) {
  return b.createLoad(b.createAccessChain(spv::StorageClassUniform, block.variable, {b.makeIntConstant(member)}),
                      spv::NoPrecision);
}

spv::Id UClamp(spv::Builder& b, spv::Id value, spv::Id low, spv::Id high) {
  const spv::Id t_bool = b.makeBoolType(), t_uint = b.makeUintType(32);
  value = b.createTriOp(spv::OpSelect, t_uint, b.createBinOp(spv::OpULessThan, t_bool, value, low), low, value);
  return b.createTriOp(spv::OpSelect, t_uint, b.createBinOp(spv::OpUGreaterThan, t_bool, value, high), high, value);
}

spv::Id FMin(spv::Builder& b, spv::Id x, spv::Id y) {
  const spv::Id t_bool = b.makeBoolType(), t_float = b.makeFloatType(32);
  return b.createTriOp(spv::OpSelect, t_float, b.createBinOp(spv::OpFOrdLessThan, t_bool, y, x), y, x);
}

spv::Id FMax(spv::Builder& b, spv::Id x, spv::Id y) {
  const spv::Id t_bool = b.makeBoolType(), t_float = b.makeFloatType(32);
  return b.createTriOp(spv::OpSelect, t_float, b.createBinOp(spv::OpFOrdGreaterThan, t_bool, y, x), y, x);
}

// (value + vertex_base_index) & 0xFFFFFF, clamped to the index range.
spv::Id OffsetIndex(spv::Builder& b, const ConstantsBlock& block, spv::Id value_int) {
  const spv::Id t_int = b.makeIntType(32), t_uint = b.makeUintType(32);
  const spv::Id sum = b.createBinOp(spv::OpIAdd, t_int, value_int, LoadMember(b, block, block.base));
  const spv::Id masked = b.createBinOp(spv::OpBitwiseAnd, t_uint, b.createUnaryOp(spv::OpBitcast, t_uint, sum),
                                       b.makeUintConstant(0xFFFFFF));
  return UClamp(b, masked, LoadMember(b, block, block.index_min), LoadMember(b, block, block.index_max));
}

std::vector<uint32_t> Finish(spv::Builder& b) {
  b.makeReturn(true);
  b.leaveFunction();
  std::vector<unsigned int> words;
  b.dump(words);
  return std::vector<uint32_t>(words.begin(), words.end());
}

}  // namespace

std::vector<uint32_t> BuildTessellationVertexShader(bool adaptive, const TessellationConstants& constants) {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);
  const spv::Id t_int = b.makeIntType(32), t_float = b.makeFloatType(32);
  const ConstantsBlock block = DeclareConstants(b, constants);
  const spv::Id vertex_index = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_int, "gl_VertexIndex");
  b.addDecoration(vertex_index, spv::DecorationBuiltIn, spv::BuiltInVertexIndex);
  const spv::Id out_value = b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_float, "xe_out_value");
  b.addDecoration(out_value, spv::DecorationLocation, 0);

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelVertex, main, "main");
  entry->addIdOperand(vertex_index);
  entry->addIdOperand(out_value);
  const spv::Id index = b.createLoad(vertex_index, spv::NoPrecision);
  spv::Id value;
  if (adaptive) {
    value = b.createBinOp(spv::OpFAdd, t_float, b.createUnaryOp(spv::OpBitcast, t_float, index), b.makeFloatConstant(1.0f));
    value = FMax(b, value, LoadMember(b, block, block.factor_min));
    value = FMin(b, value, LoadMember(b, block, block.factor_max));
  } else {
    value = b.createUnaryOp(spv::OpConvertUToF, t_float, OffsetIndex(b, block, index));
  }
  b.createStore(value, out_value);
  return Finish(b);
}

std::vector<uint32_t> BuildTessellationControlShader(bool quads, bool adaptive, uint32_t inputs, uint32_t outputs,
                                                     const TessellationConstants& constants) {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityTessellation);
  const spv::Id t_bool = b.makeBoolType(), t_int = b.makeIntType(32);
  const spv::Id t_float = b.makeFloatType(32), t_vec4 = b.makeVectorType(t_float, 4);
  const ConstantsBlock block = DeclareConstants(b, constants);
  const spv::Id t_inputs = b.makeArrayType(t_float, b.makeUintConstant(32), 0);
  const spv::Id in_values = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_inputs, "xe_input_value");
  b.addDecoration(in_values, spv::DecorationLocation, 0);
  const spv::Id invocation = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_int, "gl_InvocationID");
  b.addDecoration(invocation, spv::DecorationBuiltIn, spv::BuiltInInvocationId);
  spv::Id primitive = spv::NoResult;
  if (adaptive) {
    primitive = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_int, "gl_PrimitiveID");
    b.addDecoration(primitive, spv::DecorationBuiltIn, spv::BuiltInPrimitiveId);
  }
  const spv::Id outer = b.createVariable(spv::NoPrecision, spv::StorageClassOutput,
                                         b.makeArrayType(t_float, b.makeUintConstant(4), 0), "gl_TessLevelOuter");
  b.addDecoration(outer, spv::DecorationBuiltIn, spv::BuiltInTessLevelOuter);
  b.addDecoration(outer, spv::DecorationPatch);
  const spv::Id inner = b.createVariable(spv::NoPrecision, spv::StorageClassOutput,
                                         b.makeArrayType(t_float, b.makeUintConstant(2), 0), "gl_TessLevelInner");
  b.addDecoration(inner, spv::DecorationBuiltIn, spv::BuiltInTessLevelInner);
  b.addDecoration(inner, spv::DecorationPatch);
  const spv::Id out_indices =
      b.createVariable(spv::NoPrecision, spv::StorageClassOutput, t_vec4, "xe_out_patch_control_point_indices");
  b.addDecoration(out_indices, spv::DecorationLocation, 0);
  b.addDecoration(out_indices, spv::DecorationPatch);

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelTessellationControl, main, "main");
  for (spv::Id id : {in_values, invocation, outer, inner, out_indices}) entry->addIdOperand(id);
  if (adaptive) entry->addIdOperand(primitive);
  b.addExecutionMode(main, spv::ExecutionModeOutputVertices, int(outputs));

  const spv::Id first =
      b.createBinOp(spv::OpIEqual, t_bool, b.createLoad(invocation, spv::NoPrecision), b.makeIntConstant(0));
  spv::Builder::If if_first(first, spv::SelectionControlMaskNone, b);
  {
    auto input = [&](uint32_t i) {
      return b.createLoad(b.createAccessChain(spv::StorageClassInput, in_values, {b.makeIntConstant(int(i))}),
                          spv::NoPrecision);
    };
    auto set_level = [&](spv::Id array, uint32_t i, spv::Id value) {
      b.createStore(value, b.createAccessChain(spv::StorageClassOutput, array, {b.makeIntConstant(int(i))}));
    };
    spv::Id components[4] = {b.makeFloatConstant(0.0f), b.makeFloatConstant(0.0f), b.makeFloatConstant(0.0f),
                             b.makeFloatConstant(0.0f)};
    if (adaptive) {
      components[0] = b.createUnaryOp(spv::OpConvertUToF, t_float,
                                      OffsetIndex(b, block, b.createLoad(primitive, spv::NoPrecision)));
      if (quads) {
        const spv::Id v0 = input(0), v1 = input(1), v2 = input(2), v3 = input(3);
        set_level(outer, 0, v3), set_level(outer, 1, v0), set_level(outer, 2, v1), set_level(outer, 3, v2);
        set_level(inner, 0, FMin(b, v2, v0)), set_level(inner, 1, FMin(b, v1, v3));
      } else {
        const spv::Id v0 = input(0), v1 = input(1), v2 = input(2);
        set_level(outer, 0, v1), set_level(outer, 1, v2), set_level(outer, 2, v0);
        set_level(inner, 0, FMin(b, FMin(b, v2, v1), v0));
      }
    } else {
      for (uint32_t i = 0; i < inputs && i < 4; ++i) components[i] = input(i);
      const spv::Id factor = LoadMember(b, block, block.factor_max);
      for (uint32_t i = 0; i < (quads ? 4u : 3u); ++i) set_level(outer, i, factor);
      for (uint32_t i = 0; i < (quads ? 2u : 1u); ++i) set_level(inner, i, factor);
    }
    b.createStore(b.createCompositeConstruct(t_vec4, {components[0], components[1], components[2], components[3]}),
                  out_indices);
  }
  if_first.makeEndIf();
  return Finish(b);
}

}  // namespace any360::gfx::vk
