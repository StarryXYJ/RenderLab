using Avalonia;
using Avalonia.Controls;
using Avalonia.Controls.Primitives;
using AutoSettingUI.Avalonia.Controls;

namespace RenderLab.Editor.Controls;

/// <summary>Removes the generated form section frames in the workbench.</summary>
public sealed class WorkbenchSettingPanel : AvaloniaAutoSettingPanel
{
    private ScrollViewer? form;

    protected override Type StyleKeyOverride => typeof(AvaloniaAutoSettingPanel);

    protected override void OnApplyTemplate(TemplateAppliedEventArgs e)
    {
        if (form is not null) { form.PropertyChanged -= FormPropertyChanged; }
        base.OnApplyTemplate(e);
        form = e.NameScope.Find<ScrollViewer>("PART_FormScrollViewer");
        if (form is not null) { form.PropertyChanged += FormPropertyChanged; }
        RemoveFrames();
    }

    private void FormPropertyChanged(object? sender, AvaloniaPropertyChangedEventArgs e)
    {
        if (e.Property == ContentControl.ContentProperty) { RemoveFrames(); }
    }

    private void RemoveFrames()
    {
        if (form?.Content is not StackPanel sections) { return; }
        foreach (var frame in sections.Children.OfType<Border>())
        {
            frame.BorderThickness = new Thickness(0);
            frame.Padding = new Thickness(0);
            frame.Margin = new Thickness(0);
        }
    }
}
