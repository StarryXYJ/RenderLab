#include "shader/reload.hpp"

#include <algorithm>
#include <stdexcept>

namespace renderlab::shader
{
ReloadCompiler::ReloadCompiler() : worker_([this](std::stop_token stop) { Run(stop); }) {}
ReloadCompiler::~ReloadCompiler()
{
    worker_.request_stop();
    changed_.notify_all();
    // jthread joins before the synchronization members are destroyed.
}
uint64_t ReloadCompiler::Request(std::filesystem::path source, CompileOptions options)
{
    std::lock_guard lock(mutex_);
    latest_ = std::max(latest_ + 1, options.generation);
    options.generation = latest_;
    request_ = RequestData{std::move(source), std::move(options)};
    result_.reset();
    changed_.notify_all();
    return latest_;
}
std::optional<BuildResult> ReloadCompiler::Poll()
{
    std::lock_guard lock(mutex_);
    auto result = std::move(result_);
    result_.reset();
    return result;
}
void ReloadCompiler::Run(std::stop_token stop)
{
    while (!stop.stop_requested())
    {
        RequestData request;
        {
            std::unique_lock lock(mutex_);
            if (!changed_.wait(lock, stop, [&] { return request_.has_value(); }))
                return;
            request = std::move(*request_);
            request_.reset();
        }
        auto result = CompileShader(request.source, request.options);
        std::lock_guard lock(mutex_);
        if (!stop.stop_requested() && request.options.generation == latest_)
            result_ = std::move(result);
    }
}

bool HlslBuildResult::InputsCurrent() const
{
    try
    {
        for (const auto& dependency : dependencies)
            if (ReadText(dependency.path) != dependency.content)
                return false;
        return true;
    }
    catch (const std::exception&)
    {
        return false;
    }
}

HlslReloadCompiler::HlslReloadCompiler() : worker_([this](std::stop_token stop) { Run(stop); }) {}
HlslReloadCompiler::~HlslReloadCompiler()
{
    worker_.request_stop();
    changed_.notify_all();
}
uint64_t HlslReloadCompiler::Request(ProgramRequest request)
{
    if (request.entry.source.empty() || !request.sourceSnapshot.empty())
        throw std::invalid_argument("HLSL reload requires a source file");
    request.entry.source = std::filesystem::absolute(request.entry.source);
    std::lock_guard lock(mutex_);
    ++latest_;
    request_ = Pending{latest_, std::move(request)};
    result_.reset();
    changed_.notify_all();
    return latest_;
}
std::optional<HlslBuildResult> HlslReloadCompiler::Poll()
{
    std::optional<HlslBuildResult> result;
    {
        std::lock_guard lock(mutex_);
        result = std::move(result_);
        result_.reset();
    }
    if (!result)
        return {};
    if (!result->code.empty())
        result->stale = !result->InputsCurrent();
    std::lock_guard lock(mutex_);
    return result->generation == latest_ ? std::move(result) : std::nullopt;
}
void HlslReloadCompiler::Run(std::stop_token stop)
{
    while (!stop.stop_requested())
    {
        Pending pending;
        {
            std::unique_lock lock(mutex_);
            if (!changed_.wait(lock, stop, [&] { return request_.has_value(); }))
                return;
            pending = std::move(*request_);
            request_.reset();
        }
        HlslBuildResult result;
        result.generation = pending.generation;
        try
        {
            DxcCompiler compiler;
            // Read the entry once; preprocessing records the exact include contents it consumed.
            pending.request.sourceSnapshot = ReadText(pending.request.entry.source);
            auto preprocessed = compiler.Preprocess(pending.request);
            result.dependencies = std::move(preprocessed.dependencies);
            // Compile the preprocessed snapshot instead of reopening changing include files.
            pending.request.sourceSnapshot = std::move(preprocessed.text);
            result.code = compiler.Compile(pending.request);
        }
        catch (const std::exception& failure)
        {
            result.diagnostics = failure.what();
        }
        std::lock_guard lock(mutex_);
        if (!stop.stop_requested() && pending.generation == latest_)
            result_ = std::move(result);
    }
}
} // namespace renderlab::shader
