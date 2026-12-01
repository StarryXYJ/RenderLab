using System.Diagnostics;
using System.Text;
using System.Text.Json;

namespace RenderLab.Editor.Services;

internal sealed record ReloadArtifact(string Candidate, string Module);
internal sealed record ProjectReloadPlan(string Root, string Command, string[] Arguments, ReloadArtifact[] Artifacts)
{
    internal string[] WatchDirectories { get; init; } = [];
    internal bool BuildOnOpen { get; init; }
    internal static ProjectReloadPlan Load(string project)
    {
        var root = Path.GetDirectoryName(Path.GetFullPath(project))!;
        using var document = JsonDocument.Parse(File.ReadAllText(project));
        var data = document.RootElement;
        if (!data.TryGetProperty("reload", out var reload) || reload.GetProperty("version").GetInt32() != 1)
        { throw new InvalidDataException("This project does not declare a version 1 reload build."); }
        var command = reload.GetProperty("command").GetString();
        if (string.IsNullOrWhiteSpace(command)) { throw new InvalidDataException("Reload build command is missing."); }
        var args = reload.GetProperty("arguments").EnumerateArray().Select(value =>
            value.GetString() ?? throw new InvalidDataException("Invalid reload build argument.")).ToArray();
        var modules = data.GetProperty("rendering").GetProperty("modules").EnumerateArray()
            .Select(value => ResolveInside(root, value.GetString()!)).ToHashSet(StringComparer.OrdinalIgnoreCase);
        var artifacts = reload.GetProperty("artifacts").EnumerateArray().Select(value =>
        {
            var candidate = value.GetProperty("candidate").GetString();
            var module = ResolveInside(root, value.GetProperty("module").GetString()!);
            if (string.IsNullOrWhiteSpace(candidate) || !modules.Contains(module))
            { throw new InvalidDataException("Reload artifact must name a declared project module."); }
            // Validate the relative path now; it will be resolved against the unique build directory.
            _ = ResolveInside(root, candidate);
            return new ReloadArtifact(candidate, module);
        }).ToArray();
        if (artifacts.Length == 0 || artifacts.Length > 64 ||
            artifacts.Select(item => item.Module).Distinct(StringComparer.OrdinalIgnoreCase).Count() != artifacts.Length ||
            artifacts.Select(item => item.Candidate).Distinct(StringComparer.OrdinalIgnoreCase).Count() != artifacts.Length)
        { throw new InvalidDataException("Reload artifacts must be nonempty and unique."); }
        var watch = reload.TryGetProperty("watch", out var watchJson)
            ? watchJson.EnumerateArray().Select(value => ResolveInside(root, value.GetString()!)).ToArray()
            : [];
        if (watch.Length > 16 || watch.Distinct(StringComparer.OrdinalIgnoreCase).Count() != watch.Length)
        { throw new InvalidDataException("Reload watch directories must be unique and limited to 16."); }
        var buildOnOpen = reload.TryGetProperty("buildOnOpen", out var buildOnOpenJson) &&
            buildOnOpenJson.GetBoolean();
        return new(root, command, args, artifacts) { WatchDirectories = watch, BuildOnOpen = buildOnOpen };
    }

    internal static ProjectReloadPlan? ForOpen(string project)
    {
        using var document = JsonDocument.Parse(File.ReadAllText(project));
        if (!document.RootElement.TryGetProperty("reload", out var reload) ||
            !reload.TryGetProperty("buildOnOpen", out var enabled) || !enabled.GetBoolean()) { return null; }
        return Load(project);
    }

    internal static string ResolveInside(string root, string relative)
    {
        if (string.IsNullOrWhiteSpace(relative) || Path.IsPathRooted(relative))
        { throw new InvalidDataException("Reload artifact path must be relative."); }
        var basePath = Path.GetFullPath(root).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar) + Path.DirectorySeparatorChar;
        var path = Path.GetFullPath(relative, basePath);
        if (!path.StartsWith(basePath, StringComparison.OrdinalIgnoreCase))
        { throw new InvalidDataException("Reload artifact path escapes its directory."); }
        return path;
    }
}

internal sealed record ProjectReloadResult(Exception? Error, Exception? RollbackError, bool Restored);

