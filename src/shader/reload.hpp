#pragma once

#include "shader/compiler.hpp"
#include "shader/dxc_compiler.hpp"

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <thread>

namespace renderlab::shader
{
/** @brief Coalesced CPU-only background builds; Poll never returns superseded generations. */
class ReloadCompiler final
{
public:
    ReloadCompiler();
    ~ReloadCompiler();
    uint64_t Request(std::filesystem::path source, CompileOptions options);
    std::optional<BuildResult> Poll();

private:
    void Run(std::stop_token stop);
    struct RequestData
    {
        std::filesystem::path source;
        CompileOptions options;
    };
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::optional<RequestData> request_;
    std::optional<BuildResult> result_;
    uint64_t latest_ = 0;
    std::jthread worker_;
};

/// One immutable HLSL build and the exact source contents used for it.
struct HlslBuildResult
{
    uint64_t generation = 0;
    std::vector<std::byte> code;
    std::vector<Dependency> dependencies;
    std::string diagnostics;
    bool stale = false;
    explicit operator bool() const
    {
        return !code.empty() && !stale;
    }
    /// False if a tracked input changed, disappeared or cannot be read.
    bool InputsCurrent() const;
};

/** CPU-only HLSL builds. Requests coalesce and results identify their source snapshot. */
class HlslReloadCompiler final
{
public:
    HlslReloadCompiler();
    ~HlslReloadCompiler();
    /// Source must be a file, not an embedded sourceSnapshot.
    uint64_t Request(ProgramRequest request);
    /// A successful but stale result is marked stale and must not be published.
    std::optional<HlslBuildResult> Poll();

private:
    void Run(std::stop_token stop);
    struct Pending
    {
        uint64_t generation;
        ProgramRequest request;
    };
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::optional<Pending> request_;
    std::optional<HlslBuildResult> result_;
    uint64_t latest_ = 0;
    std::jthread worker_;
};
} // namespace renderlab::shader
