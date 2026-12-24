// --unit-counts: the GPU units a run's draws, resolves and swaps use, counted between the command processor and its
// renderer. A diagnostic: a counted run is not a timed one.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "any360/gfx/command_processor.h"

namespace any360::bench {

// Counts by unit: "<family>:<name>", or "<family>#<value>" for the hardware's numbered lists (db/gpu.json's families
// and values, tools/bench_coverage.py --counts).
using UnitCounts = std::map<std::string, uint64_t>;

// The families UnitCounter counts whole: a unit of theirs without a count was not used.
const std::vector<std::string>& CountedFamilies();

class UnitCounter : public gfx::Renderer {
 public:
  explicit UnitCounter(gfx::Renderer& target);
  ~UnitCounter() override;
  UnitCounts Take() const;

  void ShaderLoaded(const gfx::Shader& shader) override { target_.ShaderLoaded(shader); }
  void Draw(const gfx::DrawCall& draw) override;
  void Copy(const uint32_t* registers) override;
  void Swap(uint32_t frontbuffer, uint32_t width, uint32_t height, const uint32_t* registers) override;
  void Flush() override { target_.Flush(); }
  void WhenDone(std::function<void()> action) override { target_.WhenDone(std::move(action)); }
  void Invalidate(uint32_t base, uint32_t size) override { target_.Invalidate(base, size); }
  uint64_t CpuWriteMark() const override { return target_.CpuWriteMark(); }
  void CpuWritesVisible(uint64_t mark) override { target_.CpuWritesVisible(mark); }
  void GammaRamp(const uint32_t* table, const uint32_t* pwl) override;
  bool CountsSamples() const override { return target_.CountsSamples(); }
  void OcclusionQuery(bool end, uint32_t address) override;
  void SetProgressListener(std::function<void()> listener) override { target_.SetProgressListener(std::move(listener)); }
  std::vector<uint8_t> SaveState(std::string& summary) override { return target_.SaveState(summary); }
  bool RestoreState(const std::vector<uint8_t>& state, std::string& summary) override { return target_.RestoreState(state, summary); }

 private:
  struct Parsed;
  const Parsed& Of(const gfx::Shader& shader);
  void Feature(const char* name, bool used = true);
  void Numbered(const char* family, uint32_t value);

  gfx::Renderer& target_;
  mutable std::mutex mutex_;
  UnitCounts counts_;
  std::vector<uint32_t> ramp_;  // the last swap's: a ramp counts when it changes
  std::unordered_map<uint64_t, std::unique_ptr<Parsed>> shaders_;
};

}  // namespace any360::bench
