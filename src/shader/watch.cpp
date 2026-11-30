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
