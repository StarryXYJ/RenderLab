using Avalonia.Controls;
using Avalonia.Platform.Storage;
using Avalonia;
using Avalonia.Interactivity;
using Avalonia.Data;
using Avalonia.Threading;
using Avalonia.VisualTree;
using RenderLab.Editor.Docking;
using Microsoft.Extensions.Logging;
using RenderLab.Editor.Controls;
using RenderLab.Editor.Services;
using RenderLab.Editor.ViewModels;
using RenderLab.Editor.Configuration;
using RenderLab.Editor.Diagnostics;
using RenderLab.Editor.Interop;

namespace RenderLab.Editor.Views;

public partial class MainWindow : Window
{
    private NativeViewportService? viewportService;
    private ProjectSession? projectSession;
    private readonly ProjectSessionFactory? sessions;
    private readonly RecentProjects? recent;
    private readonly LogViewModel? logModel;
    private CancellationTokenSource? projectSwitch;
    private TaskCompletionSource? firstFrame;
    private string? expectedReloadPipelineId;
    private ProjectSourceWatcher? sourceWatcher;
    private string? watchedProject;
    private bool initialRecorded, projectReady;
    private SmokeTest? smoke;
    private ViewportBenchmark? benchmark;
    private WorkbenchSoak? soak;
    private RenderSettingsView settings = null!;
    private ContentControl? viewportContainer;
    private string layoutPath = "";
    private EditorOptions? options;
    private readonly ILogger? logger;
    private bool closingWindow;
    private IDisposable? dragWatch;
    private readonly HashSet<Dock.Avalonia.Controls.DockControl> draggingDocks = [];
    private bool draggingWindow;
    private readonly DispatcherTimer logStatusTimer = new() { Interval = TimeSpan.FromMilliseconds(250) };
    private readonly DispatcherTimer observationTimer = new() { Interval = TimeSpan.FromMilliseconds(500) };
    private readonly DispatcherTimer reloadTimer = new() { Interval = TimeSpan.FromMilliseconds(250) };
    internal WorkbenchDockFactory Docks { get; private set; } = null!;
    internal RenderGraphViewModel GraphModel { get; private set; } = null!;
    internal ProfilerViewModel ProfilerModel { get; private set; } = null!;
    internal NativeViewportService ViewportService => viewportService!;
    internal RenderViewportHost Viewport { get; private set; } = null!;
    internal MainWindowViewModel ViewModel => (MainWindowViewModel)DataContext!;
    internal TextBox FocusBox
    {
        get
        {
            if (options?.Smoke == true) { settings.FindControl<Expander>("HostDiagnostics")!.IsExpanded = true; }
            return settings.FindControl<TextBox>("ManagedInput")!;
        }
    }
    internal ComboBox PipelinePicker => settings.FindControl<ComboBox>("PipelineSelector")!;
    internal Slider ExposureSlider => settings.FindControl<Slider>("ExposureControl")!;
    internal Button PauseButton => this.FindControl<Button>("PauseAction")!;
    internal Button ResetButton => this.FindControl<Button>("ResetAction")!;
    internal Button RecreateButton => settings.FindControl<Button>("RecreateAction")!;
    internal IReadOnlyList<CloseReport> CloseReports => viewportService!.CloseReports;
    internal event Action<ViewportStats>? StatsUpdated;

    // The previewer loads XAML without creating native rendering resources.
    public MainWindow() => InitializeComponent();

