#include "renderer/deferred.hpp"
#include "renderer/forward.hpp"
#include "renderer/frame.hpp"
#include "renderer/pipeline.hpp"
#include "renderer/project_history.hpp"
#include "renderer/project_module.h"
#include "renderer/project_pipeline_context.hpp"
#include "renderer/project_ray_scene.hpp"
#include "renderer/project_settings.hpp"
#include "renderer/project_shader_frame.hpp"
#include "renderer/raytracing.hpp"
#include "rendergraph/graph.hpp"
#include "shader/dxc_compiler.hpp"
#include "shader/hot_compute.hpp"

#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <exception>
#include <stdexcept>

namespace
{
int32_t Blue(void*, void* opaqueGraph, const void* opaqueFrame, void*, char* error,
             uint32_t capacity)
{
    try
    {
        auto& graph = *static_cast<renderlab::rendergraph::Graph*>(opaqueGraph);
        const auto& frame = *static_cast<const renderlab::renderer::RenderFrame*>(opaqueFrame);
        double blue = .75;
        if (frame.projectSettings)
        {
            if (frame.projectSettings->version != 1)
                throw std::invalid_argument("Unsupported example settings version");
            blue = frame.projectSettings->GetNumber("example.blue", blue);
            if (blue < 0 || blue > 4)
                throw std::invalid_argument("example.blue must be in [0,4]");
        }
        auto pass = graph.AddRasterPass("Example.BlueClear");
        pass.ColorTarget("CameraColor", renderlab::rhi::LoadOp::Clear,
                         {0, .25f, static_cast<float>(blue), 1});
        pass.Execute([](renderlab::rendergraph::RasterContext&) {});
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
const rl_project_node_v1 nodes[] = {{sizeof(rl_project_node_v1), "example.clear", Blue, nullptr}};
const char* const blueNodes[] = {"example.clear"};
const rl_project_pipeline_v1 pipelines[] = {
    {sizeof(rl_project_pipeline_v1), "example.blue", RENDERLAB_PROJECT_FORWARD, 1, blueNodes}};
const rl_project_module_v1 module = {sizeof(rl_project_module_v1),
                                     RENDERLAB_PROJECT_MODULE_ABI,
                                     RENDERLAB_PROJECT_GRAPH_ABI,
                                     _MSC_FULL_VER,
                                     _ITERATOR_DEBUG_LEVEL,
                                     RENDERLAB_PROJECT_DYNAMIC_CRT,
                                     RENDERLAB_PROJECT_DEBUG_CRT,
                                     "example.renderer",
                                     1,
                                     nodes,
                                     1,
                                     pipelines};
int32_t EmptyPipeline(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        auto& context = *static_cast<renderlab::renderer::ProjectPipelineContext*>(opaqueContext);
        const auto& settings = context.Frame().projectSettings;
        double blue = .75, nearScale = 1, farScale = 1;
        if (settings)
        {
            if (settings->version != 1)
                throw std::invalid_argument("Unsupported example settings version");
            blue = settings->GetNumber("example.blue", blue);
            nearScale = renderlab::renderer::NodeSettingsView(*settings, "example.empty", "near", 1)
                            .GetNumber("scale", nearScale);
            farScale = renderlab::renderer::NodeSettingsView(*settings, "example.empty", "far", 1)
                           .GetNumber("scale", farScale);
            if (blue < 0 || blue > 4 || nearScale < 0 || nearScale > 2 || farScale < 0 ||
                farScale > 2)
                throw std::invalid_argument("Example settings outside range");
        }
        auto pass = context.Graph().AddRasterPass("Example.EmptyClear");
        pass.ColorTarget(
            "CameraColor", renderlab::rhi::LoadOp::Clear,
            {0, static_cast<float>(nearScale * .25), static_cast<float>(blue * farScale), 1});
        pass.Execute([](renderlab::rendergraph::RasterContext&) {});
        context.SetOutput("CameraColor");
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
// A project-owned compute stage using the built-in Deferred GBuffer and project DTO.
int32_t ComputePipeline(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        auto& context = *static_cast<renderlab::renderer::ProjectPipelineContext*>(opaqueContext);
        auto& graph = context.Graph();
        auto& runtime = context.Runtime();
        const auto shader = context.State<renderlab::shader::HotComputePipeline>(
            "experiment.compute",
            [&]
            {
                renderlab::shader::ProgramRequest request;
                request.entry = {
                    renderlab::rhi::ShaderStage::Compute,
                    context.Project().root / "ExperimentSource/shaders/experiment.hlsl", "CSMain"};
                request.target = context.ShaderTarget();
                return std::make_shared<renderlab::shader::HotComputePipeline>(
                    runtime, std::move(request),
                    std::vector<renderlab::rhi::BindingDesc>{
                        {0, renderlab::rhi::BindingKind::SampledTexture},
                        {1, renderlab::rhi::BindingKind::StorageTexture},
                        {2, renderlab::rhi::BindingKind::ConstantBuffer},
                        {3, renderlab::rhi::BindingKind::SampledTexture}});
            });
        shader->Poll();
        const auto selected = shader->Select();
        if (!context.Frame().projectShaders)
            throw std::logic_error("Project shader frame transaction is unavailable");
        context.Frame().projectShaders->Use("experiment.compute", shader, selected);
        const auto pipeline = selected.pipeline;
        double blue = .75;
        if (const auto& settings = context.Frame().projectSettings)
            blue = settings->GetNumber("example.blue", blue);
        if (blue < 0 || blue > 4)
            throw std::invalid_argument("example.blue must be in [0,4]");
        const auto camera = graph.GetTextureDesc(graph.GetTexture("CameraColor"));
        uint64_t revision = std::bit_cast<uint64_t>(blue) ^ selected.generation;
        const auto mix = [&](uint32_t value) { revision = (revision ^ value) * 1099511628211ull; };
        for (float value : context.Scene().viewProjection.values)
            mix(std::bit_cast<uint32_t>(value));
        for (const auto& instance : context.Scene().allInstances)
        {
            for (char c : instance.id)
                mix(static_cast<unsigned char>(c));
            for (char c : instance.model)
                mix(static_cast<unsigned char>(c));
            for (char c : instance.mesh)
                mix(static_cast<unsigned char>(c));
            for (char c : instance.material)
                mix(static_cast<unsigned char>(c));
            for (float value : instance.world.values)
                mix(std::bit_cast<uint32_t>(value));
        }
        const auto history = context.History().AcquireTexture(
            "experiment.compute", "radiance",
            {camera.width, camera.height, renderlab::rhi::Format::Rgba32Float, true, false},
            revision);
        std::array<float, 64> parameters{};
        parameters[0] = static_cast<float>(blue);
        parameters[1] = history.previousValid ? 1.f : 0.f;
        auto constants = runtime.CreateBuffer(
            {sizeof(parameters), renderlab::rhi::Memory::Upload, "Example.Compute.Parameters"});
        std::memcpy(constants->Map().data(), parameters.data(), sizeof(parameters));
        const auto input = graph.ImportBuffer("Example.Compute.Parameters", constants,
                                              {renderlab::rhi::State::HostWrite, true});
        auto pass = graph.AddComputePass("Example.Compute");
        const auto albedo = pass.ReadTexture("GBuffer.AlbedoMetallic");
        const auto previous = history.previousValid ? pass.ReadTexture(history.previous) : albedo;
        const auto output = pass.WriteTexture(history.current);
        pass.ReadBuffer(input, renderlab::rendergraph::Use::Uniform);
        pass.Execute(
            [=](renderlab::rendergraph::ComputeContext& command)
            {
                command.Bind(pipeline);
                command.BindTexture(0, albedo);
                command.BindTexture(1, output);
                command.BindBuffer(2, input, 0, sizeof(parameters));
                command.BindTexture(3, previous);
                command.Dispatch((camera.width + 7) / 8, (camera.height + 7) / 8);
            });
        context.History().Publish(output);
        context.SetOutput(history.currentName);
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
// A project-owned ray query using the host scene AS and GBuffer.
int32_t RayQueryPipeline(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        auto& context = *static_cast<renderlab::renderer::ProjectPipelineContext*>(opaqueContext);
        auto& graph = context.Graph();
        auto& runtime = context.Runtime();
        const auto& inputs = context.Frame().rayTracing;
        const renderlab::renderer::ProjectRayScene rayScene(context.Frame());
        if (!rayScene.HasAcceleration() || inputs.parameters.buffer.empty())
            throw std::invalid_argument(
                "Example ray query requires scene acceleration and parameters");
        const auto pipeline = context.State<renderlab::rhi::Pipeline>(
            "experiment.rayquery",
            [&]
            {
                renderlab::shader::DxcCompiler compiler;
                renderlab::shader::ProgramRequest request;
                request.entry = {renderlab::rhi::ShaderStage::Compute,
                                 context.Project().root / "ExperimentSource/shaders/ray_query.hlsl",
                                 "CSMain"};
                request.target = context.ShaderTarget();
                request.targetProfile = "cs_6_5";
                if (request.target == renderlab::shader::Target::Spirv)
                    request.defines["SPIRV"] = "1";
                renderlab::rhi::PipelineDesc desc;
                desc.compute = runtime.CreateShader(renderlab::rhi::ShaderStage::Compute,
                                                    compiler.Compile(request), "CSMain");
                desc.layout =
                    runtime.CreateLayout({{0, renderlab::rhi::BindingKind::AccelerationStructure},
                                          {1, renderlab::rhi::BindingKind::SampledTexture},
                                          {2, renderlab::rhi::BindingKind::SampledTexture},
                                          {3, renderlab::rhi::BindingKind::ConstantBuffer},
                                          {4, renderlab::rhi::BindingKind::StorageTexture}});
                return runtime.CreatePipeline(std::move(desc));
            });
        const auto camera = graph.GetTextureDesc(graph.GetTexture("CameraColor"));
        graph.CreateTexture(
            "Example.RayQuery.Output",
            {camera.width, camera.height, renderlab::rhi::Format::Rgba32Float, true, false});
        auto pass = graph.AddComputePass("Example.RayQuery");
        const auto storage = pass.ReadBuffer(
            rayScene.Storage(), renderlab::rendergraph::Use::AccelerationStructureRead);
        const auto depth = pass.ReadTexture("CameraDepth");
        const auto normal = pass.ReadTexture("GBuffer.NormalRoughness");
        const auto parameters =
            pass.ReadBuffer(inputs.parameters.buffer, renderlab::rendergraph::Use::Uniform,
                            inputs.parameters.range);
        const auto output = pass.WriteTexture("Example.RayQuery.Output");
        const auto scene = rayScene.Acceleration();
        const auto parameterRange = inputs.parameters.range;
        pass.Execute(
            [=](renderlab::rendergraph::ComputeContext& command)
            {
                command.Bind(pipeline);
                command.BindAccelerationStructure(0, scene, storage);
                command.BindTexture(1, depth);
                command.BindTexture(2, normal);
                command.BindBuffer(3, parameters, inputs.parameters.range.offset,
                                   inputs.parameters.range.size);
                command.BindTexture(4, output);
                command.Dispatch((camera.width + 7) / 8, (camera.height + 7) / 8);
            });
        context.SetOutput("Example.RayQuery.Output");
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
int32_t HistoryPipeline(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        auto& context = *static_cast<renderlab::renderer::ProjectPipelineContext*>(opaqueContext);
        auto& graph = context.Graph();
        auto history = context.History().AcquireTexture(
            "example.temporal", "color", graph.GetTextureDesc(graph.GetTexture("CameraColor")));
        auto pass = graph.AddRasterPass("Example.HistoryClear");
        const auto written = pass.ColorTarget(history.current, renderlab::rhi::LoadOp::Clear,
                                              {0, .25f, history.previousValid ? .8f : .4f, 1});
        pass.Execute([](renderlab::rendergraph::RasterContext&) {});
        context.History().Publish(written);
        context.SetOutput(history.previousValid ? history.previousName : history.currentName);
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
int32_t ComposedForwardPipeline(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        using namespace renderlab::renderer;
        auto& context = *static_cast<ProjectPipelineContext*>(opaqueContext);
        auto pipeline =
            CreatePipeline(PipelineType::Custom)
                .AddFeature(std::make_shared<ShadowFeature>(), RenderStage::BeforeOpaque)
                .AddFeature(std::make_shared<AreaShadowFeature>(), RenderStage::BeforeOpaque)
                .AddFeature(std::make_shared<OpaqueFeature>(), RenderStage::AfterOpaque)
                .AddFeature(std::make_shared<TransparentFeature>(), RenderStage::AfterTransparent)
                .Create();
        pipeline.Build(context.Graph(), context.Frame());
        context.SetOutput("CameraColor");
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
int32_t ComposedDeferredPipeline(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        using namespace renderlab::renderer;
        auto& context = *static_cast<ProjectPipelineContext*>(opaqueContext);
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
        context.SetOutput("CameraColor");
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
int32_t ComposedRayTracingPipeline(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        using namespace renderlab::renderer;
        auto& context = *static_cast<ProjectPipelineContext*>(opaqueContext);
        auto pipeline =
            CreatePipeline(PipelineType::Custom)
                .AddFeature(std::make_shared<ShadowFeature>(), RenderStage::BeforeOpaque)
                .AddFeature(std::make_shared<AreaShadowFeature>(), RenderStage::BeforeOpaque)
                .AddFeature(std::make_shared<GBufferFeature>(), RenderStage::AfterOpaque)
                .AddFeature(std::make_shared<RayQueryShadowFeature>(), RenderStage::AfterOpaque)
                .AddFeature(std::make_shared<DeferredLightingFeature>(),
                            RenderStage::BeforeTransparent)
                .AddFeature(std::make_shared<RayReflectionFeature>(),
                            RenderStage::BeforeTransparent)
                .AddFeature(std::make_shared<TransparentFeature>("RayTracing.Reflections"),
                            RenderStage::AfterTransparent)
                .Create();
        pipeline.Build(context.Graph(), context.Frame());
        context.SetOutput("CameraColor");
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
int32_t ComposedPathPipeline(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        using namespace renderlab::renderer;
        auto& context = *static_cast<ProjectPipelineContext*>(opaqueContext);
        auto pipeline =
            CreatePipeline(PipelineType::Custom)
                .AddFeature(std::make_shared<PathTraceFeature>(), RenderStage::AfterOpaque)
                .AddFeature(std::make_shared<PathAccumulateFeature>(),
                            RenderStage::BeforeTransparent)
                .AddFeature(std::make_shared<PathDisplayFeature>(), RenderStage::AfterTransparent)
                .Create();
        pipeline.Build(context.Graph(), context.Frame());
        context.SetOutput("PathTracing.DisplayRadiance");
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
const rl_project_pipeline_builder_v1 builders[] = {
    {sizeof(rl_project_pipeline_builder_v1), "example.empty", RENDERLAB_PROJECT_EMPTY,
     EmptyPipeline, nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "example.composed-forward", RENDERLAB_PROJECT_EMPTY,
     ComposedForwardPipeline, nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "example.composed-deferred", RENDERLAB_PROJECT_EMPTY,
     ComposedDeferredPipeline, nullptr, RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS},
    {sizeof(rl_project_pipeline_builder_v1), "example.composed-raytracing", RENDERLAB_PROJECT_EMPTY,
     ComposedRayTracingPipeline, nullptr,
     RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS | RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS |
         RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS},
    {sizeof(rl_project_pipeline_builder_v1), "example.composed-path", RENDERLAB_PROJECT_EMPTY,
     ComposedPathPipeline, nullptr, RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS},
    {sizeof(rl_project_pipeline_builder_v1), "example.history", RENDERLAB_PROJECT_EMPTY,
     HistoryPipeline, nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "example.compute", RENDERLAB_PROJECT_DEFERRED,
     ComputePipeline, nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "example.rayquery", RENDERLAB_PROJECT_RAYTRACING,
     RayQueryPipeline, nullptr,
     RENDERLAB_PROJECT_REQUIRE_ACCELERATION_STRUCTURE | RENDERLAB_PROJECT_REQUIRE_RAY_QUERY}};
const rl_project_pipeline_table_v1 table = {sizeof(rl_project_pipeline_table_v1), 8, builders};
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
