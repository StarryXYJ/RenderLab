using AutoSettingUI.Core.Interfaces;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using RenderLab.Editor.Services;
using RenderLab.Project;

namespace RenderLab.Editor.ViewModels;

/// <summary>Stages project DTO edits until the native owner confirms a submitted frame.</summary>
public sealed partial class ProjectSettingsViewModel : ObservableObject, IDisposable
{
    private readonly ProjectSettingsSession session;
    private readonly NativeViewportService viewport;
    private readonly ProjectSettingsDescriptorProvider? provider;
    private readonly Dictionary<string, ProjectSettingsDescriptorProvider> nodeProviders = new(StringComparer.Ordinal);
    private string? appliedJson, initialJson, pendingJson;
    private ulong seenSession, pendingId;
    private bool firstSession = true, pendingSave, pendingSwitch, pendingScope, appliedScope, restoringScope;

    [ObservableProperty] private bool canEdit;
    [ObservableProperty] private bool sceneOverride;
    [ObservableProperty] private string status = "Waiting for viewport…";
    [ObservableProperty] private string error = "";

    public bool IsAvailable => session.Schema is not null;
    public object[] Targets => session.Values switch
    {
        ProjectSettingsValues bundle => [bundle.Project],
        { } value => [value],
        _ => []
    };
    public NodeSettingsViewModel[] NodeSettings => session.Schema is NodeSettingsSchema schema &&
        session.Values is ProjectSettingsValues bundle
        ? schema.Nodes.Select(node =>
        {
            var id = NodeSettingsSchema.Identity(node.PipelineId, node.InstanceId, node.Schema.Version);
            return new NodeSettingsViewModel(node, bundle.Nodes[id], nodeProviders[id]);
        }).ToArray()
        : [];
    public ISettingDescriptorProvider? DescriptorProvider => provider;
    public IPropertyValueAccessor? PropertyAccessor => provider;

    public ProjectSettingsViewModel(ProjectSettingsSession session, NativeViewportService viewport)
    {
        this.session = session;
        this.viewport = viewport;
        if (session.Schema is { } schema)
        {
            provider = new ProjectSettingsDescriptorProvider(schema is NodeSettingsSchema nodes
                ? nodes.ProjectSchema.SettingsType : schema.SettingsType);
            if (schema is NodeSettingsSchema nodeSchema)
            {
                foreach (var node in nodeSchema.Nodes)
                {
                    var id = NodeSettingsSchema.Identity(node.PipelineId, node.InstanceId, node.Schema.Version);
                    nodeProviders.Add(id, new ProjectSettingsDescriptorProvider(node.Schema.SettingsType));
                }
            }
            sceneOverride = session.SceneOverride;
            appliedJson = session.DefaultsJson!;
            initialJson = schema.Serialize(session.Values!);
            Error = session.UserSettingsError ?? "";
        }
        viewport.ConfigurationUpdated += OnConfigurationUpdated;
        viewport.ProjectSettingsUpdated += OnProjectSettingsUpdated;
    }

    partial void OnSceneOverrideChanged(bool value)
    {
        if (restoringScope) { return; }
        if (!CanEdit) { RestoreScope(appliedScope); return; }
        try
        {
            var json = session.PreviewScope(value);
            Submit(json, false, true);
            session.ReplaceValues(json);
            NotifyTargets();
        }
        catch (Exception failure)
        {
            RestoreScope(appliedScope);
            Error = failure.Message;
        }
    }

    private void RestoreScope(bool value)
    {
        restoringScope = true;
        SceneOverride = value;
        restoringScope = false;
        session.RestoreScope(value);
    }

    [RelayCommand]
    private void Apply()
    {
        if (!CanEdit || session.Schema is null || session.Values is null) { return; }
        try { Submit(session.Schema.Serialize(session.Values), true); }
        catch (Exception failure) { Error = failure.Message; }
    }

    [RelayCommand]
    private void Defaults()
    {
        if (!CanEdit || session.DefaultsJson is null) { return; }
        try { session.ReplaceValues(SceneOverride ? session.PreviewScope(false) : session.DefaultsJson); NotifyTargets(); Error = ""; }
        catch (Exception failure) { Error = failure.Message; }
    }

