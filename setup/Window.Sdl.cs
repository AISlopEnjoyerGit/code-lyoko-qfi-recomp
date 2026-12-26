using System.Runtime.InteropServices;

namespace CodeLyoko.Setup;

/// <summary>The window on Linux and macOS, with SDL.</summary>
internal sealed unsafe partial class Window
{
    private static Window? _this;
    private nint _window;
    private float _unit = 1; // of the window's own measure, for each of ours
    private bool _minimised, _front = true;
    private static readonly Queue<string> Chosen = new(); // by the system's file dialog, which answers from another thread

    private static bool Open(Layout layout, Options options, bool kit)
    {
        SDL_SetAppMetadata(Title, Version, "codelyoko.qfi");
        if (SDL_Init(0x20) == 0)
        {
            Console.Error.WriteLine($"No window could be opened: {Problem()}");
            Console.Error.WriteLine(Options.Usage);
            return false;
        }
        return (_this = new Window(layout, options, kit)).Loop();
    }

    private static string Problem() => Marshal.PtrToStringUTF8(SDL_GetError()) ?? "";

    private static bool NoAnimations() => false;

    private void Name(string title) => SDL_SetWindowTitle(_window, title);

    private (int, int) Pixels()
    {
        if (_minimised) return (0, 0);
        SDL_GetWindowSizeInPixels(_window, out var width, out var height);
        SDL_GetWindowSize(_window, out var wide, out _);
        (_scale, _unit) = ((float)width / W, (float)wide / W);
        return (width, height);
    }

    private void Present()
    {
        var (pixels, width, height, rowBytes) = _canvas.Finish();
        var picture = SDL_CreateSurfaceFrom(width, height, 0x16161804, pixels, rowBytes); // XRGB8888
        var target = SDL_GetWindowSurface(_window);
        if (picture != 0 && target != 0)
        {
            SDL_BlitSurface(picture, 0, target, 0);
            SDL_UpdateWindowSurface(_window);
        }
        SDL_DestroySurface(picture);
    }

    private void Minimise() => SDL_MinimizeWindow(_window);

    private void Leave() => _open = false;

    private bool Loop()
    {
        // no title bar of the system's: ours moves the window
        _window = SDL_CreateWindow(Title, W, H, 0x10 | 0x8 | 0x2000);
        if (_window == 0)
        {
            Console.Error.WriteLine($"No window could be opened: {Problem()}");
            return false;
        }
        _open = true;
        Fit();
        SDL_SetWindowHitTest(_window, &Hit, 0);
        Draw();
        SDL_ShowWindow(_window);
        SDL_RaiseWindow(_window);
        nint hand = SDL_CreateSystemCursor(11), arrow = SDL_CreateSystemCursor(0), cursor = 0;
        var shot = Environment.GetEnvironmentVariable("LYOKO_SETUP_KEYS"); // for tests: keys to press, by the numbers of Key
        var keys = new Queue<int>((shot ?? "").Split(',', StringSplitOptions.RemoveEmptyEntries).Select(int.Parse));
        double nextKey = 2;
        var data = stackalloc byte[128];
        while (_open)
        {
            for (var any = SDL_WaitEventTimeout(data, 10); any != 0 && _open; any = SDL_PollEvent(data)) Take(data);
            lock (Chosen)
            {
                while (Chosen.TryDequeue(out var path))
                {
                    if (_page == Page.Choose) Choose(path);
                }
            }
            if (!_open) break;
            var time = _clock.Elapsed.TotalSeconds;
            if (keys.Count > 0 && time > nextKey)
            {
                nextKey = time + 0.5;
                Key(keys.Dequeue(), false, false);
            }
            var wanted = _hot.Exists(h => h.Holds(_mouseX, _mouseY)) ? hand : arrow;
            if (wanted != cursor) SDL_SetCursor(cursor = wanted);
            // smooth while it is used, slower while it only waits: the processor is for making the game
            var pause = _minimised ? 0.5 : !_front ? 0.11
                : time - _used < 0.6 || time - _pageSince < 0.6 ? 0.016 : _page == Page.Making || time - _pageSince < 3 ? 0.03 : 0.11;
            if (time - _now >= pause) Draw();
        }
        SDL_DestroyWindow(_window);
        _window = 0;
        _canvas.Dispose();
        SDL_Quit();
        return _play;
    }

