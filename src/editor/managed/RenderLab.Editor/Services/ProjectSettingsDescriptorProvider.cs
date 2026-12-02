using System.Reflection;
using AutoSettingUI.Avalonia.Attributes;
using AutoSettingUI.Core.Interfaces;
using AutoSettingUI.Core.Models;
using AutoSettingUI.Core.Providers;
using RenderLab.Editor.Controls;
using RenderLab.Project;

namespace RenderLab.Editor.Services;

/// <summary>Adapts project DTO descriptors to the workbench's accessible numeric control.</summary>
internal sealed class ProjectSettingsDescriptorProvider : ISettingDescriptorProvider, IPropertyValueAccessor
{
    private readonly SettingClassDescriptor descriptor;
    private readonly ReflectionPropertyAccessor accessor = new();

    internal ProjectSettingsDescriptorProvider(Type type)
    {
        var reflection = new ReflectionSettingDescriptorProvider();
        reflection.RegisterType(type);
        var source = reflection.GetDescriptor(type) ?? throw new InvalidDataException("Project settings DTO requires [SettingUI].");
        IReadOnlyList<PropertyDescriptor> Filter(IEnumerable<PropertyDescriptor> properties) =>
            properties.Where(p => type.GetProperty(p.PropertyName)?.GetCustomAttribute<ProjectSettingAttribute>() is not null)
                .Select(p => Adapt(type, p)).ToArray();
        var sections = source.SubSections.Select(s => new SubSectionInfo(s.Title, Filter(s.Properties), s.TitleKey))
            .Where(s => s.Properties.Count != 0).ToArray();
        descriptor = new SettingClassDescriptor(source.TypeName, source.DisplayName, source.MainHeader,
            Filter(source.Properties), sections, source.DefaultControlFactoryTypeName, source.DefaultFactoryMethod,
            source.MainHeaderKey);
    }

    private static PropertyDescriptor Adapt(Type type, PropertyDescriptor p)
    {
        var numeric = type.GetProperty(p.PropertyName)?.GetCustomAttribute<NumericUpDownAttribute>();
        if (numeric is null) { return p; }
        var decimalLimit = (double)decimal.MaxValue / 2;
        var minimum = Math.Clamp(numeric.Minimum, -decimalLimit, decimalLimit);
        var maximum = Math.Clamp(numeric.Maximum, -decimalLimit, decimalLimit);
        if (!double.IsFinite(numeric.Increment) || numeric.Increment <= 0 || numeric.Increment > decimalLimit ||
            numeric.Minimum > decimalLimit || numeric.Maximum < -decimalLimit ||
            double.IsNaN(minimum) || double.IsNaN(maximum) || minimum > maximum)
        { throw new InvalidDataException($"Invalid numeric control limits: {p.PropertyName}."); }
        return new PropertyDescriptor(p.PropertyName, p.DisplayName, p.PropertyTypeName, p.PropertyType,
            p.IsEnum, p.IsCollection, p.HasRange, p.MinValue, p.MaxValue, p.ItemsSourceTypeName,
            p.ItemsSourcePropertyName, typeof(AccessibleNumericUpDown).AssemblyQualifiedName, "Value", null,
            p.EnumValues, p.IsDelegate, p.CanExecuteMethodName, p.IsReadOnly, p.ReadOnlyMethodName,
            p.IsHidden, p.HideMethodName, p.CollectionEditorTypeName, p.CollectionEditorFactoryMethod,
            p.CollectionAllowAdd, p.CollectionAllowRemove, p.CollectionAllowReorder, p.CollectionAllowEditItems,
            p.CollectionElementTypeName, p.CollectionSelectedItemProperty, p.PlaceholderText, p.DescriptionText,
            p.IsPassword, p.PasswordMaskChar, true, minimum, maximum, numeric.Increment, p.DisplayOrder,
            p.DisplayNameKey, p.PlaceholderKey, p.DescriptionKey, p.LayoutWidth, p.LayoutHeight,
            p.LayoutMinWidth, p.LayoutMinHeight, p.LayoutMaxWidth, p.LayoutMaxHeight,
            p.LayoutHorizontalAlignment, p.LayoutVerticalAlignment, p.LayoutMargin, p.LayoutPadding);
    }

    public SettingClassDescriptor? GetDescriptor(Type type) => GetDescriptor(type.FullName ?? type.Name);
    public SettingClassDescriptor? GetDescriptor(string typeName) => descriptor.TypeName == typeName ? descriptor : null;
    public IReadOnlyList<SettingClassDescriptor> GetAllDescriptors() => [descriptor];
    public bool HasDescriptor(Type type) => GetDescriptor(type) is not null;
    public bool HasDescriptor(string typeName) => GetDescriptor(typeName) is not null;
    public object? GetValue(object target, string propertyName) => accessor.GetValue(target, propertyName);
    public void SetValue(object target, string propertyName, object? value) => accessor.SetValue(target, propertyName, value);
    public object? GetEnumValue(string typeName, string value) => accessor.GetEnumValue(typeName, value);
}
