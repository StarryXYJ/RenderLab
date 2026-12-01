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

#include <array>
#include <cstdio>
#include <exception>
#include <memory>
#include <vector>

namespace
{
int32_t Clear(void*, void* opaqueGraph, const void* opaqueFrame, void*, char* error,
              uint32_t capacity)
{
    try
    {
        auto& graph = *static_cast<renderlab::rendergraph::Graph*>(opaqueGraph);
        const auto& frame = *static_cast<const renderlab::renderer::RenderFrame*>(opaqueFrame);
        const auto blue =
            frame.projectSettings ? frame.projectSettings->GetNumber("test.blue", .75) : .75;
        auto pass = graph.AddRasterPass("Project.BlueClear");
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
int32_t Marker(void*, void* opaqueGraph, const void*, void*, char* error, uint32_t capacity)
{
    try
    {
        auto& graph = *static_cast<renderlab::rendergraph::Graph*>(opaqueGraph);
        auto pass = graph.AddCopyPass("Project.Marker");
        pass.SideEffect();
        pass.Execute([](renderlab::rendergraph::CopyContext&) {});
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
int32_t Reject(void*, void* opaqueGraph, const void*, void*, char* error, uint32_t capacity)
{
    try
    {
        auto& graph = *static_cast<renderlab::rendergraph::Graph*>(opaqueGraph);
        auto pass = graph.AddCopyPass("Project.Incomplete");
        pass.Execute([value = std::make_shared<int>(42)](renderlab::rendergraph::CopyContext&)
                     { (void)value; });
        if (error && capacity)
            std::snprintf(error, capacity, "intentional node failure");
        return 1;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
const rl_project_node_v1 nodes[] = {{sizeof(rl_project_node_v1), "test.clear", Clear, nullptr},
                                    {sizeof(rl_project_node_v1), "test.marker", Marker, nullptr},
                                    {sizeof(rl_project_node_v1), "test.reject", Reject, nullptr}};
const char* const clearNodes[] = {"test.clear", "test.marker"};
const char* const rejectNodes[] = {"test.reject"};
const rl_project_pipeline_v1 pipelines[] = {
    {sizeof(rl_project_pipeline_v1), "test.blue", RENDERLAB_PROJECT_FORWARD, 2, clearNodes},
    {sizeof(rl_project_pipeline_v1), "test.failure", RENDERLAB_PROJECT_FORWARD, 1, rejectNodes}};
const rl_project_module_v1 module = {sizeof(rl_project_module_v1),
                                     RENDERLAB_PROJECT_MODULE_ABI,
                                     RENDERLAB_PROJECT_GRAPH_ABI,
                                     _MSC_FULL_VER,
                                     _ITERATOR_DEBUG_LEVEL,
                                     RENDERLAB_PROJECT_DYNAMIC_CRT,
                                     RENDERLAB_PROJECT_DEBUG_CRT,
                                     "test.renderer",
                                     3,
                                     nodes,
                                     2,
                                     pipelines};

int32_t BuildEmpty(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        auto& context = *static_cast<renderlab::renderer::ProjectPipelineContext*>(opaqueContext);
        const renderlab::renderer::ProjectRayScene rayScene(context.Frame());
        if (rayScene.HasAcceleration() || rayScene.HasSurfaces())
            throw std::invalid_argument("Empty pipeline unexpectedly has ray scene inputs");
        bool rejected = false;
        try
        {
            (void)rayScene.Acceleration();
        }
        catch (const std::logic_error&)
        {
            rejected = true;
        }
        if (!rejected)
            throw std::invalid_argument("Unavailable ray scene acceleration was accepted");
        auto& graph = context.Graph();
        const auto desc = graph.GetTextureDesc(graph.GetTexture("CameraColor"));
        graph.CreateTexture("Project.Output", desc);
        double nearValue = .5, farValue = .75;
        if (const auto& settings = context.Frame().projectSettings)
        {
            nearValue = renderlab::renderer::NodeSettingsView(*settings, "test.empty", "near", 1)
                            .GetNumber("value", nearValue);
            farValue = renderlab::renderer::NodeSettingsView(*settings, "test.empty", "far", 1)
                           .GetNumber("value", farValue);
        }
        auto pass = graph.AddRasterPass("Project.EmptyClear");
        pass.ColorTarget("Project.Output", renderlab::rhi::LoadOp::Clear,
                         {static_cast<float>(nearValue), .25f, static_cast<float>(farValue), 1});
        pass.Execute([](renderlab::rendergraph::RasterContext&) {});
        context.SetOutput("Project.Output");
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
int32_t MissingOutput(void*, void*, char*, uint32_t)
{
    return 0;
}
int32_t BuildComposedForward(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        using namespace renderlab::renderer;
        auto& context = *static_cast<ProjectPipelineContext*>(opaqueContext);
        auto pipeline =
            CreatePipeline(PipelineType::Custom)
                .AddFeature(std::make_shared<ShadowFeature>(), RenderStage::BeforeOpaque)
                .AddFeature(std::make_shared<AreaShadowFeature>(), RenderStage::BeforeOpaque)
                .AddBuiltinStage(BuiltinStage::ForwardOpaque)
                .AddBuiltinStage(BuiltinStage::Transparent)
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
class MarkerFeature final : public renderlab::renderer::RenderFeature
{
public:
    MarkerFeature() : RenderFeature("Project.Marker", {"Deferred.GBuffer"}) {}
    void Build(renderlab::rendergraph::Graph& graph,
               const renderlab::renderer::RenderFrame&) override
    {
        auto pass = graph.AddComputePass("Project.Marker");
        pass.SideEffect();
        pass.Execute([](renderlab::rendergraph::ComputeContext&) {});
    }
};
const renderlab::renderer::RenderPipelineBuilder& ComposedDeferredStages()
{
    using namespace renderlab::renderer;
    static const auto builder =
        CreatePipeline(PipelineType::Custom)
            .AddFeature(std::make_shared<ShadowFeature>(), RenderStage::BeforeOpaque)
            .AddFeature(std::make_shared<AreaShadowFeature>(), RenderStage::BeforeOpaque)
            .AddBuiltinStage(BuiltinStage::GBuffer)
            .AddBuiltinStage(BuiltinStage::DeferredLighting)
            .AddBuiltinStage(BuiltinStage::Transparent, "Deferred.Lighting");
    return builder;
}
int32_t BuildComposedDeferred(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        using namespace renderlab::renderer;
        auto& context = *static_cast<ProjectPipelineContext*>(opaqueContext);
        auto pipeline = ComposedDeferredStages().Create();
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
int32_t BuildComposedDeferredMarker(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        using namespace renderlab::renderer;
        auto& context = *static_cast<ProjectPipelineContext*>(opaqueContext);
        auto pipeline =
            CreatePipeline(PipelineType::Custom)
                .AddFeature(std::make_shared<ShadowFeature>(), RenderStage::BeforeOpaque)
                .AddFeature(std::make_shared<AreaShadowFeature>(), RenderStage::BeforeOpaque)
                .AddBuiltinStage(BuiltinStage::GBuffer)
                .AddFeature(std::make_shared<MarkerFeature>(), RenderStage::AfterOpaque)
                .AddBuiltinStage(BuiltinStage::DeferredLighting)
                .AddBuiltinStage(BuiltinStage::Transparent, "Deferred.Lighting")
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
int32_t BuildComposedRayTracing(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        using namespace renderlab::renderer;
        auto& context = *static_cast<ProjectPipelineContext*>(opaqueContext);
        auto pipeline =
            CreatePipeline(PipelineType::Custom)
                .AddFeature(std::make_shared<ShadowFeature>(), RenderStage::BeforeOpaque)
                .AddFeature(std::make_shared<AreaShadowFeature>(), RenderStage::BeforeOpaque)
                .AddBuiltinStage(BuiltinStage::GBuffer)
                .AddBuiltinStage(BuiltinStage::RayShadows)
                .AddBuiltinStage(BuiltinStage::DeferredLighting)
                .AddBuiltinStage(BuiltinStage::RayReflections)
                .AddBuiltinStage(BuiltinStage::Transparent, "RayTracing.Reflections")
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
int32_t BuildComposedReflection(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        using namespace renderlab::renderer;
        auto& context = *static_cast<ProjectPipelineContext*>(opaqueContext);
        auto pipeline =
            CreatePipeline(PipelineType::Custom)
                .AddFeature(std::make_shared<ShadowFeature>(), RenderStage::BeforeOpaque)
                .AddFeature(std::make_shared<AreaShadowFeature>(), RenderStage::BeforeOpaque)
                .AddBuiltinStage(BuiltinStage::GBuffer)
                .AddBuiltinStage(BuiltinStage::DeferredLighting)
                .AddBuiltinStage(BuiltinStage::RayReflections)
                .AddBuiltinStage(BuiltinStage::Transparent, "RayTracing.Reflections")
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
int32_t BuildComposedPath(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        using namespace renderlab::renderer;
        auto& context = *static_cast<ProjectPipelineContext*>(opaqueContext);
        auto pipeline =
            CreatePipeline(PipelineType::Custom)
                .AddBuiltinStage(BuiltinStage::PathTrace)
                .AddBuiltinStage(BuiltinStage::PathAccumulate)
                .AddBuiltinStage(BuiltinStage::PathDisplay)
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
int32_t BuildGBufferOnly(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        auto& context = *static_cast<renderlab::renderer::ProjectPipelineContext*>(opaqueContext);
        renderlab::renderer::GBufferFeature().Build(context.Graph(), context.Frame());
        context.SetOutput("GBuffer.AlbedoMetallic");
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
int32_t UseCameraOutput(void*, void* opaqueContext, char*, uint32_t)
{
    static_cast<renderlab::renderer::ProjectPipelineContext*>(opaqueContext)
        ->SetOutput("CameraColor");
    return 0;
}
int32_t CheckRayScene(void* user, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        auto& context = *static_cast<renderlab::renderer::ProjectPipelineContext*>(opaqueContext);
        const renderlab::renderer::ProjectRayScene scene(context.Frame());
        if (!scene.HasAcceleration() || !scene.Acceleration() || scene.Storage().empty())
            throw std::invalid_argument("Project ray scene acceleration missing");
        auto pass = context.Graph().AddComputePass("Project.RaySceneInputs");
        pass.ReadBuffer(scene.Storage(), renderlab::rendergraph::Use::AccelerationStructureRead);
        if (scene.HasSurfaces())
        {
            for (const auto& buffer : scene.SurfaceBuffers())
                pass.ReadBuffer(buffer.buffer, buffer.use, buffer.range);
            pass.ReadTexture(scene.SurfaceAtlas().texture);
            if (!scene.SurfaceSampler())
                throw std::invalid_argument("Project ray scene sampler missing");
        }
        pass.SideEffect();
        pass.Execute([](renderlab::rendergraph::ComputeContext&) {});
        if (user)
        {
            if (!scene.HasSurfaces())
                throw std::invalid_argument("Project ray scene surfaces missing");
            context.SetOutput("PathTracing.DisplayRadiance");
        }
        else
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
int32_t CheckEmptyRayScene(void* user, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        auto& context = *static_cast<renderlab::renderer::ProjectPipelineContext*>(opaqueContext);
        const renderlab::renderer::ProjectRayScene scene(context.Frame());
        const bool surface = user != nullptr;
        if (!scene.HasAcceleration() || !scene.AccelerationRevision() ||
            scene.HasSurfaces() != surface)
            throw std::invalid_argument("Unexpected project ray scene resources");
        if (surface && (!scene.SurfaceRevision() || !scene.AtlasRevision()))
            throw std::invalid_argument("Project ray scene revisions missing");
        if (surface)
        {
            auto previous = context.State<std::array<uint64_t, 3>>(
                "test.surface-revisions",
                [] { return std::make_shared<std::array<uint64_t, 3>>(); });
            const auto& settings = context.Frame().projectSettings;
            const auto expectation = settings ? settings->GetInt("test.surface-revision", 0) : 0;
            if (expectation == 1 && scene.SurfaceRevision() != (*previous)[0])
                throw std::invalid_argument("Unchanged surface revision changed");
            if (expectation == 2 && scene.SurfaceRevision() <= (*previous)[0])
                throw std::invalid_argument("Material change did not update surface revision");
            if (expectation == 1 && scene.AccelerationRevision() != (*previous)[2])
                throw std::invalid_argument("Unchanged acceleration revision changed");
            if (expectation == 3 && scene.AccelerationRevision() <= (*previous)[2])
                throw std::invalid_argument("Transform did not update acceleration revision");
            *previous = {scene.SurfaceRevision(), scene.AtlasRevision(),
                         scene.AccelerationRevision()};
        }
        auto& graph = context.Graph();
        auto& runtime = context.Runtime();
        const auto pipeline = context.State<renderlab::rhi::Pipeline>(
            surface ? "test.empty-ray.surface" : "test.empty-ray.query",
            [&]
            {
                renderlab::shader::DxcCompiler compiler;
                renderlab::shader::ProgramRequest request;
                request.entry = {renderlab::rhi::ShaderStage::Compute,
                                 context.Project().root / (surface ? "project-ray-surface.hlsl"
                                                                   : "project-ray-query.hlsl"),
                                 "CSMain"};
                request.includeDirectories.push_back(context.Project().engine / "RenderLab");
                request.target = context.ShaderTarget();
                request.targetProfile = "cs_6_5";
                if (request.target == renderlab::shader::Target::Spirv)
                    request.defines["SPIRV"] = "1";
                renderlab::rhi::PipelineDesc desc;
                desc.compute = runtime.CreateShader(renderlab::rhi::ShaderStage::Compute,
                                                    compiler.Compile(request), "CSMain");
                std::vector<renderlab::rhi::BindingDesc> bindings = {
                    {0, renderlab::rhi::BindingKind::AccelerationStructure},
                    {1, renderlab::rhi::BindingKind::StorageTexture}};
                if (surface)
                {
                    for (uint32_t slot = 5; slot <= 9; ++slot)
                        bindings.push_back({slot, renderlab::rhi::BindingKind::ReadOnlyBuffer});
                    bindings.push_back({10, renderlab::rhi::BindingKind::SampledTexture});
                    bindings.push_back({11, renderlab::rhi::BindingKind::Sampler});
                }
                desc.layout = runtime.CreateLayout(std::move(bindings));
                return runtime.CreatePipeline(std::move(desc));
            });
        const auto camera = graph.GetTextureDesc(graph.GetTexture("CameraColor"));
        graph.CreateTexture(
            "Project.EmptyRayOutput",
            {camera.width, camera.height, renderlab::rhi::Format::Rgba32Float, true, false});
        auto pass = context.Graph().AddComputePass("Project.EmptyRayScene");
        const auto storage = pass.ReadBuffer(
            scene.Storage(), renderlab::rendergraph::Use::AccelerationStructureRead);
        const auto output = pass.WriteTexture("Project.EmptyRayOutput");
        const auto acceleration = scene.Acceleration();
        std::array<renderlab::rendergraph::BufferHandle, 5> buffers{};
        std::array<renderlab::renderer::BufferBinding, 5> bindings{};
        renderlab::rendergraph::TextureHandle atlas{};
        std::shared_ptr<renderlab::rhi::Sampler> sampler;
        if (surface)
        {
            const auto surfaces = scene.SurfaceBuffers();
            for (size_t i = 0; i < buffers.size(); ++i)
            {
                bindings[i] = surfaces[i];
                buffers[i] =
                    pass.ReadBuffer(bindings[i].buffer, bindings[i].use, bindings[i].range);
            }
            atlas = pass.ReadTexture(scene.SurfaceAtlas().texture);
            sampler = scene.SurfaceSampler();
        }
        pass.Execute(
            [=](renderlab::rendergraph::ComputeContext& command)
            {
                command.Bind(pipeline);
                command.BindAccelerationStructure(0, acceleration, storage);
                command.BindTexture(1, output);
                if (surface)
                {
                    for (size_t i = 0; i < buffers.size(); ++i)
                        command.BindBuffer(bindings[i].slot, buffers[i], bindings[i].range.offset,
                                           bindings[i].range.size, bindings[i].stride);
                    command.BindTexture(10, atlas);
                    command.BindSampler(11, sampler);
                }
                command.Dispatch((camera.width + 7) / 8, (camera.height + 7) / 8);
            });
        context.SetOutput("Project.EmptyRayOutput");
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
int32_t BuildHistory(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        auto& context = *static_cast<renderlab::renderer::ProjectPipelineContext*>(opaqueContext);
        auto& graph = context.Graph();
        const auto& settings = context.Frame().projectSettings;
        const auto revision = settings ? settings->GetInt("test.revision", 0) : 0;
        if (revision < 0)
            throw std::invalid_argument("Invalid history revision");
        auto history = context.History().AcquireTexture(
            "temporal", "radiance", graph.GetTextureDesc(graph.GetTexture("CameraColor")),
            static_cast<uint64_t>(revision));
        auto pass = graph.AddRasterPass("Project.HistoryClear");
        const auto written = pass.ColorTarget(history.current, renderlab::rhi::LoadOp::Clear,
                                              {history.previousValid ? .8f : .2f, 0, 0, 1});
        pass.Execute([](renderlab::rendergraph::RasterContext&) {});
        context.History().Publish(written);
        context.SetOutput(history.previousValid ? history.previousName : history.currentName);
        if (settings && settings->GetBool("test.fail", false))
            throw std::invalid_argument("intentional history build failure");
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
int32_t BuildState(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        auto& context = *static_cast<renderlab::renderer::ProjectPipelineContext*>(opaqueContext);
        if (context.Project().root.empty() || context.Scene().allInstances.empty())
            throw std::invalid_argument("Project or scene inputs missing");
        auto counter = context.State<int>("counter", [] { return std::make_shared<int>(0); });
        if (context.State<int>("counter", [] { return std::make_shared<int>(99); }) != counter)
            throw std::invalid_argument("Project state was not reused");
        bool rejected = false;
        try
        {
            (void)context.State<float>("counter", [] { return std::make_shared<float>(0.f); });
        }
        catch (const std::invalid_argument&)
        {
            rejected = true;
        }
        if (!rejected)
            throw std::invalid_argument("Project state accepted another type");
        auto pass = context.Graph().AddRasterPass("Project.StateClear");
        pass.ColorTarget("CameraColor", renderlab::rhi::LoadOp::Clear,
                         {float(++*counter) / 10, 0, 0, 1});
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
int32_t UnpublishedHistory(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        auto& context = *static_cast<renderlab::renderer::ProjectPipelineContext*>(opaqueContext);
        (void)context.History().AcquireTexture(
            "temporal", "unpublished",
            context.Graph().GetTextureDesc(context.Graph().GetTexture("CameraColor")));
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
int32_t BuildHot(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        auto& context = *static_cast<renderlab::renderer::ProjectPipelineContext*>(opaqueContext);
        auto& graph = context.Graph();
        auto shader = context.State<renderlab::shader::HotComputePipeline>(
            "hot",
            [&]
            {
                renderlab::shader::ProgramRequest request;
                request.entry = {renderlab::rhi::ShaderStage::Compute,
                                 context.Project().root / "hot-frame.hlsl", "CSMain"};
                request.target = context.ShaderTarget();
                if (request.target == renderlab::shader::Target::Spirv)
                    request.defines["SPIRV"] = "1";
                return std::make_shared<renderlab::shader::HotComputePipeline>(
                    context.Runtime(), request,
                    std::vector<renderlab::rhi::BindingDesc>{
                        {0, renderlab::rhi::BindingKind::StorageTexture}});
            });
        shader->Poll();
        const auto selected = shader->Select();
        context.Frame().projectShaders->Use("hot", shader, selected);
        if (selected.candidate && context.Frame().projectSettings &&
            context.Frame().projectSettings->GetBool("test.reject-candidate", false))
            throw std::invalid_argument("intentional candidate graph failure");
        const auto camera = graph.GetTextureDesc(graph.GetTexture("CameraColor"));
        auto texture =
            graph.CreateTexture("Project.Hot", {camera.width, camera.height,
                                                renderlab::rhi::Format::Rgba32Float, true, false});
        auto pass = graph.AddComputePass("Project.HotCompute");
        texture = pass.WriteTexture(texture);
        pass.Execute(
            [pipeline = selected.pipeline, texture](renderlab::rendergraph::ComputeContext& cmd)
            {
                cmd.Bind(pipeline);
                cmd.BindTexture(0, texture);
                cmd.Dispatch(40, 40);
            });
        context.SetOutput("Project.Hot");
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
int pathSceneMarker = 0;
int surfaceSceneMarker = 0;
const rl_project_pipeline_builder_v1 builders[] = {
    {sizeof(rl_project_pipeline_builder_v1), "test.empty", RENDERLAB_PROJECT_EMPTY, BuildEmpty,
     nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "test.composed-forward", RENDERLAB_PROJECT_EMPTY,
     BuildComposedForward, nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "test.composed-deferred", RENDERLAB_PROJECT_EMPTY,
     BuildComposedDeferred, nullptr, ComposedDeferredStages().PreparationRequirements()},
    {sizeof(rl_project_pipeline_builder_v1), "test.composed-deferred-marker", RENDERLAB_PROJECT_EMPTY,
     BuildComposedDeferredMarker, nullptr, RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS},
    {sizeof(rl_project_pipeline_builder_v1), "test.composed-raytracing", RENDERLAB_PROJECT_EMPTY,
     BuildComposedRayTracing, nullptr,
     RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS | RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS |
         RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS},
    {sizeof(rl_project_pipeline_builder_v1), "test.composed-reflection", RENDERLAB_PROJECT_EMPTY,
     BuildComposedReflection, nullptr,
     RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS | RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS},
    {sizeof(rl_project_pipeline_builder_v1), "test.composed-path", RENDERLAB_PROJECT_EMPTY,
     BuildComposedPath, nullptr, RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS},
    {sizeof(rl_project_pipeline_builder_v1), "test.gbuffer-only", RENDERLAB_PROJECT_EMPTY,
     BuildGBufferOnly, nullptr, RENDERLAB_PROJECT_REQUIRE_GBUFFER_INPUTS},
    {sizeof(rl_project_pipeline_builder_v1), "test.gbuffer-reference", RENDERLAB_PROJECT_EMPTY,
     BuildGBufferOnly, nullptr, RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS},
    {sizeof(rl_project_pipeline_builder_v1), "test.empty-ray", RENDERLAB_PROJECT_EMPTY,
     CheckEmptyRayScene, nullptr,
     RENDERLAB_PROJECT_REQUIRE_SCENE_ACCELERATION | RENDERLAB_PROJECT_REQUIRE_RAY_QUERY},
    {sizeof(rl_project_pipeline_builder_v1), "test.empty-surface", RENDERLAB_PROJECT_EMPTY,
     CheckEmptyRayScene, &surfaceSceneMarker,
     RENDERLAB_PROJECT_REQUIRE_SCENE_SURFACES | RENDERLAB_PROJECT_REQUIRE_RAY_QUERY},
    {sizeof(rl_project_pipeline_builder_v1), "test.no-output", RENDERLAB_PROJECT_EMPTY,
     MissingOutput, nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "test.deferred", RENDERLAB_PROJECT_DEFERRED,
     UseCameraOutput, nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "test.raytracing", RENDERLAB_PROJECT_RAYTRACING,
     CheckRayScene, nullptr,
     RENDERLAB_PROJECT_REQUIRE_ACCELERATION_STRUCTURE | RENDERLAB_PROJECT_REQUIRE_RAY_QUERY},
    {sizeof(rl_project_pipeline_builder_v1), "test.pathtracing", RENDERLAB_PROJECT_PATHTRACING,
     CheckRayScene, &pathSceneMarker},
    {sizeof(rl_project_pipeline_builder_v1), "test.history", RENDERLAB_PROJECT_EMPTY, BuildHistory,
     nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "test.history-other", RENDERLAB_PROJECT_EMPTY,
     BuildHistory, nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "test.history-unpublished", RENDERLAB_PROJECT_EMPTY,
     UnpublishedHistory, nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "test.state", RENDERLAB_PROJECT_EMPTY, BuildState,
     nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "test.state-other", RENDERLAB_PROJECT_EMPTY,
     BuildState, nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "test.hot", RENDERLAB_PROJECT_EMPTY, BuildHot,
     nullptr}};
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
