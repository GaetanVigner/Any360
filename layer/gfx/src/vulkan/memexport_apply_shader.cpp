// The compute shader that writes logged memory exports into video memory again (ApplyMemExportLogs): over a range of
// guest memory a batch has just uploaded from the CPU's copy while an earlier batch's exports into it had not landed
// there yet. One invocation a logged invocation, one of its entries a dispatch (`k`, in the order the shader made
// them); each entry's bits replaced atomically (other invocations may write other bits of the word). Built as SPIR-V
// with the vendored glslang builder like the depth copy. In GLSL terms:
//
//   layout(local_size_x = 64) in;
//   layout(set = 0, binding = 0) buffer Log { uint log[]; };
//   layout(set = 0, binding = 1) buffer Memory { uint memory[]; };
//   layout(push_constant) uniform Apply { uint first, invocations, stride, k, begin, end; };  // dwords
//   void main() {
//     uint i = gl_GlobalInvocationID.x;
//     if (i < invocations) {
//       uint e = first + (i * stride + k) * 3, mask = log[e + 2], address = log[e];
//       if (mask != 0 && address >= begin && address < end) {
//         atomicAnd(memory[address], ~mask);
//         atomicOr(memory[address], log[e + 1] & mask);
//       }
//     }
//   }
#include <cstdint>
#include <vector>

#include "SPIRV/SpvBuilder.h"

namespace any360::gfx::vk {

std::vector<uint32_t> BuildMemExportApplyShader() {
  spv::SpvBuildLogger logger;
  spv::Builder b(0x10000, 0, &logger);  // SPIR-V 1.0
  b.setMemoryModel(spv::AddressingModelLogical, spv::MemoryModelGLSL450);
  b.addCapability(spv::CapabilityShader);

  const spv::Id t_bool = b.makeBoolType();
  const spv::Id t_uint = b.makeUintType(32);
  const spv::Id t_uvec3 = b.makeVectorType(t_uint, 3);

  const spv::Id global_id = b.createVariable(spv::NoPrecision, spv::StorageClassInput, t_uvec3, "gl_GlobalInvocationID");
  b.addDecoration(global_id, spv::DecorationBuiltIn, spv::BuiltInGlobalInvocationId);
  const spv::Id t_array = b.makeRuntimeArray(t_uint);
  b.addDecoration(t_array, spv::DecorationArrayStride, 4);
  const spv::Id t_data = b.makeStructType({t_array}, "Data");
  b.addMemberDecoration(t_data, 0, spv::DecorationOffset, 0);
  b.addDecoration(t_data, spv::DecorationBufferBlock);
  const spv::Id log = b.createVariable(spv::NoPrecision, spv::StorageClassUniform, t_data, "log");
  b.addDecoration(log, spv::DecorationDescriptorSet, 0);
  b.addDecoration(log, spv::DecorationBinding, 0);
  const spv::Id memory = b.createVariable(spv::NoPrecision, spv::StorageClassUniform, t_data, "memory");
  b.addDecoration(memory, spv::DecorationDescriptorSet, 0);
  b.addDecoration(memory, spv::DecorationBinding, 1);
  const spv::Id t_apply = b.makeStructType({t_uint, t_uint, t_uint, t_uint, t_uint, t_uint}, "Apply");
  for (unsigned i = 0; i < 6; ++i) b.addMemberDecoration(t_apply, i, spv::DecorationOffset, int(4 * i));
  b.addDecoration(t_apply, spv::DecorationBlock);
  const spv::Id apply = b.createVariable(spv::NoPrecision, spv::StorageClassPushConstant, t_apply, "apply");

  spv::Function* main = b.makeEntryPoint("main");
  spv::Instruction* entry = b.addEntryPoint(spv::ExecutionModelGLCompute, main, "main");
  entry->addIdOperand(global_id);
  b.addExecutionMode(main, spv::ExecutionModeLocalSize, 64, 1, 1);

  const spv::Id int0 = b.makeIntConstant(0);
  auto member = [&](int index) {
    return b.createLoad(b.createAccessChain(spv::StorageClassPushConstant, apply, {b.makeIntConstant(index)}),
                        spv::NoPrecision);
  };
  auto u = [&](uint32_t value) { return b.makeUintConstant(value); };
  auto op = [&](spv::Op o, spv::Id x, spv::Id y) { return b.createBinOp(o, t_uint, x, y); };
  auto at = [&](spv::Id buffer, spv::Id index) { return b.createAccessChain(spv::StorageClassUniform, buffer, {int0, index}); };
  auto test = [&](spv::Op o, spv::Id x, spv::Id y) { return b.createBinOp(o, t_bool, x, y); };

  const spv::Id i = b.createCompositeExtract(b.createLoad(global_id, spv::NoPrecision), t_uint, 0);
  spv::Builder::If if_inside(test(spv::OpULessThan, i, member(1)), spv::SelectionControlMaskNone, b);
  {
    const spv::Id e = op(spv::OpIAdd, member(0),
                         op(spv::OpIMul, op(spv::OpIAdd, op(spv::OpIMul, i, member(2)), member(3)), u(3)));
    const spv::Id mask = b.createLoad(at(log, op(spv::OpIAdd, e, u(2))), spv::NoPrecision);
    const spv::Id address = b.createLoad(at(log, e), spv::NoPrecision);
    const spv::Id applies = b.createBinOp(
        spv::OpLogicalAnd, t_bool, test(spv::OpINotEqual, mask, u(0)),
        b.createBinOp(spv::OpLogicalAnd, t_bool, test(spv::OpUGreaterThanEqual, address, member(4)),
                      test(spv::OpULessThan, address, member(5))));
    spv::Builder::If if_applies(applies, spv::SelectionControlMaskNone, b);
    {
      const spv::Id value = b.createLoad(at(log, op(spv::OpIAdd, e, u(1))), spv::NoPrecision);
      const spv::Id word = at(memory, address);
      const spv::Id scope = u(spv::ScopeDevice), semantics = u(spv::MemorySemanticsMaskNone);
      b.createOp(spv::OpAtomicAnd, t_uint, std::vector<spv::Id>{word, scope, semantics, b.createUnaryOp(spv::OpNot, t_uint, mask)});
      b.createOp(spv::OpAtomicOr, t_uint, std::vector<spv::Id>{word, scope, semantics, op(spv::OpBitwiseAnd, value, mask)});
    }
    if_applies.makeEndIf();
  }
  if_inside.makeEndIf();
  b.makeReturn(true);
  b.leaveFunction();

  std::vector<unsigned int> words;
  b.dump(words);
  return std::vector<uint32_t>(words.begin(), words.end());
}

}  // namespace any360::gfx::vk
