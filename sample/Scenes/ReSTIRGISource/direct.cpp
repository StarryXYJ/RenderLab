#include "math/math.hpp"
#include "progressive.hpp"
#include "renderer/deferred.hpp"
#include "renderer/project_callback.hpp"
#include "renderer/project_compute.hpp"
#include "renderer/project_graph_inputs.hpp"
#include "renderer/project_history.hpp"
#include "renderer/project_pipeline_context.hpp"
#include "renderer/project_ray_scene.hpp"
#include "renderer/project_settings.hpp"
#include "rendergraph/graph.hpp"
#include "rhi/runtime.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>

namespace renderlab::restir
{
namespace
{
struct alignas(16) Parameters
{
    std::array<float, 16> inverseViewProjection{}, viewProjection{};
    std::array<float, 4> camera{};
    std::array<uint32_t, 4> options{};
    std::array<std::array<float, 4>, 16> points{};
    std::array<std::array<float, 4>, 8> rectangles{};
    std::array<uint32_t, 4> reuse{};
    std::array<uint32_t, 4> sampling{};
    std::array<float, 48> padding{};
};
static_assert(sizeof(Parameters) == 768 && offsetof(Parameters, reuse) == 544);

Parameters MakeParameters(renderer::ProjectPipelineContext& context)
{
    const auto& scene = context.Scene();
    if (scene.pointLights.size() > 8 || scene.areaLights.size() > 2)
        throw std::invalid_argument(
            "ReSTIR DI supports up to eight point and two rectangle lights");
    Parameters parameters;
    parameters.inverseViewProjection = math::Inverse(scene.viewProjection).values;
    parameters.viewProjection = scene.viewProjection.values;
    parameters.camera = {scene.cameraPosition.x, scene.cameraPosition.y, scene.cameraPosition.z, 0};
    const auto sequence = context.State<uint32_t>("restirgi.di.sequence",
                                                  [] { return std::make_shared<uint32_t>(); });
    const auto& settings = context.Frame().projectSettings;
    const int32_t seed = settings ? settings->GetInt("restirgi.di-seed", -1) : -1;
    if (seed < -1)
        throw std::invalid_argument(
            "ReSTIR DI seed must be nonnegative or -1 for the frame stream");
    const bool reference = settings && settings->GetBool("restirgi.di-reference", false);
    parameters.options = {static_cast<uint32_t>(scene.pointLights.size()),
                          static_cast<uint32_t>(scene.areaLights.size()),
                          seed < 0 ? (*sequence)++ : static_cast<uint32_t>(seed),
                          reference ? 1u : 0u};
    for (size_t i = 0; i < scene.pointLights.size(); ++i)
    {
        const auto& light = scene.pointLights[i];
        parameters.points[i * 2] = {light.position.x, light.position.y, light.position.z,
                                    light.range};
        parameters.points[i * 2 + 1] = {light.color.x, light.color.y, light.color.z,
                                        light.intensity};
    }
    for (size_t i = 0; i < scene.areaLights.size(); ++i)
    {
        const auto& light = scene.areaLights[i];
        parameters.rectangles[i * 4] = {light.center.x, light.center.y, light.center.z, light.area};
        parameters.rectangles[i * 4 + 1] = {light.edgeU.x, light.edgeU.y, light.edgeU.z,
                                            light.radiance.x};
        parameters.rectangles[i * 4 + 2] = {light.edgeV.x, light.edgeV.y, light.edgeV.z,
                                            light.radiance.y};
        parameters.rectangles[i * 4 + 3] = {light.normal.x, light.normal.y, light.normal.z,
                                            light.radiance.z};
    }
    return parameters;
}

uint64_t HistoryRevision(const Parameters& p, uint64_t acceleration, uint32_t width,
                         uint32_t height)
{
    uint64_t hash = 14695981039346656037ull;
    const auto append = [&](const auto& value)
    {
        for (const auto byte : std::as_bytes(std::span{&value, size_t{1}}))
            hash = (hash ^ std::to_integer<uint8_t>(byte)) * 1099511628211ull;
    };
    append(acceleration);
    append(width);
    append(height);
    append(p.points);
    append(p.rectangles);
    append(p.options[0]);
    append(p.options[1]);
    append(p.reuse[1]);
    return hash;
}

std::shared_ptr<rhi::Pipeline> CreateDirectProgram(renderer::ProjectPipelineContext& context,
                                                   const std::string& entry)
{
    std::vector<rhi::BindingDesc> bindings{
        {0, rhi::BindingKind::AccelerationStructure}, {1, rhi::BindingKind::SampledTexture},
        {2, rhi::BindingKind::SampledTexture},        {3, rhi::BindingKind::SampledTexture},
        {4, rhi::BindingKind::ConstantBuffer},        {5, rhi::BindingKind::StorageTexture}};
    if (entry == "TemporalMain")
    {
        bindings.push_back({6, rhi::BindingKind::ReadOnlyBuffer});
        bindings.push_back({7, rhi::BindingKind::StorageBuffer});
        bindings.push_back({8, rhi::BindingKind::ReadOnlyBuffer});
    }
    if (entry == "SpatialMain")
        bindings.push_back({9, rhi::BindingKind::ReadOnlyBuffer});
    return renderer::CreateProjectComputePipeline(
        context, context.Project().root / "ReSTIRGISource/direct.hlsl", entry, std::move(bindings));
}
} // namespace

void AddDirect(renderer::ProjectPipelineContext& context, bool composite)
{
    auto& graph = context.Graph();
    const renderer::ProjectRayScene scene(context.Frame());
    const auto camera = graph.GetTextureDesc(graph.GetTexture("CameraColor"));
    auto parameters = MakeParameters(context);
    const auto& settings = context.Frame().projectSettings;
    const auto enabled = [&](const char* key) { return settings && settings->GetBool(key, false); };
    const bool temporal =
        !parameters.options[3] &&
        (settings ? settings->GetBool("restirgi.di-temporal", composite) : composite);
    const bool progressive = composite && !parameters.options[3] &&
                             (!settings || settings->GetBool("restirgi.progressive", true)) &&
                             (!settings || settings->GetInt("restirgi.di-seed", -1) < 0) &&
                             !enabled("restirgi.di-history-diagnostics") &&
                             !enabled("restirgi.di-ray-diagnostics");
    const char* finalName = progressive ? "ReSTIRDI.Raw"
                            : composite ? "Deferred.LocalLighting"
                                        : "ReSTIRDI.Output";
    const bool spatial = !parameters.options[3] && enabled("restirgi.di-spatial");
    parameters.reuse = {0, spatial, context.Frame().submissionIndex,
                        enabled("restirgi.di-history-diagnostics") ? 1u
                        : enabled("restirgi.di-ray-diagnostics")   ? 2u
                                                                   : 0u};
    const int trials = settings ? settings->GetInt("restirgi.di-trials", 1) : 1;
    if (trials < 1 || trials > 16 ||
        (trials != 1 && (temporal || spatial || parameters.options[3])))
        throw std::invalid_argument(
            "DI trial averaging requires 1-16 independent initial estimates");
    parameters.sampling[0] = static_cast<uint32_t>(trials);
    constexpr uint32_t stride = 80;
    const uint64_t bytes = uint64_t(camera.width) * camera.height * stride;
    renderer::ProjectHistoryBuffer history, view;
    rendergraph::BufferHandle current, previous, previousView;
    if (temporal || spatial)
    {
        const rhi::BufferDesc reservoirDesc{bytes, rhi::Memory::Device, "", true};
        const rhi::BufferDesc viewDesc{80, rhi::Memory::Device, "", true};
        if (temporal)
        {
            const auto revision = HistoryRevision(parameters, scene.AccelerationRevision(),
                                                  camera.width, camera.height);
            history =
                context.History().AcquireBuffer("restirdi", "samples", reservoirDesc, revision);
            view = context.History().AcquireBuffer("restirdi", "view", viewDesc, revision);
        }
        current =
            temporal ? history.current : graph.CreateBuffer("ReSTIRDI.Candidates", reservoirDesc);
        auto upload =
            context.Runtime().CreateBuffer({80, rhi::Memory::Upload, "ReSTIRDI.ViewUpload"});
        auto mapped = upload->Map();
        std::memcpy(mapped.data(), parameters.viewProjection.data(), 64);
        std::memcpy(mapped.data() + 64, parameters.camera.data(), 12);
        std::memcpy(mapped.data() + 76, &parameters.reuse[2], 4);
        const auto source =
            graph.ImportBuffer("ReSTIRDI.ViewUpload", upload, {rhi::State::HostWrite, true});
        auto dest = temporal ? view.current : graph.CreateBuffer("ReSTIRDI.View", viewDesc);
        auto copy = graph.AddCopyPass("ReSTIRDI.SaveView");
        copy.ReadBuffer(source);
        dest = copy.WriteBuffer(dest);
        copy.Execute([=](rendergraph::CopyContext& command) { command.Copy(source, dest, 80); });
        if (temporal)
            context.History().Publish(dest);
        parameters.reuse[0] = temporal && history.previousValid && view.previousValid;
        // A valid, single-record SRV for the cold branch. It is never indexed as history.
        previous = parameters.reuse[0] ? history.previous : dest;
        previousView = parameters.reuse[0] ? view.previous : dest;
    }
    const auto parameterBuffer = renderer::UploadProjectBuffer(
        graph, context.Runtime(), "ReSTIRDI.Parameters", std::as_bytes(std::span{&parameters, 1}));
    const auto dispatch = [&](const char* passName, const char* key, const char* entry,
                              bool generate, bool gather, const char* outputName)
    {
        const auto program =
            context.State<rhi::Pipeline>(key, [&] { return CreateDirectProgram(context, entry); });
        graph.CreateTexture(outputName,
                            {camera.width, camera.height, rhi::Format::Rgba32Float, true, false});
        auto pass = graph.AddComputePass(passName);
        const auto accelerationStorage =
            pass.ReadBuffer(scene.Storage(), rendergraph::Use::AccelerationStructureRead);
        const auto depth = renderer::ProjectSurfaceInputs::Depth(pass);
        const auto normal = renderer::ProjectSurfaceInputs::NormalRoughness(pass);
        const auto albedo = renderer::ProjectSurfaceInputs::AlbedoMetallic(pass);
        const auto uniform = pass.ReadBuffer(parameterBuffer, rendergraph::Use::Uniform);
        const auto output = pass.WriteTexture(outputName);
        if (generate)
        {
            previous = pass.ReadBuffer(previous);
            previousView = pass.ReadBuffer(previousView);
            current = pass.WriteBuffer(current);
        }
        if (gather)
            current = pass.ReadBuffer(current);
        const auto acceleration = scene.Acceleration();
        const auto previousBytes = parameters.reuse[0] ? bytes : stride;
        pass.Execute(
            [=](rendergraph::ComputeContext& command)
            {
                command.Bind(program);
                command.BindAccelerationStructure(0, acceleration, accelerationStorage);
                command.BindTexture(1, depth);
                command.BindTexture(2, normal);
                command.BindTexture(3, albedo);
                command.BindBuffer(4, uniform, 0, sizeof(Parameters));
                command.BindTexture(5, output);
                if (generate)
                {
                    command.BindBuffer(6, previous, 0, previousBytes, stride);
                    command.BindBuffer(7, current, 0, bytes, stride);
                    command.BindBuffer(8, previousView, 0, 80, 16);
                }
                if (gather)
                    command.BindBuffer(9, current, 0, bytes, stride);
                command.Dispatch((camera.width + 7) / 8, (camera.height + 7) / 8);
            });
        context.SetOutput(outputName);
    };
    if (temporal || spatial)
    {
        dispatch("ReSTIRDI.Temporal", "restirdi.temporal", "TemporalMain", true, false,
                 spatial ? "ReSTIRDI.TemporalOutput" : finalName);
        if (temporal)
            context.History().Publish(current);
        if (spatial)
            dispatch("ReSTIRDI.Spatial", "restirdi.spatial", "SpatialMain", false, true, finalName);
    }
    else
        dispatch("ReSTIRDI.Initial", "restirdi.initial", "CSMain", false, false, finalName);
    if (progressive)
    {
        auto revision =
            HistoryRevision(parameters, scene.AccelerationRevision(), camera.width, camera.height);
        revision = ExtendRevision(revision, scene.SurfaceRevision());
        revision = ExtendRevision(revision, scene.AtlasRevision());
        revision = ExtendRevision(revision, temporal);
        revision = ExtendRevision(revision, trials);
        AddProgressive(context, "restirdi.progressive", finalName, finalName,
                       "Deferred.LocalLighting", revision, false);
    }
    if (enabled("restirgi.fail-before-submit"))
        throw std::invalid_argument("intentional ReSTIR DI test failure");
}

int32_t BuildDirect(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    return renderlab::renderer::InvokeProjectPipeline(error, capacity, [&]() -> int32_t
    {
        auto& context = *static_cast<renderer::ProjectPipelineContext*>(opaqueContext);
        renderer::GBufferFeature().Build(context.Graph(), context.Frame());
        AddDirect(context, false);
        return 0;
    });

}
} // namespace renderlab::restir
