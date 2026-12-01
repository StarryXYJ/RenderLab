#include "shader/hot_compute.hpp"

#include <algorithm>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace renderlab::shader
{
namespace
{
std::vector<ReflectedBinding> Reflection(Target target, const std::vector<std::byte>& code)
{
    auto result = target == Target::Dxil ? ReflectDxil(code) : ReflectSpirv(code);
    std::ranges::sort(result, {}, [](const ReflectedBinding& b)
                      { return std::tuple(b.space, b.slot, b.name); });
    return result;
}
bool SameField(const ReflectedField& a, const ReflectedField& b)
{
    return std::tie(a.name, a.offset, a.size, a.rows, a.columns, a.count, a.arrayStride,
                    a.matrixStride, a.scalar, a.columnMajor) ==
           std::tie(b.name, b.offset, b.size, b.rows, b.columns, b.count, b.arrayStride,
                    b.matrixStride, b.scalar, b.columnMajor);
}
bool SameReflection(const std::vector<ReflectedBinding>& a, const std::vector<ReflectedBinding>& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
    {
        const auto& x = a[i];
        const auto& y = b[i];
        if (std::tie(x.name, x.slot, x.space, x.count, x.kind) !=
                std::tie(y.name, y.slot, y.space, y.count, y.kind) ||
            x.fields.size() != y.fields.size())
            return false;
        for (size_t j = 0; j < x.fields.size(); ++j)
            if (!SameField(x.fields[j], y.fields[j]))
                return false;
    }
    return true;
}
HlslBuildResult InitialBuild(ProgramRequest request)
{
    if (request.entry.source.empty() || !request.sourceSnapshot.empty() ||
        request.entry.stage != rhi::ShaderStage::Compute)
        throw std::invalid_argument("Hot compute pipeline requires a compute source file");
    request.entry.source = std::filesystem::absolute(request.entry.source);
    DxcCompiler compiler;
    request.sourceSnapshot = ReadText(request.entry.source);
    auto preprocessed = compiler.Preprocess(request);
    HlslBuildResult result;
    result.dependencies = std::move(preprocessed.dependencies);
    request.sourceSnapshot = std::move(preprocessed.text);
    result.code = compiler.Compile(request);
    if (!result.InputsCurrent())
        throw std::runtime_error("HLSL changed during its initial build");
    return result;
}
} // namespace
struct HotComputePipeline::Generation
{
    uint64_t id;
    HlslBuildResult build;
    std::vector<ReflectedBinding> reflection;
    std::shared_ptr<rhi::Pipeline> pipeline;
};
HotComputePipeline::HotComputePipeline(rhi::Runtime& runtime, ProgramRequest request,
                                       std::vector<rhi::BindingDesc> layout)
    : runtime_(runtime), request_(std::move(request)), layout_(std::move(layout))
{
    auto initial = InitialBuild(request_);
    active_ = Build(std::move(initial), nextGeneration_++);
    watcher_ = std::make_unique<HlslFileWatcher>(request_, active_->build);
}
HotComputePipeline::~HotComputePipeline() = default;
std::unique_ptr<HotComputePipeline::Generation> HotComputePipeline::Build(HlslBuildResult result,
                                                                          uint64_t generation)
{
    auto reflection = Reflection(request_.target, result.code);
    for (const auto& binding : reflection)
    {
        const auto found = std::ranges::find_if(layout_,
                                                [&](const auto& item)
                                                {
                                                    return item.slot == binding.slot &&
                                                           item.space == binding.space &&
                                                           item.kind == binding.kind &&
                                                           item.count == binding.count;
                                                });
        if (found == layout_.end())
            throw std::invalid_argument("HLSL binding is not in the declared layout: " +
                                        binding.name);
    }
    if (active_ && !SameReflection(active_->reflection, reflection))
        throw std::invalid_argument("HLSL binding layout changed; rebuild the project pipeline");
    rhi::PipelineDesc desc;
    desc.compute =
        runtime_.CreateShader(rhi::ShaderStage::Compute, result.code, request_.entry.function);
    desc.layout = runtime_.CreateLayout(layout_);
    auto pipeline = runtime_.CreatePipeline(std::move(desc));
    return std::make_unique<Generation>(
        Generation{generation, std::move(result), std::move(reflection), std::move(pipeline)});
}
void HotComputePipeline::Poll()
{
    if (candidate_ && !candidate_->build.InputsCurrent())
        candidate_.reset();
    auto result = watcher_->Poll();
    if (!result)
        return;
    if (!*result)
    {
        error_ = result->diagnostics;
        return;
    }
    if (result->code == active_->build.code)
    {
        active_->build.dependencies = std::move(result->dependencies);
        candidate_.reset();
        error_.clear();
        return;
    }
    try
    {
        candidate_ = Build(std::move(*result), nextGeneration_++);
        error_.clear();
    }
    catch (const std::exception& failure)
    {
        candidate_.reset();
        error_ = failure.what();
    }
}
ComputeSelection HotComputePipeline::Select() const
{
    const auto& selected = candidate_ ? candidate_ : active_;
    return {selected->pipeline, selected->id, bool(candidate_)};
}
bool HotComputePipeline::CanSubmit(uint64_t generation) const
{
    if (candidate_ && candidate_->id == generation)
        return candidate_->build.InputsCurrent();
    return active_ && active_->id == generation;
}
void HotComputePipeline::Commit(uint64_t generation)
{
    if (!candidate_ || candidate_->id != generation)
        throw std::invalid_argument("Unknown compute pipeline candidate");
    active_ = std::move(candidate_);
}
void HotComputePipeline::Reject(uint64_t generation, std::string reason)
{
    if (!candidate_ || candidate_->id != generation)
        throw std::invalid_argument("Unknown compute pipeline candidate");
    candidate_.reset();
    error_ = std::move(reason);
}
} // namespace renderlab::shader
