#pragma once

#include "renderer/feature.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace renderlab::renderer
{
inline constexpr uint32_t MaxReflectionSamples = 1u << 24;
inline constexpr uint32_t PathSamplesPerFrame = 8;
/// Raw engine-program ABI: row-major matrix followed by two float4 values in a 256-byte slice.
struct RayQueryParameters
{
    std::array<float, 16> inverseViewProjection{};
    std::array<float, 4> directionToLight{}, shadowOptions{};
    std::array<float, 40> reserved{};
    std::array<float, 128> pointLights{};
};
static_assert(sizeof(RayQueryParameters) == 768 &&
              offsetof(RayQueryParameters, directionToLight) == 64 &&
              offsetof(RayQueryParameters, shadowOptions) == 80 &&
              offsetof(RayQueryParameters, pointLights) == 256);
struct ReflectionParameters
{
    std::array<float, 16> inverseViewProjection{};
    std::array<float, 4> cameraPosition{}, directionToLight{}, lightColor{}, environment{};
    // Sample index, history sample count, directional shadow enabled, sample count limit.
    std::array<float, 4> options{};
    std::array<float, 28> reserved{};
    // Point-light header and eight pairs of position/range and color/intensity float4s.
    std::array<float, 128> pointLights{};
};
static_assert(sizeof(ReflectionParameters) == 768 &&
              offsetof(ReflectionParameters, options) == 128 &&
              offsetof(ReflectionParameters, pointLights) == 256);
struct ReflectionTemporalParameters
{
    std::array<float, 16> inverseViewProjection{}, previousViewProjection{};
    std::array<float, 4> cameraPosition{}, previousCameraPosition{};
    // Reflection: valid, stationary spp, diagnostics, maximum pixel history length.
    // Path: valid, stationary spp, first sample index, path seed.
    // Reflection temporal moments consume per-frame (not progressive mean) signals.
    std::array<float, 4> options{};
    std::array<float, 20> reserved{};
};
static_assert(sizeof(ReflectionTemporalParameters) == 256 &&
              offsetof(ReflectionTemporalParameters, options) == 160);
/** @brief Opaque scene visibility toward the main directional light, separate from lighting. */
class RayQueryShadowFeature final : public RenderFeature
{
public:
    RayQueryShadowFeature() : RenderFeature("RayTracing.Shadows", {"Deferred.GBuffer"}) {}
    void Build(rendergraph::Graph&, const RenderFrame&) override;
};
/** @brief One specular bounce, stationary accumulation and explicit IBL replacement. */
class RayReflectionFeature final : public RenderFeature
{
public:
    RayReflectionFeature() : RenderFeature("RayTracing.Reflections", {"Deferred.Lighting"}) {}
    void Build(rendergraph::Graph&, const RenderFrame&) override;
};
/** @brief Trace primary paths and publish raw radiance and guides to the graph. */
class PathTraceFeature final : public RenderFeature
{
public:
    PathTraceFeature() : RenderFeature("PathTracing.Trace") {}
    void Build(rendergraph::Graph&, const RenderFrame&) override;
};
/** @brief Accumulate path radiance and statistics into prepared history resources. */
class PathAccumulateFeature final : public RenderFeature
{
public:
    PathAccumulateFeature() : RenderFeature("PathTracing.Accumulate", {"PathTracing.Trace"}) {}
    void Build(rendergraph::Graph&, const RenderFrame&) override;
};
/** @brief Resolve accumulated radiance through the configured display reconstruction. */
class PathDisplayFeature final : public RenderFeature
{
public:
    PathDisplayFeature() : RenderFeature("PathTracing.Display", {"PathTracing.Accumulate"}) {}
    void Build(rendergraph::Graph&, const RenderFrame&) override;
};
/** @brief Compatibility feature assembling the three path tracing stages. */
class PathTracingFeature final : public RenderFeature
{
public:
    PathTracingFeature() : RenderFeature("PathTracing") {}
    void Build(rendergraph::Graph&, const RenderFrame&) override;
};
} // namespace renderlab::renderer
