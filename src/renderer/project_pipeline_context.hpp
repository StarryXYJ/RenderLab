#pragma once

#include "project/project.hpp"
#include "scene/scene.hpp"
#include "shader/definition.hpp"

#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <typeindex>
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

/** Owner-thread state, destroyed before its project modules and runtime. */
class ProjectPipelineState final
{
    friend class ProjectPipelineContext;
    struct Entry
    {
        std::type_index type;
        std::shared_ptr<void> value;
    };
    std::map<std::pair<std::string, std::string>, Entry> entries_;
};

/** Borrowed for one graph build; output names a texture declared by the project pipeline. */
class ProjectPipelineContext final
{
public:
    ProjectPipelineContext(rendergraph::Graph& graph, const RenderFrame& frame,
                           rhi::Runtime& runtime, ProjectHistoryFrame* history,
                           const project::Project& project, const scene::Snapshot& scene,
                           shader::Target target, ProjectPipelineState& state, std::string pipeline)
        : graph_(graph), frame_(frame), runtime_(runtime), history_(history), project_(project),
          scene_(scene), target_(target), state_(state), pipeline_(std::move(pipeline))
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
    const project::Project& Project() const
    {
        return project_;
    }
    const scene::Snapshot& Scene() const
    {
        return scene_;
    }
    shader::Target ShaderTarget() const
    {
        return target_;
    }

    /// Cached state belongs to this pipeline and renderer session, not the process or graph.
    template <class T, class Factory> std::shared_ptr<T> State(std::string instance, Factory create)
    {
        if (instance.empty() || instance.size() > 128)
            throw std::invalid_argument("Invalid project state instance ID");
        for (char c : instance)
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
                  c == '_'))
                throw std::invalid_argument("Invalid project state instance ID");
        const auto key = std::make_pair(pipeline_, std::move(instance));
        if (auto found = state_.entries_.find(key); found != state_.entries_.end())
        {
            if (found->second.type != std::type_index(typeid(T)))
                throw std::invalid_argument("Project state instance type mismatch");
            return std::static_pointer_cast<T>(found->second.value);
        }
        if (state_.entries_.size() >= 256)
            throw std::invalid_argument("Project state count exceeds budget");
        std::shared_ptr<T> value = create();
        if (!value)
            throw std::invalid_argument("Project state factory returned null");
        state_.entries_.emplace(key, ProjectPipelineState::Entry{typeid(T), value});
        return value;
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
    const project::Project& project_;
    const scene::Snapshot& scene_;
    shader::Target target_;
    ProjectPipelineState& state_;
    std::string pipeline_;
};
} // namespace renderlab::renderer