    /// <summary>As large as the letters of the system, and no larger than the screen.</summary>
    private void Fit()
    {
        var density = Math.Max(0.1f, SDL_GetWindowPixelDensity(_window));
        var unit = Math.Max(1, SDL_GetWindowDisplayScale(_window) / density);
        Area area;
        if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(_window), &area) != 0) unit = Math.Min(unit, Math.Min(area.Width * 0.96f / W, area.Height * 0.96f / H));
        SDL_SetWindowSize(_window, (int)(W * unit), (int)(H * unit));
        SDL_SetWindowPosition(_window, 0x2FFF0000, 0x2FFF0000); // centred
        SDL_SyncWindow(_window);
    }

    private void Take(byte* data)
    {
        T At<T>(int offset) where T : unmanaged => *(T*)(data + offset);
        var type = At<uint>(0);
        switch (type)
        {
            case 0x100: // quit
            case 0x210:
                Close();
                break;
            case 0x204: // uncovered
                Draw();
                break;
            case 0x209:
                _minimised = true;
                break;
            case 0x20B:
                _minimised = false;
                break;
            case 0x20D:
                (_mouseX, _mouseY) = (-1, -1);
                break;
            case 0x20E:
                (_front, _minimised) = (true, false);
                break;
            case 0x20F:
                _front = false;
                break;
            case 0x214:
                Fit();
                break;
            case 0x300:
            {
                var key = At<uint>(28) switch
                {
                    0x40000052 => 0x26, 0x40000050 => 0x25, 0x40000051 => 0x28, 0x4000004F => 0x27, 0x09 => 0x09, 0x0D or 0x40000058 => 0x0D, 0x20 => 0x20, 0x1B => 0x1B, _ => 0,
                };
                if (key != 0) Key(key, At<byte>(37) != 0, (At<ushort>(32) & 3) != 0);
                break;
            }
            case 0x400:
            {
                float x = At<float>(28) / _unit, y = At<float>(32) / _unit;
                var moved = Math.Abs(x - _mouseX) + Math.Abs(y - _mouseY) > 0.5f;
                (_mouseX, _mouseY) = (x, y);
                if (!moved) break;
                _keyboard = false;
                _used = _clock.Elapsed.TotalSeconds;
                if (_hot.FindLast(h => h.Holds(x, y)) is { Id: not null, Row: true } over) _focus = over.Id;
                break;
            }
            case 0x401 when At<byte>(24) == 1:
            {
                float x = At<float>(28) / _unit, y = At<float>(32) / _unit;
                _pressed = _hot.FindLast(h => h.Holds(x, y)).Id;
                break;
            }
            case 0x402 when At<byte>(24) == 1:
            {
                float x = At<float>(28) / _unit, y = At<float>(32) / _unit;
                var hot = _hot.FindLast(h => h.Holds(x, y));
                if (hot.Id is not null && hot.Id == _pressed) hot.Act();
                _used = _clock.Elapsed.TotalSeconds;
                _pressed = null;
                break;
            }
            case 0x1000:
                if (_page == Page.Choose && Marshal.PtrToStringUTF8(At<nint>(40)) is { Length: > 0 } path) Choose(path);
                SDL_RaiseWindow(_window);
                break;
        }
    }

    /// <summary>Where nothing can be pressed, it moves the window.</summary>
    [UnmanagedCallersOnly(CallConvs = [typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
    private static int Hit(nint window, int* point, nint data)
    {
        if (_this is not { } self) return 0;
        float x = point[0] / self._unit, y = point[1] / self._unit;
        return self._hot.Exists(h => h.Holds(x, y)) || y > 60 && x > 352 ? 0 : 1;
    }

    // ---- the system's dialog ----------------------------------------------------------------------

    private static readonly nint KindName = Marshal.StringToCoTaskMemUTF8("Wii"), KindPattern = Marshal.StringToCoTaskMemUTF8("wbfs;iso;rvz;wia;gcz;ciso");
    private static readonly nint* Kind = (nint*)Marshal.AllocHGlobal(2 * sizeof(nint));

    private void Ask(bool folder)
    {
        if (folder)
        {
            SDL_ShowOpenFolderDialog(&Answer, 0, _window, 0, 0);
            return;
        }
        (Kind[0], Kind[1]) = (KindName, KindPattern);
        SDL_ShowOpenFileDialog(&Answer, 0, _window, Kind, 1, 0, 0);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
    private static void Answer(nint data, nint* files, int filter)
    {
        if (files == null)
        {
            // a system without a dialog: the file can still be dropped on the window, or given to the program
            Console.Error.WriteLine($"The file dialog could not be opened: {Problem()}");
            return;
        }
        if (files[0] == 0 || Marshal.PtrToStringUTF8(files[0]) is not { Length: > 0 } path) return;
        lock (Chosen) Chosen.Enqueue(path);
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Area
    {
        public int X, Y, Width, Height;
    }

    private const string Sdl = "SDL3";
    [DllImport(Sdl)] private static extern byte SDL_SetAppMetadata([MarshalAs(UnmanagedType.LPUTF8Str)] string name, [MarshalAs(UnmanagedType.LPUTF8Str)] string version, [MarshalAs(UnmanagedType.LPUTF8Str)] string id);
    [DllImport(Sdl)] private static extern byte SDL_Init(uint what);
    [DllImport(Sdl)] private static extern void SDL_Quit();
    [DllImport(Sdl)] private static extern nint SDL_GetError();
    [DllImport(Sdl)] private static extern nint SDL_CreateWindow([MarshalAs(UnmanagedType.LPUTF8Str)] string title, int width, int height, ulong flags);
    [DllImport(Sdl)] private static extern void SDL_DestroyWindow(nint window);
    [DllImport(Sdl)] private static extern byte SDL_ShowWindow(nint window);
    [DllImport(Sdl)] private static extern byte SDL_RaiseWindow(nint window);
    [DllImport(Sdl)] private static extern byte SDL_MinimizeWindow(nint window);
    [DllImport(Sdl)] private static extern byte SDL_SyncWindow(nint window);
    [DllImport(Sdl)] private static extern byte SDL_SetWindowTitle(nint window, [MarshalAs(UnmanagedType.LPUTF8Str)] string title);
    [DllImport(Sdl)] private static extern byte SDL_SetWindowSize(nint window, int width, int height);
    [DllImport(Sdl)] private static extern byte SDL_SetWindowPosition(nint window, int x, int y);
    [DllImport(Sdl)] private static extern byte SDL_GetWindowSize(nint window, out int width, out int height);
    [DllImport(Sdl)] private static extern byte SDL_GetWindowSizeInPixels(nint window, out int width, out int height);
    [DllImport(Sdl)] private static extern float SDL_GetWindowPixelDensity(nint window);
    [DllImport(Sdl)] private static extern float SDL_GetWindowDisplayScale(nint window);
    [DllImport(Sdl)] private static extern uint SDL_GetDisplayForWindow(nint window);
    [DllImport(Sdl)] private static extern byte SDL_GetDisplayUsableBounds(uint display, Area* area);
    [DllImport(Sdl)] private static extern byte SDL_SetWindowHitTest(nint window, delegate* unmanaged[Cdecl]<nint, int*, nint, int> test, nint data);
    [DllImport(Sdl)] private static extern nint SDL_GetWindowSurface(nint window);
    [DllImport(Sdl)] private static extern byte SDL_UpdateWindowSurface(nint window);
    [DllImport(Sdl)] private static extern nint SDL_CreateSurfaceFrom(int width, int height, uint format, nint pixels, int pitch);
    [DllImport(Sdl)] private static extern void SDL_DestroySurface(nint surface);
    [DllImport(Sdl)] private static extern byte SDL_BlitSurface(nint from, nint fromArea, nint to, nint toArea);
    [DllImport(Sdl)] private static extern nint SDL_CreateSystemCursor(int kind);
    [DllImport(Sdl)] private static extern byte SDL_SetCursor(nint cursor);
    [DllImport(Sdl)] private static extern byte SDL_PollEvent(byte* data);
    [DllImport(Sdl)] private static extern byte SDL_WaitEventTimeout(byte* data, int milliseconds);
    [DllImport(Sdl)] private static extern void SDL_ShowOpenFileDialog(delegate* unmanaged[Cdecl]<nint, nint*, int, void> answer, nint data, nint window, nint* kinds, int count, nint start, byte many);
    [DllImport(Sdl)] private static extern void SDL_ShowOpenFolderDialog(delegate* unmanaged[Cdecl]<nint, nint*, int, void> answer, nint data, nint window, nint start, byte many);
}
