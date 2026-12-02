#include "assets/json_io.hpp"
#include "core/log.hpp"
#include "project/project.hpp"
#include "renderer/pipeline.hpp"
#include "renderer/project_callback.hpp"
#include "renderer/project_graph_inputs.hpp"
#include "renderer/project_history.hpp"
#include "renderer/project_module.hpp"
#include "renderer/project_requirements.hpp"
#include "renderer/project_settings.hpp"
#include "renderer/raytracing.hpp"
#include "renderer/scene_renderer.hpp"
#include "rendergraph/pool.hpp"
#include "rhi/device.hpp"
#include "rhi/runtime.hpp"
#include "rhi/upload.hpp"
#include "shader/hot_compute.hpp"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace
{
using namespace renderlab;
void Require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}
template <class F> void Fails(F work, const std::string& text)
{
    try
    {
        work();
    }
    catch (const std::exception& failure)
    {
        Require(std::string(failure.what()).find(text) != std::string::npos, failure.what());
        return;
    }
    throw std::runtime_error("Expected failure: " + text);
}
void HotComputeContracts(rhi::Runtime& runtime, shader::Target target,
                         const std::filesystem::path& root)
{
    const auto source = root / "hot-compute.hlsl";
    const auto include = root / "hot-color.hlsli";
    const auto write = [](const auto& path, const std::string& text)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << text;
        if (!output)
            throw std::runtime_error("Cannot write hot shader fixture");
    };
    const std::string program = R"(#include "hot-color.hlsli"
#ifdef SPIRV
[[vk::image_format("rgba32f")]]
#endif
RWTexture2D<float4> Output : register(u0);
[numthreads(1,1,1)] void CSMain(uint3 id : SV_DispatchThreadID) { Output[id.xy] = Color(); }
)";
    write(source, program);
    write(include, "float4 Color() { return float4(0.25,0,0,1); }\n");
    shader::ProgramRequest request;
    request.entry = {rhi::ShaderStage::Compute, source, "CSMain"};
    request.target = target;
    if (target == shader::Target::Spirv)
        request.defines["SPIRV"] = "1";
    shader::HotComputePipeline shader(runtime, request, {{0, rhi::BindingKind::StorageTexture}});
    rendergraph::Pool pool(runtime);
    struct Readback
    {
        uint64_t completion;
        std::shared_ptr<rhi::Buffer> pixels;
    };
    const auto render = [&](const shader::ComputeSelection& selected)
    {
        rendergraph::Graph graph;
        auto color = graph.CreateTexture("Output", {1, 1, rhi::Format::Rgba32Float, true, false});
        auto pass = graph.AddComputePass("Hot.Compute");
        color = pass.WriteTexture(color);
        pass.Execute(
            [=](rendergraph::ComputeContext& context)
            {
                context.Bind(selected.pipeline);
                context.BindTexture(0, color);
                context.Dispatch(1, 1);
            });
        auto readback = runtime.CreateBuffer({256, rhi::Memory::Readback, "Hot.Readback"});
        auto buffer = graph.ImportBuffer("Readback", readback, {rhi::State::CopyDest, false});
        auto copy = graph.AddCopyPass("Hot.Readback");
        copy.ReadTexture(color);
        buffer = copy.WriteBuffer(buffer);
        copy.Execute([=](rendergraph::CopyContext& context)
                     { context.CopyTexture(buffer, color, 256, false); });
        graph.Export(buffer, rhi::State::HostRead);
        graph.Compile();
        return Readback{graph.Execute(pool).completion, std::move(readback)};
    };
    const auto check = [&](const Readback& output, float expected)
    {
        runtime.Wait(output.completion);
        float value = 0;
        std::memcpy(&value, output.pixels->Map().data(), sizeof(value));
        Require(std::abs(value - expected) < 1e-5f, "Hot compute GPU output mismatch");
    };
    const auto wait = [&](auto predicate)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (std::chrono::steady_clock::now() < deadline)
        {
            shader.Poll();
            if (predicate())
                return;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        throw std::runtime_error("Hot compute update timed out: " + shader.Error());
    };
    auto initial = shader.Select();
    Require(!initial.candidate && shader.CanSubmit(initial.generation),
            "Initial shader unavailable");
    const auto oldFrame = render(initial);
    write(include, "float4 Color() { return float4(0.75,0,0,1); }\n");
    wait([&] { return shader.Select().candidate; });
    auto candidate = shader.Select();
    Require(shader.CanSubmit(candidate.generation), "Fresh candidate rejected");
    const auto newFrame = render(candidate);
    shader.Commit(candidate.generation);
    check(oldFrame, .25f);
    check(newFrame, .75f);
    check(render(shader.Select()), .75f);
    write(include, "invalid HLSL\n");
    wait([&] { return !shader.Error().empty(); });
    Require(!shader.Select().candidate, "Failed compile replaced active shader");
    check(render(shader.Select()), .75f);
    write(include, "float4 Color() { return float4(0.5,0,0,1); }\n");
    wait([&] { return shader.Select().candidate; });
    candidate = shader.Select();
    write(include, "float4 Color() { return float4(0.125,0,0,1); }\n");
    Require(!shader.CanSubmit(candidate.generation), "Stale candidate was accepted");
    shader.Poll();
    wait([&] { return shader.Select().candidate; });
    candidate = shader.Select();
    const auto recovered = render(candidate);
    shader.Commit(candidate.generation);
    check(recovered, .125f);
    write(include, "float4 Color() { return float4(0.6,0,0,1); }\n");
    wait([&] { return shader.Select().candidate; });
    candidate = shader.Select();
    shader.Reject(candidate.generation, "candidate graph rejected");
    Require(!shader.Select().candidate && shader.Error() == "candidate graph rejected",
            "Rejected graph must preserve the active shader");
    check(render(shader.Select()), .125f);
    write(source, R"(#include "hot-color.hlsli"
RWTexture2D<float4> Output : register(u0);
RWTexture2D<float4> Extra : register(u1);
[numthreads(1,1,1)] void CSMain(uint3 id : SV_DispatchThreadID) { Output[id.xy] = Color() + Extra[id.xy]; }
)");
    wait([&] { return shader.Error().find("declared layout") != std::string::npos; });
    Require(!shader.Select().candidate, "Incompatible layout replaced active shader");
    check(render(shader.Select()), .125f);
    runtime.WaitIdle();
}
class IndependentSettingsSource final : public renderer::ProjectSettingsSource
{
public:
    std::shared_ptr<const renderer::ProjectSettings> Load() const override
    {
        return renderer::ParseProjectSettings(
            R"({"version":1,"values":{"test.blue":0.5,"node.10.test.empty.4.near.v1.value":0.1,"node.10.test.empty.3.far.v1.value":0.6}})");
    }
};
} // namespace

