using Avalonia;
using Avalonia.Controls;
using Avalonia.Headless.NUnit;
using Avalonia.Markup.Xaml.Styling;
using Avalonia.Themes.Fluent;
using Avalonia.Threading;
using Avalonia.VisualTree;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using AutoSettingUI.Avalonia.Attributes;
using AutoSettingUI.Avalonia.Controls;
using AutoSettingUI.Core.Attributes;
using NUnit.Framework;
using RenderLab.Editor.Controls;
using RenderLab.Editor.Services;
using RenderLab.Project;

namespace RenderLab.Editor.Tests;

[SettingUI]
public sealed class AutoSettingProbe
{
    [Title("Name")]
    [ProjectSetting("name")]
    public string Name { get; set; } = "Before";

    [Title("Samples"), NumericUpDown(Minimum = 1, Maximum = 128)]
    [ProjectSetting("samples")]
    public int Samples { get; set; } = 16;

    [Title("Enabled"), CheckBox]
    [ProjectSetting("enabled")]
    public bool Enabled { get; set; } = true;
    public string NotRegistered { get; set; } = "Hidden";
}

public class AutoSettingUiTests
{
    [AvaloniaTest]
    public void WorkbenchPanelRemovesFramesAfterTargetsChange()
    {
        var styles = Application.Current!.Styles;
        var fluent = new FluentTheme { DensityStyle = DensityStyle.Compact };
        var panelStyle = new StyleInclude(new Uri("avares://AutoSettingUI.Avalonia/"))
        {
            Source = new Uri("avares://AutoSettingUI.Avalonia/Themes/Generic.axaml")
        };
        styles.Add(fluent);
        styles.Add(panelStyle);
        var provider = new ProjectSettingsDescriptorProvider(typeof(AutoSettingProbe));
        var panel = new WorkbenchSettingPanel { DescriptorProvider = provider, PropertyAccessor = provider,
            Targets = new[] { new AutoSettingProbe() }, ShowNavigation = false };
        var window = new Window { Width = 400, Height = 400, Content = panel };
        try
        {
            window.Show();
            foreach (var target in new[] { new AutoSettingProbe(), new AutoSettingProbe() })
            {
                panel.Targets = new[] { target };
                Dispatcher.UIThread.RunJobs();
                var form = panel.GetVisualDescendants().OfType<ScrollViewer>()
                    .Single(s => s.Name == "PART_FormScrollViewer");
                var frame = ((StackPanel)form.Content!).Children.OfType<Border>().Single();
                Assert.That(frame.BorderThickness, Is.EqualTo(new Thickness(0)));
                Assert.That(frame.Padding, Is.EqualTo(new Thickness(0)));
                var input = panel.GetVisualDescendants().OfType<TextBox>().First();
                input.Text = "Edited";
                Dispatcher.UIThread.RunJobs();
                Assert.That(target.Name, Is.EqualTo("Edited"));
            }
        }
        finally
        {
            window.Close();
            styles.Remove(panelStyle);
            styles.Remove(fluent);
        }
    }

