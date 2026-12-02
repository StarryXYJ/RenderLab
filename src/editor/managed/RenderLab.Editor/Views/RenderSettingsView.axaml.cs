using Avalonia.Controls;
using Avalonia.VisualTree;
using AutoSettingUI.Avalonia.Controls;
namespace RenderLab.Editor.Views;

public partial class RenderSettingsView : UserControl
{
    public RenderSettingsView() => InitializeComponent();

    internal void ReleaseProjectSettings()
    {
        // Clear generated controls before disposing the project scope.
        ProjectSettingsPanel.Targets = Array.Empty<object>();
        foreach (var panel in this.GetVisualDescendants().OfType<AvaloniaAutoSettingPanel>())
        { panel.Targets = Array.Empty<object>(); }
        DataContext = null;
    }
}
