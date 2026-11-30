#pragma once

#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace renderlab::renderer
{
using ProjectSettingValue = std::variant<bool, int32_t, double, std::string>;
/** @brief Immutable, validated project values borrowed by node build callbacks. */
struct ProjectSettings
{
    uint32_t version = 0;
    std::map<std::string, ProjectSettingValue> values;

    /// Missing IDs use fallback; an existing value of the wrong type is an error.
    bool GetBool(std::string_view id, bool fallback) const
    {
        const auto found = values.find(std::string(id));
        if (found == values.end())
            return fallback;
        if (const auto* value = std::get_if<bool>(&found->second))
            return *value;
        throw std::invalid_argument("Project setting must be boolean: " + std::string(id));
    }
    int32_t GetInt(std::string_view id, int32_t fallback) const
    {
        const auto found = values.find(std::string(id));
        if (found == values.end())
            return fallback;
        if (const auto* value = std::get_if<int32_t>(&found->second))
            return *value;
        throw std::invalid_argument("Project setting must be integer: " + std::string(id));
    }
    double GetNumber(std::string_view id, double fallback) const
    {
        const auto found = values.find(std::string(id));
        if (found == values.end() && std::isfinite(fallback))
            return fallback;
        if (found == values.end())
            throw std::invalid_argument("Project setting fallback must be finite: " +
                                        std::string(id));
        if (const auto* value = std::get_if<int32_t>(&found->second))
            return *value;
        if (const auto* value = std::get_if<double>(&found->second); value && std::isfinite(*value))
            return *value;
        throw std::invalid_argument("Project setting must be a finite number: " + std::string(id));
    }
    std::string GetString(std::string_view id, std::string_view fallback) const
    {
        const auto found = values.find(std::string(id));
        if (found == values.end())
            return std::string(fallback);
        if (const auto* value = std::get_if<std::string>(&found->second))
            return *value;
        throw std::invalid_argument("Project setting must be string: " + std::string(id));
    }
};
/// Parses a UTF-8 schema snapshot; rejects duplicates, unsupported values and over-budget data.
std::shared_ptr<const ProjectSettings> ParseProjectSettings(std::string_view json);

/** Host-provided snapshot source. Loading and validation occur outside the per-frame graph. */
class ProjectSettingsSource
{
public:
    virtual ~ProjectSettingsSource() = default;
    virtual std::shared_ptr<const ProjectSettings> Load() const = 0;
};

/// UTF-8 JSON input, usable by file- and editor-based hosts.
class JsonProjectSettingsSource final : public ProjectSettingsSource
{
public:
    explicit JsonProjectSettingsSource(std::string json) : json_(std::move(json)) {}
    std::shared_ptr<const ProjectSettings> Load() const override;

private:
    std::string json_;
};
} // namespace renderlab::renderer