int main(int argc, char** argv)
{
    try
    {
        Require(argc == 6, "Expected backend, module, project, shaders, output");
        Fails(
            []
            {
                (void)renderer::CreatePipeline(renderer::PipelineType::Custom)
                    .AddFeature(std::make_shared<renderer::PathDisplayFeature>())
                    .Create();
            },
            "Missing render feature dependency");
        Fails([] { (void)renderer::CreatePipeline(renderer::PipelineType::Custom)
                              .AddBuiltinStage(static_cast<renderer::BuiltinStage>(999)); },
              "Unknown built-in render stage");
        Fails([] { (void)renderer::CreatePipeline(renderer::PipelineType::Custom)
                              .AddBuiltinStage(renderer::BuiltinStage::GBuffer, "unexpected"); },
              "Only transparent stage accepts");
        Fails([] { (void)renderer::CreatePipeline(renderer::PipelineType::Custom)
                              .AddBuiltinStage(renderer::BuiltinStage::DeferredLighting)
                              .Create(); },
              "Missing render feature dependency");
        {
            std::array<char, 8> error{};
            Require(renderer::InvokeProjectPipeline(error.data(), uint32_t(error.size()),
                                                    [] { return 0; }) == 0,
                    "Callback guard changed success status");
            Require(renderer::InvokeProjectPipeline(error.data(), uint32_t(error.size()),
                        []() -> int32_t { throw std::runtime_error("long failure"); }) == 1 &&
                        std::string(error.data()) == "long fa",
                    "Callback guard did not truncate standard exception");
            error.fill(0);
            Require(renderer::InvokeProjectPipeline(error.data(), uint32_t(error.size()),
                        []() -> int32_t { throw 7; }) == 1 &&
                        std::string(error.data()) == "Unknown",
                    "Callback guard did not contain unknown exception");
            Require(renderer::InvokeProjectPipeline(nullptr, 0,
                        []() -> int32_t { throw std::runtime_error("failure"); }) == 1,
                    "Callback guard requires a diagnostic buffer");
        }
        {
            auto stages = renderer::CreatePipeline(renderer::PipelineType::Custom);
            stages.AddBuiltinStage(renderer::BuiltinStage::GBuffer)
                .AddBuiltinStage(renderer::BuiltinStage::DeferredLighting)
                .AddBuiltinStage(renderer::BuiltinStage::RayReflections);
            const auto expected = RENDERLAB_PROJECT_REQUIRE_GBUFFER_INPUTS |
                                  RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS |
                                  RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS;
            Require(stages.PreparationRequirements() == expected,
                    "Built-in preparation requirements did not aggregate");
            renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_EMPTY, expected);
        }
        {
            const auto builtin = renderer::ResolvePipelinePreparation(
                renderer::PipelineType::RayTracing, 0);
            const auto project = renderer::ResolvePipelinePreparation(
                renderer::PipelineType::Forward,
                RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS |
                    RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS |
                    RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS);
            Require(builtin.rayShadows && builtin.deferredLighting && builtin.gbuffer &&
                        builtin.reflections && project.rayShadows == builtin.rayShadows &&
                        project.deferredLighting == builtin.deferredLighting &&
                        project.gbuffer == builtin.gbuffer && project.reflections == builtin.reflections,
                    "Built-in and composed preparation differ");
            const auto projectLight = renderer::ResolvePipelinePreparation(
                renderer::PipelineType::Forward, RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS |
                                                     RENDERLAB_PROJECT_PROVIDE_LOCAL_LIGHTING);
            Require(projectLight.projectLocalLighting && projectLight.deferredLighting &&
                        !builtin.projectLocalLighting,
                    "Project local lighting preparation flag was lost");
            const auto onlyGBuffer = renderer::ResolvePipelinePreparation(
                renderer::PipelineType::Forward, RENDERLAB_PROJECT_REQUIRE_GBUFFER_INPUTS);
            Require(onlyGBuffer.gbuffer && !onlyGBuffer.deferredLighting &&
                        !onlyGBuffer.rayShadows && !onlyGBuffer.reflections,
                    "Independent GBuffer requested unrelated preparation");
        }
        renderer::ValidateProjectRequirements(0, false, false, false);
        renderer::ValidateProjectRequirements(7, true, true, true);
        renderer::ValidateProjectRequirements(32, false, false, false);
        renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_EMPTY,
                                             RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS |
                                                 RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS |
                                                 RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS);
        renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_EMPTY,
                                             RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS |
                                                 RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS);
        renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_EMPTY,
                                             RENDERLAB_PROJECT_REQUIRE_GBUFFER_INPUTS);
        renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_EMPTY,
                                             RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS);
        renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_EMPTY,
                                             RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS |
                                                 RENDERLAB_PROJECT_PROVIDE_LOCAL_LIGHTING);
        Fails(
            []
            {
                renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_EMPTY,
                                                     RENDERLAB_PROJECT_PROVIDE_LOCAL_LIGHTING);
            },
            "requires deferred inputs");
        Fails(
            []
            {
                renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_DEFERRED,
                                                     RENDERLAB_PROJECT_PROVIDE_LOCAL_LIGHTING |
                                                         RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS);
            },
            "on the empty base");
        Fails([] { renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_FORWARD,
                                                        RENDERLAB_PROJECT_REQUIRE_GBUFFER_INPUTS); },
              "require the empty base");
        Fails([] { renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_EMPTY, 1u << 31); },
              "Unknown project pipeline requirement");
        Fails(
            []
            {
                renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_FORWARD,
                                                     RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS);
            },
            "incompatible with this base");
        Fails(
            []
            {
                renderer::ValidateProjectPreparation(
                    RENDERLAB_PROJECT_DEFERRED, RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS |
                                                    RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS);
            },
            "require the empty base");
        Fails(
            []
            {
                renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_EMPTY,
                                                     RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS);
            },
            "require deferred inputs");
        Fails(
            []
            {
                renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_EMPTY,
                                                     RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS);
            },
            "require deferred inputs");
        Fails(
            []
            {
                renderer::ValidateProjectPreparation(RENDERLAB_PROJECT_EMPTY,
                                                     RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS |
                                                         RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS);
            },
            "compatible empty base");
        Fails([] { renderer::ValidateProjectRequirements(1, false, true, true); },
              "acceleration structures");
        Fails([] { renderer::ValidateProjectRequirements(2, true, false, true); }, "Ray Query");
        Fails([] { renderer::ValidateProjectRequirements(4, true, true, false); },
              "ray tracing pipeline");
        Fails([] { renderer::ValidateProjectRequirements(8, false, true, true); },
              "acceleration structures");
        Fails([] { renderer::ValidateProjectRequirements(16, false, true, true); },
              "acceleration structures");
        Fails([] { renderer::ValidateProjectRequirements(64, true, false, true); }, "Ray Query");
        Fails([] { renderer::ValidateProjectRequirements(128, true, false, true); }, "Ray Query");
        Fails([] { renderer::ValidateProjectRequirements(128, true, true, false); },
              "ray tracing pipeline");
        Fails([] { renderer::ValidateProjectRequirements(256, false, true, true); },
              "acceleration structures");
        Fails([] { renderer::ValidateProjectRequirements(256, true, false, true); }, "Ray Query");
        Fails([] { renderer::ValidateProjectRequirements(256, true, true, false); },
              "ray tracing pipeline");
        Fails([] { renderer::ValidateProjectRequirements(1u << 31, true, true, true); },
              "Unknown project pipeline requirement");
        const auto modulePath = std::filesystem::absolute(argv[2]);
        const auto source = std::filesystem::path(argv[3]);
        const auto output = std::filesystem::path(argv[5]);
        const auto root = output / project::NewId();
        std::filesystem::create_directories(root);
        std::filesystem::copy(source.parent_path() / "Assets", root / "Assets",
                              std::filesystem::copy_options::recursive);
        std::filesystem::copy_file(source, root / "project.rlproject");
        {
            std::ofstream shader(root / "project-ray-query.hlsl", std::ios::binary);
            shader << R"(RaytracingAccelerationStructure Scene : register(t0);
#ifdef SPIRV
[[vk::image_format("rgba32f")]]
#endif
RWTexture2D<float4> Output : register(u1);
[numthreads(8,8,1)] void CSMain(uint3 id : SV_DispatchThreadID)
{
    uint width, height; Output.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) return;
    RayDesc ray; ray.Origin = float3(-2.7, 1.1, 5); ray.Direction = float3(0, 0, -1);
    ray.TMin = .001; ray.TMax = 100;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 2, ray);
    while (query.Proceed()) {}
    Output[id.xy] = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT
        ? float4(.8,0,0,1) : float4(.3,0,0,1);
})";
            if (!shader)
                throw std::runtime_error("Cannot write project ray query fixture");
        }
        {
            std::ofstream shader(root / "project-ray-surface.hlsl", std::ios::binary);
            shader << R"(#define RENDERLAB_RAY_QUERY_SURFACE
#include "RaySurface.hlsli"
RaytracingAccelerationStructure Scene : register(t0);
#ifdef SPIRV
[[vk::image_format("rgba32f")]]
#endif
RWTexture2D<float4> Output : register(u1);
[numthreads(8,8,1)] void CSMain(uint3 id : SV_DispatchThreadID)
{
    uint width, height; Output.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) return;
    RayDesc ray; ray.Origin = float3(-2.7, 1.1, 5); ray.Direction = float3(0, 0, -1);
    ray.TMin = .001; ray.TMax = 100;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(Scene, RAY_FLAG_NONE, 2, ray);
    while (query.Proceed()) {}
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
        Output[id.xy] = 0;
        return;
    }
    bool unlit;
    MaterialSurface surface = EvaluateRaySurfaceData(
        query.CommittedInstanceID(), query.CommittedPrimitiveIndex(),
        query.CommittedTriangleBarycentrics(), query.CommittedWorldToObject3x4(),
        query.CommittedObjectToWorld3x4(), ray.Direction, unlit);
    Output[id.xy] = float4(surface.baseColor.r, surface.metallic,
                            surface.perceptualRoughness, unlit ? 0 : 1);
})";
            if (!shader)
                throw std::runtime_error("Cannot write project ray surface fixture");
        }
        Logger logger(output / "project-render.log");
        rhi::DeviceOptions deviceOptions;
        deviceOptions.backend =
            std::string(argv[1]) == "dx12" ? rhi::Backend::Dx12 : rhi::Backend::Vulkan;
        deviceOptions.validation = rhi::ValidationMode::On;
        auto device = rhi::CreateDevice(deviceOptions, logger);
        {
            auto runtime = device->CreateRuntime();
            std::cout << "Ray capabilities: acceleration="
                      << runtime->SupportsAccelerationStructures()
                      << " query=" << runtime->SupportsRayQuery()
                      << " pipeline=" << runtime->SupportsRayTracingPipeline() << '\n';
            runtime->SetAllocationBudget(1024ull * 1024 * 1024);
            {
                rendergraph::Graph graph;
                Fails([&] { renderer::UploadProjectBuffer(graph, *runtime, "empty", {}); },
                      "Project upload cannot be empty");
                auto pass = graph.AddComputePass("Missing surface");
                Fails([&] { renderer::ProjectSurfaceInputs::AlbedoMetallic(pass); },
                      "GBuffer.AlbedoMetallic");
                Fails([&] { renderer::ProjectSurfaceInputs::NormalRoughness(pass); },
                      "GBuffer.NormalRoughness");
                Fails([&] { renderer::ProjectSurfaceInputs::EmissionOcclusion(pass); },
                      "GBuffer.EmissionOcclusion");
                Fails([&] { renderer::ProjectSurfaceInputs::Depth(pass); }, "CameraDepth");
            }
            HotComputeContracts(*runtime,
                                deviceOptions.backend == rhi::Backend::Dx12 ? shader::Target::Dxil
                                                                            : shader::Target::Spirv,
                                root);
            // Exercise buffer contents and transaction rollback on the actual backend.
            {
                renderer::ProjectHistoryStore store;
                rendergraph::Pool pool(*runtime);
                runtime->SetCpuProfiling(true);
                uint64_t lastHistoryBufferCreates = 0;
                auto frame = [&](uint32_t value, uint64_t revision, bool cancel)
                {
                    rendergraph::Graph graph;
                    renderer::ProjectHistoryFrame history(store, graph, *runtime, "test", "view");
                    const auto before = runtime->GetCpuProfile();
                    const auto buffer = history.AcquireBuffer("node", "reservoir", {16}, revision);
                    lastHistoryBufferCreates = rhi::Difference(runtime->GetCpuProfile(), before)
                                                   [size_t(rhi::CpuOperation::BufferCreate)]
                                                       .calls;
                    if (cancel)
                        return std::pair{buffer.previousValid, 0u};
                    auto upload =
                        runtime->CreateBuffer({16, rhi::Memory::Upload, "history upload"});
                    std::memcpy(upload->Map().data(), &value, sizeof(value));
                    auto input = graph.ImportBuffer("input", upload, {rhi::State::HostWrite, true});
                    auto write = graph.AddCopyPass("write history");
                    write.ReadBuffer(input);
                    const auto written = write.WriteBuffer(buffer.current);
                    write.Execute([=](rendergraph::CopyContext& context)
                                  { context.Copy(input, written, 16); });
                    history.Publish(written);
                    std::shared_ptr<rhi::Buffer> readback;
                    if (buffer.previousValid)
                    {
                        readback =
                            runtime->CreateBuffer({16, rhi::Memory::Readback, "history readback"});
                        auto destination =
                            graph.ImportBuffer("readback", readback, {rhi::State::CopyDest, false});
                        auto copy = graph.AddCopyPass("read previous");
                        copy.ReadBuffer(buffer.previous);
                        destination = copy.WriteBuffer(destination);
                        copy.Execute([=](rendergraph::CopyContext& context)
                                     { context.Copy(buffer.previous, destination, 16); });
                        graph.Export(destination, rhi::State::HostRead);
                    }
                    history.ValidateComplete();
                    graph.Compile();
                    const auto submission = graph.Execute(pool);
                    history.Commit(submission.completion);
                    runtime->Wait(submission.completion);
                    uint32_t previous = 0;
                    if (readback)
                        std::memcpy(&previous, readback->Map().data(), sizeof(previous));
                    return std::pair{buffer.previousValid, previous};
                };
                Require(!frame(11, 0, false).first, "First buffer history must be cold");
                Require(lastHistoryBufferCreates == 2, "Initial history must allocate two buffers");
                Require(frame(22, 0, false) == std::pair{true, 11u},
                        "Buffer history lost previous data");
                Require(!frame(99, 1, true).first, "Changed revision should be cold");
                Require(lastHistoryBufferCreates == 0, "Cancelled revision allocated history buffers");
                Require(frame(33, 0, false) == std::pair{true, 22u},
                        "Cancelled frame changed buffer history");
                Require(!frame(44, 1, false).first, "Buffer revision did not reset history");
                Require(lastHistoryBufferCreates == 0, "Revision change allocated history buffers");
                Require(frame(55, 1, false) == std::pair{true, 44u},
                        "Reset buffer did not persist");
                {
                    rendergraph::Graph graph;
                    renderer::ProjectHistoryFrame history(store, graph, *runtime, "test", "view");
                    Fails([&]
                          { history.AcquireBuffer("node", "invalid", {16, rhi::Memory::Upload}); },
                          "ordinary nonempty device memory");
                    const auto buffer = history.AcquireBuffer("node", "reservoir", {16}, 1);
                    Require(buffer.previousValid, "Existing buffer history disappeared");
                    Fails([&] { history.AcquireBuffer("node", "reservoir", {16}, 1); },
                          "acquired twice");
                    Fails([&] { history.Publish(buffer.current); }, "written buffer version");
                    Fails([&] { history.ValidateComplete(); }, "buffer was not published");
                }
                Require(frame(66, 1, false) == std::pair{true, 55u},
                        "Rejected buffer frame changed history");
                {
                    rendergraph::Graph graph;
                    renderer::ProjectHistoryFrame history(store, graph, *runtime, "test", "view");
                    const auto before = runtime->GetCpuProfile();
                    const auto resized = history.AcquireBuffer("node", "reservoir", {32}, 1);
                    const auto count = rhi::Difference(runtime->GetCpuProfile(), before)
                                           [size_t(rhi::CpuOperation::BufferCreate)]
                                               .calls;
                    Require(!resized.previousValid && count == 2,
                            "Resized history must allocate a cold pair");
                }
                Require(frame(77, 1, false) == std::pair{true, 66u},
                        "Cancelled resize changed buffer history");
                for (uint32_t revision = 100; revision != 116; ++revision)
                {
                    rendergraph::Graph graph;
                    renderer::ProjectHistoryFrame history(store, graph, *runtime, "test", "view");
                    const auto before = runtime->GetCpuProfile();
                    const auto buffer = history.AcquireBuffer("node", "reservoir", {16}, revision);
                    Require(!buffer.previousValid &&
                                rhi::Difference(runtime->GetCpuProfile(), before)
                                        [size_t(rhi::CpuOperation::BufferCreate)].calls == 0,
                            "In-flight revision reset allocated or exposed old history");
                    auto upload = runtime->CreateBuffer({16, rhi::Memory::Upload, "history upload"});
                    std::memcpy(upload->Map().data(), &revision, sizeof(revision));
                    auto input = graph.ImportBuffer("input", upload, {rhi::State::HostWrite, true});
                    auto write = graph.AddCopyPass("write history");
                    write.ReadBuffer(input);
                    const auto written = write.WriteBuffer(buffer.current);
                    write.Execute([=](rendergraph::CopyContext& context)
                                  { context.Copy(input, written, 16); });
                    history.Publish(written);
                    graph.Compile();
                    const auto submission = graph.Execute(pool);
                    history.Commit(submission.completion);
                }
                Require(frame(123, 115, false) == std::pair{true, 115u},
                        "In-flight revision reset lost the final history");
                runtime->SetCpuProfiling(false);
                runtime->WaitIdle();
            }
            {
                auto modules = std::make_shared<renderer::ProjectModules>(
                    std::vector<std::filesystem::path>{modulePath});
                Require(modules->Pipeline("test.raytracing").requirements ==
                            (RENDERLAB_PROJECT_REQUIRE_ACCELERATION_STRUCTURE |
                             RENDERLAB_PROJECT_REQUIRE_RAY_QUERY),
                        "Project pipeline requirements were not registered");
                Require(modules->Pipeline("test.empty").requirements == 0,
                        "Undeclared project requirements must default to zero");
                renderer::SceneRenderer renderer(*runtime,
                                                 deviceOptions.backend == rhi::Backend::Dx12
                                                     ? shader::Target::Dxil
                                                     : shader::Target::Spirv,
                                                 root / "project.rlproject", argv[4], {}, modules);
                modules.reset();
                Require(GetModuleHandleW(modulePath.filename().c_str()) != nullptr,
                        "Renderer did not retain its project module");
                auto color = runtime->CreateTexture({40, 40, rhi::Format::Rgba8Srgb, false, true});
                renderer::SceneRenderOptions settings;
                settings.pipeline = renderer::PipelineType::Forward;
                settings.projectPipeline = "test.blue";
                settings.sceneHdrDiagnostics = true;
                settings.captureGraph = true;
                renderer.SelectPipeline("renderlab.forward", settings);
                const auto builtinForward =
                    renderer.Render(color, rhi::State::Undefined, nullptr, false, {}, settings);
                runtime->Wait(builtinForward.completion);
                const auto builtinPixels = builtinForward.sceneHdr->Map();
                const std::vector<std::byte> builtinCopy(builtinPixels.begin(),
                                                         builtinPixels.end());
                renderer.SelectPipeline("test.composed-forward", settings);
                renderer.ValidateOptions(settings);
                const auto composedForward =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(composedForward.completion);
                const auto composedPixels = composedForward.sceneHdr->Map();
                const auto pitch = rhi::TextureRowPitch(40, rhi::Format::Rgba32Float);
                for (size_t row = 0; row < 40; ++row)
                    Require(std::memcmp(builtinCopy.data() + row * pitch,
                                        composedPixels.data() + row * pitch, 40 * 16) == 0,
                            "Composed Forward HDR differs from builtin Forward");
                for (const auto* name : {"MainLight.Shadow", "Forward.Opaque"})
                    Require(std::ranges::any_of(composedForward.graphSnapshot->passes,
                                                [name](const auto& pass)
                                                { return pass.name == name && pass.live; }),
                            "Composed Forward feature missing from graph");
                renderer.SelectPipeline("renderlab.deferred", settings);
                const auto builtinDeferred =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(builtinDeferred.completion);
                const auto deferredPixels = builtinDeferred.sceneHdr->Map();
                const std::vector<std::byte> deferredCopy(deferredPixels.begin(),
                                                          deferredPixels.end());
                renderer.SelectPipeline("test.composed-deferred-marker", settings);
                const auto markerFrame = renderer.Render(color, rhi::State::CopySource, nullptr,
                                                         false, {}, settings);
                runtime->Wait(markerFrame.completion);
                const auto& markerPasses = markerFrame.graphSnapshot->passes;
                const auto marker = std::ranges::find_if(markerPasses, [](const auto& pass)
                                                          { return pass.name == "Project.Marker"; });
                const auto gbufferStage = std::ranges::find_if(markerPasses, [](const auto& pass)
                                                                { return pass.name == "Deferred.GBuffer"; });
                const auto lightingStage = std::ranges::find_if(markerPasses, [](const auto& pass)
                                                                 { return pass.name == "Deferred.Lighting"; });
                Require(marker != markerPasses.end() && gbufferStage != markerPasses.end() &&
                            lightingStage != markerPasses.end() && marker->live &&
                            gbufferStage < marker && marker < lightingStage,
                        "Custom stage was not inserted between GBuffer and lighting");
                renderer.SelectPipeline("test.composed-deferred", settings);
                renderer.ValidateOptions(settings);
                const auto composedDeferred =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(composedDeferred.completion);
                const auto composedDeferredPixels = composedDeferred.sceneHdr->Map();
                for (size_t row = 0; row < 40; ++row)
                    Require(std::memcmp(deferredCopy.data() + row * pitch,
                                        composedDeferredPixels.data() + row * pitch, 40 * 16) == 0,
                            "Composed Deferred HDR differs from builtin Deferred");
                for (const auto* name : {"Deferred.GBuffer", "Deferred.Lighting"})
                    Require(std::ranges::any_of(composedDeferred.graphSnapshot->passes,
                                                [name](const auto& pass)
                                                { return pass.name == name && pass.live; }),
                            "Composed Deferred feature missing from graph");
                renderer.SelectPipeline("test.blue", settings);
                renderer.ValidateOptions(settings);
                const auto frame =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(frame.completion);
                Require(frame.sceneHdr && frame.graphSnapshot,
                        "Missing project graph or HDR readback");
                Require(
                    std::ranges::any_of(frame.graphSnapshot->passes, [](const auto& pass)
                                        { return pass.name == "Project.BlueClear" && pass.live; }),
                    "Project node is absent from the submitted graph");
                const auto& plan = *frame.graphSnapshot;
                Require(std::ranges::any_of(plan.edges,
                                            [&](const auto& edge)
                                            {
                                                return plan.passes[edge.before].name ==
                                                           "Project.BlueClear" &&
                                                       plan.passes[edge.after].name ==
                                                           "Project.Marker";
                                            }),
                        "Project nodes have no explicit ordering edge");
                std::array<float, 4> pixel{};
                std::memcpy(pixel.data(), frame.sceneHdr->Map().data(), sizeof(pixel));
                Require(std::abs(pixel[0]) < 1e-5f && std::abs(pixel[1] - .25f) < 1e-5f &&
                            std::abs(pixel[2] - .75f) < 1e-5f,
                        "Project node did not change rendered HDR output");
                const auto hotSource = root / "hot-frame.hlsl";
                const auto hotInclude = root / "hot-frame.hlsli";
                const auto writeHot = [](const auto& path, std::string_view value)
                {
                    std::ofstream out(path, std::ios::binary | std::ios::trunc);
                    out << value;
                    if (!out)
                        throw std::runtime_error("Cannot write project hot shader");
                };
                writeHot(hotSource, R"(#include "hot-frame.hlsli"
#ifdef SPIRV
[[vk::image_format("rgba32f")]]
#endif
RWTexture2D<float4> Output : register(u0);
[numthreads(1,1,1)] void CSMain(uint3 id : SV_DispatchThreadID) { Output[id.xy] = Color(); }
)");
                writeHot(hotInclude, "float4 Color() { return float4(0.2,0,0,1); }\n");
                renderer.SelectPipeline("test.hot", settings);
                const auto checkHot = [&](float value)
                {
                    const auto result = renderer.Render(color, rhi::State::CopySource, nullptr,
                                                        false, {}, settings);
                    runtime->Wait(result.completion);
                    std::memcpy(pixel.data(), result.sceneHdr->Map().data(), sizeof(pixel));
                    Require(std::abs(pixel[0] - value) < 1e-5f,
                            "Project shader frame output mismatch");
                };
                const auto waitHot = [&](bool candidate)
                {
                    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
                    while (std::chrono::steady_clock::now() < until)
                    {
                        const bool pending = renderer.PollProjectShaders("test.hot");
                        const auto errors = renderer.TakeProjectShaderDiagnostics();
                        if ((candidate && pending) || (!candidate && !errors.empty()))
                            return;
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                    throw std::runtime_error("Project shader update timed out");
                };
                checkHot(.2f);
                writeHot(hotInclude, "float4 Color() { return float4(0.7,0,0,1); }\n");
                waitHot(true);
                checkHot(.7f);
                writeHot(hotInclude, "invalid HLSL\n");
                waitHot(false);
                checkHot(.7f);
                writeHot(hotInclude, "float4 Color() { return float4(0.4,0,0,1); }\n");
                waitHot(true);
                settings.projectSettings = renderer::ParseProjectSettings(
                    R"({"version":1,"values":{"test.reject-candidate":true}})");
                checkHot(.7f);
                Require(!renderer.TakeProjectShaderDiagnostics().empty(),
                        "Candidate failure was not reported");
                settings.projectSettings.reset();
                writeHot(hotInclude, "float4 Color() { return float4(0.5,0,0,1); }\n");
                waitHot(true);
                checkHot(.5f);
                renderer.SelectPipeline("test.blue", settings);
                const IndependentSettingsSource customSource;
                settings.projectSettings = customSource.Load();
                const auto customFrame =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(customFrame.completion);
                std::memcpy(pixel.data(), customFrame.sceneHdr->Map().data(), sizeof(pixel));
                Require(std::abs(pixel[2] - .5f) < 1e-5f,
                        "An independent settings source did not reach the project node");
                settings.projectSettings.reset();
                settings.projectPipeline = "test.empty";
                renderer.ValidateOptions(settings);
                const auto emptyFrame =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(emptyFrame.completion);
                Require(emptyFrame.sceneHdr && emptyFrame.graphSnapshot,
                        "Missing empty project graph or HDR readback");
                std::memcpy(pixel.data(), emptyFrame.sceneHdr->Map().data(), sizeof(pixel));
                Require(std::abs(pixel[0] - .5f) < 1e-5f && std::abs(pixel[1] - .25f) < 1e-5f &&
                            std::abs(pixel[2] - .75f) < 1e-5f,
                        "Empty pipeline did not supply its declared output");
                Require(
                    std::ranges::any_of(emptyFrame.graphSnapshot->passes, [](const auto& pass)
                                        { return pass.name == "Project.EmptyClear" && pass.live; }),
                    "Empty pipeline's output pass is not live");
                Require(
                    std::ranges::none_of(emptyFrame.graphSnapshot->passes, [](const auto& pass)
                                         { return pass.name == "Forward.Opaque" && pass.live; }),
                    "Empty pipeline unexpectedly built Forward");
                settings.projectSettings = customSource.Load();
                const auto nodeFrame =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(nodeFrame.completion);
                std::memcpy(pixel.data(), nodeFrame.sceneHdr->Map().data(), sizeof(pixel));
                Require(std::abs(pixel[0] - .1f) < 1e-5f && std::abs(pixel[2] - .6f) < 1e-5f,
                        "Independent node settings did not reach the output");
                settings.projectSettings.reset();
                renderer.SelectPipeline("test.gbuffer-only", settings);
                renderer.ValidateOptions(settings);
                const auto onlyGBuffer = renderer.Render(color, rhi::State::CopySource, nullptr,
                                                         false, {}, settings);
                runtime->Wait(onlyGBuffer.completion);
                Require(std::ranges::any_of(onlyGBuffer.graphSnapshot->passes, [](const auto& pass)
                                            { return pass.name == "Deferred.GBuffer" && pass.live; }),
                        "GBuffer-only project did not execute GBuffer");
                Require(std::ranges::none_of(onlyGBuffer.graphSnapshot->passes, [](const auto& pass)
                                             { return pass.name == "Deferred.Lighting" && pass.live; }),
                        "GBuffer-only project executed Deferred lighting");
                const auto onlyGBufferBytes = onlyGBuffer.sceneHdr->Map();
                const std::vector<std::byte> onlyGBufferCopy(onlyGBufferBytes.begin(),
                                                            onlyGBufferBytes.end());
                renderer.SelectPipeline("test.gbuffer-reference", settings);
                const auto referenceGBuffer = renderer.Render(color, rhi::State::CopySource,
                                                              nullptr, false, {}, settings);
                runtime->Wait(referenceGBuffer.completion);
                const auto referenceBytes = referenceGBuffer.sceneHdr->Map();
                const auto gbufferPitch = rhi::TextureRowPitch(40, rhi::Format::Rgba32Float);
                for (size_t row = 0; row < 40; ++row)
                    Require(std::memcmp(onlyGBufferCopy.data() + row * gbufferPitch,
                                        referenceBytes.data() + row * gbufferPitch, 40 * 16) == 0,
                            "Independent GBuffer differs from Deferred GBuffer");
                renderer.SelectPipeline("test.deferred", settings);
                Require(settings.pipeline == renderer::PipelineType::Deferred,
                        "Deferred project base did not resolve");
                renderer.ValidateOptions(settings);
                const auto deferredFrame =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(deferredFrame.completion);
                Require(
                    std::ranges::any_of(deferredFrame.graphSnapshot->passes, [](const auto& pass)
                                        { return pass.name == "Deferred.Lighting" && pass.live; }),
                    "Deferred project pipeline did not execute its base");
                if (runtime->SupportsAccelerationStructures() && runtime->SupportsRayQuery() &&
                    runtime->SupportsRayTracingPipeline())
                {
                    settings.reflectionHistory = false;
                    settings.reflectionDenoise = false;
                    settings.reflectionTemporal = false;
                    renderer.SelectPipeline("renderlab.raytracing", settings);
                    const auto builtinRay = renderer.Render(color, rhi::State::CopySource, nullptr,
                                                            false, {}, settings);
                    runtime->Wait(builtinRay.completion);
                    const auto builtinRayPixels = builtinRay.sceneHdr->Map();
                    const std::vector<std::byte> builtinRayCopy(builtinRayPixels.begin(),
                                                                builtinRayPixels.end());
                    renderer.SelectPipeline("test.composed-raytracing", settings);
                    renderer.ValidateOptions(settings);
                    const auto composedRay = renderer.Render(color, rhi::State::CopySource, nullptr,
                                                             false, {}, settings);
                    runtime->Wait(composedRay.completion);
                    const auto composedRayPixels = composedRay.sceneHdr->Map();
                    const auto rayPitch = rhi::TextureRowPitch(40, rhi::Format::Rgba32Float);
                    for (size_t row = 0; row < 40; ++row)
                        Require(std::memcmp(builtinRayCopy.data() + row * rayPitch,
                                            composedRayPixels.data() + row * rayPitch,
                                            40 * 16) == 0,
                                "Composed ray tracing HDR differs from builtin");
                    for (const auto* name : {"RayTracing.Shadows", "RayTracing.Reflection.Trace"})
                        Require(std::ranges::any_of(composedRay.graphSnapshot->passes,
                                                    [name](const auto& pass)
                                                    { return pass.name == name && pass.live; }),
                                "Composed ray tracing feature missing from graph");
                    renderer.SelectPipeline("test.composed-reflection", settings);
                    renderer.ValidateOptions(settings);
                    const auto reflectionOnly = renderer.Render(color, rhi::State::CopySource,
                                                                nullptr, false, {}, settings);
                    runtime->Wait(reflectionOnly.completion);
                    Require(std::ranges::any_of(reflectionOnly.graphSnapshot->passes,
                                                [](const auto& pass)
                                                { return pass.name == "RayTracing.Reflection.Trace" &&
                                                         pass.live; }),
                            "Reflection-only pipeline did not trace reflections");
                    Require(std::ranges::none_of(reflectionOnly.graphSnapshot->passes,
                                                 [](const auto& pass)
                                                 { return pass.name == "RayTracing.Shadows" &&
                                                          pass.live; }),
                            "Reflection-only pipeline unexpectedly executed ray shadows");
                    renderer.SelectPipeline("test.composed-raytracing", settings);
                    settings.reflectionHistory = true;
                    settings.environmentIntensity = .619f;
                    const auto projectFirst = renderer.Render(color, rhi::State::CopySource,
                                                              nullptr, false, {}, settings);
                    runtime->Wait(projectFirst.completion);
                    renderer.SelectPipeline("renderlab.raytracing", settings);
                    const auto builtinFirst = renderer.Render(color, rhi::State::CopySource,
                                                              nullptr, false, {}, settings);
                    runtime->Wait(builtinFirst.completion);
                    renderer.SelectPipeline("test.composed-raytracing", settings);
                    const auto projectSecond = renderer.Render(color, rhi::State::CopySource,
                                                               nullptr, false, {}, settings);
                    runtime->Wait(projectSecond.completion);
                    Require(projectFirst.reflectionSamples == 1 &&
                                builtinFirst.reflectionSamples == 1 &&
                                projectSecond.reflectionSamples == 2,
                            "Project and builtin reflection histories were not isolated");
                    settings.environmentIntensity.reset();
                    settings.reflectionHistory = false;
                    renderer.SelectPipeline("renderlab.pathtracing", settings);
                    const auto builtinPath = renderer.Render(color, rhi::State::CopySource, nullptr,
                                                             false, {}, settings);
                    runtime->Wait(builtinPath.completion);
                    const auto builtinPathPixels = builtinPath.sceneHdr->Map();
                    const std::vector<std::byte> builtinPathCopy(builtinPathPixels.begin(),
                                                                 builtinPathPixels.end());
                    renderer.SelectPipeline("test.composed-path", settings);
                    renderer.ValidateOptions(settings);
                    const auto projectPath = renderer.Render(color, rhi::State::CopySource, nullptr,
                                                             false, {}, settings);
                    runtime->Wait(projectPath.completion);
                    const auto projectPathPixels = projectPath.sceneHdr->Map();
                    for (size_t row = 0; row < 40; ++row)
                        Require(std::memcmp(builtinPathCopy.data() + row * rayPitch,
                                            projectPathPixels.data() + row * rayPitch,
                                            40 * 16) == 0,
                                "Composed path tracing HDR differs from builtin");
                    const auto projectPathSecond = renderer.Render(color, rhi::State::CopySource,
                                                                   nullptr, false, {}, settings);
                    runtime->Wait(projectPathSecond.completion);
                    Require(builtinPath.reflectionSamples == 8 &&
                                projectPath.reflectionSamples == 8 &&
                                projectPathSecond.reflectionSamples == 16,
                            "Project path tracing history was not isolated");
                    settings.pathSeed = 43;
                    settings.reflectionDenoise = true;
                    settings.reflectionTemporal = true;
                    renderer.SelectPipeline("renderlab.pathtracing", settings);
                    const auto builtinFiltered = renderer.Render(color, rhi::State::CopySource,
                                                                 nullptr, false, {}, settings);
                    runtime->Wait(builtinFiltered.completion);
                    const auto filteredMap = builtinFiltered.sceneHdr->Map();
                    const std::vector<std::byte> filteredCopy(filteredMap.begin(),
                                                              filteredMap.end());
                    renderer.SelectPipeline("test.composed-path", settings);
                    const auto projectFiltered = renderer.Render(color, rhi::State::CopySource,
                                                                 nullptr, false, {}, settings);
                    runtime->Wait(projectFiltered.completion);
                    const auto filteredActual = projectFiltered.sceneHdr->Map();
                    for (size_t row = 0; row < 40; ++row)
                        Require(std::memcmp(filteredCopy.data() + row * rayPitch,
                                            filteredActual.data() + row * rayPitch, 40 * 16) == 0,
                                "Composed filtered path HDR differs from builtin");
                    const auto nextFiltered = renderer.Render(color, rhi::State::CopySource,
                                                              nullptr, false, {}, settings);
                    runtime->Wait(nextFiltered.completion);
                    Require(projectFiltered.reflectionTemporalFrames == 1 &&
                                nextFiltered.reflectionTemporalFrames == 2,
                            "Composed path temporal history did not advance");
                    settings.pathSeed = 0;
                    settings.reflectionDenoise = false;
                    settings.reflectionTemporal = false;
                    renderer.SelectPipeline("test.empty-ray", settings);
                    renderer.ValidateOptions(settings);
                    const auto sceneFrame = renderer.Render(color, rhi::State::CopySource, nullptr,
                                                            false, {}, settings);
                    runtime->Wait(sceneFrame.completion);
                    std::memcpy(pixel.data(), sceneFrame.sceneHdr->Map().data(), sizeof(pixel));
                    Require(std::abs(pixel[0] - .8f) < 1e-5f,
                            "Empty project Ray Query did not hit the scene");
                    Require(std::ranges::any_of(
                                sceneFrame.graphSnapshot->passes, [](const auto& pass)
                                { return pass.name == "Project.EmptyRayScene" && pass.live; }),
                            "Empty project pipeline did not read scene acceleration");
                    Require(std::ranges::none_of(
                                sceneFrame.graphSnapshot->passes, [](const auto& pass)
                                { return pass.name == "Forward.Opaque" && pass.live; }),
                            "Empty ray scene unexpectedly rendered Forward");
                    Require(std::ranges::none_of(sceneFrame.graphSnapshot->passes,
                                                 [](const auto& pass)
                                                 {
                                                     return pass.live &&
                                                            pass.name.starts_with("RayTracing.") &&
                                                            pass.name != "RayTracing.BuildTLAS";
                                                 }),
                            "Empty ray scene unexpectedly rendered an internal ray tracing pass");
                    renderer.SelectPipeline("test.empty-surface", settings);
                    renderer.ValidateOptions(settings);
                    const auto surfaceFrame = renderer.Render(color, rhi::State::CopySource,
                                                              nullptr, false, {}, settings);
                    runtime->Wait(surfaceFrame.completion);
                    std::memcpy(pixel.data(), surfaceFrame.sceneHdr->Map().data(), sizeof(pixel));
                    Require(std::abs(pixel[0] - .7f) < .01f && std::abs(pixel[1] - 1.f) < .01f &&
                                std::abs(pixel[2] - .08f) < .01f && pixel[3] == 1.f,
                            "Empty project Ray Query surface did not match the material");
                    Require(std::ranges::none_of(
                                surfaceFrame.graphSnapshot->passes,
                                [](const auto& pass)
                                {
                                    return pass.live && (pass.name == "Forward.Opaque" ||
                                                         (pass.name.starts_with("RayTracing.") &&
                                                          pass.name != "RayTracing.BuildTLAS"));
                                }),
                            "Empty surface project unexpectedly rendered an internal pipeline");
                    settings.projectSettings = renderer::ParseProjectSettings(
                        R"({"version":1,"values":{"test.surface-revision":1}})");
                    const auto stableSurface = renderer.Render(color, rhi::State::CopySource,
                                                               nullptr, false, {}, settings);
                    runtime->Wait(stableSurface.completion);
                    auto& objects = renderer.Document().objects;
                    auto firstMetal = std::ranges::find(objects, "metal-0", &scene::Object::name);
                    auto secondMetal = std::ranges::find(objects, "metal-1", &scene::Object::name);
                    Require(firstMetal != objects.end() && secondMetal != objects.end() &&
                                firstMetal->mesh && secondMetal->mesh,
                            "PBR material revision fixture is missing");
                    const auto originalMaterials = firstMetal->mesh->materials;
                    firstMetal->mesh->materials = secondMetal->mesh->materials;
                    settings.projectSettings = renderer::ParseProjectSettings(
                        R"({"version":1,"values":{"test.surface-revision":2}})");
                    const auto changedSurface = renderer.Render(color, rhi::State::CopySource,
                                                                nullptr, false, {}, settings);
                    runtime->Wait(changedSurface.completion);
                    firstMetal->mesh->materials = originalMaterials;
                    firstMetal->transform.position.x += .1f;
                    settings.projectSettings = renderer::ParseProjectSettings(
                        R"({"version":1,"values":{"test.surface-revision":3}})");
                    const auto movedSurface = renderer.Render(color, rhi::State::CopySource,
                                                              nullptr, false, {}, settings);
                    runtime->Wait(movedSurface.completion);
                    firstMetal->transform.position.x -= .1f;
                    settings.projectSettings.reset();
                    renderer.SelectPipeline("test.raytracing", settings);
                    renderer.ValidateOptions(settings);
                    const auto rayFrame = renderer.Render(color, rhi::State::CopySource, nullptr,
                                                          false, {}, settings);
                    runtime->Wait(rayFrame.completion);
                    Require(rayFrame.graphSnapshot && rayFrame.sceneHdr,
                            "Ray tracing project pipeline did not render");
                    renderer.SelectPipeline("test.pathtracing", settings);
                    renderer.ValidateOptions(settings);
                    const auto pathFrame = renderer.Render(color, rhi::State::CopySource, nullptr,
                                                           false, {}, settings);
                    runtime->Wait(pathFrame.completion);
                    Require(pathFrame.graphSnapshot && pathFrame.sceneHdr,
                            "Path tracing project pipeline did not render");
                    settings.reflectionHistory = true;
                    settings.reflectionDenoise = true;
                    settings.reflectionTemporal = true;
                }
                renderer.SelectPipeline("test.state", settings);
                const auto checkState = [&](float expected)
                {
                    auto output = renderer.Render(color, rhi::State::CopySource, nullptr, false, {},
                                                  settings);
                    runtime->Wait(output.completion);
                    std::memcpy(pixel.data(), output.sceneHdr->Map().data(), sizeof(pixel));
                    Require(std::abs(pixel[0] - expected) < 1e-5f,
                            "Project state is not reused or isolated");
                };
                checkState(.1f);
                checkState(.2f);
                renderer.SelectPipeline("test.state-other", settings);
                checkState(.1f);
                renderer.SelectPipeline("test.state", settings);
                checkState(.3f);
                renderer.SelectPipeline("test.history", settings);
                const auto firstHistory =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(firstHistory.completion);
                std::memcpy(pixel.data(), firstHistory.sceneHdr->Map().data(), sizeof(pixel));
                Require(std::abs(pixel[0] - .2f) < 1e-5f, "First history frame must be cold");
                const auto secondHistory =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(secondHistory.completion);
                std::memcpy(pixel.data(), secondHistory.sceneHdr->Map().data(), sizeof(pixel));
                Require(std::abs(pixel[0] - .2f) < 1e-5f,
                        "Previous history output was not preserved");
                renderer.SelectPipeline("test.history-other", settings);
                const auto otherHistory =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(otherHistory.completion);
                std::memcpy(pixel.data(), otherHistory.sceneHdr->Map().data(), sizeof(pixel));
                Require(std::abs(pixel[0] - .2f) < 1e-5f, "Pipeline history was not isolated");
                renderer.SelectPipeline("test.history", settings);
                const auto oldCamera = renderer.Document().activeCamera;
                auto otherCamera = renderer.Document().Get(oldCamera);
                otherCamera.id = project::NewId();
                renderer.Document().objects.push_back(otherCamera);
                renderer.Document().activeCamera = otherCamera.id;
                const auto otherView =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(otherView.completion);
                std::memcpy(pixel.data(), otherView.sceneHdr->Map().data(), sizeof(pixel));
                Require(std::abs(pixel[0] - .2f) < 1e-5f, "View history was not isolated");
                renderer.Document().activeCamera = oldCamera;
                settings.projectSettings = renderer::ParseProjectSettings(
                    R"({"version":1,"values":{"test.fail":true,"test.revision":99}})");
                Fails(
                    [&]
                    {
                        renderer.Render(color, rhi::State::CopySource, nullptr, false, {},
                                        settings);
                    },
                    "intentional history build failure");
                settings.projectSettings.reset();
                const auto recoveredHistory =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(recoveredHistory.completion);
                std::memcpy(pixel.data(), recoveredHistory.sceneHdr->Map().data(), sizeof(pixel));
                Require(std::abs(pixel[0] - .8f) < 1e-5f, "Failed frame changed committed history");
                settings.projectSettings =
                    renderer::ParseProjectSettings(R"({"version":1,"values":{"test.revision":1}})");
                const auto resetHistory =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(resetHistory.completion);
                std::memcpy(pixel.data(), resetHistory.sceneHdr->Map().data(), sizeof(pixel));
                Require(std::abs(pixel[0] - .2f) < 1e-5f,
                        "History revision did not reset the resource");
                auto smaller =
                    runtime->CreateTexture({24, 24, rhi::Format::Rgba8Srgb, false, true});
                const auto resizedHistory =
                    renderer.Render(smaller, rhi::State::Undefined, nullptr, false, {}, settings);
                runtime->Wait(resizedHistory.completion);
                std::memcpy(pixel.data(), resizedHistory.sceneHdr->Map().data(), sizeof(pixel));
                Require(std::abs(pixel[0] - .2f) < 1e-5f,
                        "History resize did not reset the resource");
                settings.projectSettings.reset();
                renderer.SelectPipeline("test.history-unpublished", settings);
                Fails(
                    [&]
                    {
                        renderer.Render(color, rhi::State::CopySource, nullptr, false, {},
                                        settings);
                    },
                    "history texture was not published");
                renderer.SelectPipeline("test.no-output", settings);
                Fails(
                    [&]
                    {
                        renderer.Render(color, rhi::State::CopySource, nullptr, false, {},
                                        settings);
                    },
                    "did not set an output");
                settings.projectPipeline = "test.failure";
                Fails(
                    [&]
                    {
                        renderer.Render(color, rhi::State::CopySource, nullptr, false, {},
                                        settings);
                    },
                    "intentional node failure");
                settings.projectPipeline = "test.missing";
                Fails([&] { renderer.ValidateOptions(settings); }, "Unknown project pipeline");
                settings.projectPipeline.clear();
                auto recovered =
                    renderer.Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                runtime->Wait(recovered.completion);
                runtime->WaitIdle();
            }
            Require(GetModuleHandleW(modulePath.filename().c_str()) == nullptr,
                    "Project module was not unloaded after renderer retirement");
            for (const auto* sceneName : {"Shadow.rlproject", "CornellBox.rlproject"})
            {
                auto modules = std::make_shared<renderer::ProjectModules>(
                    std::vector<std::filesystem::path>{modulePath});
                renderer::SceneRenderer sceneRenderer(
                    *runtime,
                    deviceOptions.backend == rhi::Backend::Dx12 ? shader::Target::Dxil
                                                                : shader::Target::Spirv,
                    source.parent_path() / sceneName, argv[4], {}, modules);
                auto target = runtime->CreateTexture({40, 40, rhi::Format::Rgba8Srgb, false, true});
                renderer::SceneRenderOptions compare;
                compare.sceneHdrDiagnostics = true;
                compare.captureGraph = true;
                compare.shadowResolution = 128;
                auto state = rhi::State::Undefined;
                for (const auto& pipelines :
                     {std::pair{"renderlab.forward", "test.composed-forward"},
                      std::pair{"renderlab.deferred", "test.composed-deferred"}})
                {
                    sceneRenderer.SelectPipeline(pipelines.first, compare);
                    const auto builtin =
                        sceneRenderer.Render(target, state, nullptr, false, {}, compare);
                    runtime->Wait(builtin.completion);
                    const auto mapped = builtin.sceneHdr->Map();
                    const std::vector<std::byte> reference(mapped.begin(), mapped.end());
                    sceneRenderer.SelectPipeline(pipelines.second, compare);
                    sceneRenderer.ValidateOptions(compare);
                    const auto composed = sceneRenderer.Render(target, rhi::State::CopySource,
                                                               nullptr, false, {}, compare);
                    runtime->Wait(composed.completion);
                    const auto actual = composed.sceneHdr->Map();
                    const auto pitch = rhi::TextureRowPitch(40, rhi::Format::Rgba32Float);
                    for (size_t row = 0; row < 40; ++row)
                        Require(std::memcmp(reference.data() + row * pitch,
                                            actual.data() + row * pitch, 40 * 16) == 0,
                                "Composed pipeline HDR differs for scene");
                    const auto feature = std::string_view(sceneName) == "Shadow.rlproject"
                                             ? "Forward.Transparent"
                                             : "AreaLight.Shadow0";
                    Require(std::ranges::any_of(composed.graphSnapshot->passes,
                                                [feature](const auto& pass)
                                                { return pass.name == feature && pass.live; }),
                            "Composed pipeline did not run the scene-specific feature");
                    state = rhi::State::CopySource;
                }
                runtime->WaitIdle();
            }
            {
                auto modules = std::make_shared<renderer::ProjectModules>(
                    std::vector<std::filesystem::path>{modulePath});
                std::weak_ptr<const renderer::ProjectModules> retained = modules;
                auto renderer = std::make_unique<renderer::SceneRenderer>(
                    *runtime,
                    deviceOptions.backend == rhi::Backend::Dx12 ? shader::Target::Dxil
                                                                : shader::Target::Spirv,
                    root / "project.rlproject", argv[4], "", std::move(modules));
                auto color = runtime->CreateTexture({40, 40, rhi::Format::Rgba8Srgb, false, true});
                renderer::SceneRenderOptions settings;
                settings.projectPipeline = "test.blue";
                (void)renderer->Render(color, rhi::State::Undefined, nullptr, false, {}, settings);
                settings.projectPipeline = "test.failure";
                Fails(
                    [&]
                    {
                        renderer->Render(color, rhi::State::CopySource, nullptr, false, {},
                                         settings);
                    },
                    "intentional node failure");
                renderer->SelectPipeline("test.history", settings);
                (void)renderer->Render(color, rhi::State::CopySource, nullptr, false, {}, settings);
                auto smaller =
                    runtime->CreateTexture({24, 24, rhi::Format::Rgba8Srgb, false, true});
                const auto resized =
                    renderer->Render(smaller, rhi::State::Undefined, nullptr, false, {}, settings);
                renderer.reset();
                if (runtime->Completed() < resized.completion)
                    Require(!retained.expired(), "In-flight submission lost its module");
                runtime->Wait(resized.completion);
                Require(retained.expired(), "Retired submission retained its module");
            }
            {
                const auto manifest = root / "project.rlproject";
                auto data = assets::detail::LoadJson(manifest);
                data["rendering"] = {{"version", 1},
                                     {"modules", {"Modules/fixture.dll"}},
                                     {"defaultPipeline", "test.blue"}};
                assets::detail::SaveJson(manifest, data);
                const auto target = deviceOptions.backend == rhi::Backend::Dx12
                                        ? shader::Target::Dxil
                                        : shader::Target::Spirv;
                Fails([&] { renderer::SceneRenderer missing(*runtime, target, manifest, argv[4]); },
                      "Cannot load project module");
                std::filesystem::create_directories(root / "Modules");
                std::filesystem::copy_file(modulePath, root / "Modules/fixture.dll");
                data["rendering"]["defaultPipeline"] = "test.missing";
                assets::detail::SaveJson(manifest, data);
                Fails([&] { renderer::SceneRenderer missing(*runtime, target, manifest, argv[4]); },
                      "Unknown project pipeline");
                data["rendering"]["defaultPipeline"] = "test.blue";
                assets::detail::SaveJson(manifest, data);
                {
                    renderer::SceneRenderer described(*runtime, target, manifest, argv[4]);
                    Require(described.ProjectDefaultPipeline() == "test.blue" &&
                                described.ProjectPipelines() ==
                                    std::vector<std::string>{
                                        "test.blue", "test.composed-deferred",
                                        "test.composed-deferred-marker", "test.composed-forward", "test.composed-path",
                                        "test.composed-raytracing", "test.composed-reflection",
                                        "test.deferred", "test.empty",
                                        "test.empty-ray", "test.empty-surface", "test.failure",
                                        "test.gbuffer-only", "test.gbuffer-reference",
                                        "test.history", "test.history-other",
                                        "test.history-unpublished", "test.hot", "test.no-output",
                                        "test.pathtracing", "test.raytracing", "test.state",
                                        "test.state-other"},
                            "Renderer did not load the project rendering descriptor");
                    auto color =
                        runtime->CreateTexture({40, 40, rhi::Format::Rgba8Srgb, false, true});
                    renderer::SceneRenderOptions settings;
                    described.SelectPipeline(described.ProjectDefaultPipeline(), settings);
                    Require(settings.pipeline == renderer::PipelineType::Forward &&
                                settings.projectPipeline == "test.blue",
                            "Stable project pipeline ID was not resolved");
                    Fails([&] { described.SelectPipeline("test.missing", settings); },
                          "Unknown project pipeline");
                    Require(settings.projectPipeline == "test.blue",
                            "Failed resolution changed the current pipeline");
                    described.SelectPipeline("renderlab.deferred", settings);
                    Require(settings.pipeline == renderer::PipelineType::Deferred &&
                                settings.projectPipeline.empty(),
                            "Built-in selection retained a project pipeline");
                    described.SelectPipeline(described.ProjectDefaultPipeline(), settings);
                    settings.sceneHdrDiagnostics = true;
                    const auto frame = described.Render(color, rhi::State::Undefined, nullptr,
                                                        false, {}, settings);
                    runtime->Wait(frame.completion);
                    std::array<float, 4> pixel{};
                    std::memcpy(pixel.data(), frame.sceneHdr->Map().data(), sizeof(pixel));
                    Require(std::abs(pixel[2] - .75f) < 1e-5f,
                            "Project-described module did not change HDR output");
                    described.SelectPipeline("test.state", settings);
                    const auto fresh = described.Render(color, rhi::State::CopySource, nullptr,
                                                        false, {}, settings);
                    runtime->Wait(fresh.completion);
                    std::memcpy(pixel.data(), fresh.sceneHdr->Map().data(), sizeof(pixel));
                    Require(std::abs(pixel[0] - .1f) < 1e-5f,
                            "Project state leaked across renderer sessions");
                }
            }
            runtime->WaitIdle();
            runtime->TrimMemory();
            Require(runtime->GetMemoryStats().used == 0, "Project render leaked GPU resources");
        }
        device->PollDiagnostics();
        device->Shutdown();
        Require(device->GetValidationErrorCount() == 0,
                "Project render produced validation errors");
        std::cout << "Project render contracts passed\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
