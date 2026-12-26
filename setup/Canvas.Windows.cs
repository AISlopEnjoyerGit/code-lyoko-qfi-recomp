using System.Runtime.InteropServices;

namespace CodeLyoko.Setup;

/// <summary>What the setup window is drawn with: GDI+, which every Windows has. Measures are for 96 dpi.</summary>
internal sealed unsafe class Canvas : IDisposable
{
    private readonly nint[] _families = new nint[3];
    private readonly int[] _styles = new int[3];
    private readonly Dictionary<(Weight, float), nint> _fonts = [];
    private readonly nint _line, _wrapped;
    private Surface _front, _back;
    private nint _graphics; // of the one that is being drawn on
    private long _backTime;
    private int _width, _height;

    /// <summary>Everything is drawn with its own opacity times this.</summary>
    internal float Opacity = 1;

    internal Canvas(string fontFolder)
    {
        var input = new StartupInput { Version = 1 };
        Check(GdiplusStartup(out _, &input, 0));
        string[] files = ["Rajdhani-Medium.ttf", "Rajdhani-SemiBold.ttf", "Rajdhani-Bold.ttf"];
        for (var i = 0; i < 3; i++)
        {
            var path = Path.Combine(fontFolder, files[i]);
            if (File.Exists(path) && GdipNewPrivateFontCollection(out var collection) == 0 && GdipPrivateAddFontFile(collection, path) == 0)
            {
                nint family;
                if (GdipGetFontCollectionFamilyList(collection, 1, &family, out var found) == 0 && found == 1) _families[i] = family;
            }
            if (_families[i] == 0) Check(GdipCreateFontFamilyFromName(i == 0 ? "Segoe UI" : "Segoe UI Semibold", 0, out _families[i]));
            GdipIsStyleAvailable(_families[i], 0, out var regular);
            _styles[i] = regular != 0 ? 0 : 1;
        }
        Check(GdipStringFormatGetGenericTypographic(out var typographic));
        Check(GdipCloneStringFormat(typographic, out _line));
        Check(GdipCloneStringFormat(typographic, out _wrapped));
        GdipSetStringFormatFlags(_line, 0x800 | 0x1000 | 0x4000); // count the spaces, one line, no clipping
        GdipSetStringFormatFlags(_wrapped, 0x2000); // whole lines only
        GdipSetStringFormatTrimming(_wrapped, 4); // ... after a word
    }

    /// <summary>Starts a picture of this many real pixels.</summary>
    internal void Begin(int width, int height, float scale)
    {
        if (width != _width || height != _height)
        {
            Release();
            (_front, _back, _backTime) = (Surface.Make(width, height), Surface.Make(width, height), 0);
            (_width, _height) = (width, height);
        }
        foreach (var graphics in new[] { _back.Graphics, _front.Graphics })
        {
            GdipResetWorldTransform(graphics);
            GdipScaleWorldTransform(graphics, scale, scale, 0);
        }
        _graphics = _front.Graphics;
        Opacity = 1;
    }

    /// <summary>What is behind everything. It moves slowly, so it is only drawn again a few times a second.</summary>
    internal void Behind(Action draw)
    {
        if (_backTime == 0 || Environment.TickCount64 - _backTime > 110)
        {
            _backTime = Environment.TickCount64;
            _graphics = _back.Graphics;
            draw();
            GdipFlush(_graphics, 1);
            _graphics = _front.Graphics;
        }
        BitBlt(_front.Dc, 0, 0, _width, _height, _back.Dc, 0, 0, 0xCC0020);
    }

    internal void Show(nint window)
    {
        GdipFlush(_graphics, 1);
        var target = GetDC(window);
        BitBlt(target, 0, 0, _width, _height, _front.Dc, 0, 0, 0xCC0020);
        ReleaseDC(window, target);
    }

    private void Release()
    {
        _front.Free();
        _back.Free();
    }

