#include "renderer/frame.hpp"
#include "renderer/project_history.hpp"
#include "renderer/project_module.h"
#include "renderer/project_pipeline_context.hpp"
#include "renderer/project_settings.hpp"
#include "rendergraph/graph.hpp"

#include <cstdio>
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
const rl_project_pipeline_builder_v1 builders[] = {
    {sizeof(rl_project_pipeline_builder_v1), "example.empty", RENDERLAB_PROJECT_EMPTY,
     EmptyPipeline, nullptr},
    {sizeof(rl_project_pipeline_builder_v1), "example.history", RENDERLAB_PROJECT_EMPTY,
     HistoryPipeline, nullptr}};
const rl_project_pipeline_table_v1 table = {sizeof(rl_project_pipeline_table_v1), 2, builders};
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
