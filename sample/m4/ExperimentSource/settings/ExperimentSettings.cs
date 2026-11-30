using AutoSettingUI.Avalonia.Attributes;
using AutoSettingUI.Core.Attributes;
using RenderLab.Project;

namespace Experiment;

[SettingUI]
public sealed class Settings
{
    [Title("Blue")]
    [NumericUpDown(Minimum = 0, Maximum = 4, Increment = 0.1)]
    [ProjectSetting("example.blue", Minimum = 0, Maximum = 4)]
    public double Blue { get; set; } = 0.75;
}

[SettingUI]
public sealed class ScaleSettings
{
    [Title("Scale")]
    [NumericUpDown(Minimum = 0, Maximum = 2, Increment = 0.1)]
    [ProjectSetting("scale", Minimum = 0, Maximum = 2)]
    public double Scale { get; set; } = 1.0;
}

public sealed class SettingsDefinition : IProjectSettingsDefinition, IProjectNodeSettingsDefinition
{
    public IProjectSettingsSchema CreateSchema() => new SettingsSchema<Settings>(1);
    public IEnumerable<NodeSettingsRegistration> CreateNodeSettings() =>
    [
        new("example.empty", "near", "Near scale", new SettingsSchema<ScaleSettings>(1)),
        new("example.empty", "far", "Far scale", new SettingsSchema<ScaleSettings>(1))
    ];
}
