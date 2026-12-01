using Avalonia.Controls;
using Avalonia.Platform;
using Avalonia.Threading;
using RenderLab.Editor.Services;
using RenderLab.Editor.Interop;

namespace RenderLab.Editor.Controls;

/// <summary>Adapts Avalonia's HWND attachment and timer to the viewport service.</summary>
internal sealed class RenderViewportHost : NativeControlHost
{
    private readonly NativeViewportService viewport;
    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromMilliseconds(16) };
    private bool dockDragging;
    internal ulong Session { get; private set; }
    internal nint Child { get; private set; }
    internal event Action? NativeCreated;

    internal RenderViewportHost(NativeViewportService viewport)
    {
        this.viewport = viewport;
        timer.Tick += (_, _) => Tick();
    }

    protected override IPlatformHandle CreateNativeControlCore(IPlatformHandle parent)
    {
        if (!OperatingSystem.IsWindows() || parent.HandleDescriptor != "HWND")
        {
            throw new PlatformNotSupportedException("This viewport requires a Windows HWND host.");
        }
        var child = viewport.Create(parent.Handle);
        Session = viewport.Session;
        Child = child;
        NativeCreated?.Invoke();
        timer.Start();
        return new PlatformHandle(child, "HWND");
    }

    protected override void DestroyNativeControlCore(IPlatformHandle control) => CloseViewport();

    private void Tick()
    {
        if (Session == 0 || Session != viewport.Session)
        {
            timer.Stop();
            return;
        }
        try
        {
            viewport.Poll(!IsEffectivelyVisible || dockDragging);
        }
        catch (Exception error)
        {
            timer.Stop();
            viewport.ReportFailure(error);
        }
    }

    internal void SetDockDragging(bool dragging)
    {
        if (dockDragging == dragging) { return; }
        dockDragging = dragging;
        if (Child != 0 && (dragging || IsEffectivelyVisible))
        {
            NativeMethods.ShowWindow(Child, dragging ? 0 : 8);
        }
    }

    internal void CloseViewport()
    {
        Dispatcher.UIThread.VerifyAccess();
        timer.Stop();
        viewport.Close(Session);
        Session = 0;
        Child = 0;
    }
}
