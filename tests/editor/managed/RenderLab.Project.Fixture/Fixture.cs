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