    private readonly record struct Surface(nint Dc, nint Bitmap, nint Graphics)
    {
        internal static Surface Make(int width, int height)
        {
            var dc = CreateCompatibleDC(0);
            var info = new BitmapInfo { Size = 40, Width = width, Height = -height, Planes = 1, Bits = 32 };
            var bitmap = CreateDIBSection(dc, &info, 0, out _, 0, 0);
            SelectObject(dc, bitmap);
            Check(GdipCreateFromHDC(dc, out var graphics));
            GdipSetSmoothingMode(graphics, 4);
            GdipSetPixelOffsetMode(graphics, 4);
            GdipSetTextRenderingHint(graphics, 4);
            return new Surface(dc, bitmap, graphics);
        }

        internal void Free()
        {
            if (Dc == 0) return;
            GdipDeleteGraphics(Graphics);
            DeleteDC(Dc);
            DeleteObject(Bitmap);
        }
    }

    public void Dispose() => Release();

    private uint Paint(Colour colour, float alpha) =>
        (uint)(Math.Clamp(alpha * Opacity, 0, 1) * 255 + 0.5f) << 24 | (uint)colour.R << 16 | (uint)colour.G << 8 | colour.B;

    // ---- shapes -----------------------------------------------------------------------------------

    internal void Fill(ReadOnlySpan<Point> points, Colour colour, float alpha)
    {
        GdipCreateSolidFill(Paint(colour, alpha), out var brush);
        fixed (Point* p = points) GdipFillPolygon(_graphics, brush, p, points.Length, 0);
        GdipDeleteBrush(brush);
    }

    /// <summary>From one colour at one point to another at the other.</summary>
    internal void Fill(ReadOnlySpan<Point> points, Point from, Colour first, float firstAlpha, Point to, Colour second, float secondAlpha)
    {
        if (GdipCreateLineBrush(&from, &to, Paint(first, firstAlpha), Paint(second, secondAlpha), 3, out var brush) != 0) return;
        fixed (Point* p = points) GdipFillPolygon(_graphics, brush, p, points.Length, 0);
        GdipDeleteBrush(brush);
    }

    internal void Box(float x, float y, float width, float height, Colour colour, float alpha) =>
        Fill([new(x, y), new(x + width, y), new(x + width, y + height), new(x, y + height)], colour, alpha);

    /// <summary>A box that fades from left to right.</summary>
    internal void Fade(float x, float y, float width, float height, Colour colour, float left, float right) =>
        Fill([new(x, y), new(x + width, y), new(x + width, y + height), new(x, y + height)], new(x, y), colour, left, new(x + width, y), colour, right);

    internal void Line(ReadOnlySpan<Point> points, Colour colour, float alpha, float width, bool closed = false, bool round = false)
    {
        GdipCreatePen1(Paint(colour, alpha), width, 0, out var pen);
        GdipSetPenLineJoin(pen, round ? 2 : 0);
        if (round) GdipSetPenLineCap197819(pen, 2, 2, 0);
        fixed (Point* p = points)
        {
            if (closed) GdipDrawPolygon(_graphics, pen, p, points.Length);
            else GdipDrawLines(_graphics, pen, p, points.Length);
        }
        GdipDeletePen(pen);
    }

    internal void Disc(float x, float y, float radius, Colour colour, float alpha)
    {
        GdipCreateSolidFill(Paint(colour, alpha), out var brush);
        GdipFillEllipse(_graphics, brush, x - radius, y - radius, radius * 2, radius * 2);
        GdipDeleteBrush(brush);
    }

    internal void Ring(float x, float y, float across, float down, Colour colour, float alpha, float width)
    {
        GdipCreatePen1(Paint(colour, alpha), width, 0, out var pen);
        GdipDrawEllipse(_graphics, pen, x - across, y - down, across * 2, down * 2);
        GdipDeletePen(pen);
    }

    internal void Arc(float x, float y, float radius, float start, float sweep, Colour colour, float alpha, float width)
    {
        GdipCreatePen1(Paint(colour, alpha), width, 0, out var pen);
        GdipSetPenLineCap197819(pen, 2, 2, 0);
        GdipDrawArc(_graphics, pen, x - radius, y - radius, radius * 2, radius * 2, start, sweep);
        GdipDeletePen(pen);
    }

    // ---- letters ----------------------------------------------------------------------------------

