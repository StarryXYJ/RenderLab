using AutoSettingUI.Core.Interfaces;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using RenderLab.Editor.Services;

namespace RenderLab.Editor.ViewModels;

/// <summary>Stages project DTO edits until the native owner confirms a submitted frame.</summary>
public sealed partial class ProjectSettingsViewModel : ObservableObject, IDisposable
{
    private readonly ProjectSettingsSession session;
    private readonly NativeViewportService viewport;
    private readonly ProjectSettingsDescriptorProvider? provider;
    private string? appliedJson, initialJson, pendingJson;
    private ulong seenSession, pendingId;
    private bool firstSession = true, pendingSave;

    [ObservableProperty] private bool canEdit;
    [ObservableProperty] private string status = "Waiting for viewport…";
    [ObservableProperty] private string error = "";

    public bool IsAvailable => session.Schema is not null;
    public object[] Targets => session.Values is { } value ? [value] : [];
    public ISettingDescriptorProvider? DescriptorProvider => provider;
    public IPropertyValueAccessor? PropertyAccessor => provider;

    public ProjectSettingsViewModel(ProjectSettingsSession session, NativeViewportService viewport)
    {
        this.session = session;
        this.viewport = viewport;
        if (session.Schema is { } schema)
        {
            provider = new ProjectSettingsDescriptorProvider(schema.SettingsType);
            appliedJson = session.DefaultsJson!;
            initialJson = schema.Serialize(session.Values!);
            Error = session.UserSettingsError ?? "";
        }
        viewport.ConfigurationUpdated += OnConfigurationUpdated;
        viewport.ProjectSettingsUpdated += OnProjectSettingsUpdated;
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
        try { session.ReplaceValues(session.DefaultsJson); OnPropertyChanged(nameof(Targets)); Error = ""; }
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
            var values = session.Schema.Apply(session.Schema.CreateDefaults(), session.LoadPreset());
            Submit(session.Schema.Serialize(values), true);
            session.ReplaceValues(session.Schema.Serialize(values));
            OnPropertyChanged(nameof(Targets));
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
                OnPropertyChanged(nameof(Targets));
            }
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

    private void Submit(string json, bool save)
    {
        CanEdit = false;
        Status = "Pending · resume or step if paused";
        try
        {
            pendingJson = json;
            pendingSave = save;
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
            if (appliedJson is not null)
            {
                session.ReplaceValues(appliedJson);
                OnPropertyChanged(nameof(Targets));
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
            if (pendingSave)
            {
                try { session.SaveApplied(appliedJson); Error = ""; }
                catch (Exception failure) { Error = "Applied, but could not save: " + failure.Message; }
            }
        }
    }

    public void Dispose()
    {
        viewport.ConfigurationUpdated -= OnConfigurationUpdated;
        viewport.ProjectSettingsUpdated -= OnProjectSettingsUpdated;
    }
}
