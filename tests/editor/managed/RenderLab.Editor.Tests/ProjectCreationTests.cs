using System.Text.Json;
using NUnit.Framework;
using RenderLab.Editor.Configuration;
using RenderLab.Editor.Services;

namespace RenderLab.Editor.Tests;

public class ProjectCreationTests
{
    private string root = null!;
    [SetUp] public void SetUp()
    {
        root = Path.Combine(Path.GetTempPath(), "renderlab-create-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(root);
    }
    [TearDown] public void TearDown() => Directory.Delete(root, true);

    [Test]
    public void NewProjectAndCustomSceneAreIndexedWithUniqueIds()
    {
        var manifest = ProjectCreation.CreateProject(Path.Combine(root, "Research.rlproject"));
        var defaultScene = Path.Combine(root, "Assets", "Scenes", "Main.scene");
        using var project = JsonDocument.Parse(File.ReadAllText(manifest));
        using var metadata = JsonDocument.Parse(File.ReadAllText(defaultScene + ".meta"));
        using var scene = JsonDocument.Parse(File.ReadAllText(defaultScene));
        Assert.That(project.RootElement.GetProperty("startScene").GetString(), Is.EqualTo(metadata.RootElement.GetProperty("id").GetString()));
        var camera = scene.RootElement.GetProperty("objects")[0];
        Assert.That(camera.GetProperty("id").GetString(), Is.EqualTo(scene.RootElement.GetProperty("activeCamera").GetString()));
        Assert.That(camera.TryGetProperty("camera", out _), Is.True);
        var custom = Path.Combine(root, "Assets", "Experiments");
        Directory.CreateDirectory(custom);
        var id = ProjectCreation.CreateScene(ProjectCreation.AssetsDirectory(manifest), Path.Combine(custom, "Second.scene"));
        var options = new EditorOptions("dx12", manifest, root, root, true, false, true, 2, 0, 0);
        var catalog = ProjectScenes.Load(options);
        Assert.That(catalog.Scenes.Select(item => item.Id), Does.Contain(id));
        Assert.That(catalog.Scenes.Select(item => item.Path), Does.Contain("Experiments/Second.scene"));
        Assert.That(catalog.Scenes.Select(item => item.Id).Distinct().Count(), Is.EqualTo(2));
    }

    [Test]
    public void ExistingFilesAndPathsOutsideAssetsAreNeverOverwritten()
    {
        var manifest = ProjectCreation.CreateProject(Path.Combine(root, "Research.rlproject"));
        var assets = ProjectCreation.AssetsDirectory(manifest);
        var existing = Path.Combine(assets, "Scenes", "Main.scene");
        var contents = File.ReadAllText(existing);
        Assert.Throws<IOException>(() => ProjectCreation.CreateScene(assets, existing));
        Assert.That(File.ReadAllText(existing), Is.EqualTo(contents));
        Assert.Throws<ArgumentException>(() => ProjectCreation.CreateScene(assets, Path.Combine(root, "Outside.scene")));
        Assert.Throws<IOException>(() => ProjectCreation.CreateProject(Path.Combine(root, "Other.rlproject")));
        Assert.That(File.Exists(Path.Combine(root, "Other.rlproject")), Is.False);
        var sidecar = Path.Combine(assets, "Scenes", "Occupied.scene.meta");
        File.WriteAllText(sidecar, "keep");
        Assert.Throws<IOException>(() => ProjectCreation.CreateScene(assets, Path.Combine(assets, "Scenes", "Occupied.scene")));
        Assert.That(File.ReadAllText(sidecar), Is.EqualTo("keep"));
    }
}
