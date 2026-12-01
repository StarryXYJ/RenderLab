using NUnit.Framework;
using RenderLab.Editor.Services;

namespace RenderLab.Editor.Tests;

public class ProjectReloadTests
{
    private string root = null!;
    private string staging = null!;
    private string manifest = null!;
    private string module = null!;

    [SetUp]
    public void SetUp()
    {
        root = Path.Combine(Path.GetTempPath(), "renderlab-reload-test-" + Guid.NewGuid().ToString("N"));
        staging = Path.Combine(root, "staging");
        Directory.CreateDirectory(staging);
        Directory.CreateDirectory(Path.Combine(root, "Library"));
        module = Path.Combine(root, "Library", "project.dll");
        File.WriteAllText(module, "old");
        manifest = Path.Combine(root, "project.rlproject");
        File.WriteAllText(manifest, """
            {"rendering":{"modules":["Library/project.dll"]},"reload":{"version":1,
             "command":"powershell.exe","arguments":["-NoProfile","-Command",
             "[IO.File]::WriteAllText((Join-Path $env:RENDERLAB_RELOAD_DIR 'new.dll'), 'new')"],
             "artifacts":[{"candidate":"new.dll","module":"Library/project.dll"}]}}
            """);
    }

    [TearDown]
    public void TearDown() => Directory.Delete(root, true);

    [Test]
    public void BuildOnOpenRequiresExplicitProjectDeclaration()
    {
        Assert.That(ProjectReloadPlan.ForOpen(manifest), Is.Null);
        File.WriteAllText(manifest, File.ReadAllText(manifest).Replace("\"version\":1,",
            "\"version\":1,\"buildOnOpen\":true,"));
        Assert.That(ProjectReloadPlan.ForOpen(manifest)!.BuildOnOpen, Is.True);
    }

    [Test]
    public async Task BuildOnOpenPublishesCandidateAfterClosingCurrentSession()
    {
        var plan = ProjectReloadPlan.Load(manifest);
        var closed = false;
        await ProjectReload.BuildAndOpenAsync(plan, () =>
        {
            Assert.That(File.ReadAllText(module), Is.EqualTo("old"));
            closed = true;
        }, _ =>
        {
            Assert.That(closed, Is.True);
            Assert.That(File.ReadAllText(module), Is.EqualTo("new"));
            return Task.CompletedTask;
        }, CancellationToken.None);
        Assert.That(File.ReadAllText(module), Is.EqualTo("new"));
    }

    [Test]
    public void BuildOnOpenRestoresExistingModuleAfterFailedFirstFrame()
    {
        var plan = ProjectReloadPlan.Load(manifest);
        var closes = 0;
        Assert.ThrowsAsync<InvalidOperationException>(async () =>
            await ProjectReload.BuildAndOpenAsync(plan, () => ++closes, _ =>
            {
                Assert.That(File.ReadAllText(module), Is.EqualTo("new"));
                throw new InvalidOperationException("first frame");
            }, CancellationToken.None));
        Assert.That(closes, Is.EqualTo(2));
        Assert.That(File.ReadAllText(module), Is.EqualTo("old"));
    }

    [Test]
    public void BuildOnOpenFailureDoesNotCloseCurrentProject()
    {
        var plan = ProjectReloadPlan.Load(manifest) with { Arguments = ["-NoProfile", "-Command", "exit 7"] };
        var closes = 0;
        Assert.ThrowsAsync<InvalidOperationException>(async () =>
            await ProjectReload.BuildAndOpenAsync(plan, () => ++closes, _ => Task.CompletedTask,
                CancellationToken.None));
        Assert.That(closes, Is.Zero);
        Assert.That(File.ReadAllText(module), Is.EqualTo("old"));
    }

    [Test]
    public void BuildOnOpenRemovesNewModuleAfterFailure()
    {
        File.Delete(module);
        var plan = ProjectReloadPlan.Load(manifest);
        Assert.ThrowsAsync<InvalidOperationException>(async () =>
            await ProjectReload.BuildAndOpenAsync(plan, () => { }, _ =>
                throw new InvalidOperationException("first frame"), CancellationToken.None));
        Assert.That(File.Exists(module), Is.False);
    }

