#pragma once

#include "renderer/project_pipeline_context.hpp"
#include "rhi/runtime.hpp"
#include "shader/dxc_compiler.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace renderlab::renderer
{
/** Compile a project Compute entry synchronously on the runtime owner thread.
 * The caller owns the layout contract and may cache the result with context.State.
 * This helper does not watch files or publish hot-reload generations.
 */
inline std::shared_ptr<rhi::Pipeline>
CreateProjectComputePipeline(ProjectPipelineContext& context, const std::filesystem::path& source,
                             const std::string& entry, std::vector<rhi::BindingDesc> bindings,
                             const std::string& profile = "cs_6_5")
{
    shader::DxcCompiler compiler;
    shader::ProgramRequest request;
    request.entry = {rhi::ShaderStage::Compute, source, entry};
    request.target = context.ShaderTarget();
    request.targetProfile = profile;
    request.includeDirectories.push_back(context.Project().engine / "RenderLab");
    if (request.target == shader::Target::Spirv)
        request.defines["SPIRV"] = "1";
    auto& runtime = context.Runtime();
    rhi::PipelineDesc desc;
    desc.compute = runtime.CreateShader(rhi::ShaderStage::Compute, compiler.Compile(request), entry);
    desc.layout = runtime.CreateLayout(std::move(bindings));
    return runtime.CreatePipeline(std::move(desc));
}
} // namespace renderlab::renderer