    public MainWindow(ProjectSessionFactory sessions, StartupOptions startup, RecentProjects recent,
        LogViewModel logModel, ILogger<MainWindow> logger) : this()
    {
        this.sessions = sessions;
        this.recent = recent;
        this.logModel = logModel;
        this.logger = logger;
        logStatusTimer.Tick += (_, _) => UpdateLogStatus();
        Opened += (_, _) => { logStatusTimer.Start(); reloadTimer.Start(); };
        reloadTimer.Tick += async (_, _) =>
        {
            var watcher = sourceWatcher;
            if (watcher?.TakeError() is { } error)
            {
                ReloadStatus.Text = "Source watcher error — see Log";
                logger.LogWarning("Project source watcher: {Error}", error);
            }
            if (watcher is not null && watcher.Ready(TimeSpan.FromMilliseconds(750)) &&
                projectSwitch is null && projectReady && viewportService?.DeviceSwitch.Busy == false)
            { await ReloadProject(automatic: true); }
        };
        observationTimer.Tick += (_, _) => { if (options?.Observation == "graph") { GraphModel.Refresh(); } else { ProfilerModel.Refresh(); } };
        Opened += (_, _) => { if (options?.Observation is "graph" or "readback") { observationTimer.Start(); } };
        Closing += (_, _) =>
        {
            closingWindow = true;
            projectSwitch?.Cancel();
            DetachProject();
        };
        Closed += (_, _) =>
        {
            dragWatch?.Dispose();
            logStatusTimer.Stop();
            observationTimer.Stop();
            reloadTimer.Stop();
            sourceWatcher?.Dispose();
            sourceWatcher = null;
        };
        dragWatch = Dock.Avalonia.Controls.DockControl.IsDraggingDockProperty.Changed.AddClassHandler<Dock.Avalonia.Controls.DockControl>((control, args) => { if (control.IsDraggingDock) { draggingDocks.Add(control); } else { draggingDocks.Remove(control); } UpdateDragging(); });
        var startupPlan = ProjectReloadPlan.ForOpen(startup.Value.Project);
        if (startupPlan is null)
        {
            AttachProject(startup.Value.Project);
            RefreshRecent();
            StartDiagnostics();
        }
        else
        {
            options = startup.Value;
            Opened += async (_, _) => await StartInitialProject(startupPlan, startup.Value.Project);
        }
    }

    private void StartDiagnostics()
    {
        if (options!.Smoke && smoke is null) { smoke = new SmokeTest(this, options); }
        else if (options.BenchmarkSeconds > 0 && benchmark is null) { benchmark = new ViewportBenchmark(this, viewportService!, options); }
        else if (options.SoakSeconds > 0 && soak is null) { soak = new WorkbenchSoak(this, viewportService!, options); }
    }

    private async Task StartInitialProject(ProjectReloadPlan plan, string project)
    {
        if (closingWindow) { return; }
        projectSwitch = new CancellationTokenSource();
        var token = projectSwitch.Token;
        FileMenu.IsEnabled = false;
        SetProjectControlsEnabled(false);
        ReloadStatus.Text = "Building project…";
        try
        {
            await ProjectReload.BuildAndOpenAsync(plan, DetachProject,
                cancellation => OpenProjectSession(project, null, cancellation, initial: true), token);
            ReloadStatus.Text = "Project built";
            RefreshRecent();
        }
        catch (OperationCanceledException) when (token.IsCancellationRequested) { }
        catch (Exception error)
        {
            logger?.LogError(error, "Cannot build or open startup project");
            if (options is { Smoke: true } or { BenchmarkSeconds: > 0 } or { SoakSeconds: > 0 })
            {
                EditorDiagnostics.WriteError(options, error);
            }
            else if (!closingWindow) { await ShowProjectError("Cannot open project", error.Message); }
            if (!closingWindow) { Close(); }
        }
        finally
        {
            firstFrame = null;
            projectSwitch.Dispose(); projectSwitch = null;
            if (!closingWindow) { FileMenu.IsEnabled = true; SetProjectControlsEnabled(projectSession is not null); }
        }
    }

