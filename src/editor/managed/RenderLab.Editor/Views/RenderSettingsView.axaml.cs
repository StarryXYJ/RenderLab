using Avalonia.Controls;
namespace RenderLab.Editor.Views;

public partial class RenderSettingsView : UserControl
{
    public RenderSettingsView() => InitializeComponent();

    internal void ReleaseProjectSettings()
    {
        // Clear generated controls before disposing the project scope.
        ProjectSettingsPanel.Targets = Array.Empty<object>();
        DataContext = null;
    }
}
