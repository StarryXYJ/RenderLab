#pragma once

#include "rendergraph/graph.hpp"
#include "rhi/runtime.hpp"

#include <array>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace renderlab::renderer
{
struct ProjectHistoryTexture
{
    rendergraph::TextureHandle previous, current;
    bool previousValid = false;
    std::string previousName, currentName;
};

struct ProjectHistoryBuffer
{
    rendergraph::BufferHandle previous, current;
    bool previousValid = false;
    std::string previousName, currentName;
};

/** Project/scene-owned history store; values become active only after a successful submission. */
class ProjectHistoryStore final
{
    friend class ProjectHistoryFrame;
    struct State
    {
        std::array<std::shared_ptr<rhi::Texture>, 2> textures;
        std::array<bool, 2> initialized{};
        std::array<uint64_t, 2> completion{};
        uint32_t index = 0;
        uint64_t revision = 0;
        bool valid = false;
    };
    struct BufferState
    {
        std::array<std::shared_ptr<rhi::Buffer>, 2> buffers;
        std::array<bool, 2> initialized{};
        std::array<uint64_t, 2> completion{};
        uint32_t index = 0;
        uint64_t revision = 0;
        bool valid = false;
    };
    using Key = std::array<std::string, 4>;
    std::map<Key, State> entries_;
    std::map<Key, BufferState> buffers_;
};

/** Per-graph transaction; never retain the transaction or returned graph handles across frames. */
class ProjectHistoryFrame final
{
public:
    ProjectHistoryFrame(ProjectHistoryStore& store, rendergraph::Graph& graph,
                        rhi::Runtime& runtime, std::string pipeline, std::string view)
        : store_(store), graph_(graph), runtime_(runtime), pipeline_(std::move(pipeline)),
          view_(std::move(view))
    {
    }
    ProjectHistoryFrame(const ProjectHistoryFrame&) = delete;
    ProjectHistoryFrame& operator=(const ProjectHistoryFrame&) = delete;
    ~ProjectHistoryFrame()
    {
        if (!committed_)
            for (const auto& pending : pending_)
                if (pending.created)
                    store_.entries_.erase(pending.entry);
        if (!committed_)
            for (const auto& pending : pendingBuffers_)
                if (pending.created)
                    store_.buffers_.erase(pending.entry);
    }

    /// revision is owned by the project; change it when semantic history must be reset.
    ProjectHistoryTexture AcquireTexture(std::string instance, std::string name,
                                         rhi::TextureDesc desc, uint64_t revision = 0)
    {
        Validate(instance);
        Validate(name);
        if (desc.width == 0 || desc.height == 0)
            throw std::invalid_argument("Project history texture has zero extent");
        ProjectHistoryStore::Key key{pipeline_, view_, std::move(instance), std::move(name)};
        for (const auto& pending : pending_)
            if (pending.entry->first == key)
                throw std::invalid_argument("Project history texture acquired twice in one frame");
        auto entry = store_.entries_.find(key);
        bool created = false;
        if (entry == store_.entries_.end())
        {
            if (store_.entries_.size() >= 64)
                throw std::invalid_argument("Project history texture count exceeds budget");
            auto inserted = store_.entries_.try_emplace(std::move(key));
            entry = inserted.first;
            created = true;
        }
        try
        {
            auto candidate = entry->second;
            const auto compatible = [&](const std::shared_ptr<rhi::Texture>& texture)
            {
                return texture && texture->desc.width == desc.width &&
                       texture->desc.height == desc.height && texture->desc.format == desc.format &&
                       texture->desc.storage == desc.storage &&
                       texture->desc.attachment == desc.attachment;
            };
            if (!compatible(candidate.textures[0]) || !compatible(candidate.textures[1]) ||
                candidate.revision != revision)
            {
                candidate = {};
                candidate.revision = revision;
                desc.name = "ProjectHistory";
                candidate.textures[0] = runtime_.CreateTexture(desc);
                candidate.textures[1] = runtime_.CreateTexture(desc);
            }
            const auto write = candidate.valid ? 1u - candidate.index : 0u;
            const auto prefix = "ProjectHistory." + std::to_string(pending_.size());
            ProjectHistoryTexture result;
            result.currentName = prefix + ".Current";
            const auto import = [&](uint32_t slot, const std::string& resourceName)
            {
                return graph_.ImportTexture(
                    resourceName, candidate.textures[slot],
                    {candidate.initialized[slot] ? rhi::State::Sampled : rhi::State::Undefined,
                     candidate.initialized[slot], candidate.completion[slot]});
            };
            result.current = import(write, result.currentName);
            result.previousValid = candidate.valid;
            if (candidate.valid)
            {
                result.previousName = prefix + ".Previous";
                result.previous = import(candidate.index, result.previousName);
                // Later passes may read it in copy or attachment states; restore the next-frame
                // contract.
                graph_.Export(result.previous, rhi::State::Sampled);
            }
            pending_.push_back(
                {entry, created, std::move(candidate), write, result.current, false});
            return result;
        }
        catch (...)
        {
            if (created)
                store_.entries_.erase(entry);
            throw;
        }
    }

    /// Buffer history uses device memory and is restored to ShaderRead between frames.
    ProjectHistoryBuffer AcquireBuffer(std::string instance, std::string name, rhi::BufferDesc desc,
                                       uint64_t revision = 0)
    {
        Validate(instance);
        Validate(name);
        if (desc.size == 0 || desc.memory != rhi::Memory::Device ||
            desc.accelerationStructureStorage || desc.shaderTable)
            throw std::invalid_argument(
                "Project history buffer requires ordinary nonempty device memory");
        ProjectHistoryStore::Key key{pipeline_, view_, std::move(instance), std::move(name)};
        for (const auto& pending : pendingBuffers_)
            if (pending.entry->first == key)
                throw std::invalid_argument("Project history buffer acquired twice in one frame");
        auto entry = store_.buffers_.find(key);
        bool created = false;
        if (entry == store_.buffers_.end())
        {
            if (store_.buffers_.size() >= 64)
                throw std::invalid_argument("Project history buffer count exceeds budget");
            entry = store_.buffers_.try_emplace(std::move(key)).first;
            created = true;
        }
        try
        {
            auto candidate = entry->second;
            const auto compatible = [&](const std::shared_ptr<rhi::Buffer>& buffer)
            {
                if (!buffer)
                    return false;
                const auto& old = buffer->desc;
                return old.size == desc.size && old.memory == desc.memory &&
                       old.storage == desc.storage && old.deviceAddress == desc.deviceAddress &&
                       old.accelerationStructureInput == desc.accelerationStructureInput &&
                       old.accelerationStructureStorage == desc.accelerationStructureStorage &&
                       old.shaderTable == desc.shaderTable;
            };
            if (!compatible(candidate.buffers[0]) || !compatible(candidate.buffers[1]))
            {
                candidate = {};
                desc.name = "ProjectHistory";
                candidate.buffers[0] = runtime_.CreateBuffer(desc);
                candidate.buffers[1] = runtime_.CreateBuffer(desc);
            }
            // Keep the last committed slot untouched until this candidate is submitted.
            // An old revision is not readable, but its other slot can be written safely.
            const auto write = candidate.valid ? 1u - candidate.index : 0u;
            const bool previousValid = candidate.valid && candidate.revision == revision;
            candidate.revision = revision;
            const auto prefix = "ProjectHistoryBuffer." + std::to_string(pendingBuffers_.size());
            ProjectHistoryBuffer result;
            result.currentName = prefix + ".Current";
            const auto import = [&](uint32_t slot, const std::string& resourceName)
            {
                return graph_.ImportBuffer(
                    resourceName, candidate.buffers[slot],
                    {candidate.initialized[slot] ? rhi::State::ShaderRead : rhi::State::Undefined,
                     candidate.initialized[slot], candidate.completion[slot]});
            };
            result.current = import(write, result.currentName);
            result.previousValid = previousValid;
            if (previousValid)
            {
                result.previousName = prefix + ".Previous";
                result.previous = import(candidate.index, result.previousName);
                graph_.Export(result.previous, rhi::State::ShaderRead);
            }
            pendingBuffers_.push_back(
                {entry, created, std::move(candidate), write, result.current, false});
            return result;
        }
        catch (...)
        {
            if (created)
                store_.buffers_.erase(entry);
            throw;
        }
    }

    void Publish(rendergraph::BufferHandle current)
    {
        for (auto& pending : pendingBuffers_)
            if (pending.current.graph == current.graph &&
                pending.current.resource == current.resource)
            {
                if (pending.published || current.version <= pending.current.version)
                    throw std::invalid_argument(
                        "Project history must publish one written buffer version");
                graph_.Export(current, rhi::State::ShaderRead);
                pending.published = true;
                return;
            }
        throw std::invalid_argument("Unknown project history buffer");
    }

    /// The written handle must be a new version of this frame's acquired current texture.
    void Publish(rendergraph::TextureHandle current)
    {
        for (auto& pending : pending_)
            if (pending.current.graph == current.graph &&
                pending.current.resource == current.resource)
            {
                if (pending.published || current.version <= pending.current.version)
                    throw std::invalid_argument(
                        "Project history must publish one written texture version");
                graph_.Export(current, rhi::State::Sampled);
                pending.published = true;
                return;
            }
        throw std::invalid_argument("Unknown project history texture");
    }

    void ValidateComplete() const
    {
        for (const auto& pending : pending_)
            if (!pending.published)
                throw std::invalid_argument("Project history texture was not published");
        for (const auto& pending : pendingBuffers_)
            if (!pending.published)
                throw std::invalid_argument("Project history buffer was not published");
    }

    /// Called by the owner only after graph submission succeeds.
    void Commit(uint64_t completion)
    {
        if (!completion || committed_)
            throw std::invalid_argument("Invalid project history submission");
        ValidateComplete();
        for (auto& pending : pending_)
        {
            pending.candidate.index = pending.write;
            pending.candidate.valid = true;
            pending.candidate.initialized[pending.write] = true;
            pending.candidate.completion[pending.write] = completion;
            if (pending.candidate.initialized[1u - pending.write])
                pending.candidate.completion[1u - pending.write] = completion;
            pending.entry->second = std::move(pending.candidate);
        }
        for (auto& pending : pendingBuffers_)
        {
            pending.candidate.index = pending.write;
            pending.candidate.valid = true;
            pending.candidate.initialized[pending.write] = true;
            pending.candidate.completion[pending.write] = completion;
            if (pending.candidate.initialized[1u - pending.write])
                pending.candidate.completion[1u - pending.write] = completion;
            pending.entry->second = std::move(pending.candidate);
        }
        committed_ = true;
    }

private:
    static void Validate(std::string_view id)
    {
        if (id.empty() || id.size() > 128)
            throw std::invalid_argument("Invalid project history ID");
        for (const auto c : id)
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
                  c == '_'))
                throw std::invalid_argument("Invalid project history ID");
    }
    struct Pending
    {
        std::map<ProjectHistoryStore::Key, ProjectHistoryStore::State>::iterator entry;
        bool created;
        ProjectHistoryStore::State candidate;
        uint32_t write;
        rendergraph::TextureHandle current;
        bool published;
    };
    struct PendingBuffer
    {
        std::map<ProjectHistoryStore::Key, ProjectHistoryStore::BufferState>::iterator entry;
        bool created;
        ProjectHistoryStore::BufferState candidate;
        uint32_t write;
        rendergraph::BufferHandle current;
        bool published;
    };
    ProjectHistoryStore& store_;
    rendergraph::Graph& graph_;
    rhi::Runtime& runtime_;
    std::string pipeline_, view_;
    std::vector<Pending> pending_;
    std::vector<PendingBuffer> pendingBuffers_;
    bool committed_ = false;
};
} // namespace renderlab::renderer