    private void AttachProject(string project, DeviceSelection? device = null, string? sceneId = null)
    {
        projectSession = sessions!.Create(project, device, sceneId);
        options = projectSession.Options;
        var viewportService = projectSession.Viewport;
        viewportService.InitializeScenes();
        projectSession.Settings.InitializeScene(viewportService.SceneId!);
        var viewModel = projectSession.ViewModel;
        viewModel.ProjectSettings = projectSession.SettingsViewModel;
        var scene = viewportService.Scenes.Scenes.First(entry => entry.Id == viewportService.SceneId);
        viewModel.SceneName = Path.GetFileNameWithoutExtension(project) + " / " + Path.GetFileNameWithoutExtension(scene.Path);
        this.viewportService = viewportService;
        DataContext = viewModel;
        initialRecorded = false;
        projectReady = false;
        GraphModel = new RenderGraphViewModel(viewportService);
        ProfilerModel = new ProfilerViewModel(viewportService, GraphModel);
        Docks = new WorkbenchDockFactory(new()
        {
            ["Scene"] = CreateSceneView,
            ["Settings"] = () => settings = new RenderSettingsView { DataContext = viewModel },
            ["Render Graph"] = () => new RenderGraphView { DataContext = GraphModel },
            ["Profiler"] = () => new ProfilerView { DataContext = ProfilerModel },
            ["Log"] = () => new LogView { DataContext = logModel }
        }, logger!);
        Workbench.Factory = Docks;
        ProfilerModel.GraphRequested += () => Docks.Show("Render Graph");
        Workbench.InitializeFactory = false;
        Workbench.InitializeLayout = false;
        var settingsRoot = viewportService.UserSettingsPath;
        layoutPath = Path.Combine(settingsRoot, "layout.json");
        Docks.UseLayout(Docks.CreateLayout());
        if (!options.Smoke && !options.Isolated && options.BenchmarkSeconds == 0 && options.SoakSeconds == 0) { LoadLayout(); }
        Workbench.Layout = Docks.Root;
        Docks.WindowMoveDragBegin += (_, _) => { draggingWindow = true; UpdateDragging(); };
        Docks.WindowMoveDragEnd += (_, _) => { draggingWindow = false; UpdateDragging(); };
        Docks.DockableClosed += (_, _) => RefreshMenus();
        Docks.DockableAdded += (_, _) => RefreshMenus();
        viewportService.RecreateRequested += RecreateViewport;
        viewportService.StatsUpdated += ForwardStats;
        viewportService.Failed += OnViewportFailure;
        RefreshScenes();
        RefreshMenus();
        ConfigureSourceWatcher(project);
    }

    private void ConfigureSourceWatcher(string project)
    {
        var path = Path.GetFullPath(project);
        if (string.Equals(path, watchedProject, StringComparison.OrdinalIgnoreCase)) { return; }
        sourceWatcher?.Dispose();
        sourceWatcher = null;
        watchedProject = path;
        ReloadStatus.Text = "";
        try
        {
            using var document = System.Text.Json.JsonDocument.Parse(File.ReadAllText(path));
            if (!document.RootElement.TryGetProperty("reload", out var reload) ||
                !reload.TryGetProperty("watch", out _)) { return; }
            var plan = ProjectReloadPlan.Load(path);
            if (plan.WatchDirectories.Length != 0)
            {
                sourceWatcher = new ProjectSourceWatcher(plan.WatchDirectories);
                logger?.LogInformation("Watching project C++ sources for automatic reload");
            }
        }
        catch (Exception error)
        {
            ReloadStatus.Text = "Auto reload unavailable — see Log";
            logger?.LogWarning(error, "Project source watching is unavailable");
        }
    }

    private void RefreshScenes()
    {
        var service = viewportService!;
        OpenSceneMenu.ItemsSource = service.Scenes.Scenes.Select(scene =>
        {
            var item = new MenuItem { Header = (scene.Id == service.SceneId ? "✓ " : "") + scene.Path };
            item.Click += async (_, _) => await SwitchScene(scene.Id);
            return item;
        }).ToArray();
    }

