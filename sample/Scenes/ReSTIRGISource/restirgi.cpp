#include "math/math.hpp"
#include "progressive.hpp"
#include "renderer/deferred.hpp"
#include "renderer/forward.hpp"
#include "renderer/project_callback.hpp"
#include "renderer/project_compute.hpp"
#include "renderer/project_graph_inputs.hpp"
#include "renderer/project_history.hpp"
#include "renderer/project_module.h"
#include "renderer/project_pipeline_context.hpp"
#include "renderer/project_ray_scene.hpp"
#include "renderer/project_settings.hpp"
#include "renderer/raytracing.hpp"
#include "rendergraph/graph.hpp"
#include "rhi/runtime.hpp"

#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <span>
#include <stdexcept>
#include <vector>

namespace renderlab::restir
{
int32_t BuildDirect(void*, void*, char*, uint32_t);
void AddDirect(renderer::ProjectPipelineContext&, bool composite);
} // namespace renderlab::restir

namespace
{
struct alignas(16) Parameters
{
    std::array<float, 16> inverseViewProjection{}, viewProjection{};
    std::array<float, 4> camera{}, lightDirection{}, lightColor{}, options{}, mode{};
    std::array<std::array<float, 4>, 10> areaLights{};
    uint32_t submissionIndex = 0;
    std::array<float, 35> padding{};
};
static_assert(sizeof(Parameters) == 512);

uint64_t HistoryRevision(const Parameters& parameters, bool temporalReuse,
                         const renderlab::renderer::ProjectRayScene& scene, uint32_t width,
                         uint32_t height)
{
    uint64_t hash = 14695981039346656037ull;
    const auto append = [&](const auto& value)
    {
        for (const auto byte : std::as_bytes(std::span{&value, size_t{1}}))
            hash = (hash ^ std::to_integer<uint8_t>(byte)) * 1099511628211ull;
    };
    append(width);
    append(height);
    append(parameters.mode[0]);
    append(temporalReuse);
    append(parameters.options[3] == 4);
    if (parameters.mode[0] == 0)
    {
        append(parameters.inverseViewProjection);
        append(parameters.camera);
    }
    append(parameters.lightDirection);
    append(parameters.lightColor);
    append(parameters.areaLights);
    append(parameters.options[0]);
    const auto acceleration = scene.AccelerationRevision();
    const auto surfaces = scene.SurfaceRevision();
    const auto atlas = scene.AtlasRevision();
    append(acceleration);
    append(surfaces);
    append(atlas);
    return hash;
}

bool AddIndirect(renderlab::renderer::ProjectPipelineContext& context)
{
    using namespace renderlab::renderer;
    const ProjectRayScene scene(context.Frame());
    auto& graph = context.Graph();
    auto& runtime = context.Runtime();
    const auto program = context.State<renderlab::rhi::Pipeline>(
        "restirgi.baseline.compute",
        [&]
        {
            std::vector<renderlab::rhi::BindingDesc> layout = {
                {0, renderlab::rhi::BindingKind::AccelerationStructure},
                {1, renderlab::rhi::BindingKind::SampledTexture},
                {2, renderlab::rhi::BindingKind::SampledTexture},
                {3, renderlab::rhi::BindingKind::SampledTexture},
                {4, renderlab::rhi::BindingKind::ConstantBuffer}};
            for (uint32_t slot = 5; slot <= 9; ++slot)
                layout.push_back({slot, renderlab::rhi::BindingKind::ReadOnlyBuffer});
            layout.push_back({10, renderlab::rhi::BindingKind::SampledTexture});
            layout.push_back({11, renderlab::rhi::BindingKind::Sampler});
            layout.push_back({12, renderlab::rhi::BindingKind::StorageTexture});
            layout.push_back({13, renderlab::rhi::BindingKind::SampledTexture});
            layout.push_back({14, renderlab::rhi::BindingKind::StorageBuffer});
            layout.push_back({15, renderlab::rhi::BindingKind::ReadOnlyBuffer});
            layout.push_back({17, renderlab::rhi::BindingKind::ReadOnlyBuffer});
            return CreateProjectComputePipeline(
                context, context.Project().root / "ReSTIRGISource/indirect.hlsl", "CSMain",
                std::move(layout));
        });
    const auto& snapshot = context.Scene();
    Parameters parameters;
    parameters.inverseViewProjection = renderlab::math::Inverse(snapshot.viewProjection).values;
    parameters.viewProjection = snapshot.viewProjection.values;
    parameters.mode[0] =
        context.Frame().projectSettings &&
                context.Frame().projectSettings->GetBool("restirgi.motion-preview", false)
            ? 1.f
            : 0.f;
    parameters.camera = {snapshot.cameraPosition.x, snapshot.cameraPosition.y,
                         snapshot.cameraPosition.z, 0};
    parameters.lightDirection = {snapshot.light.direction.x, snapshot.light.direction.y,
                                 snapshot.light.direction.z, 0};
    parameters.lightColor = {snapshot.light.color.x, snapshot.light.color.y, snapshot.light.color.z,
                             snapshot.light.intensity};
    auto sequence =
        context.State<uint32_t>("restirgi.sequence", [] { return std::make_shared<uint32_t>(0); });
    parameters.options = {static_cast<float>(snapshot.areaLights.size()),
                          static_cast<float>((*sequence)++), 0, 0};
    parameters.mode[2] = 4;
    bool temporalReuse = true;
    if (const auto& settings = context.Frame().projectSettings)
    {
        parameters.mode[1] = settings->GetBool("restirgi.indirect-only", false) ? 1.f : 0.f;
        const bool average = settings->GetBool("restirgi.candidate-average", false);
        parameters.mode[3] = average ? 1.f : 0.f;
        temporalReuse = !average && settings->GetBool("restirgi.temporal-reuse", true);
        const int count = settings->GetInt("restirgi.candidate-count", 4);
        const int seed = settings->GetInt("restirgi.sample-seed", -1);
        if (count < 1 || count > 1024 || (!average && count != 4) || seed < -1 ||
            seed >= (1 << 24) || (seed >= 0 && temporalReuse))
            throw std::invalid_argument("Invalid ReSTIR GI comparison settings");
        parameters.mode[2] = static_cast<float>(count);
        if (seed >= 0)
            parameters.options[1] = static_cast<float>(seed);
        parameters.options[3] =
            settings->GetBool("restirgi.ray-diagnostics", false)                              ? 5.f
            : settings->GetBool("restirgi.surface-diagnostics", false)                        ? 4.f
            : settings->GetBool("restirgi.spatial-diagnostics", false)                        ? 3.f
            : context.Frame().projectSettings->GetBool("restirgi.sample-diagnostics", false)  ? 2.f
            : context.Frame().projectSettings->GetBool("restirgi.history-diagnostics", false) ? 1.f
                                                                                              : 0.f;
    }
    if (snapshot.areaLights.size() > 2)
        throw std::invalid_argument("ReSTIR GI baseline supports at most two area lights");
    for (size_t i = 0; i < snapshot.areaLights.size(); ++i)
    {
        const auto& light = snapshot.areaLights[i];
        parameters.areaLights[i * 5] = {light.center.x, light.center.y, light.center.z, light.area};
        parameters.areaLights[i * 5 + 1] = {light.edgeU.x, light.edgeU.y, light.edgeU.z, 0};
        parameters.areaLights[i * 5 + 2] = {light.edgeV.x, light.edgeV.y, light.edgeV.z, 0};
        parameters.areaLights[i * 5 + 3] = {light.normal.x, light.normal.y, light.normal.z, 0};
        parameters.areaLights[i * 5 + 4] = {light.radiance.x, light.radiance.y, light.radiance.z,
                                            0};
    }
    const auto camera = graph.GetTextureDesc(graph.GetTexture("CameraColor"));
    parameters.submissionIndex = context.Frame().submissionIndex;
    const auto revision =
        HistoryRevision(parameters, temporalReuse, scene, camera.width, camera.height);
    const uint64_t reservoirBytes = uint64_t(camera.width) * camera.height * 144;
    const auto history = context.History().AcquireBuffer(
        "restirgi.temporal", "reservoirs",
        {reservoirBytes, renderlab::rhi::Memory::Device, "", true}, revision);
    const auto viewHistory = context.History().AcquireBuffer(
        "restirgi.temporal", "view", {80, renderlab::rhi::Memory::Device, "", true}, revision);
    parameters.options[2] =
        temporalReuse && history.previousValid && viewHistory.previousValid ? 1.f : 0.f;
    constexpr size_t viewOffset = sizeof(Parameters);
    std::array<std::byte, viewOffset + 80> upload{};
    std::memcpy(upload.data(), &parameters, sizeof(parameters));
    std::memcpy(upload.data() + viewOffset, parameters.viewProjection.data(), 64);
    std::memcpy(upload.data() + viewOffset + 64, &parameters.submissionIndex, 4);
    const auto parameterBuffer =
        UploadProjectBuffer(graph, runtime, "ReSTIRGI.Parameters", upload);
    auto viewCopy = graph.AddCopyPass("ReSTIRGI.SaveView");
    viewCopy.ReadBuffer(parameterBuffer);
    const auto currentView = viewCopy.WriteBuffer(viewHistory.current);
    viewCopy.Execute([=](renderlab::rendergraph::CopyContext& command)
                     { command.Copy(parameterBuffer, currentView, 80, viewOffset); });
    context.History().Publish(currentView);
    graph.CreateTexture("ReSTIRGI.Output", {camera.width, camera.height,
                                            renderlab::rhi::Format::Rgba32Float, true, false});
    auto previous = history.previous;
    if (!history.previousValid)
    {
        auto zeros = runtime.CreateBuffer({144, renderlab::rhi::Memory::Upload, "ReSTIRGI.Empty"});
        std::memset(zeros->Map().data(), 0, 144);
        const auto source = graph.ImportBuffer("ReSTIRGI.EmptyUpload", zeros,
                                               {renderlab::rhi::State::HostWrite, true});
        auto empty =
            graph.CreateBuffer("ReSTIRGI.Empty", {144, renderlab::rhi::Memory::Device, "", true});
        auto clear = graph.AddCopyPass("ReSTIRGI.EmptyHistory");
        clear.ReadBuffer(source);
        empty = clear.WriteBuffer(empty);
        clear.Execute([=](renderlab::rendergraph::CopyContext& command)
                      { command.Copy(source, empty, 144); });
        previous = empty;
    }
    auto pass = graph.AddComputePass("ReSTIRGI.IndirectBaseline");
    const auto accelerationStorage =
        pass.ReadBuffer(scene.Storage(), renderlab::rendergraph::Use::AccelerationStructureRead);
    const auto depth = ProjectSurfaceInputs::Depth(pass);
    const auto normal = ProjectSurfaceInputs::NormalRoughness(pass);
    const auto albedo = ProjectSurfaceInputs::AlbedoMetallic(pass);
    const auto constantHandle =
        pass.ReadBuffer(parameterBuffer, renderlab::rendergraph::Use::Uniform);
    const auto direct = pass.ReadTexture("CameraColor");
    const auto atlas = pass.ReadTexture(scene.SurfaceAtlas().texture);
    const auto output = pass.WriteTexture("ReSTIRGI.Output");
    const auto reservoirs = pass.WriteBuffer(history.current);
    const auto previousReservoirs = pass.ReadBuffer(previous);
    const auto previousView =
        pass.ReadBuffer(viewHistory.previousValid ? viewHistory.previous : currentView);
    std::array<renderlab::rendergraph::BufferHandle, 5> handles{};
    std::array<renderlab::renderer::BufferBinding, 5> bindings{};
    const auto surfaceBuffers = scene.SurfaceBuffers();
    for (size_t i = 0; i < handles.size(); ++i)
    {
        bindings[i] = surfaceBuffers[i];
        handles[i] = pass.ReadBuffer(bindings[i].buffer, bindings[i].use, bindings[i].range);
    }
    const auto acceleration = scene.Acceleration();
    const auto sampler = scene.SurfaceSampler();
    pass.Execute(
        [=](renderlab::rendergraph::ComputeContext& command)
        {
            command.Bind(program);
            command.BindAccelerationStructure(0, acceleration, accelerationStorage);
            command.BindTexture(1, depth);
            command.BindTexture(2, normal);
            command.BindTexture(3, albedo);
            command.BindBuffer(4, constantHandle, 0, sizeof(parameters));
            for (size_t i = 0; i < handles.size(); ++i)
                command.BindBuffer(bindings[i].slot, handles[i], bindings[i].range.offset,
                                   bindings[i].range.size, bindings[i].stride);
            command.BindTexture(10, atlas);
            command.BindSampler(11, sampler);
            command.BindTexture(12, output);
            command.BindTexture(13, direct);
            command.BindBuffer(14, reservoirs, 0, reservoirBytes, 144);
            command.BindBuffer(15, previousReservoirs, 0,
                               history.previousValid ? reservoirBytes : 144, 144);
            command.BindBuffer(17, previousView, 0, 80, 16);
            command.Dispatch((camera.width + 7) / 8, (camera.height + 7) / 8);
        });
    context.History().Publish(reservoirs);
    if (context.Frame().projectSettings &&
        context.Frame().projectSettings->GetBool("restirgi.fail-before-submit", false))
        throw std::invalid_argument("intentional ReSTIR GI test failure");
    const bool spatialPreview =
        context.Frame().projectSettings &&
        context.Frame().projectSettings->GetBool("restirgi.spatial-preview", false) &&
        parameters.mode[3] == 0 && parameters.options[3] != 4 &&
        (parameters.options[3] == 0 || parameters.options[3] >= 3);
    if (spatialPreview)
    {
        const auto spatialProgram = context.State<renderlab::rhi::Pipeline>(
            "restirgi.spatial.compute",
            [&]
            {
                std::vector<renderlab::rhi::BindingDesc> layout = {
                    {0, renderlab::rhi::BindingKind::AccelerationStructure},
                    {1, renderlab::rhi::BindingKind::SampledTexture},
                    {2, renderlab::rhi::BindingKind::SampledTexture},
                    {3, renderlab::rhi::BindingKind::SampledTexture},
                    {4, renderlab::rhi::BindingKind::ConstantBuffer}};
                for (uint32_t slot = 5; slot <= 9; ++slot)
                    layout.push_back({slot, renderlab::rhi::BindingKind::ReadOnlyBuffer});
                layout.push_back({10, renderlab::rhi::BindingKind::SampledTexture});
                layout.push_back({11, renderlab::rhi::BindingKind::Sampler});
                layout.push_back({12, renderlab::rhi::BindingKind::StorageTexture});
                layout.push_back({13, renderlab::rhi::BindingKind::SampledTexture});
                layout.push_back({16, renderlab::rhi::BindingKind::ReadOnlyBuffer});
                layout.push_back({18, renderlab::rhi::BindingKind::SampledTexture});
                return CreateProjectComputePipeline(
                    context, context.Project().root / "ReSTIRGISource/indirect.hlsl", "SpatialMain",
                    std::move(layout));
            });
        graph.CreateTexture(
            "ReSTIRGI.SpatialOutput",
            {camera.width, camera.height, renderlab::rhi::Format::Rgba32Float, true, false});
        auto spatial = graph.AddComputePass("ReSTIRGI.SpatialPreview");
        const auto spatialScene = spatial.ReadBuffer(
            accelerationStorage, renderlab::rendergraph::Use::AccelerationStructureRead);
        const auto spatialDepth = spatial.ReadTexture(depth);
        const auto spatialNormal = spatial.ReadTexture(normal);
        const auto spatialAlbedo = spatial.ReadTexture(albedo);
        const auto spatialConstants =
            spatial.ReadBuffer(constantHandle, renderlab::rendergraph::Use::Uniform);
        const auto spatialDirect = spatial.ReadTexture(direct);
        const auto spatialBase = spatial.ReadTexture(output);
        const auto spatialAtlas = spatial.ReadTexture(atlas);
        const auto spatialReservoirs = spatial.ReadBuffer(reservoirs);
        const auto spatialOutput = spatial.WriteTexture("ReSTIRGI.SpatialOutput");
        std::array<renderlab::rendergraph::BufferHandle, 5> spatialSurfaces{};
        for (size_t i = 0; i < handles.size(); ++i)
            spatialSurfaces[i] = spatial.ReadBuffer(handles[i], bindings[i].use, bindings[i].range);
        spatial.Execute(
            [=](renderlab::rendergraph::ComputeContext& command)
            {
                command.Bind(spatialProgram);
                command.BindAccelerationStructure(0, acceleration, spatialScene);
                command.BindTexture(1, spatialDepth);
                command.BindTexture(2, spatialNormal);
                command.BindTexture(3, spatialAlbedo);
                command.BindBuffer(4, spatialConstants, 0, sizeof(parameters));
                for (size_t i = 0; i < spatialSurfaces.size(); ++i)
                    command.BindBuffer(bindings[i].slot, spatialSurfaces[i],
                                       bindings[i].range.offset, bindings[i].range.size,
                                       bindings[i].stride);
                command.BindTexture(10, spatialAtlas);
                command.BindSampler(11, sampler);
                command.BindTexture(12, spatialOutput);
                command.BindTexture(13, spatialDirect);
                command.BindTexture(18, spatialBase);
                command.BindBuffer(16, spatialReservoirs, 0, reservoirBytes, 144);
                command.Dispatch((camera.width + 7) / 8, (camera.height + 7) / 8);
            });
        context.SetOutput("ReSTIRGI.SpatialOutput");
    }
    else
        context.SetOutput("ReSTIRGI.Output");
    const auto& settings = context.Frame().projectSettings;
    const bool progressive = parameters.options[3] == 0 && parameters.mode[3] == 0 &&
                             (!settings || settings->GetBool("restirgi.progressive", true)) &&
                             (!settings || settings->GetInt("restirgi.sample-seed", -1) < 0);
    if (progressive)
    {
        // The view comparison is performed on the GPU to avoid reallocating history while moving.
        Parameters stableParameters = parameters;
        stableParameters.mode[0] = 1;
        auto accumulationRevision =
            HistoryRevision(stableParameters, temporalReuse, scene, camera.width, camera.height);
        accumulationRevision =
            renderlab::restir::ExtendRevision(accumulationRevision, parameters.mode[0]);
        accumulationRevision =
            renderlab::restir::ExtendRevision(accumulationRevision, parameters.mode[1]);
        accumulationRevision =
            renderlab::restir::ExtendRevision(accumulationRevision, spatialPreview);
        renderlab::restir::AddProgressive(
            context, "restirgi.progressive",
            spatialPreview ? "ReSTIRGI.SpatialOutput" : "ReSTIRGI.Output", "CameraColor",
            "ReSTIRGI.ProgressiveOutput", accumulationRevision, parameters.mode[1] == 0);
        context.SetOutput("ReSTIRGI.ProgressiveOutput");
    }
    return parameters.mode[1] != 0 || parameters.options[3] != 0;
}

template <bool Direct, bool Indirect, bool Reflections = false>
int32_t BuildScene(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    return renderlab::renderer::InvokeProjectPipeline(error, capacity, [&]() -> int32_t
    {
        using namespace renderlab::renderer;
        auto& context = *static_cast<ProjectPipelineContext*>(opaqueContext);
        auto& graph = context.Graph();
        const auto& frame = context.Frame();
        ShadowFeature().Build(graph, frame);
        // Transparent draws still use the forward area shadow maps.
        AreaShadowFeature().Build(graph, frame);
        GBufferFeature().Build(graph, frame);
        if constexpr (Direct)
            renderlab::restir::AddDirect(context, true);
        DeferredLightingFeature().Build(graph, frame);
        if constexpr (Reflections)
        {
            RayReflectionFeature().Build(graph, frame);
            if (frame.projectSettings &&
                frame.projectSettings->GetBool("restirgi.fail-after-reflections", false))
                throw std::invalid_argument("intentional failure after reflection construction");
        }
        context.SetOutput("CameraColor");
        if constexpr (Indirect)
        {
            const bool diagnostic = AddIndirect(context);
            if (diagnostic || frame.transparent.empty())
                return 0;
            auto copy = graph.AddCopyPass("ReSTIRGI.OpaqueToCamera");
            const auto source = copy.ReadTexture(context.Output());
            const auto destination = copy.WriteTexture("CameraColor");
            copy.Execute([=](renderlab::rendergraph::CopyContext& command)
                         { command.CopyTexture(source, destination); });
            context.SetOutput("CameraColor");
        }
        TransparentFeature().Build(graph, frame);
        return 0;
    });

}
const rl_project_module_v1 module = {sizeof(rl_project_module_v1),
                                     RENDERLAB_PROJECT_MODULE_ABI,
                                     RENDERLAB_PROJECT_GRAPH_ABI,
                                     _MSC_FULL_VER,
                                     _ITERATOR_DEBUG_LEVEL,
                                     RENDERLAB_PROJECT_DYNAMIC_CRT,
                                     RENDERLAB_PROJECT_DEBUG_CRT,
                                     "restirgi",
                                     0,
                                     nullptr,
                                     0,
                                     nullptr};
const rl_project_pipeline_builder_v1 builders[] = {
    {sizeof(rl_project_pipeline_builder_v1), "restirgi.baseline", RENDERLAB_PROJECT_EMPTY,
     BuildScene<false, true>, nullptr,
     RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS | RENDERLAB_PROJECT_REQUIRE_SCENE_SURFACES |
         RENDERLAB_PROJECT_REQUIRE_RAY_QUERY | RENDERLAB_PROJECT_CONTINUOUS},
    {sizeof(rl_project_pipeline_builder_v1), "restirgi.direct", RENDERLAB_PROJECT_EMPTY,
     renderlab::restir::BuildDirect, nullptr,
     RENDERLAB_PROJECT_REQUIRE_GBUFFER_INPUTS | RENDERLAB_PROJECT_REQUIRE_SCENE_ACCELERATION |
         RENDERLAB_PROJECT_REQUIRE_RAY_QUERY},
    {sizeof(rl_project_pipeline_builder_v1), "restirgi.di", RENDERLAB_PROJECT_EMPTY,
     BuildScene<true, false>, nullptr,
     RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS | RENDERLAB_PROJECT_PROVIDE_LOCAL_LIGHTING |
         RENDERLAB_PROJECT_REQUIRE_SCENE_SURFACES | RENDERLAB_PROJECT_REQUIRE_RAY_QUERY |
         RENDERLAB_PROJECT_CONTINUOUS},
    {sizeof(rl_project_pipeline_builder_v1), "restirgi.di-gi", RENDERLAB_PROJECT_EMPTY,
     BuildScene<true, true>, nullptr,
     RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS | RENDERLAB_PROJECT_PROVIDE_LOCAL_LIGHTING |
         RENDERLAB_PROJECT_REQUIRE_SCENE_SURFACES | RENDERLAB_PROJECT_REQUIRE_RAY_QUERY |
         RENDERLAB_PROJECT_CONTINUOUS},
    {sizeof(rl_project_pipeline_builder_v1), "restirgi.di-gi-reflections", RENDERLAB_PROJECT_EMPTY,
     BuildScene<true, true, true>, nullptr,
     RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS | RENDERLAB_PROJECT_PROVIDE_LOCAL_LIGHTING |
         RENDERLAB_PROJECT_REQUIRE_SCENE_SURFACES | RENDERLAB_PROJECT_REQUIRE_RAY_QUERY |
         RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS | RENDERLAB_PROJECT_CONTINUOUS}};
const rl_project_pipeline_table_v1 table = {sizeof(rl_project_pipeline_table_v1),
                                            static_cast<uint32_t>(std::size(builders)), builders};
} // namespace

extern "C" __declspec(dllexport) const rl_project_module_v1* renderlab_project_module_v1()
{
    return &module;
}
extern "C" __declspec(dllexport) const rl_project_pipeline_table_v1*
renderlab_project_pipeline_table_v1()
{
    return &table;
}
