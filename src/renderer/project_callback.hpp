#pragma once

#include <cstdint>
#include <cstdio>
#include <exception>
#include <utility>

namespace renderlab::renderer
{
/** Contain exceptions at the project pipeline C callback boundary.
 * The callable returns the callback status; failure messages are truncated to capacity.
 */
template <class Callable>
int32_t InvokeProjectPipeline(char* error, uint32_t capacity, Callable&& callable) noexcept
{
    try
    {
        return std::forward<Callable>(callable)();
    }
    catch (const std::exception& failure)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", failure.what());
    }
    catch (...)
    {
        if (error && capacity)
            std::snprintf(error, capacity, "%s", "Unknown project pipeline error");
    }
    return 1;
}
} // namespace renderlab::renderer
