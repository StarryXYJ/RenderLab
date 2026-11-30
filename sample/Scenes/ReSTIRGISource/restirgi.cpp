#include "math/math.hpp"
#include "renderer/deferred.hpp"
#include "renderer/forward.hpp"
#include "renderer/pipeline.hpp"
#include "renderer/project_module.h"
#include "renderer/project_pipeline_context.hpp"
#include "renderer/project_ray_scene.hpp"
#include "rendergraph/graph.hpp"
#include "rhi/runtime.hpp"
#include "shader/dxc_compiler.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <exception>
#include <memory>
#include <stdexcept>
#include <vector>

namespace
{
struct alignas(16) Parameters
{
    std::array<float, 16> inverseViewProjection{};
    std::array<float, 4> camera{}, lightDirection{}, lightColor{}, options{};
    std::array<std::array<float, 4>, 10> areaLights{};
    std::array<float, 56> padding{};
};
static_assert(sizeof(Parameters) == 512);

int32_t BuildBaseline(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        using namespace renderlab::renderer;
        auto& context = *static_cast<ProjectPipelineContext*>(opaqueContext);
        const ProjectRayScene scene(context.Frame());
        if (!scene.HasAcceleration() || !scene.HasSurfaces())
            throw std::logic_error("ReSTIR GI requires scene acceleration and surface data");
        auto pipeline =
            CreatePipeline(PipelineType::Custom)
                .AddFeature(std::make_shared<ShadowFeature>(), RenderStage::BeforeOpaque)
                .AddFeature(std::make_shared<AreaShadowFeature>(), RenderStage::BeforeOpaque)
                .AddFeature(std::make_shared<GBufferFeature>(), RenderStage::AfterOpaque)
                .AddFeature(std::make_shared<DeferredLightingFeature>(),
                            RenderStage::BeforeTransparent)
                .AddFeature(std::make_shared<TransparentFeature>("Deferred.Lighting"),
                            RenderStage::AfterTransparent)
                .Create();
        pipeline.Build(context.Graph(), context.Frame());
        auto& graph = context.Graph();
        auto& runtime = context.Runtime();
        const auto program = context.State<renderlab::rhi::Pipeline>(
            "restirgi.baseline.compute",
            [&]
            {
                renderlab::shader::DxcCompiler compiler;
                renderlab::shader::ProgramRequest request;
                request.entry = {renderlab::rhi::ShaderStage::Compute,
                                 context.Project().root / "ReSTIRGISource/indirect.hlsl", "CSMain"};
                request.target = context.ShaderTarget();
                request.targetProfile = "cs_6_5";
                request.includeDirectories.push_back(context.Project().engine / "RenderLab");
                if (request.target == renderlab::shader::Target::Spirv)
                    request.defines["SPIRV"] = "1";
                renderlab::rhi::PipelineDesc desc;
                desc.compute = runtime.CreateShader(renderlab::rhi::ShaderStage::Compute,
                                                    compiler.Compile(request), "CSMain");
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
                desc.layout = runtime.CreateLayout(std::move(layout));
                return runtime.CreatePipeline(std::move(desc));
            });
        const auto& snapshot = context.Scene();
        Parameters parameters;
        parameters.inverseViewProjection = renderlab::math::Inverse(snapshot.viewProjection).values;
        parameters.camera = {snapshot.cameraPosition.x, snapshot.cameraPosition.y,
                             snapshot.cameraPosition.z, 0};
        parameters.lightDirection = {snapshot.light.direction.x, snapshot.light.direction.y,
                                     snapshot.light.direction.z, 0};
        parameters.lightColor = {snapshot.light.color.x, snapshot.light.color.y,
                                 snapshot.light.color.z, snapshot.light.intensity};
        auto sequence = context.State<uint32_t>("restirgi.sequence",
                                                [] { return std::make_shared<uint32_t>(0); });
        parameters.options = {static_cast<float>(snapshot.areaLights.size()),
                              static_cast<float>((*sequence)++), 0, 0};
        if (snapshot.areaLights.size() > 2)
            throw std::invalid_argument("ReSTIR GI baseline supports at most two area lights");
        for (size_t i = 0; i < snapshot.areaLights.size(); ++i)
        {
            const auto& light = snapshot.areaLights[i];
            parameters.areaLights[i * 5] = {light.center.x, light.center.y, light.center.z,
                                            light.area};
            parameters.areaLights[i * 5 + 1] = {light.edgeU.x, light.edgeU.y, light.edgeU.z, 0};
            parameters.areaLights[i * 5 + 2] = {light.edgeV.x, light.edgeV.y, light.edgeV.z, 0};
            parameters.areaLights[i * 5 + 3] = {light.normal.x, light.normal.y, light.normal.z, 0};
            parameters.areaLights[i * 5 + 4] = {light.radiance.x, light.radiance.y,
                                                light.radiance.z, 0};
        }
        auto constants = runtime.CreateBuffer(
            {sizeof(parameters), renderlab::rhi::Memory::Upload, "ReSTIRGI.Parameters"});
        std::memcpy(constants->Map().data(), &parameters, sizeof(parameters));
        const auto parameterBuffer = graph.ImportBuffer("ReSTIRGI.Parameters", constants,
                                                        {renderlab::rhi::State::HostWrite, true});
        const auto camera = graph.GetTextureDesc(graph.GetTexture("CameraColor"));
        graph.CreateTexture("ReSTIRGI.Output", {camera.width, camera.height,
                                                renderlab::rhi::Format::Rgba32Float, true, false});
        const uint64_t reservoirBytes = uint64_t(camera.width) * camera.height * 96;
        graph.CreateBuffer("ReSTIRGI.Reservoirs",
                           {reservoirBytes, renderlab::rhi::Memory::Device, "", true});
        auto pass = graph.AddComputePass("ReSTIRGI.IndirectBaseline");
        const auto accelerationStorage = pass.ReadBuffer(
            scene.Storage(), renderlab::rendergraph::Use::AccelerationStructureRead);
        const auto depth = pass.ReadTexture("CameraDepth");
        const auto normal = pass.ReadTexture("GBuffer.NormalRoughness");
        const auto albedo = pass.ReadTexture("GBuffer.AlbedoMetallic");
        const auto constantHandle =
            pass.ReadBuffer(parameterBuffer, renderlab::rendergraph::Use::Uniform);
        const auto direct = pass.ReadTexture("CameraColor");
        const auto atlas = pass.ReadTexture(scene.SurfaceAtlas().texture);
        const auto output = pass.WriteTexture("ReSTIRGI.Output");
        const auto reservoirs = pass.WriteBuffer("ReSTIRGI.Reservoirs");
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
                command.BindBuffer(14, reservoirs, 0, reservoirBytes, 96);
                command.Dispatch((camera.width + 7) / 8, (camera.height + 7) / 8);
            });
        context.SetOutput("ReSTIRGI.Output");
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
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
     BuildBaseline, nullptr,
     RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS | RENDERLAB_PROJECT_REQUIRE_SCENE_SURFACES |
         RENDERLAB_PROJECT_REQUIRE_RAY_QUERY}};
const rl_project_pipeline_table_v1 table = {sizeof(rl_project_pipeline_table_v1), 1, builders};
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