    private void DetachProject()
    {
        if (projectSession is null) { return; }
        viewportService?.CancelSwitch();
        settings?.ReleaseProjectSettings();
        if (Docks is not null)
        {
            if (projectReady)
            {
                try { Directory.CreateDirectory(Path.GetDirectoryName(layoutPath)!); File.WriteAllText(layoutPath, Docks.Serialize()); }
                catch (Exception error) { logger?.LogWarning(error, "Saving layout failed"); }
            }
            Viewport?.CloseViewport();
            Docks.CloseFloatingWindows();
            Workbench.Layout = null;
        }
        if (viewportService is not null)
        {
            viewportService.RecreateRequested -= RecreateViewport;
            viewportService.StatsUpdated -= ForwardStats;
            viewportService.Failed -= OnViewportFailure;
        }
        DataContext = null;
        settings = null!;
        viewportContainer = null;
        Viewport = null!;
        projectSession.Dispose();
        projectSession = null;
        viewportService = null;
        Docks = null!;
    }

    private async void NewProject(object? sender, RoutedEventArgs args)
    {
        if (projectSwitch is not null || closingWindow) { return; }
        var file = await StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions
        {
            Title = "Create RenderLab project", SuggestedFileName = "NewProject.rlproject",
            DefaultExtension = "rlproject",
            FileTypeChoices = [new FilePickerFileType("RenderLab project") { Patterns = ["*.rlproject"] }]
        });
        var path = file?.TryGetLocalPath();
        if (path is null || closingWindow || projectSwitch is not null) { return; }
        try
        {
            ProjectCreation.CreateProject(path);
            await SwitchProject(path);
        }
        catch (Exception error) { await ShowProjectError("Cannot create project", error.Message); }
    }

    private async void NewScene(object? sender, RoutedEventArgs args)
    {
        if (projectSwitch is not null || closingWindow || options is null || viewportService is null) { return; }
        var project = options.Project;
        try
        {
            var assets = ProjectCreation.AssetsDirectory(project);
            var defaultDirectory = Path.Combine(assets, "Scenes");
            Directory.CreateDirectory(defaultDirectory);
            var folder = await StorageProvider.TryGetFolderFromPathAsync(new Uri(defaultDirectory));
            var file = await StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions
            {
                Title = "Create scene", SuggestedFileName = "NewScene.scene", DefaultExtension = "scene",
                SuggestedStartLocation = folder,
                FileTypeChoices = [new FilePickerFileType("RenderLab scene") { Patterns = ["*.scene"] }]
            });
            var path = file?.TryGetLocalPath();
            if (path is null || closingWindow || projectSwitch is not null || options?.Project != project || viewportService is null) { return; }
            var sceneId = ProjectCreation.CreateScene(assets, path);
            viewportService.RefreshScenes();
            RefreshScenes();
            await SwitchScene(sceneId);
        }
        catch (Exception error) { if (!closingWindow) { await ShowProjectError("Cannot create scene", error.Message); } }
    }

    private async void OpenProject(object? sender, RoutedEventArgs args)
    {
        var files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "Open RenderLab project", AllowMultiple = false,
            FileTypeFilter = [new FilePickerFileType("RenderLab project") { Patterns = ["*.rlproject"] }]
        });
        if (files.Count == 0) { return; }
        var path = files[0].TryGetLocalPath();
        if (path is not null) { await SwitchProject(path); }
    }

    private async void BuildAndReloadProject(object? sender, RoutedEventArgs args) => await ReloadProject(automatic: false);

    private async Task ReloadProject(bool automatic)
    {
        if (projectSwitch is not null || closingWindow || projectSession is null ||
            viewportService is null || options is null) { return; }
        if (!projectReady || viewportService.DeviceSwitch.Busy)
        { await ShowProjectError("Cannot reload project", "Wait for the project and graphics device to finish opening."); return; }
        var project = options.Project;
        var scene = viewportService.SceneId;
        var device = viewportService.DeviceSwitch.Current;
        var pipelineId = viewportService.AppliedPipelineId;
        var watcher = sourceWatcher;
        var sourceRevision = watcher?.BeginBuild() ?? 0;
        ProjectReloadPlan plan;
        try { plan = ProjectReloadPlan.Load(project); }
        catch (Exception error)
        {
            ReloadStatus.Text = "Reload configuration error — see Log";
            logger?.LogWarning(error, "Cannot load project reload configuration");
            if (!automatic) { await ShowProjectError("Cannot reload project", error.Message); }
            return;
        }
        projectSwitch = new CancellationTokenSource();
        var token = projectSwitch.Token;
        FileMenu.IsEnabled = false;
        SetProjectControlsEnabled(false);
        string? staging = null;
        var preserveStaging = false;
        try
        {
            staging = Directory.CreateTempSubdirectory("renderlab-project-reload-").FullName;
            ReloadStatus.Text = "Building project…";
            logger?.LogInformation("Building project reload candidates in {Directory}", staging);
            await ProjectReload.BuildAsync(plan, staging, token);
            if (watcher?.ChangedSince(sourceRevision) == true)
            {
                ReloadStatus.Text = "Sources changed; rebuilding…";
                logger?.LogInformation("Project sources changed during build; discarding candidate and rebuilding");
                return;
            }
            expectedReloadPipelineId = pipelineId;
            var result = await ProjectReload.ActivateAsync(plan, staging, DetachProject,
                cancellation => OpenProjectSession(project, device, cancellation, scene), token);
            if (result.Error is not null)
            {
                ReloadStatus.Text = "Project reload failed — see Log";
                logger?.LogWarning(result.Error, "Project reload failed; restored={Restored}", result.Restored);
                if (result.RollbackError is not null)
                {
                    preserveStaging = true;
                    logger?.LogError(result.RollbackError, "Project reload rollback failed; backups retained at {Directory}", staging);
                }
                if (!closingWindow && (!automatic || result.RollbackError is not null) &&
                    result.Error is not OperationCanceledException)
                {
                    var message = result.Error.Message;
                    if (result.Restored) { message += "\n\nPrevious project reopened."; }
                    if (result.RollbackError is not null)
                    { message += $"\n\nRecovery failed: {result.RollbackError.Message}\nBackups retained at {staging}."; }
                    await ShowProjectError("Cannot reload project", message);
                }
            }
            else { ReloadStatus.Text = "Project reloaded"; logger?.LogInformation("Project reloaded after successful first frame"); }
        }
        catch (OperationCanceledException) when (token.IsCancellationRequested) { }
        catch (Exception error)
        {
            ReloadStatus.Text = "Project build failed — see Log";
            logger?.LogWarning(error, "Project build or reload failed");
            if (!closingWindow && !automatic)
            {
                var message = error.Message;
                if (message.Length > 2000) { message = "Project build failed. Last output:\n" + message[^2000..] + "\n\nSee Log for more output."; }
                await ShowProjectError("Cannot build project", message);
            }
        }
        finally
        {
            if (staging is not null && !preserveStaging)
            {
                try { Directory.Delete(staging, true); }
                catch (Exception error) { logger?.LogWarning(error, "Cannot remove reload directory {Directory}", staging); }
            }
            firstFrame = null;
            expectedReloadPipelineId = null;
            projectSwitch.Dispose(); projectSwitch = null;
            if (!closingWindow) { FileMenu.IsEnabled = true; SetProjectControlsEnabled(projectSession is not null); }
        }
    }

    private void ClearRecentProjects(object? sender, RoutedEventArgs args) { recent!.Clear(); RefreshRecent(); }

    private void RefreshRecent()
    {
        if (recent is null) { return; }
        var entries = new List<MenuItem>();
        foreach (var path in recent.Items)
        {
            var item = new MenuItem { Header = Path.GetFileNameWithoutExtension(path) };
            ToolTip.SetTip(item, path);
            item.Click += async (_, _) => await SwitchProject(path);
            entries.Add(item);
        }
        if (entries.Count == 0) { entries.Add(new MenuItem { Header = "No recent projects", IsEnabled = false }); }
        RecentMenu.ItemsSource = entries;
    }

    private async Task SwitchProject(string project)
    {
        if (projectSwitch is not null || closingWindow) { return; }
        string target;
        try { target = ProjectSwitchTransaction.ValidateProject(project); }
        catch (Exception error)
        {
            if (!File.Exists(project)) { recent!.Remove(project); RefreshRecent(); }
            await ShowProjectError("Cannot open project", error.Message);
            return;
        }
        if (options is not null && projectSession is not null && string.Equals(target, options.Project, StringComparison.OrdinalIgnoreCase)) { return; }
        ProjectReloadPlan? buildPlan;
        try { buildPlan = ProjectReloadPlan.ForOpen(target); }
        catch (Exception error) { await ShowProjectError("Cannot open project", error.Message); return; }
        var previous = projectSession?.Options.Project;
        var previousScene = viewportService?.SceneId;
        var device = viewportService?.DeviceSwitch.Current;
        var targetDetached = false;
        async Task BuildTarget(ProjectReloadPlan plan, string path, CancellationToken cancellation)
        {
            ReloadStatus.Text = "Building project…";
            try
            {
                await ProjectReload.BuildAndOpenAsync(plan,
                    () => { targetDetached = true; DetachProject(); },
                    token => OpenProjectSession(path, device, token), cancellation);
                ReloadStatus.Text = "Project built";
            }
            catch (Exception error)
            {
                logger?.LogWarning(error, "Project build or open failed");
                ReloadStatus.Text = "Project build or open failed — see Log";
                throw;
            }
        }
        await SwitchSession(target, previous, "project", (path, cancellation) =>
        {
            if (string.Equals(path, target, StringComparison.OrdinalIgnoreCase))
            {
                if (buildPlan is not null)
                {
                    return BuildTarget(buildPlan, path, cancellation);
                }
                targetDetached = true;
                return OpenProjectSession(path, device, cancellation);
            }
            return targetDetached ? OpenProjectSession(path, device, cancellation, previousScene)
                                  : Task.CompletedTask;
        });
    }

    private async Task OpenProjectSession(string path, DeviceSelection? device, CancellationToken token, string? sceneId = null, bool initial = false)
    {
        DetachProject();
        token.ThrowIfCancellationRequested();
        firstFrame = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
        try
        {
            AttachProject(path, device, sceneId);
            if (initial) { StartDiagnostics(); }
            Docks.Show("Scene");
            await firstFrame.Task.WaitAsync(TimeSpan.FromSeconds(120), token);
        }
        catch (Exception error) when (error is not OperationCanceledException && sceneId is null &&
            viewportService?.SceneId is { } selected && selected != viewportService.Scenes.StartScene)
        {
            var fallback = viewportService!.Scenes.StartScene;
            logger?.LogWarning(error, "Saved scene failed; reopening project start scene");
            await OpenProjectSession(path, device, token, fallback, initial);
        }
    }

    private async Task SwitchScene(string target)
    {
        if (projectSwitch is not null || closingWindow || viewportService is null || options is null ||
            target == viewportService.SceneId) { return; }
        var project = options.Project;
        var previous = viewportService.SceneId;
        var device = viewportService.DeviceSwitch.Current;
        await SwitchSession(target, previous, "scene",
            (id, cancellation) => OpenProjectSession(project, device, cancellation, id));
    }

    private async Task SwitchSession(string target, string? previous, string kind,
        Func<string, CancellationToken, Task> open)
    {
        if (viewportService?.DeviceSwitch.Busy == true)
        { await ShowProjectError($"Cannot open {kind}", "Wait for the graphics device switch to finish."); return; }
        projectSwitch = new CancellationTokenSource();
        var token = projectSwitch.Token;
        FileMenu.IsEnabled = false;
        SetProjectControlsEnabled(false);
        try
        {
            var result = await ProjectSwitchTransaction.RunAsync(target, previous, open, token);
            if (result.TargetError is not null)
            {
                var message = result.TargetError.Message;
                if (result.Restored) { message += $"\n\nPrevious {kind} reopened."; }
                else
                {
                    DetachProject();
                    if (result.RollbackError is not null) { message += $"\n\nCould not reopen previous {kind}: " + result.RollbackError.Message; }
                }
                if (!closingWindow) { await ShowProjectError($"Cannot open {kind}", message); }
            }
        }
        catch (OperationCanceledException) when (token.IsCancellationRequested) { }
        finally
        {
            firstFrame = null;
            projectSwitch.Dispose(); projectSwitch = null;
            if (!closingWindow) { FileMenu.IsEnabled = true; SetProjectControlsEnabled(projectSession is not null); }
        }
    }

    private void SetProjectControlsEnabled(bool enabled)
    {
        WindowMenu.IsEnabled = enabled;
        LayoutMenu.IsEnabled = enabled;
        SceneActionsMenu.IsEnabled = enabled;
        Workbench.IsEnabled = enabled;
    }

    private async Task ShowProjectError(string title, string message)
    {
        var dialog = new Window { Title = title, Width = 520, SizeToContent = SizeToContent.Height,
            WindowStartupLocation = WindowStartupLocation.CenterOwner, CanResize = false };
        var panel = new StackPanel { Margin = new Thickness(20), Spacing = 16 };
        panel.Children.Add(new TextBlock { Text = message, TextWrapping = Avalonia.Media.TextWrapping.Wrap });
        var button = new Button { Content = "OK", HorizontalAlignment = Avalonia.Layout.HorizontalAlignment.Right };
        button.Click += (_, _) => dialog.Close();
        panel.Children.Add(button); dialog.Content = panel;
        await dialog.ShowDialog(this);
    }

    private void OnViewportFailure(Exception error)
    {
        if (firstFrame is not null) { firstFrame.TrySetException(error); }
        else if (!projectReady && projectSwitch is null && viewportService is { } service &&
            options?.SceneId is null && service.SceneId != service.Scenes.StartScene)
        {
            logger?.LogWarning(error, "Saved scene failed; reopening project start scene");
            Dispatcher.UIThread.Post(async () => await SwitchScene(service.Scenes.StartScene));
        }
        smoke?.Fail(error);
    }

    private void ForwardStats(ViewportStats stats)
    {
        if (stats.Ready != 0 && stats.Frames > 0 && viewportService is { } service &&
            stats.SessionGeneration == service.Session && service.Configuration.Applied.Size == 112 &&
            service.Configuration.Status is 2 or 3 &&
            stats.ConfigRevision == service.Configuration.AppliedId)
        {
            if (firstFrame is not null && expectedReloadPipelineId is not null &&
                (service.Configuration.Status == 3 || service.AppliedPipelineId != expectedReloadPipelineId))
            {
                firstFrame.TrySetException(new InvalidOperationException(
                    "Reloaded project did not apply the previously selected pipeline: " + service.ConfigurationError));
                return;
            }
            if (!projectReady) { projectReady = true; service.RecordSuccessfulScene(); }
            firstFrame?.TrySetResult();
            if (!initialRecorded && options is { Smoke: false, Isolated: false, BenchmarkSeconds: 0, SoakSeconds: 0 })
            { initialRecorded = true; recent!.Add(options.Project); RefreshRecent(); }
        }
        StatsUpdated?.Invoke(stats);
    }
    private void UpdateLogStatus()
    {
        if (viewportService is null) { return; }
        var counts = Program.Logging!.Buffer.Counts;
        LogStatus.Content = $"Log · W {counts.Warnings} / E {counts.Errors} · dropped {viewportService!.NativeLogDropped + (ulong)counts.Dropped}";
        if (viewportService.NativeLogFileFailed || Program.Logging.SinkError.Length > 0) { LogStatus.Content += " · log file failed"; }
    }

    internal void RecreateViewport()
    {
        if (viewportContainer is null || !viewportContainer.IsAttachedToVisualTree()) { Docks.Show("Scene"); return; }
        Viewport?.CloseViewport();
        viewportContainer.Content = null;
        viewportContainer.Content = CreateHost(viewportContainer);
    }
    private Control CreateSceneView()
    {
        var container = new ContentControl();
        container.Content = CreateHost(container);
        return container;
    }
    private RenderViewportHost CreateHost(ContentControl container)
    {
        var host = new RenderViewportHost(viewportService!);
        host.NativeCreated += () => { Viewport = host; viewportContainer = container; host.SetDockDragging(draggingWindow || draggingDocks.Count > 0); };
        return host;
    }

    private void UpdateDragging()
    {
        if (Viewport is null || closingWindow) { return; }
        var dragging = draggingWindow || draggingDocks.Count > 0;
        var capture = NativeMethods.GetCapture();
        if (dragging && Viewport.Child != 0 &&
            (capture == Viewport.Child || NativeMethods.IsChild(Viewport.Child, capture)))
        {
            NativeMethods.ReleaseCapture();
            NativeMethods.SetFocus(TryGetPlatformHandle()?.Handle ?? 0);
        }
        Viewport.SetDockDragging(dragging);
    }
    private void ShowPanel(object? sender, RoutedEventArgs args)
    {
        if (sender is MenuItem { Tag: string id }) { Docks.Show(id); RefreshMenus(); }
    }
    private void OpenLog(object? sender, RoutedEventArgs args) { Docks.Show("Log"); RefreshMenus(); }
    private void DefaultLayout(object? sender, RoutedEventArgs args) => ResetLayout(false);
    private void DiagnosticLayout(object? sender, RoutedEventArgs args) => ResetLayout(true);
    private void RestoreLayout(object? sender, RoutedEventArgs args)
    {
        viewportService!.CancelSwitch();
        Viewport?.CloseViewport();
        Docks.CloseFloatingWindows();
        Workbench.Layout = null;
        LoadLayout();
        Workbench.Layout = Docks.Root;
        RefreshMenus();
    }
    internal void ResetLayout(bool diagnostics)
    {
        viewportService!.CancelSwitch();
        Viewport?.CloseViewport();
        Docks.CloseFloatingWindows();
        Workbench.Layout = null;
        Docks.UseLayout(Docks.CreateLayout());
        Workbench.Layout = Docks.Root;
        if (diagnostics) { Docks.Show("Render Graph"); Docks.Show("Profiler"); Docks.Show("Log"); }
        RefreshMenus();
    }
    private void LoadLayout()
    {
        try
        {
            var screen = Screens.Primary;
            var area = screen is null ? new Rect(0, 0, 1920, 1080) : new Rect(screen.WorkingArea.X, screen.WorkingArea.Y, screen.WorkingArea.Width, screen.WorkingArea.Height);
            var source = layoutPath;
            if (!File.Exists(source) && options is not null && ProjectUserSettings.Persistent(options))
            { source = Path.Combine(ProjectUserSettings.LegacyDirectory(options), "layout.json"); }
            Docks.UseLayout(File.Exists(source) ? Docks.Restore(File.ReadAllText(source), area) : Docks.CreateLayout());
        }
        catch (Exception error) { logger?.LogWarning(error, "Restoring layout failed; using default"); Docks.UseLayout(Docks.CreateLayout()); }
    }
    private void RefreshMenus()
    {
        if (Docks is null) { return; }
        foreach (var menu in new[] { SceneMenu, SettingsMenu, GraphMenu, ProfilerMenu, LogMenu })
        {
            var id = (string)menu.Tag!;
            menu.Header = (Docks.IsOpen(id) ? "✓ " : "") + (id == "Settings" ? "Render Settings" : id);
        }
    }
}
