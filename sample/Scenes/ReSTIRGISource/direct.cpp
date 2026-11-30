#include "math/math.hpp"
#include "renderer/deferred.hpp"
#include "renderer/project_pipeline_context.hpp"
#include "renderer/project_ray_scene.hpp"
#include "renderer/project_settings.hpp"
#include "rendergraph/graph.hpp"
#include "rhi/runtime.hpp"
#include "shader/dxc_compiler.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace renderlab::restir
{
namespace
{
struct alignas(16) Parameters
{
    std::array<float, 16> inverseViewProjection{};
    std::array<float, 4> camera{};
    std::array<uint32_t, 4> options{};
    std::array<std::array<float, 4>, 16> points{};
    std::array<std::array<float, 4>, 8> rectangles{};
    std::array<float, 8> padding{};
};
static_assert(sizeof(Parameters) == 512);

Parameters MakeParameters(renderer::ProjectPipelineContext& context)
{
    const auto& scene = context.Scene();
    if (scene.pointLights.size() > 8 || scene.areaLights.size() > 2)
        throw std::invalid_argument(
            "ReSTIR DI supports up to eight point and two rectangle lights");
    Parameters parameters;
    parameters.inverseViewProjection = math::Inverse(scene.viewProjection).values;
    parameters.camera = {scene.cameraPosition.x, scene.cameraPosition.y, scene.cameraPosition.z, 0};
    const auto sequence = context.State<uint32_t>("restirgi.di.sequence",
                                                  [] { return std::make_shared<uint32_t>(); });
    const auto& settings = context.Frame().projectSettings;
    const int32_t seed = settings ? settings->GetInt("restirgi.di-seed", -1) : -1;
    if (seed < -1)
        throw std::invalid_argument(
            "ReSTIR DI seed must be nonnegative or -1 for the frame stream");
    const bool reference = settings && settings->GetBool("restirgi.di-reference", false);
    parameters.options = {static_cast<uint32_t>(scene.pointLights.size()),
                          static_cast<uint32_t>(scene.areaLights.size()),
                          seed < 0 ? (*sequence)++ : static_cast<uint32_t>(seed),
                          reference ? 1u : 0u};
    for (size_t i = 0; i < scene.pointLights.size(); ++i)
    {
        const auto& light = scene.pointLights[i];
        parameters.points[i * 2] = {light.position.x, light.position.y, light.position.z,
                                    light.range};
        parameters.points[i * 2 + 1] = {light.color.x, light.color.y, light.color.z,
                                        light.intensity};
    }
    for (size_t i = 0; i < scene.areaLights.size(); ++i)
    {
        const auto& light = scene.areaLights[i];
        parameters.rectangles[i * 4] = {light.center.x, light.center.y, light.center.z, light.area};
        parameters.rectangles[i * 4 + 1] = {light.edgeU.x, light.edgeU.y, light.edgeU.z,
                                            light.radiance.x};
        parameters.rectangles[i * 4 + 2] = {light.edgeV.x, light.edgeV.y, light.edgeV.z,
                                            light.radiance.y};
        parameters.rectangles[i * 4 + 3] = {light.normal.x, light.normal.y, light.normal.z,
                                            light.radiance.z};
    }
    return parameters;
}

std::shared_ptr<rhi::Pipeline> CreateDirectProgram(renderer::ProjectPipelineContext& context)
{
    auto& runtime = context.Runtime();
    shader::DxcCompiler compiler;
    shader::ProgramRequest request;
    request.entry = {rhi::ShaderStage::Compute,
                     context.Project().root / "ReSTIRGISource/direct.hlsl", "CSMain"};
    request.target = context.ShaderTarget();
    request.targetProfile = "cs_6_5";
    request.includeDirectories.push_back(context.Project().engine / "RenderLab");
    if (request.target == shader::Target::Spirv)
        request.defines["SPIRV"] = "1";
    rhi::PipelineDesc desc;
    desc.compute =
        runtime.CreateShader(rhi::ShaderStage::Compute, compiler.Compile(request), "CSMain");
    desc.layout = runtime.CreateLayout({{0, rhi::BindingKind::AccelerationStructure},
                                        {1, rhi::BindingKind::SampledTexture},
                                        {2, rhi::BindingKind::SampledTexture},
                                        {3, rhi::BindingKind::SampledTexture},
                                        {4, rhi::BindingKind::ConstantBuffer},
                                        {5, rhi::BindingKind::StorageTexture}});
    return runtime.CreatePipeline(std::move(desc));
}
} // namespace

int32_t BuildDirect(void*, void* opaqueContext, char* error, uint32_t capacity)
{
    try
    {
        auto& context = *static_cast<renderer::ProjectPipelineContext*>(opaqueContext);
        auto& graph = context.Graph();
        const renderer::ProjectRayScene scene(context.Frame());
        renderer::GBufferFeature().Build(graph, context.Frame());
        const auto camera = graph.GetTextureDesc(graph.GetTexture("CameraColor"));
        const auto parameters = MakeParameters(context);
        auto constants = context.Runtime().CreateBuffer(
            {sizeof(parameters), rhi::Memory::Upload, "ReSTIRDI.Parameters"});
        std::memcpy(constants->Map().data(), &parameters, sizeof(parameters));
        const auto parameterBuffer =
            graph.ImportBuffer("ReSTIRDI.Parameters", constants, {rhi::State::HostWrite, true});
        const auto program = context.State<rhi::Pipeline>("restirgi.di.compute", [&]
                                                          { return CreateDirectProgram(context); });
        graph.CreateTexture("ReSTIRDI.Output",
                            {camera.width, camera.height, rhi::Format::Rgba32Float, true, false});
        auto pass = graph.AddComputePass("ReSTIRDI.Initial");
        const auto accelerationStorage =
            pass.ReadBuffer(scene.Storage(), rendergraph::Use::AccelerationStructureRead);
        const auto depth = pass.ReadTexture("CameraDepth");
        const auto normal = pass.ReadTexture("GBuffer.NormalRoughness");
        const auto albedo = pass.ReadTexture("GBuffer.AlbedoMetallic");
        const auto uniform = pass.ReadBuffer(parameterBuffer, rendergraph::Use::Uniform);
        const auto output = pass.WriteTexture("ReSTIRDI.Output");
        const auto acceleration = scene.Acceleration();
        pass.Execute(
            [=](rendergraph::ComputeContext& command)
            {
                command.Bind(program);
                command.BindAccelerationStructure(0, acceleration, accelerationStorage);
                command.BindTexture(1, depth);
                command.BindTexture(2, normal);
                command.BindTexture(3, albedo);
                command.BindBuffer(4, uniform, 0, sizeof(Parameters));
                command.BindTexture(5, output);
                command.Dispatch((camera.width + 7) / 8, (camera.height + 7) / 8);
            });
        context.SetOutput("ReSTIRDI.Output");
        return 0;
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
        return 1;
    }
}
} // namespace renderlab::restir
