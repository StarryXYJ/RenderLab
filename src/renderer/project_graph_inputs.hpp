#pragma once

#include "rendergraph/graph.hpp"
#include "rhi/runtime.hpp"

#include <cstddef>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

namespace renderlab::renderer
{
/** Common per-frame surface inputs. Each accessor declares a read on the supplied pass. */
class ProjectSurfaceInputs final
{
public:
    static rendergraph::TextureHandle Depth(rendergraph::PassBuilder& pass)
    {
        return pass.ReadTexture("CameraDepth");
    }
    static rendergraph::TextureHandle NormalRoughness(rendergraph::PassBuilder& pass)
    {
        return pass.ReadTexture("GBuffer.NormalRoughness");
    }
    static rendergraph::TextureHandle AlbedoMetallic(rendergraph::PassBuilder& pass)
    {
        return pass.ReadTexture("GBuffer.AlbedoMetallic");
    }
    static rendergraph::TextureHandle EmissionOcclusion(rendergraph::PassBuilder& pass)
    {
        return pass.ReadTexture("GBuffer.EmissionOcclusion");
    }
};

/** Copy nonempty bytes into an upload buffer imported into this frame's graph.
 * Callers must declare each read and retain no graph handle after the frame.
 */
inline rendergraph::BufferHandle UploadProjectBuffer(rendergraph::Graph& graph,
                                                       rhi::Runtime& runtime, std::string name,
                                                       std::span<const std::byte> bytes)
{
    if (bytes.empty())
        throw std::invalid_argument("Project upload cannot be empty");
    auto buffer = runtime.CreateBuffer({bytes.size(), rhi::Memory::Upload, name});
    std::memcpy(buffer->Map().data(), bytes.data(), bytes.size());
    return graph.ImportBuffer(std::move(name), std::move(buffer), {rhi::State::HostWrite, true});
}
} // namespace renderlab::renderer
