using System.Text.Json;

namespace RenderLab.Editor.Services;

/// <summary>Creates the files understood by the existing project and asset loaders.</summary>
internal static class ProjectCreation
{
    private static readonly JsonSerializerOptions JsonOptions = new() { WriteIndented = true };

    internal static string CreateProject(string manifest)
    {
        var path = Path.GetFullPath(manifest);
        if (!string.Equals(Path.GetExtension(path), ".rlproject", StringComparison.OrdinalIgnoreCase))
        { throw new ArgumentException("Project file must end in .rlproject."); }
        var root = Path.GetDirectoryName(path)!;
        if (!Directory.Exists(root)) { throw new DirectoryNotFoundException(root); }
        var assets = Path.Combine(root, "Assets");
        var library = Path.Combine(root, "Library");
        if (File.Exists(path) || Directory.Exists(assets) || File.Exists(assets) ||
            Directory.Exists(library) || File.Exists(library))
        { throw new IOException("Project file, Assets or Library already exists in this directory."); }
        var scenes = Path.Combine(assets, "Scenes");
        var scene = Path.Combine(scenes, "Main.scene");
        var sceneCreated = false;
        try
        {
            Directory.CreateDirectory(scenes);
            var sceneId = CreateScene(assets, scene);
            sceneCreated = true;
            WriteNew(path, new { version = 1, id = NewId(), assets = "Assets", library = "Library", startScene = sceneId });
            return path;
        }
        catch
        {
            if (sceneCreated) { File.Delete(scene); File.Delete(scene + ".meta"); }
            RemoveEmpty(scenes);
            RemoveEmpty(assets);
            throw;
        }
    }

    internal static string AssetsDirectory(string manifest)
    {
        var path = Path.GetFullPath(manifest);
        var root = Path.GetDirectoryName(path)!;
        using var document = JsonDocument.Parse(File.ReadAllText(path));
        var assets = document.RootElement.TryGetProperty("assets", out var value) ? value.GetString() : "Assets";
        if (string.IsNullOrWhiteSpace(assets) || Path.IsPathRooted(assets))
        { throw new InvalidDataException("Invalid project Assets path."); }
        var directory = Path.GetFullPath(assets, root);
        if (!Within(root, directory)) { throw new InvalidDataException("Project Assets path escapes the project."); }
        CheckDirectories(root, directory);
        if (!Directory.Exists(directory)) { throw new DirectoryNotFoundException(directory); }
        return directory;
    }

    internal static string CreateScene(string assets, string path)
    {
        var root = Path.GetFullPath(assets);
        var scene = Path.GetFullPath(path);
        if (!Directory.Exists(root) || !Within(root, scene) || Path.GetExtension(scene) != ".scene")
        { throw new ArgumentException("Select a .scene file inside the project Assets directory."); }
        var directory = Path.GetDirectoryName(scene)!;
        CheckDirectories(root, directory);
        if (!Directory.Exists(directory)) { throw new DirectoryNotFoundException(directory); }
        var sidecar = scene + ".meta";
        if (File.Exists(scene) || File.Exists(sidecar) || Directory.Exists(scene) || Directory.Exists(sidecar))
        { throw new IOException("The scene or its metadata already exists."); }
        var sceneId = NewId();
        var cameraId = NewId();
        var sceneCreated = false;
        try
        {
            WriteNew(scene, new
            {
                version = 1,
                activeCamera = cameraId,
                objects = new[] { new { id = cameraId, name = "Camera", camera = new { fov = 60, near = 0.1, far = 100 } } }
            });
            sceneCreated = true;
            WriteNew(sidecar, new { version = 1, id = sceneId, dependencies = new { }, subresources = new { } });
            return sceneId;
        }
        catch
        {
            if (sceneCreated) { File.Delete(scene); }
            throw;
        }
    }

    private static bool Within(string root, string path) => path.StartsWith(
        Path.TrimEndingDirectorySeparator(Path.GetFullPath(root)) + Path.DirectorySeparatorChar,
        StringComparison.OrdinalIgnoreCase);

    private static void CheckDirectories(string root, string directory)
    {
        var current = Path.GetFullPath(root);
        var relative = Path.GetRelativePath(current, directory);
        foreach (var part in relative.Split(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar))
        {
            if (part == ".") { continue; }
            current = Path.Combine(current, part);
            if (Directory.Exists(current) && (File.GetAttributes(current) & FileAttributes.ReparsePoint) != 0)
            { throw new InvalidDataException("Scene directories cannot use links or junctions."); }
        }
    }
    private static string NewId() => Guid.NewGuid().ToString("N");
    private static void WriteNew(string path, object value)
    {
        using var stream = new FileStream(path, FileMode.CreateNew, FileAccess.Write, FileShare.None);
        try { JsonSerializer.Serialize(stream, value, JsonOptions); }
        catch { stream.Dispose(); File.Delete(path); throw; }
    }
    private static void RemoveEmpty(string path)
    {
        try { Directory.Delete(path); }
        catch (IOException) { }
        catch (UnauthorizedAccessException) { }
    }
}
