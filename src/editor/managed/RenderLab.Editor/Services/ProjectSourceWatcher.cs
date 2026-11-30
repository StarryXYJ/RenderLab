using System.Diagnostics;

namespace RenderLab.Editor.Services;

/// <summary>Tracks relevant project source changes; all scheduling remains on the UI thread.</summary>
internal sealed class ProjectSourceWatcher : IDisposable
{
    private static readonly HashSet<string> Extensions = new(StringComparer.OrdinalIgnoreCase)
        { ".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inl", ".cmake" };
    private readonly List<FileSystemWatcher> watchers = [];
    private readonly object gate = new();
    private long revision, accepted, lastChange;
    private string? error;

    internal ProjectSourceWatcher(IEnumerable<string> directories)
    {
        try
        {
            foreach (var directory in directories)
            {
                var watcher = new FileSystemWatcher(directory)
                {
                    IncludeSubdirectories = true,
                    NotifyFilter = NotifyFilters.FileName | NotifyFilters.DirectoryName |
                                   NotifyFilters.LastWrite | NotifyFilters.Size
                };
                watcher.Changed += OnChanged;
                watcher.Created += OnChanged;
                watcher.Deleted += OnChanged;
                watcher.Renamed += OnRenamed;
                watcher.Error += OnError;
                watchers.Add(watcher);
                watcher.EnableRaisingEvents = true;
            }
        }
        catch { Dispose(); throw; }
    }

    private static bool Relevant(string path) =>
        Path.GetFileName(path).Equals("CMakeLists.txt", StringComparison.OrdinalIgnoreCase) ||
        Extensions.Contains(Path.GetExtension(path)) || string.IsNullOrEmpty(Path.GetExtension(path));
    private void OnChanged(object sender, FileSystemEventArgs args)
    {
        if (Relevant(args.FullPath)) { Changed(); }
    }
    private void OnRenamed(object sender, RenamedEventArgs args)
    {
        if (Relevant(args.FullPath) || Relevant(args.OldFullPath)) { Changed(); }
    }
    private void OnError(object sender, ErrorEventArgs args)
    {
        lock (gate) { error = args.GetException().Message; }
        // An overflow may hide changes, so conservatively request another build.
        Changed();
    }
    private void Changed()
    {
        lock (gate) { ++revision; lastChange = Stopwatch.GetTimestamp(); }
    }
    internal string? TakeError()
    {
        lock (gate) { var result = error; error = null; return result; }
    }
    internal long BeginBuild()
    {
        lock (gate) { accepted = revision; return revision; }
    }
    internal bool ChangedSince(long previous)
    {
        lock (gate) { return revision != previous; }
    }
    internal bool Ready(TimeSpan quietPeriod)
    {
        lock (gate)
        {
            return revision != accepted && Stopwatch.GetElapsedTime(lastChange) >= quietPeriod;
        }
    }
    public void Dispose()
    {
        foreach (var watcher in watchers) { watcher.Dispose(); }
        watchers.Clear();
    }
}
