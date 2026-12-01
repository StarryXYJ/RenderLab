#include "core/log.hpp"
#include "rendergraph/graph.hpp"
#include "rendergraph/pool.hpp"
#include "rhi/device.hpp"
#include "rhi/runtime.hpp"
#include "shader/dxc_compiler.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>

int main(int argc, char** argv)
{
    try
    {
        if (argc != 4)
            throw std::invalid_argument("Expected backend, shader and log");
        renderlab::Logger logger(argv[3]);
        renderlab::rhi::DeviceOptions options;
        options.backend = std::string(argv[1]) == "dx12" ? renderlab::rhi::Backend::Dx12
                                                         : renderlab::rhi::Backend::Vulkan;
        options.validation = renderlab::rhi::ValidationMode::On;
        auto device = renderlab::rhi::CreateDevice(options, logger);
        {
            auto runtime = device->CreateRuntime();
            renderlab::shader::DxcCompiler compiler;
            renderlab::shader::ProgramRequest request;
            request.entry = {renderlab::rhi::ShaderStage::Compute, argv[2], "CSMain"};
            request.target = options.backend == renderlab::rhi::Backend::Dx12
                                 ? renderlab::shader::Target::Dxil
                                 : renderlab::shader::Target::Spirv;
            request.includeDirectories.push_back(std::filesystem::path(argv[2]).parent_path());
            renderlab::rhi::PipelineDesc desc;
            desc.compute = runtime->CreateShader(renderlab::rhi::ShaderStage::Compute,
                                                 compiler.Compile(request), "CSMain");
            desc.layout = runtime->CreateLayout({{0, renderlab::rhi::BindingKind::StorageBuffer}});
            const auto pipeline = runtime->CreatePipeline(std::move(desc));
            constexpr uint32_t count = 65536;
            constexpr uint64_t bytes = uint64_t(count) * sizeof(float) * 4;
            renderlab::rendergraph::Graph graph;
            auto result = graph.CreateBuffer(
                "Reservoir.Test", {bytes, renderlab::rhi::Memory::Device, "Reservoir.Test", true});
            auto pass = graph.AddComputePass("Reservoir.Test");
            result = pass.WriteBuffer(result);
            pass.Execute(
                [=](renderlab::rendergraph::ComputeContext& command)
                {
                    command.Bind(pipeline);
                    command.BindBuffer(0, result, 0, bytes, 16);
                    command.Dispatch(count / 64, 1);
                });
            auto readback = runtime->CreateBuffer(
                {bytes, renderlab::rhi::Memory::Readback, "Reservoir.Readback"});
            auto destination = graph.ImportBuffer("Reservoir.Readback", readback,
                                                  {renderlab::rhi::State::CopyDest, false});
            auto copy = graph.AddCopyPass("Reservoir.Readback");
            copy.ReadBuffer(result);
            destination = copy.WriteBuffer(destination);
            copy.Execute([=](renderlab::rendergraph::CopyContext& command)
                         { command.Copy(result, destination, bytes); });
            graph.Export(destination, renderlab::rhi::State::HostRead);
            renderlab::rendergraph::Pool pool(*runtime);
            graph.Compile();
            const auto submission = graph.Execute(pool);
            runtime->Wait(submission.completion);
            const auto mapped = readback->Map();
            std::array<double, 3> sums{}, frequencies{};
            constexpr uint32_t statisticalCount = count - 9;
            for (uint32_t i = 0; i < statisticalCount; ++i)
            {
                std::array<float, 4> sample{};
                std::memcpy(sample.data(), mapped.data() + i * sizeof(sample), sizeof(sample));
                const auto chosen = static_cast<uint32_t>(sample[3]);
                if (chosen >= 3)
                    throw std::runtime_error("Invalid selected reservoir candidate");
                ++frequencies[chosen];
                for (size_t c = 0; c < sums.size(); ++c)
                    sums[c] += sample[c];
            }
            constexpr std::array<double, 3> expected{.1, .2, .7};
            for (size_t c = 0; c < sums.size(); ++c)
            {
                sums[c] /= statisticalCount;
                frequencies[c] /= statisticalCount;
                if (std::abs(sums[c] - 1.0 / 3.0) > .012 ||
                    std::abs(frequencies[c] - expected[c]) > .006)
                    throw std::runtime_error("Reservoir estimate or selection frequency mismatch");
            }
            std::array<std::array<float, 4>, 9> edge{};
            std::memcpy(edge.data(), mapped.data() + statisticalCount * sizeof(edge[0]),
                        sizeof(edge));
            if (edge[0] != std::array<float, 4>{50, 25, 1, 0} ||
                std::abs(edge[1][0] - 4.f) > 1e-5f || edge[1][1] != 0 || edge[1][2] != 0 ||
                std::abs(edge[2][0] - 33.f / (68.f * 500.f)) > 1e-6f || edge[2][1] != 68.f ||
                std::abs(edge[2][2] - 33.f) > 1e-5f || edge[2][3] != 2.f ||
                std::abs(edge[3][0] - 1.f / 12.f) > 1e-6f || edge[3][1] != 12.f ||
                edge[3][2] != 1.f || edge[3][3] != 1.f || std::abs(edge[4][0] - .125f) > 1e-6f ||
                edge[4][1] != 12.f || edge[4][2] != 3.f || edge[4][3] != 2.f ||
                std::abs(edge[5][0] - 1.f) > 1e-5f || edge[5][1] != 3.f ||
                edge[6] != std::array<float, 4>{} || edge[8] != std::array<float, 4>{} ||
                std::abs(edge[7][0] - 1.f) > 1e-5f || edge[7][1] != 4.f ||
                std::abs(double(edge[7][2]) / 3e38 - 1.) > 1e-5)
            {
                for (const auto& value : edge)
                    std::cerr << "Edge: " << value[0] << ", " << value[1] << ", " << value[2]
                              << ", " << value[3] << '\n';
                throw std::runtime_error("Reservoir zero, nonfinite or overflow handling mismatch");
            }
            std::cout << "Selection: " << frequencies[0] << ", " << frequencies[1] << ", "
                      << frequencies[2] << "; mean: " << sums[0] << ", " << sums[1] << ", "
                      << sums[2] << '\n';
            runtime->WaitIdle();
        }
        device->Shutdown();
        if (device->GetValidationErrorCount())
            throw std::runtime_error("GPU validation errors");
        return 0;
    }
    catch (const std::exception& failure)
    {
        std::cerr << failure.what() << '\n';
        return 1;
    }
}
