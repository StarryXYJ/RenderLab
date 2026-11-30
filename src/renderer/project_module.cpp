#include "renderer/project_module.hpp"
#include "renderer/project_pipeline_context.hpp"
#include "rendergraph/graph.hpp"

#include <Windows.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace renderlab::renderer
{
namespace
{
struct Library
{
    HMODULE handle = nullptr;
    explicit Library(const std::filesystem::path& path)
    {
        if (!path.is_absolute())
            throw std::invalid_argument("Project module path must be absolute");
        handle =
            LoadLibraryExW(path.c_str(), nullptr,
                           LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!handle)
        {
            const auto utf8 = path.generic_u8string();
            throw std::runtime_error("Cannot load project module: " +
                                     std::string(utf8.begin(), utf8.end()));
        }
    }
    ~Library()
    {
        if (handle)
            FreeLibrary(handle);
    }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};
std::string Id(std::string_view id)
{
    if (id.empty() || id.size() > 128 ||
        !std::ranges::all_of(id,
                             [](char c)
                             {
                                 return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                                        c == '.' || c == '-' || c == '_';
                             }))
        throw std::invalid_argument("Invalid project module ID");
    return std::string(id);
}
std::string Id(const char* value)
{
    if (!value)
        throw std::invalid_argument("Missing project module ID");
    return Id(std::string_view(value));
}
} // namespace

struct ProjectModules::Impl
{
    std::vector<std::unique_ptr<Library>> libraries;
    std::set<std::string> modules;
    std::map<std::string, ProjectNode> nodes;
    std::map<std::string, ProjectPipeline> pipelines;

    explicit Impl(const std::vector<std::filesystem::path>& paths,
                  const std::optional<std::filesystem::path>& description)
    {
        if (paths.size() > 64)
            throw std::invalid_argument("Too many project modules");
        for (const auto& path : paths)
        {
            auto library = std::make_unique<Library>(path);
            const auto entry = std::bit_cast<rl_project_module_entry_v1>(
                GetProcAddress(library->handle, "renderlab_project_module_v1"));
            if (!entry)
                throw std::invalid_argument("Project module entry is missing");
            const auto* module = entry();
            if (!module || module->size != sizeof(rl_project_module_v1) ||
                module->abi != RENDERLAB_PROJECT_MODULE_ABI ||
                module->graph_abi != RENDERLAB_PROJECT_GRAPH_ABI ||
                module->compiler != _MSC_FULL_VER ||
                module->iterator_debug != _ITERATOR_DEBUG_LEVEL ||
                module->dynamic_crt != RENDERLAB_PROJECT_DYNAMIC_CRT ||
                module->debug_crt != RENDERLAB_PROJECT_DEBUG_CRT)
                throw std::invalid_argument("Project module ABI or build configuration mismatch");
            if (!modules.insert(Id(module->id)).second)
                throw std::invalid_argument("Duplicate project module ID");
            if (module->node_count > 256 || (module->node_count && !module->nodes) ||
                module->pipeline_count > 256 || (module->pipeline_count && !module->pipelines))
                throw std::invalid_argument("Invalid project module descriptor counts");
            for (uint32_t i = 0; i < module->node_count; ++i)
            {
                const auto& source = module->nodes[i];
                if (source.size != sizeof(source) || !source.build)
                    throw std::invalid_argument("Invalid project node descriptor");
                ProjectNode node{Id(source.id), source.build, source.user};
                const auto key = node.id;
                if (!nodes.emplace(key, std::move(node)).second)
                    throw std::invalid_argument("Duplicate project node ID: " + key);
            }
            for (uint32_t i = 0; i < module->pipeline_count; ++i)
            {
                const auto& source = module->pipelines[i];
                if (source.size != sizeof(source) || source.base != RENDERLAB_PROJECT_FORWARD ||
                    source.node_count > 256 || (source.node_count && !source.nodes))
                    throw std::invalid_argument("Invalid project pipeline descriptor");
                ProjectPipeline pipeline{Id(source.id), source.base, {}};
                if (pipeline.id.starts_with("renderlab."))
                    throw std::invalid_argument(
                        "Project pipeline ID uses reserved renderlab namespace");
                std::set<std::string> used;
                for (uint32_t n = 0; n < source.node_count; ++n)
                {
                    auto id = Id(source.nodes[n]);
                    if (!used.insert(id).second)
                        throw std::invalid_argument("Duplicate project node in pipeline: " + id);
                    pipeline.nodes.push_back(std::move(id));
                }
                const auto key = pipeline.id;
                if (!pipelines.emplace(key, std::move(pipeline)).second)
                    throw std::invalid_argument("Duplicate project pipeline ID: " + key);
            }
            const auto tableEntry = std::bit_cast<rl_project_pipeline_table_entry_v1>(
                GetProcAddress(library->handle, "renderlab_project_pipeline_table_v1"));
            if (tableEntry)
            {
                const auto* table = tableEntry();
                if (!table || table->size != sizeof(*table) || table->count > 256 ||
                    (table->count && !table->pipelines))
                    throw std::invalid_argument("Invalid project pipeline table");
                for (uint32_t i = 0; i < table->count; ++i)
                {
                    const auto& source = table->pipelines[i];
                    if (source.size != sizeof(source) || !source.build ||
                        (source.base != RENDERLAB_PROJECT_EMPTY &&
                         source.base != RENDERLAB_PROJECT_FORWARD &&
                         source.base != RENDERLAB_PROJECT_DEFERRED &&
                         source.base != RENDERLAB_PROJECT_RAYTRACING &&
                         source.base != RENDERLAB_PROJECT_PATHTRACING))
                        throw std::invalid_argument("Invalid project pipeline builder");
                    constexpr uint32_t knownRequirements =
                        RENDERLAB_PROJECT_REQUIRE_ACCELERATION_STRUCTURE |
                        RENDERLAB_PROJECT_REQUIRE_RAY_QUERY |
                        RENDERLAB_PROJECT_REQUIRE_RAY_TRACING_PIPELINE |
                        RENDERLAB_PROJECT_REQUIRE_SCENE_ACCELERATION |
                        RENDERLAB_PROJECT_REQUIRE_SCENE_SURFACES |
                        RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS |
                        RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS |
                        RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS |
                        RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS;
                    if (source.requirements & ~knownRequirements)
                        throw std::invalid_argument("Unknown project pipeline requirement");
                    if ((source.requirements & RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS) &&
                        source.base != RENDERLAB_PROJECT_EMPTY &&
                        source.base != RENDERLAB_PROJECT_DEFERRED &&
                        source.base != RENDERLAB_PROJECT_RAYTRACING)
                        throw std::invalid_argument("Deferred inputs are incompatible with this base");
                    if ((source.requirements & (RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS |
                                                RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS)) &&
                        source.base != RENDERLAB_PROJECT_EMPTY)
                        throw std::invalid_argument("Ray stage inputs require the empty base");
                    if ((source.requirements & RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS) &&
                        !(source.requirements & RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS))
                        throw std::invalid_argument("Ray shadow inputs require deferred inputs");
                    if ((source.requirements & RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS) &&
                        !(source.requirements & RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS))
                        throw std::invalid_argument("Reflection inputs require ray shadow inputs");
                    if ((source.requirements & RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS) &&
                        (source.base != RENDERLAB_PROJECT_EMPTY ||
                         (source.requirements & (RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS |
                                                 RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS |
                                                 RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS))))
                        throw std::invalid_argument("Path inputs require a compatible empty base");
                    ProjectPipeline pipeline{
                        Id(source.id), source.base, {}, source.build, source.user,
                        source.requirements};
                    if (pipeline.id.starts_with("renderlab."))
                        throw std::invalid_argument(
                            "Project pipeline ID uses reserved renderlab namespace");
                    const auto key = pipeline.id;
                    if (!pipelines.emplace(key, std::move(pipeline)).second)
                        throw std::invalid_argument("Duplicate project pipeline ID: " + key);
                }
            }
            libraries.push_back(std::move(library));
        }
        if (description)
        {
            if (std::filesystem::file_size(*description) > 1024 * 1024)
                throw std::invalid_argument("Project pipelines descriptor exceeds budget");
            std::ifstream input(*description, std::ios::binary);
            if (!input)
                throw std::runtime_error("Cannot open project pipelines descriptor");
            const auto data = nlohmann::json::parse(input);
            if (!data.is_object() || data.at("version") != 1 || !data.at("pipelines").is_array() ||
                data.at("pipelines").size() > 256)
                throw std::invalid_argument("Invalid project pipelines descriptor");
            for (const auto& source : data.at("pipelines"))
            {
                if (!source.is_object() || source.at("base") != "forward" ||
                    !source.at("nodes").is_array() || source.at("nodes").size() > 256)
                    throw std::invalid_argument("Invalid project pipeline descriptor");
                const auto pipelineId = source.at("id").get<std::string>();
                ProjectPipeline pipeline{
                    Id(std::string_view(pipelineId)), RENDERLAB_PROJECT_FORWARD, {}};
                if (pipeline.id.starts_with("renderlab."))
                    throw std::invalid_argument(
                        "Project pipeline ID uses reserved renderlab namespace");
                std::set<std::string> used;
                for (const auto& entry : source.at("nodes"))
                {
                    const auto nodeId = entry.get<std::string>();
                    auto id = Id(std::string_view(nodeId));
                    if (!used.insert(id).second)
                        throw std::invalid_argument("Duplicate project node in pipeline: " + id);
                    pipeline.nodes.push_back(std::move(id));
                }
                const auto key = pipeline.id;
                if (!pipelines.emplace(key, std::move(pipeline)).second)
                    throw std::invalid_argument("Duplicate project pipeline ID: " + key);
            }
        }
        for (const auto& [pipelineId, pipeline] : pipelines)
            for (const auto& node : pipeline.nodes)
                if (!nodes.contains(node))
                    throw std::invalid_argument("Missing node " + node + " in pipeline " +
                                                pipelineId);
    }
};

ProjectModules::ProjectModules(const std::vector<std::filesystem::path>& paths,
                               const std::optional<std::filesystem::path>& pipelines)
    : impl_(std::make_unique<Impl>(paths, pipelines))
{
}
ProjectModules::~ProjectModules() = default;
const ProjectNode& ProjectModules::Node(const std::string& id) const
{
    const auto found = impl_->nodes.find(id);
    if (found == impl_->nodes.end())
        throw std::invalid_argument("Unknown project node: " + id);
    return found->second;
}
const ProjectPipeline& ProjectModules::Pipeline(const std::string& id) const
{
    const auto found = impl_->pipelines.find(id);
    if (found == impl_->pipelines.end())
        throw std::invalid_argument("Unknown project pipeline: " + id);
    return found->second;
}
const std::map<std::string, ProjectPipeline>& ProjectModules::Pipelines() const
{
    return impl_->pipelines;
}
std::string ProjectModules::Build(const std::string& id, rendergraph::Graph& graph,
                                  const RenderFrame& frame, rhi::Runtime& runtime,
                                  ProjectHistoryFrame* history, const project::Project& project,
                                  const scene::Snapshot& scene, shader::Target target,
                                  ProjectPipelineState& state) const
{
    const auto& pipeline = Pipeline(id);
    if (pipeline.build)
    {
        ProjectPipelineContext context(graph, frame, runtime, history, project, scene, target,
                                       state, id);
        std::array<char, 1024> error{};
        const auto status = pipeline.build(pipeline.user, &context, error.data(),
                                           static_cast<uint32_t>(error.size()));
        if (status != 0)
        {
            error.back() = '\0';
            throw ProjectPipelineError("Project pipeline " + id + " failed: " + error.data());
        }
        if (context.Output().empty())
            throw ProjectPipelineError("Project pipeline " + id + " did not set an output");
        const auto output = graph.GetTextureDesc(graph.GetTexture(context.Output()));
        const auto camera = graph.GetTextureDesc(graph.GetTexture("CameraColor"));
        if (output.width != camera.width || output.height != camera.height ||
            output.format != rhi::Format::Rgba32Float)
            throw ProjectPipelineError("Project pipeline output must be viewport-sized RGBA32F");
        return context.Output();
    }
    for (const auto& nodeId : pipeline.nodes)
    {
        const auto& node = Node(nodeId);
        const auto first = graph.PassCount();
        std::array<char, 1024> error{};
        const auto status = node.build(node.user, &graph, &frame, &runtime, error.data(),
                                       static_cast<uint32_t>(error.size()));
        if (status != 0)
        {
            error.back() = '\0';
            throw ProjectPipelineError("Project node " + nodeId + " failed: " + error.data());
        }
        const auto end = graph.PassCount();
        for (auto pass = first; pass < end; ++pass)
            for (uint32_t predecessor = 0; predecessor < first; ++predecessor)
                graph.After(graph.GetPass(pass), graph.GetPass(predecessor));
    }
    return {};
}
} // namespace renderlab::renderer
