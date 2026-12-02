#pragma once

#include "renderer/pipeline.hpp"
#include "renderer/project_module.h"

#include <cstdint>
#include <stdexcept>

namespace renderlab::renderer
{
inline constexpr uint32_t ProjectKnownRequirements =
    RENDERLAB_PROJECT_REQUIRE_ACCELERATION_STRUCTURE | RENDERLAB_PROJECT_REQUIRE_RAY_QUERY |
    RENDERLAB_PROJECT_REQUIRE_RAY_TRACING_PIPELINE | RENDERLAB_PROJECT_REQUIRE_SCENE_ACCELERATION |
    RENDERLAB_PROJECT_REQUIRE_SCENE_SURFACES | RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS |
    RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS | RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS |
    RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS | RENDERLAB_PROJECT_PROVIDE_LOCAL_LIGHTING |
    RENDERLAB_PROJECT_REQUIRE_GBUFFER_INPUTS | RENDERLAB_PROJECT_CONTINUOUS;

/** Resolved preparation shared by built-in and project pipeline selection.
 * It describes work to prepare; it does not add Features or Graph passes.
 */
struct PipelinePreparation
{
    bool path = false, rayShadows = false, deferredLighting = false, gbuffer = false;
    bool sceneAcceleration = false, sceneSurfaces = false, reflections = false;
    bool projectLocalLighting = false;
};

inline PipelinePreparation ResolvePipelinePreparation(PipelineType base, uint32_t requirements)
{
    PipelinePreparation result;
    result.projectLocalLighting =
        (requirements & RENDERLAB_PROJECT_PROVIDE_LOCAL_LIGHTING) != 0;
    result.path = base == PipelineType::PathTracing ||
                  (requirements & RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS) != 0;
    result.rayShadows = base == PipelineType::RayTracing || result.path ||
                        (requirements & RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS) != 0;
    result.deferredLighting = base == PipelineType::Deferred || base == PipelineType::RayTracing ||
                              (requirements & RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS) != 0;
    result.gbuffer = result.deferredLighting ||
                     (requirements & RENDERLAB_PROJECT_REQUIRE_GBUFFER_INPUTS) != 0;
    result.sceneSurfaces = (requirements & RENDERLAB_PROJECT_REQUIRE_SCENE_SURFACES) != 0;
    result.sceneAcceleration =
        result.sceneSurfaces || (requirements & RENDERLAB_PROJECT_REQUIRE_SCENE_ACCELERATION) != 0;
    result.reflections = base == PipelineType::RayTracing ||
                         (requirements & RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS) != 0;
    return result;
}

/** Validate stage-preparation dependencies before publishing a project pipeline. */
inline void ValidateProjectPreparation(uint32_t base, uint32_t requirements)
{
    if (requirements & ~ProjectKnownRequirements)
        throw std::invalid_argument("Unknown project pipeline requirement");
    if ((requirements & RENDERLAB_PROJECT_REQUIRE_GBUFFER_INPUTS) &&
        base != RENDERLAB_PROJECT_EMPTY)
        throw std::invalid_argument("GBuffer-only inputs require the empty base");
    if ((requirements & RENDERLAB_PROJECT_PROVIDE_LOCAL_LIGHTING) &&
        (base != RENDERLAB_PROJECT_EMPTY ||
         !(requirements & RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS)))
        throw std::invalid_argument(
            "Project local lighting requires deferred inputs on the empty base");
    if ((requirements & RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS) &&
        base != RENDERLAB_PROJECT_EMPTY && base != RENDERLAB_PROJECT_DEFERRED &&
        base != RENDERLAB_PROJECT_RAYTRACING)
        throw std::invalid_argument("Deferred inputs are incompatible with this base");
    if ((requirements & (RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS |
                         RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS)) &&
        base != RENDERLAB_PROJECT_EMPTY)
        throw std::invalid_argument("Ray stage inputs require the empty base");
    if ((requirements & RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS) &&
        !(requirements & RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS))
        throw std::invalid_argument("Ray shadow inputs require deferred inputs");
    if ((requirements & RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS) &&
        !(requirements & RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS))
        throw std::invalid_argument("Reflection inputs require deferred inputs");
    if ((requirements & RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS) &&
        (base != RENDERLAB_PROJECT_EMPTY ||
         (requirements &
          (RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS | RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS |
           RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS | RENDERLAB_PROJECT_REQUIRE_GBUFFER_INPUTS))))
        throw std::invalid_argument("Path inputs require a compatible empty base");
}

/** Validates enabled runtime features; this does not create scene resources. */
inline void ValidateProjectRequirements(uint32_t requirements, bool acceleration, bool rayQuery,
                                        bool rayTracingPipeline)
{
    if (requirements & ~ProjectKnownRequirements)
        throw std::invalid_argument("Unknown project pipeline requirement");
    if ((requirements &
         (RENDERLAB_PROJECT_REQUIRE_ACCELERATION_STRUCTURE |
          RENDERLAB_PROJECT_REQUIRE_SCENE_ACCELERATION | RENDERLAB_PROJECT_REQUIRE_SCENE_SURFACES |
          RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS |
          RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS | RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS)) &&
        !acceleration)
        throw std::invalid_argument("Project pipeline requires acceleration structures");
    if ((requirements &
         (RENDERLAB_PROJECT_REQUIRE_RAY_QUERY | RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS |
          RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS | RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS)) &&
        !rayQuery)
        throw std::invalid_argument("Project pipeline requires Ray Query");
    if ((requirements &
         (RENDERLAB_PROJECT_REQUIRE_RAY_TRACING_PIPELINE |
          RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS | RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS)) &&
        !rayTracingPipeline)
        throw std::invalid_argument("Project pipeline requires ray tracing pipeline support");
}
} // namespace renderlab::renderer
