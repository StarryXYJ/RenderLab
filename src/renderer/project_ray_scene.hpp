#pragma once

#include "renderer/frame.hpp"

#include <span>
#include <stdexcept>

namespace renderlab::renderer
{
/** Borrowed inputs for the current graph; resource names require explicit Graph reads. */
class ProjectRayScene final
{
public:
    explicit ProjectRayScene(const RenderFrame& frame) : inputs_(frame.rayTracing) {}

    bool HasAcceleration() const
    {
        return inputs_.scene && !inputs_.storage.empty();
    }

    const std::shared_ptr<rhi::AccelerationStructure>& Acceleration() const
    {
        RequireAcceleration();
        return inputs_.scene;
    }

    const std::string& Storage() const
    {
        RequireAcceleration();
        return inputs_.storage;
    }

    /// Changes when the prepared TLAS is replaced, including transform and mask changes.
    uint64_t AccelerationRevision() const
    {
        RequireAcceleration();
        return inputs_.accelerationRevision;
    }

    /// Present only when the selected host pipeline prepared ray surface data.
    bool HasSurfaces() const
    {
        return inputs_.surfaces.size() == 5 && !inputs_.reflectionTextures.empty() &&
               inputs_.sampler != nullptr;
    }

    std::span<const BufferBinding> SurfaceBuffers() const
    {
        RequireSurfaces();
        return inputs_.surfaces;
    }

    const TextureBinding& SurfaceAtlas() const
    {
        RequireSurfaces();
        return inputs_.reflectionTextures.front();
    }

    const std::shared_ptr<rhi::Sampler>& SurfaceSampler() const
    {
        RequireSurfaces();
        return inputs_.sampler;
    }

    /// Revisions are local to this renderer session and valid when surfaces are available.
    uint64_t SurfaceRevision() const
    {
        RequireSurfaces();
        return inputs_.surfaceRevision;
    }

    uint64_t AtlasRevision() const
    {
        RequireSurfaces();
        return inputs_.atlasRevision;
    }

private:
    void RequireAcceleration() const
    {
        if (!HasAcceleration())
            throw std::logic_error("Project ray scene acceleration is unavailable");
    }
    void RequireSurfaces() const
    {
        if (!HasSurfaces())
            throw std::logic_error("Project ray scene surfaces are unavailable");
    }
    const RenderFrame::RayTracingInputs& inputs_;
};
} // namespace renderlab::renderer
