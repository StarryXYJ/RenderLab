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

/// Canonical key for a field belonging to one pipeline node instance.
inline std::string NodeSettingId(std::string_view pipeline, std::string_view instance,
                                 uint32_t schemaVersion, std::string_view field)
{
    const auto valid = [](std::string_view value)
    {
        if (value.empty() || value.size() > 128)
            return false;
        for (const char c : value)
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' ||
                  c == '_'))
                return false;
        return true;
    };
    if (!valid(pipeline) || !valid(instance) || !valid(field) || schemaVersion == 0 ||
        schemaVersion > static_cast<uint32_t>(INT32_MAX))
        throw std::invalid_argument("Invalid node setting ID");
    auto id = "node." + std::to_string(pipeline.size()) + "." + std::string(pipeline) + "." +
              std::to_string(instance.size()) + "." + std::string(instance) + ".v" +
              std::to_string(schemaVersion) + "." + std::string(field);
    if (id.size() > 128)
        throw std::invalid_argument("Node setting ID exceeds budget");
    return id;
}

/** Borrowed view of one node instance in a frame snapshot. */
class NodeSettingsView final
{
public:
    NodeSettingsView(const ProjectSettings& settings, std::string pipeline, std::string instance,
                     uint32_t schemaVersion)
        : settings_(settings), pipeline_(std::move(pipeline)), instance_(std::move(instance)),
          schemaVersion_(schemaVersion)
    {
        const auto expected = NodeSettingId(pipeline_, instance_, schemaVersion_, "x");
        const auto versionPrefix = expected.substr(0, expected.size() - 1);
        const auto base = "node." + std::to_string(pipeline_.size()) + "." + pipeline_ + "." +
                          std::to_string(instance_.size()) + "." + instance_ + ".";
        for (auto it = settings_.values.lower_bound(base);
             it != settings_.values.end() && it->first.starts_with(base); ++it)
            if (!it->first.starts_with(versionPrefix))
                throw std::invalid_argument("Node settings schema version mismatch");
    }
    bool GetBool(std::string_view field, bool fallback) const
    {
        return settings_.GetBool(NodeSettingId(pipeline_, instance_, schemaVersion_, field),
                                 fallback);
    }
    int32_t GetInt(std::string_view field, int32_t fallback) const
    {
        return settings_.GetInt(NodeSettingId(pipeline_, instance_, schemaVersion_, field),
                                fallback);
    }
    double GetNumber(std::string_view field, double fallback) const
    {
        return settings_.GetNumber(NodeSettingId(pipeline_, instance_, schemaVersion_, field),
                                   fallback);
    }
    std::string GetString(std::string_view field, std::string_view fallback) const
    {
        return settings_.GetString(NodeSettingId(pipeline_, instance_, schemaVersion_, field),
                                   fallback);
    }

private:
    const ProjectSettings& settings_;
    std::string pipeline_;
    std::string instance_;
    uint32_t schemaVersion_;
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
