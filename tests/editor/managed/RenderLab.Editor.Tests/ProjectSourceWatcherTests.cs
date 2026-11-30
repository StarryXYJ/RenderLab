using NUnit.Framework;
using RenderLab.Editor.Services;

namespace RenderLab.Editor.Tests;

public class ProjectSourceWatcherTests
{
    [Test]
    public void SourceChangesAreDebouncedAndChangesDuringBuildStayPending()
    {
        var root = Path.Combine(Path.GetTempPath(), "renderlab-watch-test-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(root);
        try
        {
            using var watcher = new ProjectSourceWatcher([root]);
            var source = Path.Combine(root, "node.cpp");
            File.WriteAllText(source, "first");
            Assert.That(SpinWait.SpinUntil(() => watcher.Ready(TimeSpan.Zero), TimeSpan.FromSeconds(5)), Is.True);
            Assert.That(watcher.Ready(TimeSpan.FromMinutes(1)), Is.False, "Recent saves must be debounced");
            var revision = watcher.BeginBuild();
            Assert.That(watcher.Ready(TimeSpan.Zero), Is.False);
            File.WriteAllText(source, "second");
            Assert.That(SpinWait.SpinUntil(() => watcher.ChangedSince(revision), TimeSpan.FromSeconds(5)), Is.True);
            Assert.That(watcher.Ready(TimeSpan.Zero), Is.True, "Change during build must remain pending");
            watcher.BeginBuild();
            File.Move(source, Path.Combine(root, "renamed.cpp"));
            Assert.That(SpinWait.SpinUntil(() => watcher.Ready(TimeSpan.Zero), TimeSpan.FromSeconds(5)), Is.True);
        }
        finally { Directory.Delete(root, true); }
    }

    [Test]
    public void ShaderAndCSharpChangesDoNotTriggerCppBuild()
    {
        var root = Path.Combine(Path.GetTempPath(), "renderlab-watch-filter-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(root);
        try
        {
            using var watcher = new ProjectSourceWatcher([root]);
            File.WriteAllText(Path.Combine(root, "shader.hlsl"), "shader");
            File.WriteAllText(Path.Combine(root, "settings.cs"), "settings");
            Assert.That(SpinWait.SpinUntil(() => watcher.Ready(TimeSpan.Zero), TimeSpan.FromMilliseconds(600)), Is.False);
            File.WriteAllText(Path.Combine(root, "CMakeLists.txt"), "cmake");
            Assert.That(SpinWait.SpinUntil(() => watcher.Ready(TimeSpan.Zero), TimeSpan.FromSeconds(5)), Is.True);
        }
        finally { Directory.Delete(root, true); }
    }
}
