#include "shader/watch.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace renderlab::shader
{
HlslFileWatcher::HlslFileWatcher(ProgramRequest request) : request_(std::move(request))
{
    if (request_.entry.source.empty() || !request_.sourceSnapshot.empty())
        throw std::invalid_argument("HLSL watcher requires a source file");
    request_.entry.source = std::filesystem::absolute(request_.entry.source);
    paths_.push_back(request_.entry.source);
    Request(Capture());
}
HlslFileWatcher::HlslFileWatcher(ProgramRequest request, const HlslBuildResult& initial)
    : request_(std::move(request))
{
    if (request_.entry.source.empty() || !request_.sourceSnapshot.empty() || !initial ||
        initial.dependencies.empty() || !initial.InputsCurrent())
        throw std::invalid_argument("HLSL watcher requires a current initial build");
    request_.entry.source = std::filesystem::absolute(request_.entry.source);
    if (std::filesystem::weakly_canonical(initial.dependencies.front().path) !=
        std::filesystem::weakly_canonical(request_.entry.source))
        throw std::invalid_argument("HLSL watcher initial build does not match the source");
    for (const auto& dependency : initial.dependencies)
        if (std::ranges::find(paths_, dependency.path) == paths_.end())
            paths_.push_back(dependency.path);
    requested_ = Capture();
    if (!initial.InputsCurrent())
        Request(requested_);
}
HlslFileWatcher::Snapshot HlslFileWatcher::Capture() const
{
    Snapshot result;
    for (const auto& path : paths_)
    {
        try
        {
            result.emplace(path, ReadText(path));
        }
        catch (const std::exception&)
        {
            result.emplace(path, std::nullopt);
        }
    }
    return result;
}
void HlslFileWatcher::Request(const Snapshot& snapshot)
{
    requested_ = snapshot;
    compiler_.Request(request_);
    inFlight_ = true;
}
std::optional<HlslBuildResult> HlslFileWatcher::Poll()
{
    const auto now = std::chrono::steady_clock::now();
    if (now >= nextScan_)
    {
        nextScan_ = now + std::chrono::milliseconds(250);
        const auto snapshot = Capture();
        if (snapshot != requested_ || (failed_ && !inFlight_ && now >= nextRetry_))
        {
            Request(snapshot);
            failed_ = false;
        }
    }
    auto result = compiler_.Poll();
    if (!result)
        return {};
    inFlight_ = false;
    if (result->stale)
    {
        Request(Capture());
        return {};
    }
    if (*result)
    {
        paths_.clear();
        for (const auto& dependency : result->dependencies)
            if (std::ranges::find(paths_, dependency.path) == paths_.end())
                paths_.push_back(dependency.path);
        const auto snapshot = Capture();
        if (!result->InputsCurrent())
        {
            Request(snapshot);
            return {};
        }
        requested_ = snapshot;
        failed_ = false;
    }
    else
    {
        // A failed include may not be in the last successful dependency set; retry at a
        // bounded interval so creating the missing file can recover without editing the entry.
        failed_ = true;
        nextRetry_ = now + std::chrono::seconds(2);
    }
    return result;
}
} // namespace renderlab::shader
