// gfx_shader_tests: smoke test of the vendored Xenos microcode -> SPIR-V translator (any360_xenos_shader).
//
// Hand-assembles tiny Xenos shaders (no game data): the control flow and ALU words are packed from the bit layouts of
// ucode.h's ControlFlowExecInstruction / ControlFlowAllocInstruction / AluInstruction, then decoded back through those
// structures' accessors to prove the encoding matches. Each shader is analyzed and translated the way the SDK's Vulkan
// pipeline cache requests it (Shader::AnalyzeUcode, then SpirvShaderTranslator::TranslateAnalyzedShader on the
// translation of GetDefault{Vertex,Pixel}ShaderModification), and the result is checked to be a plausible SPIR-V
// module. The words are written next to the executable (smoke_*.spv) for feeding to a Vulkan driver.
//
//   gfx_shader_tests [output directory]
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include <rex/graphics/format/ucode.h>
#include <rex/graphics/pipeline/shader/spirv.h>
#include <rex/graphics/pipeline/shader/spirv_translator.h>
#include <rex/string/buffer.h>

#include "ucode_encode.h"

namespace {

using namespace rex::graphics;
namespace uc = rex::graphics::ucode;

int g_failures = 0;

void Check(bool ok, const std::string& what) {
    if (!ok) {
        ++g_failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

// The encoders (control flow, vector ALU, vertex fetch) are shared with gfx_render_tests.
using namespace any360::gfx::test;

// Decodes the words back through ucode.h's structures and checks they say what the encoders meant.
void CheckDecode(const std::vector<uint32_t>& words, uc::AllocType alloc, uint32_t export_reg, AluOperand src,
                 const std::string& name) {
    uc::ControlFlowInstruction cf[2];
    uc::UnpackControlFlowInstructions(words.data(), cf);
    Check(cf[0].opcode() == uc::ControlFlowOpcode::kAlloc, name + ": cf0 decodes as alloc");
    Check(cf[0].alloc.alloc_type() == alloc, name + ": cf0 alloc type");
    Check(cf[1].opcode() == uc::ControlFlowOpcode::kExecEnd, name + ": cf1 decodes as exece");
    Check(cf[1].exec.address() == 1 && cf[1].exec.count() == 1 && cf[1].exec.sequence() == 0,
          name + ": cf1 exec address/count/sequence");
    Check(cf[1].exec.is_predicate_clean(), name + ": cf1 predicate clean");
    uc::AluInstruction alu;
    static_assert(sizeof(alu) == 3 * sizeof(uint32_t));
    std::memcpy(&alu, words.data() + 3, sizeof(alu));
    Check(alu.is_export() && alu.vector_dest() == export_reg, name + ": alu exports to the expected register");
    Check(alu.vector_opcode() == uc::AluVectorOpcode::kMax, name + ": alu vector opcode is max");
    Check(alu.scalar_opcode() == uc::AluScalarOpcode::kRetainPrev && alu.scalar_write_mask() == 0,
          name + ": alu scalar unit idle");
    Check(alu.vector_write_mask() == 0b1111, name + ": alu writes xyzw");
    Check(alu.src_is_temp(1) == src.is_temp && alu.src_is_temp(2) == src.is_temp, name + ": alu operand kinds");
    Check(alu.src_reg(1) == src.reg && alu.src_reg(2) == src.reg, name + ": alu operand registers");
    Check(alu.src_swizzle(1) == 0 && alu.src_swizzle(2) == 0, name + ": alu identity swizzles");
}

// ---- Translation ---------------------------------------------------------------------------------------------------

struct Result {
    bool translated = false;
    std::vector<uint32_t> spirv;
};

// Vertex shader modification beyond the default: the host vertex shader type and the user clip planes.
struct VertexVariant {
    Shader::HostVertexShaderType host_type = Shader::HostVertexShaderType::kVertex;
    uint32_t user_clip_planes = 0;
    bool user_clip_planes_cull = false;
};

Result Translate(SpirvShaderTranslator& translator, xenos::ShaderType type, const std::vector<uint32_t>& words,
                 uint64_t hash, const std::string& name, const VertexVariant& variant = {}) {
    Result result;
    // The SDK's pipeline cache hands the guest (big-endian) ucode to the Shader; ours is host-endian.
    SpirvShader shader(type, hash, words.data(), words.size(), std::endian::native);
    rex::string::StringBuffer disasm;
    shader.AnalyzeUcode(disasm);
    Check(shader.is_ucode_analyzed(), name + ": ucode analyzed");
    Check(!shader.ucode_disassembly().empty(), name + ": ucode disassembly produced");

    // Default modification bits, as VulkanPipelineCache::GetCurrent{Vertex,Pixel}ShaderModification start from
    // (SQ_PROGRAM_CNTL num_reg 0: no dynamic register addressing in these shaders anyway).
    uint64_t modification =
        type == xenos::ShaderType::kVertex
            ? translator.GetDefaultVertexShaderModification(shader.GetDynamicAddressableRegisterCount(0),
                                                            variant.host_type)
            : translator.GetDefaultPixelShaderModification(shader.GetDynamicAddressableRegisterCount(0));
    if (type == xenos::ShaderType::kVertex) {
        SpirvShaderTranslator::Modification vertex_modification(modification);
        vertex_modification.vertex.user_clip_plane_count = variant.user_clip_planes;
        vertex_modification.vertex.user_clip_plane_cull = variant.user_clip_planes_cull ? 1 : 0;
        modification = vertex_modification.value;
    }
    Shader::Translation& translation = *shader.GetOrCreateTranslation(modification);
    result.translated = translator.TranslateAnalyzedShader(translation);
    Check(result.translated, name + ": TranslateAnalyzedShader reports success");
    Check(translation.is_translated() && translation.is_valid(), name + ": translation marked translated and valid");

    const std::vector<uint8_t>& binary = translation.translated_binary();
    Check(!binary.empty() && binary.size() % 4 == 0, name + ": SPIR-V is a non-empty whole number of words");
    result.spirv.resize(binary.size() / 4);
    if (!binary.empty()) std::memcpy(result.spirv.data(), binary.data(), result.spirv.size() * 4);
    if (result.spirv.size() >= 5) {
        const uint32_t* w = result.spirv.data();
        Check(w[0] == 0x07230203u, name + ": SPIR-V magic");
        uint32_t major = (w[1] >> 16) & 0xFF, minor = (w[1] >> 8) & 0xFF;
        Check(major == 1 && minor <= 6 && (w[1] & 0xFF0000FFu) == 0, name + ": SPIR-V version word");
        Check(w[2] >> 16 == SpirvShaderTranslator::kSpirvMagicToolId, name + ": generator is the Xenos translator");
        Check(w[3] > 1 && w[3] < 0x100000, name + ": SPIR-V id bound is sane");
        Check(w[4] == 0, name + ": SPIR-V schema word is 0");
    } else {
        Check(false, name + ": SPIR-V has a 5-word header");
    }
    return result;
}

// Variables in Function and Private storage whose type is, or contains, an array decorated with ArrayStride: an
// explicit layout decoration spirv-val refuses there (VUID-StandaloneSpirv-None-10684).
uint32_t CountLaidOutUnlaidOutVariables(const std::vector<uint32_t>& spirv) {
    constexpr uint32_t kOpDecorate = 71, kOpTypeArray = 28, kOpTypeStruct = 30, kOpTypePointer = 32, kOpVariable = 59;
    constexpr uint32_t kDecorationArrayStride = 6, kStorageClassPrivate = 6, kStorageClassFunction = 7;
    std::vector<bool> strided;
    std::vector<std::vector<uint32_t>> contained;
    std::vector<uint32_t> pointee;
    std::vector<uint32_t> unlaid_out_variable_types;
    const uint32_t bound = spirv.size() >= 5 ? spirv[3] : 0;
    strided.resize(bound);
    contained.resize(bound);
    pointee.resize(bound);
    for (size_t i = 5; i < spirv.size();) {
        const uint32_t count = spirv[i] >> 16, opcode = spirv[i] & 0xFFFF;
        if (!count || i + count > spirv.size()) break;
        const uint32_t* op = &spirv[i];
        if (opcode == kOpDecorate && count >= 3 && op[2] == kDecorationArrayStride && op[1] < bound) {
            strided[op[1]] = true;
        } else if (opcode == kOpTypeArray && count >= 3 && op[1] < bound) {
            contained[op[1]].push_back(op[2]);
        } else if (opcode == kOpTypeStruct && count >= 2 && op[1] < bound) {
            contained[op[1]].assign(op + 2, op + count);
        } else if (opcode == kOpTypePointer && count >= 4 && op[1] < bound) {
            pointee[op[1]] = op[3];
        } else if (opcode == kOpVariable && count >= 4 &&
                   (op[3] == kStorageClassFunction || op[3] == kStorageClassPrivate) && op[1] < bound) {
            unlaid_out_variable_types.push_back(pointee[op[1]]);
        }
        i += count;
    }
    uint32_t variables = 0;
    for (uint32_t type : unlaid_out_variable_types) {
        std::vector<uint32_t> pending{type};
        bool found = false;
        while (!pending.empty() && !found) {
            const uint32_t id = pending.back();
            pending.pop_back();
            if (id >= bound) continue;
            found = strided[id];
            pending.insert(pending.end(), contained[id].begin(), contained[id].end());
        }
        variables += found ? 1 : 0;
    }
    return variables;
}

void WriteSpv(const std::filesystem::path& dir, const char* file, const std::vector<uint32_t>& words) {
    std::filesystem::path path = dir / file;
    FILE* f = std::fopen(path.string().c_str(), "wb");
    if (!f) {
        Check(false, "open " + path.string());
        return;
    }
    std::fwrite(words.data(), sizeof(uint32_t), words.size(), f);
    std::fclose(f);
}

}  // namespace

int main(int argc, char** argv) {
    std::filesystem::path out_dir =
        argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::absolute(argv[0]).parent_path();

    const uint32_t kPosition = uint32_t(uc::ExportRegister::kVSPosition);
    const uint32_t kColor0 = uint32_t(uc::ExportRegister::kPSColor0);

    // (a) Vertex shaders: oPos = c0 (float constant), and oPos = r0 (temp register; r0.x holds the vertex index).
    AluOperand c0{0, false}, r0{0, true};
    std::vector<uint32_t> vs_const = BuildSingleExportShader(uc::AllocType::kVsPosition, kPosition, c0);
    std::vector<uint32_t> vs_reg = BuildSingleExportShader(uc::AllocType::kVsPosition, kPosition, r0);
    // (b) Pixel shader: oC0 = c0.
    std::vector<uint32_t> ps_const = BuildSingleExportShader(uc::AllocType::kPsColors, kColor0, c0);
    CheckDecode(vs_const, uc::AllocType::kVsPosition, kPosition, c0, "vs_const");
    CheckDecode(vs_reg, uc::AllocType::kVsPosition, kPosition, r0, "vs_reg");
    CheckDecode(ps_const, uc::AllocType::kPsColors, kColor0, c0, "ps_const");

    // Host render target path (no fragment shader interlock), every feature on (SPIR-V 1.5) - what a desktop
    // Vulkan 1.2+ device yields through the SDK's Features(VulkanDevice*).
    SpirvShaderTranslator full(SpirvShaderTranslator::Features(true), true, true, false);
    Result vs_full = Translate(full, xenos::ShaderType::kVertex, vs_const, 0x5A0001, "vs_const/full");
    Result vs_reg_full = Translate(full, xenos::ShaderType::kVertex, vs_reg, 0x5A0002, "vs_reg/full");
    Result ps_full = Translate(full, xenos::ShaderType::kPixel, ps_const, 0x5A0003, "ps_const/full");

    // Minimum features (SPIR-V 1.0, no optional capabilities).
    SpirvShaderTranslator minimal(SpirvShaderTranslator::Features(false), false, false, false);
    Result vs_min = Translate(minimal, xenos::ShaderType::kVertex, vs_const, 0x5A0001, "vs_const/min");
    Result ps_min = Translate(minimal, xenos::ShaderType::kPixel, ps_const, 0x5A0003, "ps_const/min");
    if (vs_min.spirv.size() >= 2) Check(vs_min.spirv[1] == 0x00010000u, "vs_const/min: SPIR-V 1.0");
    if (vs_full.spirv.size() >= 2) Check(vs_full.spirv[1] == 0x00010500u, "vs_const/full: SPIR-V 1.5");

    // EDRAM through fragment shader interlock (the render-backend emulation in spirv_translator_rb.cpp).
    SpirvShaderTranslator fsi(SpirvShaderTranslator::Features(true), true, true, true);
    Result ps_fsi = Translate(fsi, xenos::ShaderType::kPixel, ps_const, 0x5A0003, "ps_const/fsi");
    std::vector<uint8_t> depth_only = fsi.CreateDepthOnlyFragmentShader();
    Check(depth_only.size() >= 20 && depth_only.size() % 4 == 0, "fsi: depth-only fragment shader produced");

    // Vertex fetches keep their address within the 512 MB of physical memory the shared memory binding holds: the
    // dword address is masked with 2^27 - 1 before the load (a read past the buffer is undefined in Vulkan; the
    // rendered effect is gfx_render_tests' "vertex fetch past 512 MB").
    {
        Result fetch = Translate(full, xenos::ShaderType::kVertex, BuildFetchPositionShader(), 0x5A0004, "vs_fetch/full");
        uint32_t mask_id = 0;
        bool masked = false;
        for (size_t i = 5; i < fetch.spirv.size();) {
            const uint32_t count = fetch.spirv[i] >> 16, opcode = fetch.spirv[i] & 0xFFFF;
            if (!count || i + count > fetch.spirv.size()) break;
            if (opcode == 43 /* OpConstant */ && count == 4 && fetch.spirv[i + 3] == (1u << 27) - 1) {
                mask_id = fetch.spirv[i + 2];
            }
            if (opcode == 199 /* OpBitwiseAnd */ && count == 5 && mask_id &&
                (fetch.spirv[i + 3] == mask_id || fetch.spirv[i + 4] == mask_id)) {
                masked = true;
            }
            i += count;
        }
        Check(mask_id != 0 && masked, "vs_fetch/full: the shared memory address is masked to 512 MB");
    }

    // A forward jump to the next label (`jmp` over one exec, on a bool constant) is a selection within the same pass
    // of the main loop: the jump stores true into xe_var_jump_skip and the label stores false back, instead of
    // continuing the main loop (a quad whose pixels took different passes hung NVIDIA GPUs on derivatives after
    // the target; the jump's effect is gfx_render_tests' "shader control flow:kCondJmp").
    {
        using O = uc::ControlFlowOpcode;
        Alu a, b, c;
        a.vector_mask = 0b1111, a.dest = 1, a.src1 = c0, a.src2 = c0;
        b.vector = uc::AluVectorOpcode::kAdd, b.vector_mask = 0b1111, b.dest = 1, b.src1 = {1, true}, b.src2 = c0;
        c.vector_mask = 0b1111, c.dest = kColor0, c.is_export = true, c.src1 = c.src2 = {1, true};
        std::vector<uint32_t> body;
        for (const Alu* alu : {&a, &b, &c}) PushAlu(body, *alu);
        // Control flow 0 alloc, 1 exec A, 2 jmp to 4 on bool 3, 3 exec B, 4 exece C; instructions at slots 3-5.
        std::vector<uint32_t> ps_jump =
            BuildCfShader({CfAlloc(uc::AllocType::kPsColors, 0), CfExec(O::kExec, 3, 1, 0),
                           CfBranch(O::kCondJmp, 4, false, 3, true), CfExec(O::kExec, 4, 1, 0),
                           CfExec(O::kExecEnd, 5, 1, 0)},
                          body);
        Result jump = Translate(full, xenos::ShaderType::kPixel, ps_jump, 0x5A0005, "ps_forward_jump/full");
        uint32_t skip_id = 0, stores = 0;
        for (size_t i = 5; i < jump.spirv.size();) {
            const uint32_t count = jump.spirv[i] >> 16, opcode = jump.spirv[i] & 0xFFFF;
            if (!count || i + count > jump.spirv.size()) break;
            if (opcode == 5 /* OpName */ && count >= 3 &&
                std::strcmp(reinterpret_cast<const char*>(&jump.spirv[i + 2]), "xe_var_jump_skip") == 0) {
                skip_id = jump.spirv[i + 1];
            }
            if (opcode == 62 /* OpStore */ && count >= 3 && skip_id && jump.spirv[i + 1] == skip_id) ++stores;
            i += count;
        }
        Check(skip_id != 0 && stores >= 2, "ps_forward_jump/full: the forward jump skips within the pass (" +
                                               std::to_string(stores) + " stores to xe_var_jump_skip)");
    }

    // Features::implicit_lod_sampling: a pixel shader's computed-LOD fetch samples with the implicit LOD biased by the
    // fetch's LOD (OpImageSampleImplicitLod, Bias) instead of explicit gradients (OpImageSampleExplicitLod, Grad); a
    // fetch with register gradients keeps them. 2D (an unsigned and a signed sample), 3D or stacked (3D, then the
    // stacked layer and the next one, each unsigned and signed) and cube; off, every sample keeps its gradients (the
    // rendered effect is gfx_render_tests' textured draws, which run with the renderer's setting).
    {
        struct Samples {
            uint32_t implicit_bias = 0, implicit_other = 0, explicit_grad = 0, explicit_other = 0;
        };
        auto count_samples = [](const std::vector<uint32_t>& spirv) {
            Samples s;
            for (size_t i = 5; i < spirv.size();) {
                const uint32_t count = spirv[i] >> 16, opcode = spirv[i] & 0xFFFF;
                if (!count || i + count > spirv.size()) break;
                const uint32_t operands = count > 5 ? spirv[i + 5] : 0;  // result type, result, sampled image, coordinates
                if (opcode == 87 /* OpImageSampleImplicitLod */) {
                    ++((operands & 0x1 /* Bias */) && !(operands & 0x6) ? s.implicit_bias : s.implicit_other);
                } else if (opcode == 88 /* OpImageSampleExplicitLod */) {
                    ++((operands & 0x4 /* Grad */) ? s.explicit_grad : s.explicit_other);
                }
                i += count;
            }
            return s;
        };
        SpirvShaderTranslator::Features implicit_features(true);
        implicit_features.implicit_lod_sampling = true;
        SpirvShaderTranslator implicit(implicit_features, true, true, false);
        struct Case {
            const char* name;
            xenos::FetchOpDimension dimension;
            bool register_gradients;
            uint32_t samples;
        };
        for (const Case& c : {Case{"2D", xenos::FetchOpDimension::k2D, false, 2},
                              Case{"3D or stacked", xenos::FetchOpDimension::k3DOrStacked, false, 6},
                              Case{"cube", xenos::FetchOpDimension::kCube, false, 2},
                              Case{"2D, register gradients", xenos::FetchOpDimension::k2D, true, 2}}) {
            Tex t;
            t.dimension = c.dimension;
            t.register_gradients = c.register_gradients;
            std::vector<uint32_t> ps;
            PushCfPair(ps, CfAlloc(uc::AllocType::kPsColors, 0), CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 2, 0b0001));
            PushTex(ps, t);
            PushAluVector(ps, uc::AluVectorOpcode::kMax, kColor0, true, 0b1111, {1, true}, {1, true});
            const std::string name = std::string("ps_tfetch ") + c.name;
            const Samples on = count_samples(Translate(implicit, xenos::ShaderType::kPixel, ps, 0x5A0010 + c.samples, name + "/implicit").spirv);
            const Samples off = count_samples(Translate(full, xenos::ShaderType::kPixel, ps, 0x5A0010 + c.samples, name + "/full").spirv);
            const std::string counts = " (implicit with bias " + std::to_string(on.implicit_bias) + ", other implicit " +
                                       std::to_string(on.implicit_other) + ", gradients " + std::to_string(on.explicit_grad) +
                                       ", other explicit " + std::to_string(on.explicit_other) + ")";
            if (c.register_gradients) {
                Check(on.explicit_grad == c.samples && !on.implicit_bias && !on.implicit_other,
                      name + "/implicit: register gradients still sample with them" + counts);
            } else {
                Check(on.implicit_bias == c.samples && !on.implicit_other && !on.explicit_grad && !on.explicit_other,
                      name + "/implicit: every sample implicit with the LOD as its bias" + counts);
            }
            Check(off.explicit_grad == c.samples && !off.implicit_bias && !off.implicit_other,
                  name + "/full: without the feature every sample keeps its gradients");
        }
    }

    // Features::zero_multiply_by_comparisons: the Xenos multiply rule (+0 times anything is +0) of a vector mul and a
    // scalar muls written as (a == 0 || b == 0) ? 0 : a * b (OpLogicalOr of two OpFOrdEqual) instead of the
    // reference's min(|a|, |b|) == 0 (GLSLstd450NMin), which stays without the feature (the form Mesa folds into one
    // instruction). Their results on the GPU, both forms: gfx_render_tests' "shader ALU" multiply-rule cases.
    {
        auto count_ops = [](const std::vector<uint32_t>& spirv, uint32_t& nmin, uint32_t& logical_or) {
            nmin = logical_or = 0;
            for (size_t i = 5; i < spirv.size();) {
                const uint32_t count = spirv[i] >> 16, opcode = spirv[i] & 0xFFFF;
                if (!count || i + count > spirv.size()) break;
                if (opcode == 12 /* OpExtInst */ && count >= 5 && spirv[i + 4] == 79 /* GLSLstd450NMin */) ++nmin;
                if (opcode == 166 /* OpLogicalOr */) ++logical_or;
                i += count;
            }
        };
        SpirvShaderTranslator::Features compare_features(true);
        compare_features.zero_multiply_by_comparisons = true;
        SpirvShaderTranslator compare(compare_features, true, true, false);
        Alu vector_mul, scalar_mul;
        vector_mul.vector = uc::AluVectorOpcode::kMul, vector_mul.vector_mask = 0b1111, vector_mul.dest = kColor0;
        vector_mul.is_export = true, vector_mul.src1 = {0, true}, vector_mul.src2 = c0;
        scalar_mul.scalar = uc::AluScalarOpcode::kMuls, scalar_mul.scalar_mask = 0b1111, scalar_mul.dest = kColor0;
        scalar_mul.is_export = true, scalar_mul.src3 = {0, true};  // r0.w * r0.x
        for (const auto& [name, alu] : {std::pair{"vector mul", vector_mul}, std::pair{"scalar muls", scalar_mul}}) {
            const std::vector<uint32_t> ps = BuildAluPixelShader({alu});
            uint32_t nmin_on, or_on, nmin_off, or_off;
            count_ops(Translate(compare, xenos::ShaderType::kPixel, ps, 0x5A0020, std::string(name) + "/compare").spirv, nmin_on, or_on);
            count_ops(Translate(full, xenos::ShaderType::kPixel, ps, 0x5A0020, std::string(name) + "/full").spirv, nmin_off, or_off);
            Check(nmin_off >= 1 && nmin_on == nmin_off - 1 && or_on == or_off + 1,
                  std::string(name) + ": the multiply rule by comparisons with the feature, by min(|a|, |b|) without (NMin " +
                      std::to_string(nmin_on) + "/" + std::to_string(nmin_off) + ", OR " + std::to_string(or_on) + "/" +
                      std::to_string(or_off) + ")");
        }
    }

    // Features::dot_product_rule_on_zero_or_nan: a dp4 of different operands sums plain products, then tests the sum
    // for zero or NaN (OpFUnordEqual) and applies the rule in a branch; without the feature, no such test (the rule on
    // every product). Their results on the GPU: gfx_render_tests' dp4 cases (0 * inf terms, plain sums), which
    // test.ps1 runs with and without the feature.
    {
        auto count_unord_equal = [](const std::vector<uint32_t>& spirv) {
            uint32_t n = 0;
            for (size_t i = 5; i < spirv.size();) {
                const uint32_t count = spirv[i] >> 16, opcode = spirv[i] & 0xFFFF;
                if (!count || i + count > spirv.size()) break;
                if (opcode == 181 /* OpFUnordEqual */) ++n;
                i += count;
            }
            return n;
        };
        SpirvShaderTranslator::Features dot_features(true);
        dot_features.dot_product_rule_on_zero_or_nan = true;
        SpirvShaderTranslator dot_translator(dot_features, true, true, false);
        Alu dp4;
        dp4.vector = uc::AluVectorOpcode::kDp4, dp4.vector_mask = 0b1111, dp4.dest = kColor0, dp4.is_export = true;
        dp4.src1 = {0, true}, dp4.src2 = c0;
        const std::vector<uint32_t> ps = BuildAluPixelShader({dp4});
        const uint32_t on = count_unord_equal(Translate(dot_translator, xenos::ShaderType::kPixel, ps, 0x5A0030, "dp4/plain first").spirv);
        const uint32_t off = count_unord_equal(Translate(full, xenos::ShaderType::kPixel, ps, 0x5A0030, "dp4/full").spirv);
        Check(on == off + 1, "dp4: one zero-or-NaN test of the plain sum with the feature, none without (" +
                                 std::to_string(on) + " / " + std::to_string(off) + ")");
    }

    // Features::structured_loops: a shader whose labels are only those of nested loops translates each loop as a
    // structured loop (an OpLoopMerge of its own, no program counter OpSwitch); without the feature, or when a jump,
    // a call or a shader end inside a loop makes the labels more than loops', the switch stays. Their results on the
    // GPU: gfx_render_tests' "shader control flow" loop cases, which test.ps1 runs with and without the feature.
    {
        using O = uc::ControlFlowOpcode;
        struct Ops {
            uint32_t switches = 0, loop_merges = 0;
        };
        auto count_ops = [](const std::vector<uint32_t>& spirv) {
            Ops ops;
            for (size_t i = 5; i < spirv.size();) {
                const uint32_t count = spirv[i] >> 16, opcode = spirv[i] & 0xFFFF;
                if (!count || i + count > spirv.size()) break;
                if (opcode == 251 /* OpSwitch */) ++ops.switches;
                if (opcode == 246 /* OpLoopMerge */) ++ops.loop_merges;
                i += count;
            }
            return ops;
        };
        SpirvShaderTranslator::Features structured_features(true);
        structured_features.structured_loops = true;
        SpirvShaderTranslator structured(structured_features, true, true, false);
        Alu a, b, c;
        a.vector_mask = 0b1111, a.dest = 1, a.src1 = c0, a.src2 = c0;
        b.vector = uc::AluVectorOpcode::kAdd, b.vector_mask = 0b1111, b.dest = 1, b.src1 = {1, true}, b.src2 = c0;
        c.vector_mask = 0b1111, c.dest = kColor0, c.is_export = true, c.src1 = c.src2 = {1, true};
        std::vector<uint32_t> body;
        for (const Alu* alu : {&a, &b, &c}) PushAlu(body, *alu);
        // Instruction slots after four control flow pairs: A 4, B 5, C 6.
        const Cf exec_a = CfExec(O::kExec, 4, 1, 0), exec_b = CfExec(O::kExec, 5, 1, 0),
                 end_c = CfExec(O::kExecEnd, 6, 1, 0), alloc = CfAlloc(uc::AllocType::kPsColors, 0);
        struct Case {
            const char* name;
            std::vector<Cf> cf;
            bool structurable;
            uint32_t loops;
        };
        const Case cases[] = {
            {"one loop", {alloc, exec_a, CfLoopStart(5, 0), exec_b, CfLoopEnd(3, 0), end_c}, true, 1},
            {"nested loops",
             {alloc, exec_a, CfLoopStart(7, 0), CfLoopStart(6, 0), exec_b, CfLoopEnd(4, 0), CfLoopEnd(3, 0), end_c},
             true, 2},
            {"two loops in a row",
             {alloc, CfLoopStart(4, 0), exec_a, CfLoopEnd(2, 0), CfLoopStart(7, 1), exec_b, CfLoopEnd(5, 1), end_c},
             true, 2},
            {"predicated break", {alloc, exec_a, CfLoopStart(5, 0), exec_b, CfLoopEndPredicatedBreak(3, 0, true), end_c},
             true, 1},
            {"shader end in a loop", {alloc, exec_a, CfLoopStart(5, 0), end_c, CfLoopEnd(3, 0), end_c}, false, 1},
            {"jump in a loop",
             {alloc, exec_a, CfLoopStart(6, 0), CfBranch(O::kCondJmp, 5, false, 3, true), exec_b, CfLoopEnd(3, 0), end_c},
             false, 1},
            {"loop end not after its start", {alloc, exec_a, CfLoopStart(5, 0), exec_b, CfLoopEnd(2, 0), end_c}, false, 1},
        };
        uint64_t hash = 0x5A0040;
        for (const Case& k : cases) {
            std::vector<Cf> cf = k.cf;
            while (cf.size() < 8) cf.push_back(CfNop());
            const std::vector<uint32_t> ps = BuildCfShader(cf, body);
            SpirvShader shader(xenos::ShaderType::kPixel, hash, ps.data(), ps.size(), std::endian::native);
            rex::string::StringBuffer disasm;
            shader.AnalyzeUcode(disasm);
            Check(shader.loops_structurable() == k.structurable,
                  std::string(k.name) + ": loops " + (k.structurable ? "" : "not ") + "structurable");
            const Ops on = count_ops(Translate(structured, xenos::ShaderType::kPixel, ps, hash, std::string(k.name) + "/structured").spirv);
            const Ops off = count_ops(Translate(full, xenos::ShaderType::kPixel, ps, hash, std::string(k.name) + "/full").spirv);
            ++hash;
            const std::string counts = " (switches " + std::to_string(on.switches) + "/" + std::to_string(off.switches) +
                                       ", loop merges " + std::to_string(on.loop_merges) + "/" +
                                       std::to_string(off.loop_merges) + ")";
            // Other switches (the fragment's output conversions) are the same in both translations.
            Check(off.switches >= 1 && off.loop_merges == 1, std::string(k.name) + "/full: the program counter switch in the main loop" + counts);
            if (k.structurable) {
                Check(on.switches == off.switches - 1 && on.loop_merges == off.loop_merges + k.loops,
                      std::string(k.name) + "/structured: a structured loop for each guest loop instead of the switch" + counts);
            } else {
                Check(on.switches == off.switches && on.loop_merges == off.loop_merges,
                      std::string(k.name) + "/structured: not structurable, the switch stays" + counts);
            }
        }
    }

    // Features::structured_jumps: a shader whose labels are only forward jumps' targets translates each jump as a
    // guard on the pending target (xe_var_jump_target), with no program counter OpSwitch (the main loop stays, once);
    // without the feature, or with a loop, a call or a backward jump, the switch stays. Their results on the GPU:
    // gfx_render_tests' "shader control flow:kCondJmp" cases, which test.ps1 runs with and without the feature.
    {
        using O = uc::ControlFlowOpcode;
        struct Ops {
            uint32_t switches = 0, loop_merges = 0, target_stores = 0;
        };
        auto count_ops = [](const std::vector<uint32_t>& spirv) {
            Ops ops;
            uint32_t target_id = 0;
            for (size_t i = 5; i < spirv.size();) {
                const uint32_t count = spirv[i] >> 16, opcode = spirv[i] & 0xFFFF;
                if (!count || i + count > spirv.size()) break;
                if (opcode == 5 /* OpName */ && count >= 3 &&
                    std::strcmp(reinterpret_cast<const char*>(&spirv[i + 2]), "xe_var_jump_target") == 0) {
                    target_id = spirv[i + 1];
                }
                if (opcode == 251 /* OpSwitch */) ++ops.switches;
                if (opcode == 246 /* OpLoopMerge */) ++ops.loop_merges;
                if (opcode == 62 /* OpStore */ && count >= 3 && target_id && spirv[i + 1] == target_id) ++ops.target_stores;
                i += count;
            }
            return ops;
        };
        SpirvShaderTranslator::Features jump_features(true);
        jump_features.structured_jumps = true;
        SpirvShaderTranslator structured(jump_features, true, true, false);
        Alu a, b, c;
        a.vector_mask = 0b1111, a.dest = 1, a.src1 = c0, a.src2 = c0;
        b.vector = uc::AluVectorOpcode::kAdd, b.vector_mask = 0b1111, b.dest = 1, b.src1 = {1, true}, b.src2 = c0;
        c.vector_mask = 0b1111, c.dest = kColor0, c.is_export = true, c.src1 = c.src2 = {1, true};
        std::vector<uint32_t> body;
        for (const Alu* alu : {&a, &b, &c}) PushAlu(body, *alu);
        // Instruction slots after four control flow pairs: A 4, B 5, C 6.
        const Cf exec_a = CfExec(O::kExec, 4, 1, 0), exec_b = CfExec(O::kExec, 5, 1, 0),
                 end_c = CfExec(O::kExecEnd, 6, 1, 0), alloc = CfAlloc(uc::AllocType::kPsColors, 0);
        struct Case {
            const char* name;
            std::vector<Cf> cf;
            bool structurable;
            uint32_t target_stores;  // each jump's, each label's that clears its own
        };
        const Case cases[] = {
            {"jump to the next label", {alloc, exec_a, CfBranch(O::kCondJmp, 4, false, 3, true), exec_b, end_c}, true, 2},
            {"nested jumps",
             {alloc, exec_a, CfBranch(O::kCondJmp, 6, false, 3, true), CfPredicatedBranch(O::kCondJmp, 5, true), exec_b,
              exec_b, end_c},
             true, 4},
            {"if/else",
             {alloc, exec_a, CfPredicatedBranch(O::kCondJmp, 5, true), exec_b, CfBranch(O::kCondJmp, 7, true), exec_b,
              exec_b, end_c},
             true, 4},
            {"jump over a shader end", {alloc, exec_a, CfPredicatedBranch(O::kCondJmp, 4, true), end_c, end_c}, true, 2},
            {"backward jump", {alloc, exec_a, exec_b, CfBranch(O::kCondJmp, 2, false, 3, true), end_c}, false, 0},
            {"call", {alloc, exec_a, CfBranch(O::kCondCall, 4, false, 3, true), end_c, exec_b, CfReturn()}, false, 0},
            {"jump and loop",
             {alloc, exec_a, CfBranch(O::kCondJmp, 3, false, 3, true), CfLoopStart(6, 0), exec_b, CfLoopEnd(4, 0), end_c},
             false, 0},
        };
        uint64_t hash = 0x5A0050;
        for (const Case& k : cases) {
            std::vector<Cf> cf = k.cf;
            while (cf.size() < 8) cf.push_back(CfNop());
            const std::vector<uint32_t> ps = BuildCfShader(cf, body);
            SpirvShader shader(xenos::ShaderType::kPixel, hash, ps.data(), ps.size(), std::endian::native);
            rex::string::StringBuffer disasm;
            shader.AnalyzeUcode(disasm);
            Check(shader.jumps_structurable() == k.structurable,
                  std::string(k.name) + ": jumps " + (k.structurable ? "" : "not ") + "structurable");
            const Ops on = count_ops(Translate(structured, xenos::ShaderType::kPixel, ps, hash, std::string(k.name) + "/structured").spirv);
            const Ops off = count_ops(Translate(full, xenos::ShaderType::kPixel, ps, hash, std::string(k.name) + "/full").spirv);
            ++hash;
            const std::string counts = " (switches " + std::to_string(on.switches) + "/" + std::to_string(off.switches) +
                                       ", loop merges " + std::to_string(on.loop_merges) + "/" +
                                       std::to_string(off.loop_merges) + ", target stores " +
                                       std::to_string(on.target_stores) + "/" + std::to_string(off.target_stores) + ")";
            Check(off.switches >= 1 && off.target_stores == 0,
                  std::string(k.name) + "/full: the program counter switch, no pending target" + counts);
            if (k.structurable) {
                Check(on.switches == off.switches - 1 && on.loop_merges == off.loop_merges &&
                          on.target_stores == k.target_stores,
                      std::string(k.name) + "/structured: guards on the pending target instead of the switch" + counts);
            } else {
                Check(on.switches == off.switches && on.loop_merges == off.loop_merges && on.target_stores == 0,
                      std::string(k.name) + "/structured: not structurable, the switch stays" + counts);
            }
        }
    }

    // Rectangle lists drawn as triangle strips keep the 3 guest vertices' outputs in Function arrays (float4[3] for the
    // position and each interpolator, float[3] for each clip or cull distance). The float constants a shader reads
    // (here 3: float4[3]) and gl_PerVertex's clip and cull distances (here 3: float[3]) are arrays of the same shapes
    // decorated with ArrayStride; none of those decorations may reach a Function variable.
    std::vector<uint32_t> vs_three_constants;
    PushCfPair(vs_three_constants, CfAlloc(uc::AllocType::kVsInterpolators, 0),
               CfExec(uc::ControlFlowOpcode::kExecEnd, 1, 3, 0));
    PushAluVector(vs_three_constants, uc::AluVectorOpcode::kMax, 0, false, 0b1111, AluOperand{0, false},
                  AluOperand{1, false});
    PushAluVector(vs_three_constants, uc::AluVectorOpcode::kMax, 0, true, 0b1111, AluOperand{0, true},
                  AluOperand{0, true});
    PushAluVector(vs_three_constants, uc::AluVectorOpcode::kMax, kPosition, true, 0b1111, AluOperand{0, true},
                  AluOperand{2, false});
    std::vector<std::pair<std::string, std::vector<uint32_t>>> rectangle_spirv;
    {
        struct RectangleCase {
            const char* name;
            uint32_t clip_planes;
            bool cull;
        };
        const RectangleCase rectangle_cases[] = {{"rect", 0, false}, {"rect_clip3", 3, false}, {"rect_cull3", 3, true}};
        for (SpirvShaderTranslator* translator : {&full, &minimal}) {
            const bool is_full = translator == &full;
            for (const RectangleCase& c : rectangle_cases) {
                if (!is_full && c.clip_planes) continue;
                VertexVariant variant;
                variant.host_type = Shader::HostVertexShaderType::kRectangleListAsTriangleStrip;
                variant.user_clip_planes = c.clip_planes;
                variant.user_clip_planes_cull = c.cull;
                const std::string name = std::string("vs_three_constants/") + c.name + (is_full ? "/full" : "/min");
                Result rect = Translate(*translator, xenos::ShaderType::kVertex, vs_three_constants, 0x5A0040, name,
                                        variant);
                const uint32_t laid_out = CountLaidOutUnlaidOutVariables(rect.spirv);
                Check(laid_out == 0, name + ": no Function or Private variable has an ArrayStride-decorated type (" +
                                         std::to_string(laid_out) + " have)");
                rectangle_spirv.emplace_back("smoke_vs_" + std::string(c.name) + (is_full ? "" : "_min") + ".spv",
                                             std::move(rect.spirv));
            }
        }
    }

    // The shaders gfx_vulkan_tests runs on whatever device it finds: every feature but the float controls, which the
    // renderer sets as each device reports them (a mode a device lacks is invalid: NVIDIA has no 32-bit denormal flush).
    SpirvShaderTranslator::Features portable_features(true);
    portable_features.denorm_flush_to_zero_float32 = false;
    portable_features.signed_zero_inf_nan_preserve_float32 = false;
    portable_features.rounding_mode_rte_float32 = false;
    SpirvShaderTranslator portable(portable_features, true, true, false);
    SpirvShaderTranslator portable_fsi(portable_features, true, true, true);
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);
    WriteSpv(out_dir, "smoke_vs.spv", Translate(portable, xenos::ShaderType::kVertex, vs_const, 0x5A0001, "vs_const/portable").spirv);
    WriteSpv(out_dir, "smoke_vs_reg.spv", Translate(portable, xenos::ShaderType::kVertex, vs_reg, 0x5A0002, "vs_reg/portable").spirv);
    WriteSpv(out_dir, "smoke_ps.spv", Translate(portable, xenos::ShaderType::kPixel, ps_const, 0x5A0003, "ps_const/portable").spirv);
    for (const auto& [file, spirv] : rectangle_spirv) WriteSpv(out_dir, file.c_str(), spirv);
    WriteSpv(out_dir, "smoke_ps_fsi.spv", Translate(portable_fsi, xenos::ShaderType::kPixel, ps_const, 0x5A0003, "ps_const/portable fsi").spirv);

    std::printf("gfx_shader_tests: SPIR-V words vs=%zu vs_reg=%zu ps=%zu (min: vs=%zu ps=%zu) ps_fsi=%zu, written to %s\n",
                vs_full.spirv.size(), vs_reg_full.spirv.size(), ps_full.spirv.size(), vs_min.spirv.size(),
                ps_min.spirv.size(), ps_fsi.spirv.size(), out_dir.string().c_str());
    std::printf("gfx_shader_tests: %d failing checks\n", g_failures);
    return g_failures ? 1 : 0;
}