    private nint Font(Weight weight, float size)
    {
        if (!_fonts.TryGetValue((weight, size), out var font))
        {
            Check(GdipCreateFont(_families[(int)weight], size, _styles[(int)weight], 0, out font));
            _fonts[(weight, size)] = font;
        }
        return font;
    }

    internal float Width(Weight weight, float size, string text)
    {
        Area layout = new(0, 0, 10000, 1000), bounds;
        GdipMeasureString(_graphics, text, text.Length, Font(weight, size), &layout, _line, &bounds, out _, out _);
        return bounds.Width;
    }

    /// <summary>One line whose middle is at this height. Returns where it ends.</summary>
    internal float Text(Weight weight, float size, float x, float middle, string text, Colour colour, float alpha = 1)
    {
        GdipCreateSolidFill(Paint(colour, alpha), out var brush);
        Area layout = new(x, middle - size * 0.62f, 0, 0);
        GdipDrawString(_graphics, text, text.Length, Font(weight, size), &layout, _line, brush);
        GdipDeleteBrush(brush);
        return x + Width(weight, size, text);
    }

    internal void TextRight(Weight weight, float size, float right, float middle, string text, Colour colour, float alpha = 1) =>
        Text(weight, size, right - Width(weight, size, text), middle, text, colour, alpha);

    internal void TextCentred(Weight weight, float size, float centre, float middle, string text, Colour colour, float alpha = 1) =>
        Text(weight, size, centre - Width(weight, size, text) / 2, middle, text, colour, alpha);

    /// <summary>One line, shortened in its middle when it does not fit.</summary>
    internal string Shorten(Weight weight, float size, string text, float width)
    {
        if (Width(weight, size, text) <= width) return text;
        for (var keep = text.Length - 1; keep > 4; keep--)
        {
            var tail = keep / 2;
            var shorter = text[..(keep - tail)].TrimEnd() + "…" + text[^tail..].TrimStart();
            if (Width(weight, size, shorter) <= width) return shorter;
        }
        return "…";
    }

    /// <summary>Letters set apart, for titles.</summary>
    internal void Spaced(Weight weight, float size, float x, float middle, string text, float gap, Colour colour, float alpha = 1)
    {
        foreach (var letter in text) x = Text(weight, size, x, middle, letter.ToString(), colour, alpha) + gap;
    }

    /// <summary>As many lines as fit.</summary>
    internal void Paragraph(Weight weight, float size, float x, float y, float width, float height, string text, Colour colour, float alpha = 1)
    {
        GdipCreateSolidFill(Paint(colour, alpha), out var brush);
        Area layout = new(x, y, width, height);
        GdipDrawString(_graphics, text, text.Length, Font(weight, size), &layout, _wrapped, brush);
        GdipDeleteBrush(brush);
    }

    // ---- Windows ----------------------------------------------------------------------------------

    private readonly record struct Area(float X, float Y, float Width, float Height);

    [StructLayout(LayoutKind.Sequential)]
    private struct StartupInput
    {
        public uint Version;
        public nint Callback;
        public int NoThread, NoCodecs;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct BitmapInfo
    {
        public uint Size;
        public int Width, Height;
        public ushort Planes, Bits;
        public uint Compression, ImageSize;
        public int AcrossPerMetre, DownPerMetre;
        public uint Used, Important, Colours;
    }

    private static void Check(int status)
    {
        if (status != 0) throw new InvalidOperationException($"GDI+ status {status}");
    }

