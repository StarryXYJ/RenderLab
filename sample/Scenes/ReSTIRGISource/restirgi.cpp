#include "renderer/deferred.hpp"
#include "renderer/forward.hpp"
#include "renderer/pipeline.hpp"
#include "renderer/project_module.h"
#include "renderer/project_pipeline_context.hpp"
#include "renderer/project_ray_scene.hpp"

#include <cstdio>
#include <exception>
#include <memory>
#include <stdexcept>

namespace
{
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
