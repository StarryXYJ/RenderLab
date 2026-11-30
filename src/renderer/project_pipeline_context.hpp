#pragma once

#include <stdexcept>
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
class ProjectHistoryFrame;

/** Borrowed for one graph build; output names a texture declared by the project pipeline. */
class ProjectPipelineContext final
{
public:
    ProjectPipelineContext(rendergraph::Graph& graph, const RenderFrame& frame,
                           rhi::Runtime& runtime, ProjectHistoryFrame* history = nullptr)
        : graph_(graph), frame_(frame), runtime_(runtime), history_(history)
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
    ProjectHistoryFrame& History() const
    {
        if (!history_)
            throw std::logic_error("Project history is unavailable in this context");
        return *history_;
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
    ProjectHistoryFrame* history_;
};
} // namespace renderlab::renderer
