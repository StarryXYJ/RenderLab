using System.Text.Json;

namespace RenderLab.Editor.Services;

internal sealed record ProjectSwitchResult(Exception? TargetError, Exception? RollbackError, bool Restored);

internal static class ProjectSwitchTransaction
{
    internal static string ValidateProject(string project)
    {
        var path = Path.GetFullPath(project);
        if (!string.Equals(Path.GetExtension(path), ".rlproject", StringComparison.OrdinalIgnoreCase))
        { throw new ArgumentException("Select a .rlproject file."); }
        using var json = JsonDocument.Parse(File.ReadAllText(path));
        if (json.RootElement.ValueKind != JsonValueKind.Object ||
            !json.RootElement.TryGetProperty("startScene", out var scene) || scene.ValueKind != JsonValueKind.String ||
            string.IsNullOrWhiteSpace(scene.GetString()))
        { throw new ArgumentException("The project does not contain a valid startScene."); }
        return path;
    }

    internal static async Task<ProjectSwitchResult> RunAsync(string target, string? previous,
        Func<string, CancellationToken, Task> open, CancellationToken cancellation)
    {
        try
        {
            await open(target, cancellation);
            cancellation.ThrowIfCancellationRequested();
            return new(null, null, false);
        }
        catch (OperationCanceledException) when (cancellation.IsCancellationRequested) { throw; }
        catch (Exception error)
        {
            if (previous is null) { return new(error, null, false); }
            try
            {
                await open(previous, cancellation);
                cancellation.ThrowIfCancellationRequested();
                return new(error, null, true);
            }
            catch (OperationCanceledException) when (cancellation.IsCancellationRequested) { throw; }
            catch (Exception rollback) { return new(error, rollback, false); }
        }
    }
}
