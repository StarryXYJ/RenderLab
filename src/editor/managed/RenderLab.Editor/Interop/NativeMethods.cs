using System.Runtime.InteropServices;
using System.Text;

namespace RenderLab.Editor.Interop;

[StructLayout(LayoutKind.Sequential)]
internal struct ViewportStats
{
    public ulong Frames, Resizes, PausedTicks, InputFrames, NativeBytes, PeakBytes;
    public uint Width, Height, Dpi, ReflectionSamples, Focused, Captured, PressedKeys, Pipeline;
    public ulong TickNs, FenceWaitNs, AcquireNs, RenderNs, PresentNs, ResizeNs;
    public ulong DiagnosticsNs, GraphCompileNs, GraphPrepareNs, GraphRecordNs, GpuNs, GpuFrame;
    public uint ValidationEnabled, ProfilingEnabled;
    public ulong ScenePrepareNs;
    public ulong FrameIntervalNs, FrameTimeNs, DroppedSamples;
    public uint Activity, Ready, UiThreadId, RenderThreadId;
    public ulong ConfigRevision, GpuConfigRevision, SessionGeneration;
}

[StructLayout(LayoutKind.Sequential)]
internal struct CloseReport
{
    public ulong RemainingBytes, PeakBytes;
    public uint ValidationErrors, WorkerFailed;
}

[StructLayout(LayoutKind.Sequential)]
internal struct ProjectSettingsState
{
    public ulong RequestedId, AppliedId, RejectedId;
}

internal static class NativeMethods
{
    private const string Library = "renderlab_editor_bridge";

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_editor_abi_version")]
    internal static extern uint AbiVersion();
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_project_scenes")]
    internal static extern int ProjectScenes([MarshalAs(UnmanagedType.LPUTF8Str)] string project,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string shaders, [Out] byte[]? output, uint capacity, out uint required);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_request_snapshot")]
    internal static extern int RequestSnapshot(ulong session);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_acquire_snapshot")]
    internal static extern int AcquireSnapshot(ulong session, out ulong snapshot, out uint required);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_copy_snapshot")]
    internal static extern int CopySnapshot(ulong session, ulong snapshot, [Out] byte[] buffer, uint capacity);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_release_snapshot")]
    internal static extern int ReleaseSnapshot(ulong session, ulong snapshot);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_begin_stop")]
    internal static extern int BeginStop(ulong session);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_is_retired")]
    internal static extern int IsRetired(ulong session, out uint retired);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_configure_v2")]
    internal static extern int ConfigureV2(ulong session, in ViewportConfig config);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_configure_project_v1")]
    internal static extern int ConfigureProject(ulong session, in ViewportConfig config, byte[] json, uint length);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_get_project_settings_state")]
    internal static extern int GetProjectSettingsState(ulong session, out ProjectSettingsState state);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_get_config")]
    internal static extern int GetConfig(ulong session, out ViewportConfigState state, out ViewportConfig defaults);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_config_text")]
    internal static extern int ConfigText(ulong session, uint kind, [Out] byte[]? buffer, uint capacity, out uint required);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_step")]
    internal static extern int Step(ulong session);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_stop")]
    internal static extern int Stop(ulong session, out CloseReport report);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_read_logs")]
    internal static extern int ReadLogs(ulong session, [Out] byte[]? buffer, uint capacity, out uint required);
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_camera")]
    internal static extern int Camera(ulong session, [In, Out] float[] pose, uint write);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_create_v2")]
    internal static extern int Create(nint parent, uint backend, uint validation, uint profiling,
        uint targetFps, uint continuous,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string project,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string shaders,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string log,
        [MarshalAs(UnmanagedType.LPUTF8Str)] string? sceneId,
        out ulong session, out nint child);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_update")]
    internal static extern int Update(ulong session, uint paused);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_configure")]
    internal static extern int Configure(ulong session, uint pipeline, float exposure, uint reset);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_get_stats")]
    internal static extern int GetStats(ulong session, out ViewportStats stats);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_read_frames")]
    internal static extern int ReadFrames(ulong session, [Out] ViewportStats[] frames, uint capacity, out uint count);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_viewport_destroy")]
    internal static extern int Destroy(ulong session, out CloseReport report);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, EntryPoint = "rl_editor_last_error")]
    internal static extern int LastError([Out] byte[]? buffer, uint capacity, out uint required);

    internal static string Error()
    {
        LastError(null, 0, out var size);
        var buffer = new byte[size];
        LastError(buffer, size, out _);
        return Encoding.UTF8.GetString(buffer, 0, Math.Max(0, buffer.Length - 1));
    }

    internal static void Check(int status)
    {
        if (status != 0)
        {
            throw new InvalidOperationException($"Native viewport ({status}): {Error()}");
        }
    }

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    internal static extern bool ShowWindow(nint window, int command);

    [DllImport("user32.dll")]
    internal static extern nint SetFocus(nint window);
    [DllImport("user32.dll")]
    internal static extern nint GetCapture();
    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    internal static extern bool ReleaseCapture();

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    internal static extern bool IsChild(nint parent, nint child);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    internal static extern nint SendMessage(nint window, uint message, nuint w, nint l);
}