    [RelayCommand]
    private void SavePreset()
    {
        if (!CanEdit || appliedJson is null) { return; }
        try { session.SavePreset(appliedJson); Error = ""; Status = "Preset saved"; }
        catch (Exception failure) { Error = failure.Message; }
    }

    [RelayCommand]
    private void LoadPreset()
    {
        if (!CanEdit || session.Schema is null) { return; }
        try
        {
            var values = session.LoadPreset();
            Submit(session.Schema.Serialize(values), true);
            session.ReplaceValues(session.Schema.Serialize(values));
            NotifyTargets();
        }
        catch (Exception failure) { Error = failure.Message; }
    }

    private void OnConfigurationUpdated()
    {
        if (!IsAvailable) { return; }
        if (viewport.Session == 0 || viewport.Configuration.Ready == 0)
        {
            if (pendingId != 0 && appliedJson is not null)
            {
                session.ReplaceValues(appliedJson);
                NotifyTargets();
            }
            if (pendingId != 0) { RestoreScope(appliedScope); }
            seenSession = pendingId = 0;
            pendingJson = null;
            CanEdit = false;
            Status = "Waiting for viewport…";
            return;
        }
        if (seenSession == viewport.Session || viewport.Configuration.Applied.Size == 0 ||
            viewport.Configuration.Status is not (2 or 3)) { return; }
        seenSession = viewport.Session;
        var startup = firstSession ? initialJson : appliedJson;
        firstSession = false;
        try { Submit(startup!, false); }
        catch (Exception failure) { Error = failure.Message; CanEdit = true; Status = "Not applied"; }
    }

    private void Submit(string json, bool save, bool switching = false)
    {
        CanEdit = false;
        Status = "Pending · resume or step if paused";
        try
        {
            pendingJson = json;
            pendingSave = save;
            pendingSwitch = switching;
            pendingScope = SceneOverride;
            pendingId = viewport.SubmitProjectSettings(json);
        }
        catch
        {
            pendingId = 0;
            pendingJson = null;
            CanEdit = true;
            Status = "Not applied";
            throw;
        }
    }

    private void OnProjectSettingsUpdated()
    {
        if (pendingId == 0 || pendingJson is null) { return; }
        var state = viewport.ProjectSettingsState;
        if (state.RejectedId == pendingId)
        {
            var message = viewport.ConfigurationError;
            pendingId = 0;
            pendingJson = null;
            RestoreScope(appliedScope);
            if (appliedJson is not null)
            {
                session.ReplaceValues(appliedJson);
                NotifyTargets();
            }
            CanEdit = true;
            Status = "Rejected";
            Error = string.IsNullOrEmpty(message) ? "Project settings were rejected." : message;
        }
        else if (state.AppliedId == pendingId)
        {
            appliedJson = pendingJson;
            pendingId = 0;
            pendingJson = null;
            CanEdit = true;
            Status = "Applied";
            appliedScope = pendingScope;
            try
            {
                if (pendingSwitch) { session.CommitScope(appliedScope); }
                if (pendingSave) { session.SaveApplied(appliedJson); }
                if (pendingSwitch || pendingSave) { Error = ""; }
            }
            catch (Exception failure) { Error = "Applied, but could not save: " + failure.Message; }
        }
    }

    public void Dispose()
    {
        viewport.ConfigurationUpdated -= OnConfigurationUpdated;
        viewport.ProjectSettingsUpdated -= OnProjectSettingsUpdated;
    }

    private void NotifyTargets()
    {
        OnPropertyChanged(nameof(Targets));
        OnPropertyChanged(nameof(NodeSettings));
    }
}

/// <summary>UI projection of one node instance within the current project session.</summary>
public sealed class NodeSettingsViewModel
{
    private readonly ProjectSettingsDescriptorProvider provider;
    public string Title { get; }
    public object[] Targets { get; }
    public ISettingDescriptorProvider DescriptorProvider => provider;
    public IPropertyValueAccessor PropertyAccessor => provider;

    internal NodeSettingsViewModel(NodeSettingsRegistration registration, object value,
        ProjectSettingsDescriptorProvider descriptorProvider)
    {
        Title = $"{registration.DisplayName} · {registration.PipelineId} / {registration.InstanceId}";
        Targets = [value];
        provider = descriptorProvider;
    }
}
