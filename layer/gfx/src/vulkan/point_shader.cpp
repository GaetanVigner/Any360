// The corners of a guest point: the translated vertex shader runs once a point (point_in_geometry_shader) and this
// geometry shader makes the point's square, the way the translator's own strip expansion does (same order, same
// arithmetic: the same bits). Built as SPIR-V with the vendored glslang builder. In GLSL terms:
//
//   layout(points) in;
//   layout(triangle_strip, max_vertices = 4) out;
//   layout(location = 0..N-1) in vec4 in_interpolator[];   layout(location = N) in vec2 radius[];  // clip space
//   layout(location = 0..N-1) out vec4 out_interpolator;   layout(location = N) out vec2 coordinates;  // when read
//   void main() {
//     if (radius[0].x == 0.0 || radius[0].y == 0.0) return;  // covers nothing
//     for (uint i = 0; i < 4; ++i) {  // top left, bottom left, top right, bottom right
//       bvec2 positive = bvec2(i & 2, i & 1);
//       gl_Position = vec4(gl_in[0].gl_Position.xy + mix(-radius[0], radius[0], positive), gl_in[0].gl_Position.zw);
//       coordinates = vec2(positive);
//       out_interpolator = in_interpolator[0];
//       EmitVertex();
//     }
//     EndPrimitive();
//   }
#include <cstdint>
#include <memory>
#include <vector>

#include "SPIRV/SpvBuilder.h"

namespace any360::gfx::vk {

std::vector<uint32_t> BuildPointShader(uint32_t interpolators, bool coordinates) {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityGeometry);
  const spv::Id t_bool = b.makeBoolType(), t_float = b.makeFloatType(32);
  const spv::Id t_vec2 = b.makeVectorType(t_float, 2), t_vec4 = b.makeVectorType(t_float, 4);
  const spv::Id one = b.makeUintConstant(1), zero_index = b.makeIntConstant(0);
  std::vector<spv::Id> interface;

  auto per_vertex = [&](const char* name) {
    const spv::Id block = b.makeStructType({t_vec4}, name);
    b.addMemberDecoration(block, 0, spv::DecorationBuiltIn, spv::BuiltInPosition);
    b.addDecoration(block, spv::DecorationBlock);
    return block;
  };
  auto variable = [&](spv::StorageClass storage, spv::Id type, const char* name, int location) {
    const spv::Id id = b.createVariable(spv::NoPrecision, storage, type, name);
    if (location >= 0) b.addDecoration(id, spv::DecorationLocation, location);
    if (storage == spv::StorageClassOutput) b.addDecoration(id, spv::DecorationInvariant);
    interface.push_back(id);
    return id;
  };
  const spv::Id in_vertex =
      variable(spv::StorageClassInput, b.makeArrayType(per_vertex("gl_PerVertexIn"), one, 0), "gl_in", -1);
  const spv::Id in_radius =
      variable(spv::StorageClassInput, b.makeArrayType(t_vec2, one, 0), "xe_in_point_radius", int(interpolators));
  const spv::Id out_vertex = variable(spv::StorageClassOutput, per_vertex("gl_PerVertexOut"), "gl_out", -1);
  const spv::Id out_coordinates =
      coordinates ? variable(spv::StorageClassOutput, t_vec2, "xe_out_point_coordinates", int(interpolators)) : spv::NoResult;
  std::vector<spv::Id> in_interpolators, out_interpolators;
  for (uint32_t i = 0; i < interpolators; ++i) {
    in_interpolators.push_back(
        variable(spv::StorageClassInput, b.makeArrayType(t_vec4, one, 0), "xe_in_interpolator", int(i)));
    out_interpolators.push_back(variable(spv::StorageClassOutput, t_vec4, "xe_out_interpolator", int(i)));
  }

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelGeometry, main, "main");
  for (spv::Id id : interface) entry->addIdOperand(id);
  b.addExecutionMode(main, spv::ExecutionModeInputPoints);
  b.addExecutionMode(main, spv::ExecutionModeInvocations, 1);
  b.addExecutionMode(main, spv::ExecutionModeOutputTriangleStrip);
  b.addExecutionMode(main, spv::ExecutionModeOutputVertices, 4);

  const spv::Id center = b.createLoad(
      b.createAccessChain(spv::StorageClassInput, in_vertex, {zero_index, b.makeIntConstant(0)}), spv::NoPrecision);
  const spv::Id radius =
      b.createLoad(b.createAccessChain(spv::StorageClassInput, in_radius, {zero_index}), spv::NoPrecision);
  spv::Id at[4], r[2];
  for (unsigned i = 0; i < 4; ++i) at[i] = b.createCompositeExtract(center, t_float, i);
  for (unsigned i = 0; i < 2; ++i) r[i] = b.createCompositeExtract(radius, t_float, i);
  std::vector<spv::Id> passed;
  for (spv::Id in : in_interpolators) {
    passed.push_back(b.createLoad(b.createAccessChain(spv::StorageClassInput, in, {zero_index}), spv::NoPrecision));
  }

  // Unordered: a NaN radius draws whatever the strip's NaN corners draw.
  const spv::Id zero = b.makeFloatConstant(0.0f), unit = b.makeFloatConstant(1.0f);
  const spv::Id covers = b.createBinOp(spv::OpLogicalAnd, t_bool, b.createBinOp(spv::OpFUnordNotEqual, t_bool, r[0], zero),
                                       b.createBinOp(spv::OpFUnordNotEqual, t_bool, r[1], zero));
  spv::Builder::If if_covers(covers, spv::SelectionControlMaskNone, b);
  for (uint32_t corner = 0; corner < 4; ++corner) {
    const bool positive[2] = {(corner & 2) != 0, (corner & 1) != 0};
    spv::Id xy[2];
    for (uint32_t i = 0; i < 2; ++i) {
      xy[i] = b.createBinOp(positive[i] ? spv::OpFAdd : spv::OpFSub, t_float, at[i], r[i]);  // at - r is at + -r
      b.addDecoration(xy[i], spv::DecorationNoContraction);
    }
    b.createStore(b.createCompositeConstruct(t_vec4, {xy[0], xy[1], at[2], at[3]}),
                  b.createAccessChain(spv::StorageClassOutput, out_vertex, {b.makeIntConstant(0)}));
    if (coordinates) {
      b.createStore(b.makeCompositeConstant(t_vec2, {positive[0] ? unit : zero, positive[1] ? unit : zero}), out_coordinates);
    }
    for (size_t i = 0; i < passed.size(); ++i) b.createStore(passed[i], out_interpolators[i]);
    b.createNoResultOp(spv::OpEmitVertex);
  }
  b.createNoResultOp(spv::OpEndPrimitive);
  if_covers.makeEndIf();
  b.makeReturn(true);
  b.leaveFunction();
  std::vector<unsigned int> words;
  b.dump(words);
  return std::vector<uint32_t>(words.begin(), words.end());
}

}  // namespace any360::gfx::vk
