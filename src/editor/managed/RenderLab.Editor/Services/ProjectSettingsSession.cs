using System.Text.Json;
using RenderLab.Editor.Configuration;
using RenderLab.Project;

namespace RenderLab.Editor.Services;

/// <summary>Owns one project's optional settings schema and values for the project scope.</summary>
public sealed class ProjectSettingsSession : IDisposable
{
    private ProjectSettingsAssembly? assembly;
    private readonly EditorOptions options;
    internal IProjectSettingsSchema? Schema => assembly?.Schema;
    internal object? Values { get; private set; }
    internal string? DefaultsJson { get; private set; }
    internal string? UserSettingsError { get; private set; }

    public ProjectSettingsSession(EditorOptions options)
    {
        this.options = options;
        using var manifest = JsonDocument.Parse(File.ReadAllText(options.Project));
        if (!manifest.RootElement.TryGetProperty("settings", out var settings)) { return; }
        if (settings.ValueKind != JsonValueKind.Object || settings.GetProperty("version").GetInt32() != 1)
        { throw new InvalidDataException("Unsupported project settings declaration."); }
        var root = Path.GetDirectoryName(Path.GetFullPath(options.Project))!;
        var path = Inside(root, settings.GetProperty("assembly").GetString());
        var type = settings.GetProperty("entry").GetString();
        if (string.IsNullOrWhiteSpace(type) || type.Length > 512)
        { throw new InvalidDataException("Invalid project settings entry type."); }
        try
        {
            assembly = ProjectSettingsAssembly.Load(path, type);
            var schema = Schema!;
            Values = schema.CreateDefaults();
            if (settings.TryGetProperty("defaults", out var defaults))
            {
                var defaultsPath = Inside(root, defaults.GetString());
                Values = schema.Apply(Values, ReadLimited(defaultsPath));
            }
            DefaultsJson = schema.Serialize(Values);
            if (ProjectUserSettings.Persistent(options))
            {
                var userPath = Path.Combine(ProjectUserSettings.DirectoryFor(options), "project-settings.json");
                if (File.Exists(userPath))
                {
                    try { Values = assembly.ApplyPersisted(Values, ReadLimited(userPath)); }
                    catch (Exception error)
                    {
                        UserSettingsError = error.Message;
                        Program.Logging?.Logger.Warning(error, "Unable to restore project settings; preserving the file");
                    }
                }
            }
        }
        catch
        {
            Dispose();
            throw;
        }
    }

    internal void ReplaceValues(string json)
    {
        var schema = Schema ?? throw new InvalidOperationException("Project settings are unavailable.");
        Values = schema.Apply(schema.CreateDefaults(), json);
    }

    internal void SaveApplied(string json)
    {
        if (!ProjectUserSettings.Persistent(options)) { return; }
        Save("project-settings.json", json);
        UserSettingsError = null;
    }

    internal void SavePreset(string json) => Save("project-settings-preset.json", json);

    internal object LoadPreset() => (assembly ?? throw new InvalidOperationException("Project settings are unavailable."))
        .ApplyPersisted(Schema!.CreateDefaults(), ReadLimited(Path.Combine(ProjectUserSettings.DirectoryFor(options), "project-settings-preset.json")));

    private void Save(string name, string json)
    {
        var schema = Schema ?? throw new InvalidOperationException("Project settings are unavailable.");
        _ = schema.Apply(schema.CreateDefaults(), json);
        var directory = ProjectUserSettings.DirectoryFor(options);
        Directory.CreateDirectory(directory);
        var path = Path.Combine(directory, name);
        var temporary = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            File.WriteAllText(temporary, json);
            File.Move(temporary, path, true);
        }
        finally { if (File.Exists(temporary)) { File.Delete(temporary); } }
    }

    private static string ReadLimited(string path)
    {
        if (new FileInfo(path).Length > 65536) { throw new InvalidDataException("Project settings exceed budget."); }
        return File.ReadAllText(path);
    }

    private static string Inside(string root, string? relative)
    {
        if (string.IsNullOrWhiteSpace(relative) || Path.IsPathRooted(relative))
        { throw new InvalidDataException("Project settings path must be relative."); }
        var path = Path.GetFullPath(relative, root);
        var remainder = Path.GetRelativePath(root, path);
        if (remainder == ".." || remainder.StartsWith(".." + Path.DirectorySeparatorChar, StringComparison.Ordinal) ||
            Path.IsPathRooted(remainder))
        { throw new InvalidDataException("Project settings path escapes the project."); }
        var current = root;
        foreach (var part in remainder.Split(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar))
        {
            current = Path.Combine(current, part);
            if ((File.Exists(current) || Directory.Exists(current)) &&
                (File.GetAttributes(current) & FileAttributes.ReparsePoint) != 0)
            { throw new InvalidDataException("Project settings paths cannot contain symbolic links."); }
        }
        return path;
    }

    public void Dispose()
    {
        Values = null;
        DefaultsJson = null;
        assembly?.Dispose();
        assembly = null;
    }
}