    [Test]
    public async Task BuildPassesEditorConfigurationToProject()
    {
        var plan = ProjectReloadPlan.Load(manifest) with
        {
            Arguments = ["-NoProfile", "-Command",
                "[IO.File]::WriteAllText((Join-Path $env:RENDERLAB_RELOAD_DIR 'new.dll'), $env:RENDERLAB_RELOAD_CONFIGURATION)"]
        };
        await ProjectReload.BuildAsync(plan, staging, CancellationToken.None);
#if DEBUG
        Assert.That(File.ReadAllText(Path.Combine(staging, "new.dll")), Is.EqualTo("Debug"));
#else
        Assert.That(File.ReadAllText(Path.Combine(staging, "new.dll")), Is.EqualTo("Release"));
#endif
    }

    [Test]
    public async Task BuildDoesNotTouchActiveModuleAndActivationUsesCandidate()
    {
        var plan = ProjectReloadPlan.Load(manifest);
        await ProjectReload.BuildAsync(plan, staging, CancellationToken.None);
        Assert.That(File.ReadAllText(module), Is.EqualTo("old"));
        var closeCount = 0;
        var result = await ProjectReload.ActivateAsync(plan, staging, () => ++closeCount,
            _ => { Assert.That(File.ReadAllText(module), Is.EqualTo("new")); return Task.CompletedTask; }, CancellationToken.None);
        Assert.That(result.Error, Is.Null);
        Assert.That(closeCount, Is.EqualTo(1));
        Assert.That(File.ReadAllText(module), Is.EqualTo("new"));
    }

    [Test]
    public async Task FailedFirstFrameRestoresModuleBeforeReopening()
    {
        var plan = ProjectReloadPlan.Load(manifest);
        await ProjectReload.BuildAsync(plan, staging, CancellationToken.None);
        var closeCount = 0;
        var opens = 0;
        var result = await ProjectReload.ActivateAsync(plan, staging, () => ++closeCount, _ =>
        {
            ++opens;
            if (opens == 1) { Assert.That(File.ReadAllText(module), Is.EqualTo("new")); throw new InvalidOperationException("first frame"); }
            Assert.That(File.ReadAllText(module), Is.EqualTo("old"));
            return Task.CompletedTask;
        }, CancellationToken.None);
        Assert.That(result.Error!.Message, Is.EqualTo("first frame"));
        Assert.That(result.Restored, Is.True);
        Assert.That(result.RollbackError, Is.Null);
        Assert.That(closeCount, Is.EqualTo(2));
        Assert.That(opens, Is.EqualTo(2));
    }

    [Test]
    public async Task CancellationAfterReplacementRestoresWithoutReopening()
    {
        var plan = ProjectReloadPlan.Load(manifest);
        await ProjectReload.BuildAsync(plan, staging, CancellationToken.None);
        using var cancellation = new CancellationTokenSource();
        var opens = 0;
        var result = await ProjectReload.ActivateAsync(plan, staging, () => { }, _ =>
        {
            ++opens;
            cancellation.Cancel();
            throw new OperationCanceledException(cancellation.Token);
        }, cancellation.Token);
        Assert.That(result.Error, Is.InstanceOf<OperationCanceledException>());
        Assert.That(result.RollbackError, Is.Null);
        Assert.That(opens, Is.EqualTo(1));
        Assert.That(File.ReadAllText(module), Is.EqualTo("old"));
    }

