#include "apps/sandbox/statistics.hpp"
#include "benchmark/recording.hpp"
#include "core/file_io.hpp"
#include "platform/text.hpp"

#include <nlohmann/json.hpp>

#include <Windows.h>
#include <psapi.h>

#include <algorithm>
#include <chrono>
#include <format>

namespace renderlab::sandbox
{
renderer::SceneRenderOptions RenderOptions(const Options& options)
{
    renderer::SceneRenderOptions render;
    render.pipeline = options.pipeline == "pathtracing"  ? renderer::PipelineType::PathTracing
                      : options.pipeline == "deferred"   ? renderer::PipelineType::Deferred
                      : options.pipeline == "raytracing" ? renderer::PipelineType::RayTracing
                                                         : renderer::PipelineType::Forward;
    render.reflectionDenoise = options.reflectionDenoise;
    render.pathHdrNormalize = options.pathHdrNormalize;
    render.recordingThreads = options.recordingThreads;
    render.asyncCompute = options.asyncCompute;
    render.memoryAlias = options.memoryAlias;
    render.submission =
        options.submission == "gpu-culled"       ? renderer::GeometrySubmission::GpuCulled
        : options.submission == "cpu-indirect"   ? renderer::GeometrySubmission::CpuIndirect
        : options.submission == "indexed-direct" ? renderer::GeometrySubmission::IndexedDirect
                                                 : renderer::GeometrySubmission::Direct;
    render.reflectionTemporal = options.reflectionTemporal;
    render.profile = options.debugPanel || !options.profilePath.empty() || options.Benchmark();
    render.cpuDiagnostics = options.cpuProfile;
    if (options.quality != "scene")
        render.shadowResolution = options.quality == "low"      ? 128u
                                  : options.quality == "medium" ? 512u
                                                                : 1024u;
    if (options.view == "hdr")
        render.view = renderer::SceneView::Hdr;
    else if (options.view == "shadow")
        render.view = renderer::SceneView::Shadow;
    else if (options.view == "environment")
        render.view = renderer::SceneView::Environment;
    else if (options.view == "brdf")
        render.view = renderer::SceneView::Brdf;
    if (options.view == "reflection-raw")
        render.view = renderer::SceneView::ReflectionRaw;
    if (options.view == "reflection-history")
        render.view = renderer::SceneView::ReflectionHistory;
    if (options.view == "reflection-denoised")
        render.view = renderer::SceneView::ReflectionDenoised;
    return render;
}
std::string SelectScenePipeline(renderer::SceneRenderer& scene, const Options& options,
                                renderer::SceneRenderOptions& render)
{
    std::string id = options.pipeline;
    if (!options.pipelineExplicit && !scene.ProjectDefaultPipeline().empty())
        id = scene.ProjectDefaultPipeline();
    else if (id == "forward" || id == "deferred" || id == "raytracing" || id == "pathtracing")
        id = "renderlab." + id;
    scene.SelectPipeline(id, render);
    scene.ValidateOptions(render);
    return id;
}
void Statistics::Samples::Add(double value)
{
    if (!count)
        minimum = maximum = value;
    ++count;
    total += value;
    minimum = std::min(minimum, value);
    maximum = std::max(maximum, value);
}
double Statistics::Samples::Mean() const
{
    return count ? total / double(count) : 0;
}
void Statistics::Add(const renderer::SceneReadback& frame, const rhi::Runtime& runtime,
                     double cpuMs, benchmark::Sample* sample)
{
    reflectionSamples_ = frame.reflectionSamples;
    reflectionTemporalFrames_ = frame.reflectionTemporalFrames;
    reflectionResets_ += frame.reflectionHistoryReset ? 1 : 0;
    indexedScene_ = frame.indexedScene;
    const auto timings = frame.profile.Read(runtime);
    queueTimeline_ = timings;
    queueTrace_ = runtime.LastQueueTrace();
    cpu_.Add(cpuMs);
    compile_.Add(double(frame.compileNs) / 1e6);
    prepare_.Add(double(frame.prepareNs) / 1e6);
    record_.Add(double(frame.recordNs) / 1e6);
    for (const auto& pass : timings)
    {
        passes_[pass.name].Add(pass.nanoseconds / 1e6);
        if (sample)
            sample->gpuPassesMs.emplace(pass.name, pass.nanoseconds / 1e6);
    }
    if (sample)
    {
        sample->metricsMs.insert({{"cpuRenderMs", cpuMs},
                                  {"scenePrepareMs", double(frame.scenePrepareNs) / 1e6},
                                  {"graphCompileMs", double(frame.compileNs) / 1e6},
                                  {"graphPrepareMs", double(frame.prepareNs) / 1e6},
                                  {"graphRecordMs", double(frame.recordNs) / 1e6}});
        if (frame.cpuDiagnostics)
        {
            sample->metricsMs.insert(
                {{"assetUpdateMs", double(frame.assetUpdateNs) / 1e6},
                 {"sceneExtractMs", double(frame.sceneExtractNs) / 1e6},
                 {"environmentUpdateMs", double(frame.environmentUpdateNs) / 1e6},
                 {"scenePrepareOtherMs", double(frame.scenePrepareNs - frame.assetUpdateNs -
                                                frame.sceneExtractNs - frame.environmentUpdateNs) /
                                             1e6}});
        }
        double gpuSumMs = 0;
        for (const auto& [name, ms] : sample->gpuPassesMs)
            gpuSumMs += ms;
        sample->metricsMs.emplace("gpuPassSumMs", gpuSumMs);
        double overlap = 0;
        for (size_t i = 0; i < timings.size(); ++i)
            for (size_t j = i + 1; j < timings.size(); ++j)
                if (timings[i].queue != timings[j].queue)
                    overlap += std::max(
                        0.0,
                        std::min(timings[i].endNanoseconds, timings[j].endNanoseconds) -
                            std::max(timings[i].startNanoseconds, timings[j].startNanoseconds));
        double span = 0;
        if (!timings.empty())
        {
            const auto first = std::ranges::min(
                timings, {}, &rendergraph::Submission::GpuProfile::Timing::startNanoseconds);
            const auto last = std::ranges::max(
                timings, {}, &rendergraph::Submission::GpuProfile::Timing::endNanoseconds);
            span = std::max(0.0, last.endNanoseconds - first.startNanoseconds);
        }
        sample->metricsMs.emplace("gpuQueueOverlapMs", overlap / 1e6);
        sample->metricsMs.emplace("gpuQueueSpanMs", span / 1e6);
    }
}
std::string Statistics::Text(const scene::Snapshot& snapshot, rhi::MemoryStats memory) const
{
    auto text = std::format(
        "Completed samples: {}\nCPU render: {:.3f} ms (mean)\nGraph "
        "compile/prepare/record: {:.3f}/{:.3f}/{:.3f} ms\nVisible / total: {} / "
        "{}\nRHI allocated / peak: {:.1f} / {:.1f} MiB\n"
        "RHI reserved / peak: {:.1f} / {:.1f} MiB | allocations / blocks: {} / {}\n",
        cpu_.count, cpu_.Mean(), compile_.Mean(), prepare_.Mean(), record_.Mean(),
        snapshot.cpuVisibilityKnown ? std::to_string(snapshot.instances.size()) : "GPU",
        snapshot.totalInstances, double(memory.used) / (1024 * 1024),
        double(memory.highWater) / (1024 * 1024), double(memory.reserved) / (1024 * 1024),
        double(memory.reservedHighWater) / (1024 * 1024), memory.allocations, memory.blocks);
    if (reflectionSamples_)
        text += std::format("RT history: {} spp | observed resets: {}\n", reflectionSamples_,
                            reflectionResets_);
    if (reflectionTemporalFrames_)
        text += std::format("Temporal source: {} frames (pixel rejection on GPU)\n",
                            reflectionTemporalFrames_);
    text += "\nGPU pass means (ms):\n";
    for (const auto& [name, pass] : passes_)
        text += std::format("{}: {:.3f}\n", name, pass.Mean());
    return text;
}
void Statistics::Save(const std::filesystem::path& path, const Options& options,
                      const rhi::DeviceReport& device, rhi::MemoryStats memory,
                      const benchmark::Recording* recording,
                      const rhi::CpuProfileSnapshot* cpuOperations,
                      const rhi::DescriptorStats* descriptors,
                      const rhi::UploadPool::Statistics* uploads,
                      const renderer::RaySceneStatistics* rayScene,
                      const std::vector<rhi::DriverMemoryBudget>* driverBudgets) const
{
    const auto summary = [](const Samples& samples)
    {
        return nlohmann::json{{"samples", samples.count},
                              {"meanMs", samples.Mean()},
                              {"minMs", samples.minimum},
                              {"maxMs", samples.maximum}};
    };
    nlohmann::json result{{"schemaVersion", recording ? 2 : 1},
                          {"backend", device.backend},
                          {"adapter", device.adapters.at(device.selectedAdapter).name},
                          {"driver", device.driverVersion},
                          {"validation", device.validationEnabled},
                          {"fixedCamera", options.fixedCamera || options.headless},
                          {"configurationMayChange", !options.headless},
                          {"project", options.projectPath},
                          {"scene", options.scene},
                          {"width", options.width},
                          {"height", options.height},
                          {"quality", options.quality},
                          {"view", options.view},
                          {"reflectionDenoise", options.reflectionDenoise},
                          {"pathHdrNormalize", options.pathHdrNormalize},
                          {"reflectionTemporal", options.reflectionTemporal},
                          {"pipeline", options.pipeline},
                          {"submission", options.submission},
                          {"recordingThreads", options.recordingThreads},
                          {"asyncCompute", options.asyncCompute},
                          {"memoryAlias", options.memoryAlias},
                          {"warmupFrames", options.Benchmark() ? options.warmupFrames : 0},
                          {"cpuRender", summary(cpu_)},
                          {"graphCompile", summary(compile_)},
                          {"graphPrepare", summary(prepare_)},
                          {"graphRecord", summary(record_)},
                          {"memory",
                           {{"usedBytes", memory.used},
                            {"highWaterBytes", memory.highWater},
                            {"budgetBytes", memory.budget},
                            {"reservedBytes", memory.reserved},
                            {"reservedHighWaterBytes", memory.reservedHighWater},
                            {"allocationCount", memory.allocations},
                            {"allocationHighWater", memory.allocationHighWater},
                            {"blockCount", memory.blocks},
                            {"blockHighWater", memory.blockHighWater},
                            {"budgetScope", "tracked backing reservations; not driver residency"},
                            {"driverBudgets", nullptr}}},
                          {"gpuPasses", nlohmann::json::object()}};
    if (driverBudgets && !driverBudgets->empty())
    {
        auto& budgets = result["memory"]["driverBudgets"] = nlohmann::json::array();
        for (const auto& segment : *driverBudgets)
            budgets.push_back({{"name", segment.name},
                               {"deviceLocal", segment.deviceLocal},
                               {"usageBytes", segment.usage ? nlohmann::json(*segment.usage)
                                                            : nlohmann::json(nullptr)},
                               {"budgetBytes", segment.budget ? nlohmann::json(*segment.budget)
                                                              : nlohmann::json(nullptr)}});
    }
    result["reflectionHistory"] = {{"samples", reflectionSamples_},
                                   {"observedResets", reflectionResets_},
                                   {"temporalSourceFrames", reflectionTemporalFrames_}};
    result["queueTimeline"] = nlohmann::json::array();
    result["queueSubmissions"] = nlohmann::json::array();
    constexpr const char* actions[] = {"execute",     "waitGraphics",   "waitCompute",
                                       "waitFrame",   "signalGraphics", "signalCompute",
                                       "signalFrame", "waitAcquire",    "signalPresent"};
    for (const auto& event : queueTrace_)
        result["queueSubmissions"].push_back(
            {{"queue", event.queue == rhi::QueueType::Compute ? "compute" : "graphics"},
             {"action", actions[static_cast<size_t>(event.action)]},
             {"value", event.value},
             {"range",
              event.range == UINT32_MAX ? nlohmann::json(nullptr) : nlohmann::json(event.range)}});
    result["queueClockDomain"] =
        device.backend == "dx12"
            ? "QPC calibrated per queue"
            : "device timestamp clock relative to first slot; async requires calibrated_timestamps";
    for (const auto& timing : queueTimeline_)
        result["queueTimeline"].push_back(
            {{"pass", timing.name},
             {"queue", timing.queue == rhi::QueueType::Compute ? "compute" : "graphics"},
             {"startNs", timing.startNanoseconds},
             {"endNs", timing.endNanoseconds}});
    result["indexedScene"] = {{"instances", indexedScene_.instances},
                              {"visible", indexedScene_.gpuCulling
                                              ? nlohmann::json(nullptr)
                                              : nlohmann::json(indexedScene_.visible)},
                              {"visibilitySource", indexedScene_.gpuCulling ? "gpu" : "cpu"},
                              {"materials", indexedScene_.materials},
                              {"textures", indexedScene_.textures},
                              {"batches", indexedScene_.batches},
                              {"geometryUploads", indexedScene_.geometryUploads}};
    result["recordedAtUtc"] = std::format(
        "{:%FT%TZ}", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
#ifdef NDEBUG
    result["buildConfiguration"] = "Release";
#else
    result["buildConfiguration"] = "Debug";
#endif
    const auto& adapter = device.adapters.at(device.selectedAdapter);
    if (descriptors)
        result["resourceReuse"]["descriptors"] = {{"pages", descriptors->pages},
                                                  {"capacitySlots", descriptors->capacity},
                                                  {"inUseSlots", descriptors->inUse},
                                                  {"highWaterSlots", descriptors->highWater},
                                                  {"nativeCreations", descriptors->creations}};
    if (uploads)
        result["resourceReuse"]["frameUpload"] = {{"pages", uploads->pages},
                                                  {"reservedBytes", uploads->reservedBytes},
                                                  {"batchHighWaterBytes", uploads->highWaterBytes},
                                                  {"batches", uploads->batches}};
    if (rayScene)
        result["resourceReuse"]["rayScene"] = {{"geometryPacks", rayScene->geometryPacks},
                                               {"uploadBatches", rayScene->uploadBatches},
                                               {"uploadedBytes", rayScene->uploadedBytes},
                                               {"historyEvictions", rayScene->historyEvictions},
                                               {"cachedViews", rayScene->cachedViews},
                                               {"historyBytes", rayScene->historyBytes}};
    result["adapterIdentity"] = {{"vendorId", adapter.vendorId},
                                 {"deviceId", adapter.deviceId},
                                 {"software", adapter.software}};
    if (recording)
    {
        result["project"] = platform::WideToUtf8(
            std::filesystem::weakly_canonical(
                std::filesystem::path(platform::Utf8ToWide(options.projectPath)))
                .generic_wstring());
        result["benchmark"] = recording->Summary(path);
        result["benchmark"]["requestedFrames"] = options.benchmarkFrames;
        result["benchmark"]["requestedSeconds"] = options.benchmarkSeconds;
        result["benchmark"]["requestedWarmupFrames"] = options.warmupFrames;
        result["benchmark"]["requestedWarmupSeconds"] = options.warmupSeconds;
        result["benchmark"]["cpuProfiling"] = options.cpuProfile;
        if (cpuOperations)
            for (size_t i = 0; i < cpuOperations->size(); ++i)
                result["benchmark"]["cpuOperations"][rhi::CpuOperationNames[i]] = {
                    {"calls", (*cpuOperations)[i].calls},
                    {"totalMs", double((*cpuOperations)[i].nanoseconds) / 1e6}};
    }
    for (const auto& [name, pass] : passes_)
        result["gpuPasses"][name] = summary(pass);
    PROCESS_MEMORY_COUNTERS_EX process{};
    process.cb = sizeof(process);
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&process), sizeof(process)))
    {
        result["memory"]["processWorkingSetBytes"] = process.WorkingSetSize;
        result["memory"]["processPrivateBytes"] = process.PrivateUsage;
    }
    else
    {
        result["memory"]["processWorkingSetBytes"] = nullptr;
        result["memory"]["processPrivateBytes"] = nullptr;
    }
    const auto text = result.dump(2) + "\n";
    WriteFileAtomically(path, std::as_bytes(std::span{text.data(), text.size()}));
}
} // namespace renderlab::sandbox
