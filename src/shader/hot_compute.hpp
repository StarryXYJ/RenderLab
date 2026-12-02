#pragma once

#include "rhi/runtime.hpp"
#include "shader/watch.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace renderlab::shader
{
struct ComputeSelection
{
    std::shared_ptr<rhi::Pipeline> pipeline;
    uint64_t generation = 0;
    bool candidate = false;
};

/** Owner-thread compute pipeline with immutable active and candidate generations. */
class HotComputePipeline final
{
public:
    /// The initial build is synchronous; subsequent file changes compile in the background.
    HotComputePipeline(rhi::Runtime& runtime, ProgramRequest request,
                       std::vector<rhi::BindingDesc> layout);
    ~HotComputePipeline();
    HotComputePipeline(const HotComputePipeline&) = delete;
    HotComputePipeline& operator=(const HotComputePipeline&) = delete;
    /// Polls inputs and prepares a compatible candidate on the runtime owner thread.
    void Poll();
    ComputeSelection Select() const;
    /// Check immediately before submitting a graph using the selected candidate.
    bool CanSubmit(uint64_t generation) const;
    /// Publish only after successful submission; recorded work retains its own pipeline.
    void Commit(uint64_t generation);
    /// Discard a candidate after a rejected graph and keep the active pipeline.
    void Reject(uint64_t generation, std::string reason);
    const std::string& Error() const
    {
        return error_;
    }

private:
    struct Generation;
    std::unique_ptr<Generation> Build(HlslBuildResult result, uint64_t generation);
    rhi::Runtime& runtime_;
    ProgramRequest request_;
    std::vector<rhi::BindingDesc> layout_;
    std::unique_ptr<HlslFileWatcher> watcher_;
    std::unique_ptr<Generation> active_, candidate_;
    uint64_t nextGeneration_ = 1;
    std::string error_;
};
} // namespace renderlab::shader