    private const string Plus = "gdiplus.dll";
    [DllImport(Plus)] private static extern int GdiplusStartup(out nuint token, StartupInput* input, nint output);
    [DllImport(Plus)] private static extern int GdipCreateFromHDC(nint dc, out nint graphics);
    [DllImport(Plus)] private static extern int GdipDeleteGraphics(nint graphics);
    [DllImport(Plus)] private static extern int GdipFlush(nint graphics, int wait);
    [DllImport(Plus)] private static extern int GdipSetSmoothingMode(nint graphics, int mode);
    [DllImport(Plus)] private static extern int GdipSetPixelOffsetMode(nint graphics, int mode);
    [DllImport(Plus)] private static extern int GdipSetTextRenderingHint(nint graphics, int hint);
    [DllImport(Plus)] private static extern int GdipResetWorldTransform(nint graphics);
    [DllImport(Plus)] private static extern int GdipScaleWorldTransform(nint graphics, float x, float y, int order);
    [DllImport(Plus)] private static extern int GdipCreateSolidFill(uint colour, out nint brush);
    [DllImport(Plus)] private static extern int GdipCreateLineBrush(Point* from, Point* to, uint first, uint second, int wrap, out nint brush);
    [DllImport(Plus)] private static extern int GdipDeleteBrush(nint brush);
    [DllImport(Plus)] private static extern int GdipCreatePen1(uint colour, float width, int unit, out nint pen);
    [DllImport(Plus)] private static extern int GdipDeletePen(nint pen);
    [DllImport(Plus)] private static extern int GdipSetPenLineJoin(nint pen, int join);
    [DllImport(Plus)] private static extern int GdipSetPenLineCap197819(nint pen, int start, int end, int dash);
    [DllImport(Plus)] private static extern int GdipFillPolygon(nint graphics, nint brush, Point* points, int count, int mode);
    [DllImport(Plus)] private static extern int GdipDrawPolygon(nint graphics, nint pen, Point* points, int count);
    [DllImport(Plus)] private static extern int GdipDrawLines(nint graphics, nint pen, Point* points, int count);
    [DllImport(Plus)] private static extern int GdipFillEllipse(nint graphics, nint brush, float x, float y, float width, float height);
    [DllImport(Plus)] private static extern int GdipDrawEllipse(nint graphics, nint pen, float x, float y, float width, float height);
    [DllImport(Plus)] private static extern int GdipDrawArc(nint graphics, nint pen, float x, float y, float width, float height, float start, float sweep);
    [DllImport(Plus)] private static extern int GdipNewPrivateFontCollection(out nint collection);
    [DllImport(Plus, CharSet = CharSet.Unicode)] private static extern int GdipPrivateAddFontFile(nint collection, string path);
    [DllImport(Plus)] private static extern int GdipGetFontCollectionFamilyList(nint collection, int wanted, nint* families, out int found);
    [DllImport(Plus, CharSet = CharSet.Unicode)] private static extern int GdipCreateFontFamilyFromName(string name, nint collection, out nint family);
    [DllImport(Plus)] private static extern int GdipIsStyleAvailable(nint family, int style, out int available);
    [DllImport(Plus)] private static extern int GdipCreateFont(nint family, float size, int style, int unit, out nint font);
    [DllImport(Plus)] private static extern int GdipStringFormatGetGenericTypographic(out nint format);
    [DllImport(Plus)] private static extern int GdipCloneStringFormat(nint format, out nint copy);
    [DllImport(Plus)] private static extern int GdipSetStringFormatFlags(nint format, int flags);
    [DllImport(Plus)] private static extern int GdipSetStringFormatTrimming(nint format, int trimming);
    [DllImport(Plus, CharSet = CharSet.Unicode)]
    private static extern int GdipDrawString(nint graphics, string text, int length, nint font, Area* layout, nint format, nint brush);
    [DllImport(Plus, CharSet = CharSet.Unicode)]
    private static extern int GdipMeasureString(nint graphics, string text, int length, nint font, Area* layout, nint format, Area* bounds, out int fitted, out int lines);

    [DllImport("gdi32.dll")] private static extern nint CreateCompatibleDC(nint dc);
    [DllImport("gdi32.dll")] private static extern nint CreateDIBSection(nint dc, BitmapInfo* info, uint usage, out nint bits, nint section, uint offset);
    [DllImport("gdi32.dll")] private static extern nint SelectObject(nint dc, nint thing);
    [DllImport("gdi32.dll")] private static extern int DeleteObject(nint thing);
    [DllImport("gdi32.dll")] private static extern int DeleteDC(nint dc);
    [DllImport("gdi32.dll")] private static extern int BitBlt(nint to, int x, int y, int width, int height, nint from, int fromX, int fromY, uint operation);
    [DllImport("user32.dll")] private static extern nint GetDC(nint window);
    [DllImport("user32.dll")] private static extern int ReleaseDC(nint window, nint dc);
}
