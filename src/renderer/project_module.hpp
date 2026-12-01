#pragma once

#include "renderer/project_module.h"
#include "renderer/project_pipeline_context.hpp"

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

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
/// Project graph construction or recording failed before graph submission.
class ProjectPipelineError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};
struct ProjectNode
{
    std::string id;
    rl_project_node_build_fn build = nullptr;
    void* user = nullptr;
};
struct ProjectPipeline
{
    std::string id;
    uint32_t base = 0;
    std::vector<std::string> nodes;
    rl_project_pipeline_build_fn build = nullptr;
    void* user = nullptr;
    uint32_t requirements = 0;
};
/** @brief Validated module set. Callbacks remain valid while this owner is alive. */
class ProjectModules final
{
public:
    explicit ProjectModules(const std::vector<std::filesystem::path>& paths,
                            const std::optional<std::filesystem::path>& pipelines = std::nullopt);
    ~ProjectModules();
    ProjectModules(const ProjectModules&) = delete;
    ProjectModules& operator=(const ProjectModules&) = delete;
    const ProjectNode& Node(const std::string& id) const;
    const ProjectPipeline& Pipeline(const std::string& id) const;
    const std::map<std::string, ProjectPipeline>& Pipelines() const;
    /// Builds into the caller's graph; the caller must keep this owner through GPU retirement.
    std::string Build(const std::string& id, rendergraph::Graph& graph, const RenderFrame& frame,
                      rhi::Runtime& runtime, ProjectHistoryFrame* history,
                      const project::Project& project, const scene::Snapshot& scene,
                      shader::Target target, ProjectPipelineState& state) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace renderlab::renderer