internal static class ProjectReload
{
    // The project command writes only candidates into this directory; active modules are untouched.
    internal static async Task BuildAsync(ProjectReloadPlan plan, string staging, CancellationToken token)
    {
        var start = new ProcessStartInfo(plan.Command)
        {
            WorkingDirectory = plan.Root,
            UseShellExecute = false,
            CreateNoWindow = false,
            WindowStyle = ProcessWindowStyle.Hidden,
            RedirectStandardOutput = true,
            RedirectStandardError = true
        };
        foreach (var argument in plan.Arguments) { start.ArgumentList.Add(argument); }
        start.Environment["RENDERLAB_RELOAD_DIR"] = staging;
#if DEBUG
        start.Environment["RENDERLAB_RELOAD_CONFIGURATION"] = "Debug";
#else
        start.Environment["RENDERLAB_RELOAD_CONFIGURATION"] = "Release";
#endif
        var nativeBuildInfo = Path.Combine(AppContext.BaseDirectory, "renderlab-native-build.txt");
        if (File.Exists(nativeBuildInfo))
        {
            var nativeBuildDirectory = File.ReadAllText(nativeBuildInfo).Trim();
            if (!string.IsNullOrEmpty(nativeBuildDirectory))
            { start.Environment["RENDERLAB_EDITOR_NATIVE_DIR"] = nativeBuildDirectory; }
        }
        using var process = Process.Start(start) ?? throw new InvalidOperationException("Could not start the project build.");
        using var cancellationRegistration = token.Register(() =>
        {
            try { if (!process.HasExited) { process.Kill(entireProcessTree: true); } }
            catch (InvalidOperationException) { }
            catch (System.ComponentModel.Win32Exception) { }
        });
        var stdout = CaptureAsync(process.StandardOutput);
        var stderr = CaptureAsync(process.StandardError);
        try { await process.WaitForExitAsync(token); }
        catch (OperationCanceledException)
        {
            try { if (!process.HasExited) { process.Kill(entireProcessTree: true); } }
            catch (InvalidOperationException) { }
            catch (System.ComponentModel.Win32Exception) { }
            await process.WaitForExitAsync(CancellationToken.None);
            await Task.WhenAll(stdout, stderr);
            throw;
        }
        var output = (await stdout) + (await stderr);
        token.ThrowIfCancellationRequested();
        if (process.ExitCode != 0)
        { throw new InvalidOperationException($"Project build failed (exit {process.ExitCode}).\n{output}"); }
        foreach (var artifact in plan.Artifacts)
        {
            var candidate = ProjectReloadPlan.ResolveInside(staging, artifact.Candidate);
            if (!File.Exists(candidate)) { throw new FileNotFoundException("Project build did not produce a declared candidate.", candidate); }
        }
    }

    // Build before detaching the current project. Restore all prior modules if opening fails.
    internal static async Task BuildAndOpenAsync(ProjectReloadPlan plan, Action close,
        Func<CancellationToken, Task> open, CancellationToken token)
    {
        var staging = Directory.CreateTempSubdirectory("renderlab-project-open-").FullName;
        var preserveStaging = false;
        try
        {
            await BuildAsync(plan, staging, token);
            token.ThrowIfCancellationRequested();
            var backups = new List<(string Module, string? Backup)>();
            foreach (var (artifact, index) in plan.Artifacts.Select((value, index) => (value, index)))
            {
                var backup = Path.Combine(staging, $"original-{index}.dll");
                if (File.Exists(artifact.Module)) { File.Copy(artifact.Module, backup); }
                backups.Add((artifact.Module, File.Exists(backup) ? backup : null));
            }
            close();
            try
            {
                token.ThrowIfCancellationRequested();
                foreach (var artifact in plan.Artifacts)
                {
                    Directory.CreateDirectory(Path.GetDirectoryName(artifact.Module)!);
                    File.Copy(ProjectReloadPlan.ResolveInside(staging, artifact.Candidate), artifact.Module, true);
                }
                await open(token);
                token.ThrowIfCancellationRequested();
            }
            catch (Exception error)
            {
                try
                {
                    close();
                    foreach (var (module, backup) in backups)
                    {
                        if (backup is null) { File.Delete(module); }
                        else { File.Copy(backup, module, true); }
                    }
                }
                catch (Exception rollback)
                {
                    preserveStaging = true;
                    throw new InvalidOperationException($"Project open failed and rollback failed; backups retained at {staging}.",
                        new AggregateException(error, rollback));
                }
                throw;
            }
        }
        finally
        {
            if (!preserveStaging) { Directory.Delete(staging, true); }
        }
    }

    private static async Task<string> CaptureAsync(StreamReader reader)
    {
        var result = new StringBuilder();
        var buffer = new char[4096];
        int count;
        while ((count = await reader.ReadAsync(buffer)) != 0)
        {
            // Retain the tail, where compiler diagnostics normally appear, while draining the pipe.
            result.Append(buffer, 0, count);
            if (result.Length > 32768) { result.Remove(0, result.Length - 32768); }
        }
        return result.ToString();
    }

    // The caller must close the viewport before replacing a module, and before restoring on failure.
    internal static async Task<ProjectReloadResult> ActivateAsync(ProjectReloadPlan plan, string staging,
        Action close, Func<CancellationToken, Task> open, CancellationToken token)
    {
        var backup = Path.Combine(staging, ".backup-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(backup);
        var originals = new List<(string Module, string Backup)>();
        foreach (var (artifact, index) in plan.Artifacts.Select((value, index) => (value, index)))
        {
            var candidate = ProjectReloadPlan.ResolveInside(staging, artifact.Candidate);
            if (!File.Exists(candidate)) { throw new FileNotFoundException("Reload candidate is missing.", candidate); }
            var saved = Path.Combine(backup, index + ".dll");
            File.Copy(artifact.Module, saved);
            originals.Add((artifact.Module, saved));
        }
        token.ThrowIfCancellationRequested();
        try
        {
            close();
            token.ThrowIfCancellationRequested();
            foreach (var artifact in plan.Artifacts)
            { File.Copy(ProjectReloadPlan.ResolveInside(staging, artifact.Candidate), artifact.Module, true); }
            await open(token);
            token.ThrowIfCancellationRequested();
            return new(null, null, false);
        }
        catch (Exception error)
        {
            try
            {
                close();
                foreach (var (module, saved) in originals) { File.Copy(saved, module, true); }
                if (!token.IsCancellationRequested) { await open(token); }
                return new(error, null, !token.IsCancellationRequested);
            }
            catch (Exception rollback) { return new(error, rollback, false); }
        }
    }
}
