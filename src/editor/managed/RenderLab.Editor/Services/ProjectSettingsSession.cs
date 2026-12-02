using System.Text;
using System.Text.Json;
using RenderLab.Editor.Configuration;
using RenderLab.Project;

namespace RenderLab.Editor.Services;

/// <summary>Owns one project's optional settings schema and values for the project scope.</summary>
public sealed class ProjectSettingsSession : IDisposable
{
    private ProjectSettingsAssembly? assembly;
    private readonly EditorOptions options;
    private string? projectJson, sceneId, scenePatch;
    internal bool SceneOverride { get; private set; }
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
            projectJson = schema.Serialize(Values);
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

    internal void InitializeScene(string id)
    {
        if (Schema is null) { return; }
        if (sceneId is not null || id.Length != 32 || id.Any(c => !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))))
        { throw new InvalidDataException("Invalid scene ID for project settings."); }
        sceneId = id;
        if (!ProjectUserSettings.Persistent(options)) { return; }
        var path = Path.Combine(ProjectUserSettings.DirectoryFor(options), SceneFile);
        if (!File.Exists(path)) { return; }
        try
        {
            using var document = JsonDocument.Parse(ReadLimited(path));
            var root = document.RootElement;
            if (root.ValueKind != JsonValueKind.Object || root.GetProperty("version").GetInt32() != 1 ||
                root.GetProperty("enabled").ValueKind is not (JsonValueKind.True or JsonValueKind.False))
            { throw new InvalidDataException("Invalid scene settings document."); }
            var patch = root.GetProperty("settings").GetRawText();
            var schema = Schema;
            var baseline = schema.Apply(schema.CreateDefaults(), projectJson!);
            object values;
            try
            {
                values = schema.Apply(baseline, patch);
                scenePatch = patch;
            }
            catch (Exception error) when (error is InvalidDataException or JsonException)
            {
                values = assembly!.ApplyPersisted(baseline, patch);
                scenePatch = Difference(projectJson!, schema.Serialize(values));
            }
            SceneOverride = root.GetProperty("enabled").GetBoolean();
            if (SceneOverride) { Values = values; }
        }
        catch (Exception error)
        {
            UserSettingsError = error.Message;
            Program.Logging?.Logger.Warning(error, "Unable to restore scene settings; preserving the file");
        }
    }

    private string SceneFile => "scene-settings-" + (sceneId ?? throw new InvalidOperationException("Scene is unavailable.")) + ".json";

    internal string PreviewScope(bool scene)
    {
        var schema = Schema ?? throw new InvalidOperationException("Project settings are unavailable.");
        var project = schema.Apply(schema.CreateDefaults(), projectJson!);
        if (scene && scenePatch is not null) { project = assembly!.ApplyPersisted(project, scenePatch); }
        return schema.Serialize(project);
    }

    internal void RestoreScope(bool scene) => SceneOverride = scene;

    internal void CommitScope(bool scene)
    {
        SceneOverride = scene;
        SaveScene();
    }

    internal void SaveApplied(string json)
    {
        var schema = Schema ?? throw new InvalidOperationException("Project settings are unavailable.");
        _ = schema.Apply(schema.CreateDefaults(), json);
        if (SceneOverride)
        {
            scenePatch = Difference(projectJson!, json);
            SaveScene();
        }
        else
        {
            projectJson = json;
            if (ProjectUserSettings.Persistent(options)) { Save("project-settings.json", json); }
        }
        UserSettingsError = null;
    }

    private void SaveScene()
    {
        if (!ProjectUserSettings.Persistent(options)) { return; }
        var patch = scenePatch ?? Difference(projectJson!, projectJson!);
        using var document = JsonDocument.Parse(patch);
        SaveRaw(SceneFile, JsonSerializer.Serialize(new { version = 1, enabled = SceneOverride, settings = document.RootElement }));
    }

    private static string Difference(string baseline, string current)
    {
        using var first = JsonDocument.Parse(baseline);
        using var second = JsonDocument.Parse(current);
        var oldValues = first.RootElement.GetProperty("values");
        var values = new SortedDictionary<string, JsonElement>(StringComparer.Ordinal);
        foreach (var entry in second.RootElement.GetProperty("values").EnumerateObject())
        {
            if (!oldValues.TryGetProperty(entry.Name, out var old) || old.GetRawText() != entry.Value.GetRawText())
            { values.Add(entry.Name, entry.Value.Clone()); }
        }
        return JsonSerializer.Serialize(new { version = second.RootElement.GetProperty("version").GetInt32(), values });
    }

    internal void SavePreset(string json) => Save("project-settings-preset.json", json);

    internal object LoadPreset() => (assembly ?? throw new InvalidOperationException("Project settings are unavailable."))
        .ApplyPersisted(Schema!.CreateDefaults(), ReadLimited(Path.Combine(ProjectUserSettings.DirectoryFor(options), "project-settings-preset.json")));

    private void Save(string name, string json)
    {
        var schema = Schema ?? throw new InvalidOperationException("Project settings are unavailable.");
        _ = schema.Apply(schema.CreateDefaults(), json);
        SaveRaw(name, json);
    }

    private void SaveRaw(string name, string json)
    {
        if (Encoding.UTF8.GetByteCount(json) > 65536) { throw new InvalidDataException("Project settings exceed budget."); }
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
