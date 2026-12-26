using System.Runtime.InteropServices;

namespace CodeLyoko.Setup;

/// <summary>The window on Windows.</summary>
internal sealed unsafe partial class Window
{
    private static Window? _this;
    private nint _window;

    private static bool Open(Layout layout, Options options, bool kit)
    {
        var play = false;
        var thread = new Thread(() => play = (_this = new Window(layout, options, kit)).Loop());
        thread.SetApartmentState(ApartmentState.STA); // Windows' file dialogs want it
        thread.Start();
        thread.Join();
        return play;
    }

    private static bool NoAnimations()
    {
        var animations = 1;
        SystemParametersInfoW(0x1042, 0, &animations, 0);
        return animations == 0;
    }

    private void Name(string title) => SetWindowTextW(_window, title);

    private (int, int) Pixels()
    {
        GetClientRect(_window, out var size);
        return IsIconic(_window) != 0 ? (0, 0) : (size.Right, size.Bottom);
    }

    private void Present() => _canvas.Show(_window);

    private void Minimise() => ShowWindow(_window, 6);

    private void Leave() => DestroyWindow(_window);

    private void Ask(bool folder) => Choose(PickPath(folder));

    // ---- the window itself ------------------------------------------------------------------------

    private bool Loop()
    {
        OleInitialize(0);
        var instance = GetModuleHandleW(0);
        fixed (char* name = "CodeLyokoSetup")
        {
            var info = new WindowClass
            {
                Size = (uint)sizeof(WindowClass), Procedure = &Handle, Instance = instance, Name = name,
                Icon = LoadImageW(instance, 32512, 1, 0, 0, 0x40), SmallIcon = LoadImageW(instance, 32512, 1, 16, 16, 0),
            };
            RegisterClassExW(&info);
        }
        // a title bar that Windows knows about but does not draw: moving, minimising and the shadow stay as in any window
        _window = CreateWindowExW(0, "CodeLyokoSetup", Title, 0x00C00000 | 0x00080000 | 0x00020000, unchecked((int)0x80000000), 0, W, H, 0, 0, instance, 0);
        _open = true;
        var dark = 1;
        DwmSetWindowAttribute(_window, 20, &dark, 4);
        var border = 0x00583C10; // blue, green, red
        DwmSetWindowAttribute(_window, 34, &border, 4);
        var margins = stackalloc int[4] { 0, 0, 0, 1 };
        DwmExtendFrameIntoClientArea(_window, margins);
        DragAcceptFiles(_window, 1);
        var monitor = new MonitorInfo { Size = (uint)sizeof(MonitorInfo) };
        GetMonitorInfoW(MonitorFromWindow(_window, 2), &monitor);
        var area = monitor.Work;
        _scale = Fit(GetDpiForWindow(_window), area);
        int width = (int)(W * _scale), height = (int)(H * _scale);
        SetWindowPos(_window, 0, (area.Left + area.Right - width) / 2, (area.Top + area.Bottom - height) / 2, width, height, 0x20 | 0x4);
        Draw();
        ShowWindow(_window, 5);
        SetForegroundWindow(_window);
        SetTimer(_window, 1, 16, 0);
        while (GetMessageW(out var message, 0, 0, 0) > 0)
        {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        _canvas.Dispose();
        return _play;
    }

    private static float Fit(uint dpi, Rect area) =>
#if DEMO
        Environment.GetEnvironmentVariable("LYOKO_DEMO_SCALE") is { } scale ? float.Parse(scale, System.Globalization.CultureInfo.InvariantCulture) :
#endif
        Math.Min(dpi / 96f, Math.Min((area.Right - area.Left) * 0.96f / W, (area.Bottom - area.Top) * 0.96f / H));

    [UnmanagedCallersOnly]
    private static nint Handle(nint window, uint message, nint first, nint second)
    {
        if (_this is not { } self || self._window != 0 && self._window != window) return DefWindowProcW(window, message, first, second);
        return self.Take(window, message, first, second) ?? DefWindowProcW(window, message, first, second);
    }

    private nint? Take(nint window, uint message, nint first, nint second)
    {
        float X() => (short)(second & 0xFFFF) / _scale;
        float Y() => (short)(second >> 16 & 0xFFFF) / _scale;
        switch (message)
        {
            case 0x0083 when first != 0: // the picture takes the whole window
                return 0;
            case 0x0084: // where nothing can be pressed, it moves the window
            {
                var at = new Int2 { X = (short)(second & 0xFFFF), Y = (short)(second >> 16 & 0xFFFF) };
                ScreenToClient(window, &at);
                float x = at.X / _scale, y = at.Y / _scale;
                return _hot.Exists(h => h.Holds(x, y)) || y > 60 && x > 352 ? 1 : 2;
            }
            case 0x000F:
                ValidateRect(window, 0);
                Draw();
                return 0;
            case 0x0014:
                return 1;
            case 0x0113:
            {
                // smooth while it is used, slower while it only waits: the processor is for making the game
                var time = _clock.Elapsed.TotalSeconds;
                var pause = IsIconic(window) != 0 ? 0.5 : GetForegroundWindow() != window ? 0.11
                    : time - _used < 0.6 || time - _pageSince < 0.6 ? 0 : _page == Page.Making || time - _pageSince < 3 ? 0.03 : 0.11;
                if (time - _now >= pause) Draw();
                return 0;
            }
            case 0x0200:
            {
                var moved = Math.Abs(X() - _mouseX) + Math.Abs(Y() - _mouseY) > 0.5f;
                (_mouseX, _mouseY) = (X(), Y());
                if (!moved) return 0;
                _keyboard = false;
                _used = _clock.Elapsed.TotalSeconds;
                if (_hot.FindLast(h => h.Holds(_mouseX, _mouseY)) is { Id: not null, Row: true } over) _focus = over.Id;
                var track = new Tracking { Size = (uint)sizeof(Tracking), Flags = 2, Window = window };
                TrackMouseEvent(&track);
                return 0;
            }
            case 0x02A3:
                (_mouseX, _mouseY) = (-1, -1);
                return 0;
            case 0x0020 when (second & 0xFFFF) == 1:
                SetCursor(LoadCursorW(0, _hot.Exists(h => h.Holds(_mouseX, _mouseY)) ? 32649 : 32512));
                return 1;
            case 0x0201:
                _pressed = _hot.FindLast(h => h.Holds(X(), Y())).Id;
                SetCapture(window);
                return 0;
            case 0x0202:
            {
                ReleaseCapture();
                var hot = _hot.FindLast(h => h.Holds(X(), Y()));
                if (hot.Id is not null && hot.Id == _pressed) hot.Act();
                _used = _clock.Elapsed.TotalSeconds;
                _pressed = null;
                return 0;
            }
            case 0x0100:
                return Key((int)first, (second >> 30 & 1) != 0, GetKeyState(0x10) < 0) ? 0 : null;
            case 0x0233:
            {
                var path = stackalloc char[32768];
                if (DragQueryFileW(first, 0, path, 32768) > 0 && _page == Page.Choose) Choose(new string(path));
                DragFinish(first);
                SetForegroundWindow(window);
                return 0;
            }
            case 0x02E0: // another screen, with letters of another size
            {
                var place = (Rect*)second;
                var monitor = new MonitorInfo { Size = (uint)sizeof(MonitorInfo) };
                GetMonitorInfoW(MonitorFromRect(place, 2), &monitor);
                _scale = Fit((uint)(first & 0xFFFF), monitor.Work);
                SetWindowPos(window, 0, place->Left, place->Top, (int)(W * _scale), (int)(H * _scale), 0x14);
                return 0;
            }
            case 0x0010:
                Close();
                return 0;
            case 0x0002:
                (_window, _open) = (0, false);
                KillTimer(window, 1);
                PostQuitMessage(0);
                return 0;
            default:
                return null;
        }
    }

    /// <summary>Windows' own dialog, for a file or for a folder.</summary>
    private string? PickPath(bool folder)
    {
        var dialog = (IFileOpenDialog)new FileOpenDialog();
        dialog.GetOptions(out var options);
        dialog.SetOptions(options | 0x40u | 0x1000u | 0x800u | (folder ? 0x20u : 0)); // real files that exist
        dialog.SetTitle(folder ? Say.In("The folder with sys and files inside", "La carpeta que tiene dentro sys y files", "Le dossier contenant sys et files", "La cartella con dentro sys e files")
                               : Say.In("Your copy of the game", "Tu copia del juego", "Votre copie du jeu", "La tua copia del gioco"));
        const string kinds = "*.wbfs;*.iso;*.rvz;*.wia;*.gcz;*.ciso";
        fixed (char* name = "Wii", pattern = kinds)
        {
            var filter = stackalloc char*[2] { name, pattern };
            if (!folder) dialog.SetFileTypes(1, (nint)filter);
            if (dialog.Show(_window) != 0) return null;
        }
        dialog.GetResult(out var item);
        item.GetDisplayName(0x80058000, out var text);
        var path = Marshal.PtrToStringUni(text);
        Marshal.FreeCoTaskMem(text);
        return path;
    }

    [ComImport, Guid("DC1C5A9C-E88A-4dde-A5A1-60F82A20AEF7")]
    private class FileOpenDialog;

    [ComImport, Guid("d57c7288-d4ad-4768-be02-9d969532d960"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IFileOpenDialog
    {
        [PreserveSig] int Show(nint owner);
        void SetFileTypes(uint count, nint types);
        void SetFileTypeIndex(uint index);
        void GetFileTypeIndex(out uint index);
        void Advise(nint events, out uint cookie);
        void Unadvise(uint cookie);
        void SetOptions(uint options);
        void GetOptions(out uint options);
        void SetDefaultFolder(IShellItem item);
        void SetFolder(IShellItem item);
        void GetFolder(out IShellItem item);
        void GetCurrentSelection(out IShellItem item);
        void SetFileName([MarshalAs(UnmanagedType.LPWStr)] string name);
        void GetFileName(out nint name);
        void SetTitle([MarshalAs(UnmanagedType.LPWStr)] string title);
        void SetOkButtonLabel([MarshalAs(UnmanagedType.LPWStr)] string label);
        void SetFileNameLabel([MarshalAs(UnmanagedType.LPWStr)] string label);
        void GetResult(out IShellItem item);
    }

    [ComImport, Guid("43826d1e-e718-42ee-bc55-a1e261c37bfe"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
    private interface IShellItem
    {
        void BindToHandler(nint context, ref Guid handler, ref Guid type, out nint result);
        void GetParent(out IShellItem parent);
        void GetDisplayName(uint kind, out nint name);
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Rect
    {
        public int Left, Top, Right, Bottom;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Int2
    {
        public int X, Y;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct MonitorInfo
    {
        public uint Size;
        public Rect Whole, Work;
        public uint Flags;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Message
    {
        public nint Window;
        public uint Number;
        public nint First, Second;
        public uint Time;
        public Int2 Place;
        public uint Extra;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Tracking
    {
        public uint Size, Flags;
        public nint Window;
        public uint Hover;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct WindowClass
    {
        public uint Size, Style;
        public delegate* unmanaged<nint, uint, nint, nint, nint> Procedure;
        public int ClassExtra, WindowExtra;
        public nint Instance, Icon, Cursor, Background;
        public char* Menu, Name;
        public nint SmallIcon;
    }

    private const string User = "user32.dll", Shell = "shell32.dll", Dwm = "dwmapi.dll";
    [DllImport("kernel32.dll")] private static extern nint GetModuleHandleW(nint name);
    [DllImport("ole32.dll")] private static extern int OleInitialize(nint reserved);
    [DllImport(Dwm)] private static extern int DwmSetWindowAttribute(nint window, int attribute, int* value, int size);
    [DllImport(Dwm)] private static extern int DwmExtendFrameIntoClientArea(nint window, int* margins);
    [DllImport(Shell)] private static extern void DragAcceptFiles(nint window, int accept);
    [DllImport(Shell)] private static extern uint DragQueryFileW(nint drop, uint index, char* path, uint length);
    [DllImport(Shell)] private static extern void DragFinish(nint drop);
    [DllImport(User)] private static extern ushort RegisterClassExW(WindowClass* info);
    [DllImport(User, CharSet = CharSet.Unicode)]
    private static extern nint CreateWindowExW(uint extra, string kind, string title, uint style, int x, int y, int width, int height, nint parent, nint menu, nint instance, nint data);
    [DllImport(User)] private static extern int DestroyWindow(nint window);
    [DllImport(User)] private static extern nint DefWindowProcW(nint window, uint message, nint first, nint second);
    [DllImport(User)] private static extern int GetMessageW(out Message message, nint window, uint from, uint to);
    [DllImport(User)] private static extern int TranslateMessage(Message* message);
    [DllImport(User)] private static extern nint DispatchMessageW(Message* message);
    [DllImport(User)] private static extern void PostQuitMessage(int code);
    [DllImport(User)] private static extern int ShowWindow(nint window, int how);
    [DllImport(User)] private static extern int IsIconic(nint window);
    [DllImport(User)] private static extern nint GetForegroundWindow();
    [DllImport(User)] private static extern int SetForegroundWindow(nint window);
    [DllImport(User)] private static extern int SetWindowPos(nint window, nint after, int x, int y, int width, int height, uint flags);
    [DllImport(User, CharSet = CharSet.Unicode)] private static extern int SetWindowTextW(nint window, string text);
    [DllImport(User)] private static extern int GetClientRect(nint window, out Rect rect);
    [DllImport(User)] private static extern int ScreenToClient(nint window, Int2* point);
    [DllImport(User)] private static extern int ValidateRect(nint window, nint rect);
    [DllImport(User)] private static extern uint GetDpiForWindow(nint window);
    [DllImport(User)] private static extern nint MonitorFromWindow(nint window, uint how);
    [DllImport(User)] private static extern nint MonitorFromRect(Rect* rect, uint how);
    [DllImport(User)] private static extern int GetMonitorInfoW(nint monitor, MonitorInfo* info);
    [DllImport(User)] private static extern nint SetTimer(nint window, nint id, uint time, nint procedure);
    [DllImport(User)] private static extern int KillTimer(nint window, nint id);
    [DllImport(User)] private static extern int TrackMouseEvent(Tracking* track);
    [DllImport(User)] private static extern nint SetCapture(nint window);
    [DllImport(User)] private static extern int ReleaseCapture();
    [DllImport(User)] private static extern nint LoadCursorW(nint instance, nint name);
    [DllImport(User)] private static extern nint SetCursor(nint cursor);
    [DllImport(User)] private static extern nint LoadImageW(nint instance, nint name, uint kind, int width, int height, uint flags);
    [DllImport(User)] private static extern short GetKeyState(int key);
    [DllImport(User)] private static extern int SystemParametersInfoW(uint action, uint number, int* value, uint flags);
}
