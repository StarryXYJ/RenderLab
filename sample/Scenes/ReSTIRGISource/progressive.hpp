#pragma once

#include "renderer/frame.hpp"
#include "renderer/project_compute.hpp"
#include "renderer/project_graph_inputs.hpp"
#include "renderer/project_history.hpp"
#include "renderer/project_pipeline_context.hpp"
#include "rendergraph/graph.hpp"
#include "rhi/runtime.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>

namespace renderlab::restir
{
inline uint64_t ExtendRevision(uint64_t hash, std::span<const std::byte> data)
{
    for (const auto value : data)
        hash = (hash ^ std::to_integer<uint8_t>(value)) * 1099511628211ull;
    return hash;
}

template <class T> uint64_t ExtendRevision(uint64_t hash, const T& value)
{
    return ExtendRevision(hash, std::as_bytes(std::span{&value, size_t{1}}));
}

inline void AddProgressive(renderer::ProjectPipelineContext& context, const char* instance,
                           const char* sourceName, const char* baseName, const char* outputName,
                           uint64_t revision, bool subtractBase)
{
    auto& graph = context.Graph();
    auto& runtime = context.Runtime();
    const auto desc = graph.GetTextureDesc(graph.GetTexture(sourceName));
    const rhi::TextureDesc historyDesc{desc.width, desc.height, rhi::Format::Rgba32Float, true,
                                       false};
    const auto image =
        context.History().AcquireTexture(instance, "radiance", historyDesc, revision);
    const auto view = context.History().AcquireBuffer(
        instance, "view", {80, rhi::Memory::Device, "", true}, revision);
    struct alignas(16) Constants
    {
        std::array<float, 16> viewProjection;
        std::array<uint32_t, 4> flags;
        std::array<uint32_t, 44> padding{};
    };
    const Constants constants{context.Scene().viewProjection.values,
                              {image.previousValid && view.previousValid ? 1u : 0u,
                               context.Frame().submissionIndex, subtractBase ? 1u : 0u, 0}};
    const auto uniform =
        renderer::UploadProjectBuffer(graph, runtime, std::string(instance) + ".constants",
                                      std::as_bytes(std::span{&constants, 1}));
    auto viewCopy = graph.AddCopyPass(std::string(instance) + ".SaveView");
    viewCopy.ReadBuffer(uniform);
    const auto currentView = viewCopy.WriteBuffer(view.current);
    viewCopy.Execute([=](rendergraph::CopyContext& command)
                     { command.Copy(uniform, currentView, 80); });
    context.History().Publish(currentView);
    const auto program = context.State<rhi::Pipeline>(
        "restirgi.progressive.compute",
        [&]
        {
            return renderer::CreateProjectComputePipeline(
                context, context.Project().root / "ReSTIRGISource/progressive.hlsl", "CSMain",
                {{0, rhi::BindingKind::SampledTexture},
                 {1, rhi::BindingKind::SampledTexture},
                 {2, rhi::BindingKind::SampledTexture},
                 {3, rhi::BindingKind::ConstantBuffer},
                 {4, rhi::BindingKind::ReadOnlyBuffer},
                 {5, rhi::BindingKind::StorageTexture},
                 {6, rhi::BindingKind::StorageTexture}});
        });
    graph.CreateTexture(outputName, historyDesc);
    auto pass = graph.AddComputePass(std::string(instance) + ".Accumulate");
    const auto source = pass.ReadTexture(sourceName);
    const auto base = pass.ReadTexture(baseName);
    const auto previous =
        pass.ReadTexture(image.previousValid ? image.previous : graph.GetTexture(sourceName));
    const auto previousView = pass.ReadBuffer(view.previousValid ? view.previous : currentView);
    const auto params = pass.ReadBuffer(uniform, rendergraph::Use::Uniform);
    const auto output = pass.WriteTexture(outputName);
    const auto current = pass.WriteTexture(image.current);
    pass.Execute(
        [=](rendergraph::ComputeContext& command)
        {
            command.Bind(program);
            command.BindTexture(0, source);
            command.BindTexture(1, base);
            command.BindTexture(2, previous);
            command.BindBuffer(3, params, 0, sizeof(Constants));
            command.BindBuffer(4, previousView, 0, 80, 16);
            command.BindTexture(5, output);
            command.BindTexture(6, current);
            command.Dispatch((desc.width + 7) / 8, (desc.height + 7) / 8);
        });
    context.History().Publish(current);
}
} // namespace renderlab::restir
