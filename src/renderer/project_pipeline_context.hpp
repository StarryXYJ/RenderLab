#pragma once

#include <string>
#include <utility>

namespace renderlab::rendergraph
{
class Graph;
}
namespace renderlab::rhi
{
class Runtime;
}
namespace renderlab::renderer
{
struct RenderFrame;

/** Borrowed for one graph build; output names a texture declared by the project pipeline. */
class ProjectPipelineContext final
{
public:
    ProjectPipelineContext(rendergraph::Graph& graph, const RenderFrame& frame,
                           rhi::Runtime& runtime)
        : graph_(graph), frame_(frame), runtime_(runtime)
    {
    }
    rendergraph::Graph& Graph() const
    {
        return graph_;
    }
    const RenderFrame& Frame() const
    {
        return frame_;
    }
    rhi::Runtime& Runtime() const
    {
        return runtime_;
    }
    void SetOutput(std::string name)
    {
        output_ = std::move(name);
    }
    const std::string& Output() const
    {
        return output_;
    }

private:
    rendergraph::Graph& graph_;
    const RenderFrame& frame_;
    rhi::Runtime& runtime_;
    std::string output_;
};
} // namespace renderlab::renderer