    [AvaloniaTest]
    public void DescriptorDoesNotRetainProjectAssembly()
    {
        var context = CreateAndReleaseDescriptor();
        for (var i = 0; i < 10 && context.IsAlive; ++i)
        {
            GC.Collect();
            GC.WaitForPendingFinalizers();
            GC.Collect();
        }
        Assert.That(context.IsAlive, Is.False);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference CreateAndReleaseDescriptor()
    {
        using var project = ProjectSettingsAssembly.Load(
            Path.Combine(AppContext.BaseDirectory, "RenderLab.Project.Fixture.dll"),
            "RenderLab.Project.Fixture.FixtureDefinition");
        var type = project.Schema!.SettingsType;
        var context = AssemblyLoadContext.GetLoadContext(type.Assembly)!;
        _ = new ProjectSettingsDescriptorProvider(type);
        return new WeakReference(context);
    }

    [AvaloniaTest]
    public async Task ClosingBoundPanelReleasesProjectAssembly()
    {
        var styles = Application.Current!.Styles;
        var fluent = new FluentTheme { DensityStyle = DensityStyle.Compact };
        var panelStyle = new StyleInclude(new Uri("avares://AutoSettingUI.Avalonia/"))
        {
            Source = new Uri("avares://AutoSettingUI.Avalonia/Themes/Generic.axaml")
        };
        styles.Add(fluent);
        styles.Add(panelStyle);
        try
        {
            var context = ShowAndReleaseProjectPanel();
            for (var i = 0; i < 40 && context.IsAlive; ++i)
            {
                await Task.Delay(50);
                GC.Collect();
                GC.WaitForPendingFinalizers();
                GC.Collect();
            }
            Assert.That(context.IsAlive, Is.False, "A closed settings panel must not retain the project assembly.");
        }
        finally
        {
            styles.Remove(panelStyle);
            styles.Remove(fluent);
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference ShowAndReleaseProjectPanel()
    {
        using var project = ProjectSettingsAssembly.Load(
            Path.Combine(AppContext.BaseDirectory, "RenderLab.Project.Fixture.dll"),
            "RenderLab.Project.Fixture.FixtureDefinition");
        var schema = project.Schema!;
        var context = AssemblyLoadContext.GetLoadContext(schema.SettingsType.Assembly)!;
        var provider = new ProjectSettingsDescriptorProvider(schema.SettingsType);
        var panel = new AvaloniaAutoSettingPanel
        {
            PropertyAccessor = provider, DescriptorProvider = provider,
            Targets = new[] { schema.CreateDefaults() }, ShowNavigation = false
        };
        var window = new Window { Width = 400, Height = 400, Content = panel };
        window.Show();
        Dispatcher.UIThread.RunJobs();
        Assert.That(panel.GetVisualDescendants().OfType<TextBlock>().Any(c => c.Text == "Count"), Is.True);
        var number = panel.GetVisualDescendants().OfType<AccessibleNumericUpDown>().Single();
        number.Value = 7;
        Dispatcher.UIThread.RunJobs();
        Assert.That(schema.Serialize(panel.Targets!.Cast<object>().Single()), Does.Contain("\"fixture.count\": 7"));
        window.Close();
        window.Content = null;
        panel.Targets = Array.Empty<object>();
        panel.DescriptorProvider = null;
        panel.PropertyAccessor = null;
        Dispatcher.UIThread.RunJobs();
        return new WeakReference(context);
    }

    [AvaloniaTest]
    public void PublishedPanelCreatesControlsAndWritesBackToDto()
    {
        var styles = Application.Current!.Styles;
        var fluent = new FluentTheme { DensityStyle = DensityStyle.Compact };
        var panelStyle = new StyleInclude(new Uri("avares://AutoSettingUI.Avalonia/"))
        {
            Source = new Uri("avares://AutoSettingUI.Avalonia/Themes/Generic.axaml")
        };
        styles.Add(fluent);
        styles.Add(panelStyle);
        var dto = new AutoSettingProbe();
        var provider = new ProjectSettingsDescriptorProvider(typeof(AutoSettingProbe));
        var panel = new AvaloniaAutoSettingPanel
        {
            PropertyAccessor = provider, DescriptorProvider = provider,
            Targets = new object[] { dto }, ShowNavigation = false
        };
        var window = new Window { Width = 400, Height = 400, Content = panel };
        try
        {
            window.Show();
            Dispatcher.UIThread.RunJobs();
            var controls = panel.GetVisualDescendants().ToArray();
            controls.OfType<TextBox>().Single(c => c.Text == "Before").Text = "After";
            var number = controls.OfType<AccessibleNumericUpDown>().Single();
            Assert.That(number.Minimum, Is.EqualTo(1m));
            Assert.That(number.Maximum, Is.EqualTo(128m));
            number.Value = 32;
            controls.OfType<CheckBox>().Single().IsChecked = false;
            Assert.That(controls.OfType<TextBox>().Any(c => c.Text == "Hidden"), Is.False);
            Dispatcher.UIThread.RunJobs();
            Assert.Multiple(() =>
            {
                Assert.That(dto.Name, Is.EqualTo("After"));
                Assert.That(dto.Samples, Is.EqualTo(32));
                Assert.That(dto.Enabled, Is.False);
            });
        }
        finally
        {
            window.Close();
            styles.Remove(panelStyle);
            styles.Remove(fluent);
        }
    }
}
