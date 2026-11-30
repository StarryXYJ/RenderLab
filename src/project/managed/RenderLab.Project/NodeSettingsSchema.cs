using System.Globalization;
using System.Text;
using System.Text.Json;

namespace RenderLab.Project;

/// <summary>Optional project entry contract for independently configured pipeline node instances.</summary>
public interface IProjectNodeSettingsDefinition
{
    IEnumerable<NodeSettingsRegistration> CreateNodeSettings();
}

/// <summary>Stable pipeline and instance identity, display name, and DTO schema.</summary>
public sealed record NodeSettingsRegistration(string PipelineId, string InstanceId, string DisplayName,
    IProjectSettingsSchema Schema);

/// <summary>Project DTO and node DTOs owned by one settings session.</summary>
public sealed class ProjectSettingsValues
{
    public object Project { get; }
    public IReadOnlyDictionary<string, object> Nodes { get; }
    internal ProjectSettingsValues(object project, Dictionary<string, object> nodes)
    { Project = project; Nodes = nodes; }
}

/// <summary>Combines node DTOs into the existing flat, versioned snapshot without modifying inputs.</summary>
public sealed class NodeSettingsSchema : IProjectSettingsSchema
{
    private const int MaxBytes = 65536;
    public IProjectSettingsSchema ProjectSchema { get; }
    public IReadOnlyList<NodeSettingsRegistration> Nodes { get; }
    public Type SettingsType => typeof(ProjectSettingsValues);
    public int Version => ProjectSchema.Version;

    public NodeSettingsSchema(IProjectSettingsSchema projectSchema, IEnumerable<NodeSettingsRegistration> nodes)
    {
        ProjectSchema = projectSchema ?? throw new ArgumentNullException(nameof(projectSchema));
        ArgumentNullException.ThrowIfNull(nodes);
        var result = nodes.ToArray();
        if (result.Length > 256) { throw new InvalidDataException("Too many node settings registrations."); }
        var ids = new HashSet<string>(StringComparer.Ordinal);
        foreach (var node in result)
        {
            ArgumentNullException.ThrowIfNull(node.Schema);
            if (node.Schema.Version < 1 || string.IsNullOrWhiteSpace(node.DisplayName) ||
                !ids.Add(Identity(node.PipelineId, node.InstanceId, 1)))
            { throw new InvalidDataException("Invalid or duplicate node settings registration."); }
        }
        Nodes = result;
        _ = Serialize(CreateDefaults());
    }

    /// <summary>Returns the stable key identifying one pipeline node instance.</summary>
    public static string Identity(string pipelineId, string instanceId, int schemaVersion)
    {
        ValidateId(pipelineId);
        ValidateId(instanceId);
        if (schemaVersion < 1) { throw new InvalidDataException("Invalid node schema version."); }
        return string.Create(CultureInfo.InvariantCulture,
            $"node.{pipelineId.Length}.{pipelineId}.{instanceId.Length}.{instanceId}.v{schemaVersion}.");
    }

    public object CreateDefaults()
    {
        var values = new Dictionary<string, object>(StringComparer.Ordinal);
        foreach (var node in Nodes) { values.Add(Identity(node.PipelineId, node.InstanceId, node.Schema.Version), node.Schema.CreateDefaults()); }
        return new ProjectSettingsValues(ProjectSchema.CreateDefaults(), values);
    }

    public string Serialize(object settings)
    {
        var values = (ProjectSettingsValues)settings;
        var result = new SortedDictionary<string, JsonElement>(StringComparer.Ordinal);
        AddFields(result, "", ProjectSchema.Serialize(values.Project));
        foreach (var node in Nodes)
        {
            var key = Identity(node.PipelineId, node.InstanceId, node.Schema.Version);
            if (!values.Nodes.TryGetValue(key, out var target)) { throw new InvalidDataException("Missing node settings instance."); }
            AddFields(result, key, node.Schema.Serialize(target));
        }
        var json = JsonSerializer.Serialize(new { version = Version, values = result }, new JsonSerializerOptions { WriteIndented = true }) + "\n";
        if (result.Count > 256 || Encoding.UTF8.GetByteCount(json) > MaxBytes)
        { throw new InvalidDataException("Project settings exceed budget."); }
        return json;
    }

