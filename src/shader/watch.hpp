#pragma once

#include "shader/reload.hpp"

#include <chrono>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace renderlab::shader
{
/** Owner-thread polling adapter for one HLSL request. It does not publish GPU objects. */
class HlslFileWatcher final
{
public:
    explicit HlslFileWatcher(ProgramRequest request);
    /// Starts from a validated build without recompiling the same initial source.
    HlslFileWatcher(ProgramRequest request, const HlslBuildResult& initial);
    /// Returns only completed, current builds; failures carry diagnostics and may be retried.
    std::optional<HlslBuildResult> Poll();

private:
    using Snapshot = std::map<std::filesystem::path, std::optional<std::string>>;
    Snapshot Capture() const;
    void Request(const Snapshot& snapshot);
    ProgramRequest request_;
    HlslReloadCompiler compiler_;
    std::vector<std::filesystem::path> paths_;
    Snapshot requested_;
    std::chrono::steady_clock::time_point nextScan_{}, nextRetry_{};
    bool inFlight_ = false, failed_ = false;
};
} // namespace renderlab::shader
