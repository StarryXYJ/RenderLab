#pragma once

#include "renderer/project_module.h"

#include <cstdint>
#include <stdexcept>

namespace renderlab::renderer
{
/** Validates enabled runtime features; this does not create scene resources. */
inline void ValidateProjectRequirements(uint32_t requirements, bool acceleration, bool rayQuery,
                                        bool rayTracingPipeline)
{
    constexpr uint32_t known =
        RENDERLAB_PROJECT_REQUIRE_ACCELERATION_STRUCTURE | RENDERLAB_PROJECT_REQUIRE_RAY_QUERY |
        RENDERLAB_PROJECT_REQUIRE_RAY_TRACING_PIPELINE |
        RENDERLAB_PROJECT_REQUIRE_SCENE_ACCELERATION | RENDERLAB_PROJECT_REQUIRE_SCENE_SURFACES |
        RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS | RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS |
        RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS | RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS;
    if (requirements & ~known)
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
          RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS)) &&
        !rayQuery)
        throw std::invalid_argument("Project pipeline requires Ray Query");
    if ((requirements &
         (RENDERLAB_PROJECT_REQUIRE_RAY_TRACING_PIPELINE |
          RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS | RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS)) &&
        !rayTracingPipeline)
        throw std::invalid_argument("Project pipeline requires ray tracing pipeline support");
}
} // namespace renderlab::renderer