    [Test]
    public async Task PartialReplacementRestoresEveryModule()
    {
        var plan = ProjectReloadPlan.Load(manifest);
        await ProjectReload.BuildAsync(plan, staging, CancellationToken.None);
        var second = Path.Combine(root, "Library", "second.dll");
        File.WriteAllText(second, "second old");
        File.WriteAllText(Path.Combine(staging, "second.dll"), "second new");
        plan = plan with { Artifacts = [.. plan.Artifacts, new("second.dll", second)] };
        var closes = 0;
        var result = await ProjectReload.ActivateAsync(plan, staging, () =>
        {
            if (++closes == 1) { File.Delete(Path.Combine(staging, "second.dll")); }
        }, _ => Task.CompletedTask, CancellationToken.None);
        Assert.That(result.Error, Is.Not.Null);
        Assert.That(result.Restored, Is.True);
        Assert.That(File.ReadAllText(module), Is.EqualTo("old"));
        Assert.That(File.ReadAllText(second), Is.EqualTo("second old"));
    }

    [Test]
    public async Task FailedRollbackReportsBothErrorsAndLeavesBackup()
    {
        var plan = ProjectReloadPlan.Load(manifest);
        await ProjectReload.BuildAsync(plan, staging, CancellationToken.None);
        var calls = 0;
        var result = await ProjectReload.ActivateAsync(plan, staging, () =>
        {
            if (++calls == 2) { throw new InvalidOperationException("cannot close candidate"); }
        }, _ => throw new InvalidOperationException("first frame"), CancellationToken.None);
        Assert.That(result.Error!.Message, Is.EqualTo("first frame"));
        Assert.That(result.RollbackError!.Message, Is.EqualTo("cannot close candidate"));
        Assert.That(Directory.GetFiles(staging, "0.dll", SearchOption.AllDirectories).Length, Is.EqualTo(1));
    }

    [Test]
    public async Task CancellationStopsBuildProcessImmediately()
    {
        var pidFile = Path.Combine(staging, "pid.txt");
        var plan = ProjectReloadPlan.Load(manifest) with
        {
            Arguments = ["-NoProfile", "-Command",
                "[IO.File]::WriteAllText((Join-Path $env:RENDERLAB_RELOAD_DIR 'pid.txt'), $PID); Start-Sleep -Seconds 20"]
        };
        using var cancellation = new CancellationTokenSource();
        var build = ProjectReload.BuildAsync(plan, staging, cancellation.Token);
        for (var i = 0; i < 100 && !File.Exists(pidFile); ++i) { await Task.Delay(50); }
        Assert.That(File.Exists(pidFile), Is.True, "Build process did not start");
        using var process = System.Diagnostics.Process.GetProcessById(int.Parse(File.ReadAllText(pidFile)));
        cancellation.Cancel();
        Assert.That(process.WaitForExit(5000), Is.True, "Cancelled build process was left running");
        Assert.CatchAsync<OperationCanceledException>(async () => await build);
    }

    [Test]
    public void CancelledBuildLeavesActiveModuleAlone()
    {
        var plan = ProjectReloadPlan.Load(manifest) with { Arguments = ["-NoProfile", "-Command", "Start-Sleep -Seconds 20"] };
        using var cancellation = new CancellationTokenSource(TimeSpan.FromMilliseconds(500));
        Assert.CatchAsync<OperationCanceledException>(async () => await ProjectReload.BuildAsync(plan, staging, cancellation.Token));
        Assert.That(File.ReadAllText(module), Is.EqualTo("old"));
    }

    [Test]
    public void BuildFailureAndUnsafeArtifactDoNotChangeModule()
    {
        var plan = ProjectReloadPlan.Load(manifest) with { Arguments = ["-NoProfile", "-Command", "exit 7"] };
        Assert.ThrowsAsync<InvalidOperationException>(async () => await ProjectReload.BuildAsync(plan, staging, CancellationToken.None));
        Assert.That(File.ReadAllText(module), Is.EqualTo("old"));
        Assert.Throws<InvalidDataException>(() => ProjectReloadPlan.ResolveInside(staging, "../outside.dll"));
        File.WriteAllText(manifest, File.ReadAllText(manifest).Replace("Library/project.dll\"}]", "Library/other.dll\"}]"));
        Assert.Throws<InvalidDataException>(() => ProjectReloadPlan.Load(manifest));
    }
}