    public object Apply(object baseline, string json)
    {
        var input = (ProjectSettingsValues)baseline;
        if (Encoding.UTF8.GetByteCount(json) > MaxBytes) { throw new InvalidDataException("Project settings exceed budget."); }
        using var document = JsonDocument.Parse(json);
        var root = document.RootElement;
        if (root.ValueKind != JsonValueKind.Object || !root.TryGetProperty("version", out var version) ||
            version.ValueKind != JsonValueKind.Number || !version.TryGetInt32(out var number) || number != Version ||
            !root.TryGetProperty("values", out var entries) || entries.ValueKind != JsonValueKind.Object)
        { throw new InvalidDataException("Unsupported project settings document."); }
        var rootNames = new HashSet<string>(StringComparer.Ordinal);
        foreach (var entry in root.EnumerateObject())
            if (entry.Name is not ("version" or "values") || !rootNames.Add(entry.Name))
                throw new InvalidDataException("Duplicate or unknown project settings document field.");

        var allowed = new Dictionary<string, string>(StringComparer.Ordinal);
        CollectFields(allowed, "", ProjectSchema.Serialize(input.Project));
        foreach (var node in Nodes)
        {
            var id = Identity(node.PipelineId, node.InstanceId, node.Schema.Version);
            if (!input.Nodes.TryGetValue(id, out var target)) { throw new InvalidDataException("Missing node settings instance."); }
            CollectFields(allowed, id, node.Schema.Serialize(target));
        }
        var groups = new Dictionary<string, Dictionary<string, JsonElement>>(StringComparer.Ordinal);
        var seen = new HashSet<string>(StringComparer.Ordinal);
        foreach (var entry in entries.EnumerateObject())
        {
            if (!seen.Add(entry.Name) || !allowed.TryGetValue(entry.Name, out var prefix))
            { throw new InvalidDataException($"Duplicate or unknown project setting: {entry.Name}."); }
            if (!groups.TryGetValue(prefix, out var group)) { groups.Add(prefix, group = new(StringComparer.Ordinal)); }
            group.Add(entry.Name[prefix.Length..], entry.Value.Clone());
        }
        object ApplyGroup(IProjectSettingsSchema schema, object value, string prefix) =>
            schema.Apply(value, JsonSerializer.Serialize(new { version = schema.Version, values = groups.GetValueOrDefault(prefix) ?? new() }));
        var project = ApplyGroup(ProjectSchema, input.Project, "");
        var updated = new Dictionary<string, object>(StringComparer.Ordinal);
        foreach (var node in Nodes)
        {
            var id = Identity(node.PipelineId, node.InstanceId, node.Schema.Version);
            updated.Add(id, ApplyGroup(node.Schema, input.Nodes[id], id));
        }
        return new ProjectSettingsValues(project, updated);
    }

    private static void AddFields(IDictionary<string, JsonElement> output, string prefix, string json)
    {
        using var document = JsonDocument.Parse(json);
        foreach (var entry in document.RootElement.GetProperty("values").EnumerateObject())
        {
            var id = prefix + entry.Name;
            ValidateId(id);
            if (!output.TryAdd(id, entry.Value.Clone())) { throw new InvalidDataException("Duplicate project or node setting ID: " + id); }
        }
    }

    private static void CollectFields(IDictionary<string, string> output, string prefix, string json)
    {
        using var document = JsonDocument.Parse(json);
        foreach (var entry in document.RootElement.GetProperty("values").EnumerateObject())
        {
            var id = prefix + entry.Name;
            ValidateId(id);
            if (!output.TryAdd(id, prefix)) { throw new InvalidDataException("Duplicate project or node setting ID: " + id); }
        }
    }

    private static void ValidateId(string? id)
    {
        if (id is not { Length: > 0 and <= 128 } || id.Any(c =>
            !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c is '.' or '-' or '_')))
        { throw new InvalidDataException("Invalid project or node setting ID."); }
    }
}
