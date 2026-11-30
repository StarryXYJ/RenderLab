#pragma once

#include "shader/hot_compute.hpp"

#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace renderlab::renderer
{
/** Owner-thread registry; project state owns shader instances. */
class ProjectShaderRegistry final
{
public:
    void Register(const std::string& pipeline, const std::string& instance,
                  const std::shared_ptr<shader::HotComputePipeline>& shader)
    {
        auto& entry = entries_[{pipeline, instance}];
        if (entry.shader.lock() != shader)
        {
            entry.shader = shader;
            entry.lastError.clear();
        }
        Collect(pipeline, instance, entry, shader);
    }
    bool Poll(std::string_view pipeline)
    {
        bool pending = false;
        for (auto it = entries_.begin(); it != entries_.end();)
        {
            auto shader = it->second.shader.lock();
            if (!shader)
            {
                it = entries_.erase(it);
                continue;
            }
            if (it->first.first == pipeline)
            {
                shader->Poll();
                Collect(it->first.first, it->first.second, it->second, shader);
                pending |= shader->Select().candidate;
            }
            ++it;
        }
        return pending;
    }
    std::vector<std::string> TakeDiagnostics()
    {
        auto result = std::move(diagnostics_);
        diagnostics_.clear();
        return result;
    }
    void CollectAll()
    {
        for (auto& [key, entry] : entries_)
            if (auto shader = entry.shader.lock())
                Collect(key.first, key.second, entry, shader);
    }

private:
    struct Entry
    {
        std::weak_ptr<shader::HotComputePipeline> shader;
        std::string lastError;
    };
    void Collect(const std::string& pipeline, const std::string& instance, Entry& entry,
                 const std::shared_ptr<shader::HotComputePipeline>& shader)
    {
        const auto& error = shader->Error();
        if (!error.empty() && error != entry.lastError && diagnostics_.size() < 64)
            diagnostics_.push_back("Project shader " + pipeline + "/" + instance + ": " +
                                   error.substr(0, 2048));
        entry.lastError = error;
    }
    std::map<std::pair<std::string, std::string>, Entry> entries_;
    std::vector<std::string> diagnostics_;
};

/** Per-frame candidate transaction. Commit only after the graph submission succeeds. */
class ProjectShaderFrame final
{
public:
    ProjectShaderFrame(ProjectShaderRegistry& registry, std::string pipeline)
        : registry_(registry), pipeline_(std::move(pipeline))
    {
    }
    void Use(std::string instance, const std::shared_ptr<shader::HotComputePipeline>& shader,
             const shader::ComputeSelection& selected)
    {
        if (!shader || !selected.pipeline)
            throw std::invalid_argument("Invalid project shader selection");
        registry_.Register(pipeline_, instance, shader);
        if (!selected.candidate)
            return;
        for (const auto& item : candidates_)
            if (item.shader == shader)
            {
                if (item.generation != selected.generation)
                    throw std::invalid_argument(
                        "Conflicting project shader candidates in one frame");
                return;
            }
        candidates_.push_back({shader, selected.generation});
    }
    bool HasCandidates() const
    {
        return !candidates_.empty();
    }
    void Validate() const
    {
        for (const auto& item : candidates_)
            if (!item.shader->CanSubmit(item.generation))
                throw std::invalid_argument("Project shader candidate changed before submission");
    }
    void Commit()
    {
        for (auto& item : candidates_)
            item.shader->Commit(item.generation);
        candidates_.clear();
    }
    void Reject(const std::string& reason)
    {
        for (auto& item : candidates_)
            item.shader->Reject(item.generation, reason);
        candidates_.clear();
        registry_.CollectAll();
    }

private:
    struct Candidate
    {
        std::shared_ptr<shader::HotComputePipeline> shader;
        uint64_t generation;
    };
    ProjectShaderRegistry& registry_;
    std::string pipeline_;
    std::vector<Candidate> candidates_;
};
} // namespace renderlab::renderer
