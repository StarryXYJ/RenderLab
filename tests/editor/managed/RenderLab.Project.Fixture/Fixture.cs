using AutoSettingUI.Core.Attributes;
using AutoSettingUI.Avalonia.Attributes;
using RenderLab.Project;

namespace RenderLab.Project.Fixture;

[SettingUI]
public sealed class FixtureSettings
{
    [ProjectSetting("fixture.count", Minimum = 1, Maximum = 10)]
    [NumericUpDown(Minimum = 1, Maximum = 10)]
    public int Count { get; set; } = 3;
}

public sealed class FixtureDefinition : IProjectSettingsDefinition
{
    public IProjectSettingsSchema CreateSchema() => new SettingsSchema<FixtureSettings>(1);
}

public sealed class NodeFixtureDefinition : IProjectSettingsDefinition, IProjectNodeSettingsDefinition
{
    public IProjectSettingsSchema CreateSchema() => new SettingsSchema<FixtureSettings>(1);
    public IEnumerable<NodeSettingsRegistration> CreateNodeSettings() =>
    [
        new("test.pipeline", "near", "Near", new SettingsSchema<FixtureSettings>(1)),
        new("test.pipeline", "far", "Far", new SettingsSchema<FixtureSettings>(1))
    ];
}

public sealed class MigratingDefinition : IProjectSettingsDefinition, IProjectSettingsMigration, IProjectNodeSettingsDefinition
{
    public IProjectSettingsSchema CreateSchema() => new SettingsSchema<FixtureSettings>(2);
    public IEnumerable<NodeSettingsRegistration> CreateNodeSettings() =>
        [new("test.pipeline", "near", "Near", new SettingsSchema<FixtureSettings>(2))];
    public string? Migrate(string json) => json switch
    {
        "{\"version\":1,\"values\":{\"node.13.test.pipeline.4.near.v1.fixture.count\":7}}" =>
            "{\"version\":2,\"values\":{\"node.13.test.pipeline.4.near.v2.fixture.count\":7}}",
        "bad" => "{\"version\":2,\"values\":{\"fixture.count\":99}}",
        _ => null
    };
}
