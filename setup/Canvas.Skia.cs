using SkiaSharp;

namespace CodeLyoko.Setup;

/// <summary>What the setup window is drawn with outside Windows. The same calls as Canvas.Windows.cs, and the same measures.</summary>
internal sealed class Canvas : IDisposable
{
    private readonly SKTypeface[] _faces = new SKTypeface[3];
    private readonly Dictionary<(Weight, float), SKFont> _fonts = [];
    private readonly SKPaint _fill = new() { IsAntialias = true, Style = SKPaintStyle.Fill };
    private readonly SKPaint _stroke = new() { IsAntialias = true, Style = SKPaintStyle.Stroke };
    private SKBitmap? _front, _back;
    private SKCanvas? _frontCanvas, _backCanvas;
    private SKCanvas _canvas = null!; // of the one that is being drawn on
    private long _backTime;
    private int _width, _height;

    /// <summary>Everything is drawn with its own opacity times this.</summary>
    internal float Opacity = 1;

    internal Canvas(string fontFolder)
    {
        string[] files = ["Rajdhani-Medium.ttf", "Rajdhani-SemiBold.ttf", "Rajdhani-Bold.ttf"];
        for (var i = 0; i < 3; i++)
        {
            var path = Path.Combine(fontFolder, files[i]);
            _faces[i] = (File.Exists(path) ? SKTypeface.FromFile(path) : null) ?? SKTypeface.Default;
        }
    }

    /// <summary>Starts a picture of this many real pixels.</summary>
    internal void Begin(int width, int height, float scale)
    {
        if (width != _width || height != _height)
        {
            Release();
            var info = new SKImageInfo(width, height, SKColorType.Bgra8888, SKAlphaType.Premul);
            (_front, _back, _backTime) = (new SKBitmap(info), new SKBitmap(info), 0);
            (_frontCanvas, _backCanvas) = (new SKCanvas(_front), new SKCanvas(_back));
            (_width, _height) = (width, height);
        }
        foreach (var canvas in new[] { _backCanvas!, _frontCanvas! })
        {
            canvas.ResetMatrix();
            canvas.Scale(scale, scale);
        }
        _canvas = _frontCanvas!;
        Opacity = 1;
    }

    /// <summary>What is behind everything. It moves slowly, so it is only drawn again a few times a second.</summary>
    internal unsafe void Behind(Action draw)
    {
        if (_backTime == 0 || Environment.TickCount64 - _backTime > 110)
        {
            _backTime = Environment.TickCount64;
            _canvas = _backCanvas!;
            draw();
            _canvas.Flush();
            _canvas = _frontCanvas!;
        }
        Buffer.MemoryCopy((void*)_back!.GetPixels(), (void*)_front!.GetPixels(), _front.ByteCount, _back.ByteCount);
    }

    /// <summary>The finished picture: blue, green, red and alpha.</summary>
    internal (nint Pixels, int Width, int Height, int RowBytes) Finish()
    {
        _canvas.Flush();
        return (_front!.GetPixels(), _width, _height, _front.RowBytes);
    }

    private void Release()
    {
        _frontCanvas?.Dispose();
        _backCanvas?.Dispose();
        _front?.Dispose();
        _back?.Dispose();
    }

    public void Dispose() => Release();

    private SKColor Paint(Colour colour, float alpha) => new(colour.R, colour.G, colour.B, (byte)(Math.Clamp(alpha * Opacity, 0, 1) * 255 + 0.5f));

    // ---- shapes -----------------------------------------------------------------------------------

    private static SKPath Shape(ReadOnlySpan<Point> points, bool closed)
    {
        var path = new SKPathBuilder();
        path.MoveTo(points[0].X, points[0].Y);
        foreach (var point in points[1..]) path.LineTo(point.X, point.Y);
        if (closed) path.Close();
        return path.Detach();
    }

    internal void Fill(ReadOnlySpan<Point> points, Colour colour, float alpha)
    {
        using var path = Shape(points, true);
        _fill.Color = Paint(colour, alpha);
        _canvas.DrawPath(path, _fill);
    }

    /// <summary>From one colour at one point to another at the other.</summary>
    internal void Fill(ReadOnlySpan<Point> points, Point from, Colour first, float firstAlpha, Point to, Colour second, float secondAlpha)
    {
        if (from == to) return;
        using var path = Shape(points, true);
        using var shader = SKShader.CreateLinearGradient(new SKPoint(from.X, from.Y), new SKPoint(to.X, to.Y),
            [Paint(first, firstAlpha), Paint(second, secondAlpha)], new float[] { 0, 1 }, SKShaderTileMode.Clamp);
        _fill.Color = SKColors.White;
        _fill.Shader = shader;
        _canvas.DrawPath(path, _fill);
        _fill.Shader = null;
    }

    internal void Box(float x, float y, float width, float height, Colour colour, float alpha)
    {
        _fill.Color = Paint(colour, alpha);
        _canvas.DrawRect(x, y, width, height, _fill);
    }

    /// <summary>A box that fades from left to right.</summary>
    internal void Fade(float x, float y, float width, float height, Colour colour, float left, float right) =>
        Fill([new(x, y), new(x + width, y), new(x + width, y + height), new(x, y + height)], new(x, y), colour, left, new(x + width, y), colour, right);

    private SKPaint Pen(Colour colour, float alpha, float width, bool round)
    {
        _stroke.Color = Paint(colour, alpha);
        _stroke.StrokeWidth = width;
        _stroke.StrokeJoin = round ? SKStrokeJoin.Round : SKStrokeJoin.Miter;
        _stroke.StrokeCap = round ? SKStrokeCap.Round : SKStrokeCap.Butt;
        return _stroke;
    }

    internal void Line(ReadOnlySpan<Point> points, Colour colour, float alpha, float width, bool closed = false, bool round = false)
    {
        using var path = Shape(points, closed);
        _canvas.DrawPath(path, Pen(colour, alpha, width, round));
    }

    internal void Disc(float x, float y, float radius, Colour colour, float alpha)
    {
        _fill.Color = Paint(colour, alpha);
        _canvas.DrawCircle(x, y, radius, _fill);
    }

    internal void Ring(float x, float y, float across, float down, Colour colour, float alpha, float width) =>
        _canvas.DrawOval(x, y, across, down, Pen(colour, alpha, width, false));

    internal void Arc(float x, float y, float radius, float start, float sweep, Colour colour, float alpha, float width) =>
        _canvas.DrawArc(new SKRect(x - radius, y - radius, x + radius, y + radius), start, sweep, false, Pen(colour, alpha, width, true));

    // ---- letters ----------------------------------------------------------------------------------

    private SKFont Font(Weight weight, float size)
    {
        if (!_fonts.TryGetValue((weight, size), out var font))
        {
            font = new SKFont(_faces[(int)weight], size) { Subpixel = true, Edging = SKFontEdging.Antialias, Hinting = SKFontHinting.None };
            _fonts[(weight, size)] = font;
        }
        return font;
    }

    internal float Width(Weight weight, float size, string text) => Font(weight, size).MeasureText(text);

    /// <summary>One line whose middle is at this height. Returns where it ends.</summary>
    internal float Text(Weight weight, float size, float x, float middle, string text, Colour colour, float alpha = 1)
    {
        var font = Font(weight, size);
        _fill.Color = Paint(colour, alpha);
        _canvas.DrawText(text, x, middle - size * 0.62f - font.Metrics.Ascent, SKTextAlign.Left, font, _fill);
        return x + font.MeasureText(text);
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
        var font = Font(weight, size);
        var line = font.Metrics.Descent - font.Metrics.Ascent + font.Metrics.Leading;
        var room = Math.Max(1, (int)(height / line + 0.01f));
        var lines = new List<string>();
        foreach (var part in text.Split('\n'))
        {
            var current = "";
            foreach (var word in part.Split(' '))
            {
                var longer = current.Length == 0 ? word : current + " " + word;
                if (font.MeasureText(longer) <= width || current.Length == 0)
                {
                    current = longer;
                    continue;
                }
                lines.Add(current);
                current = word;
            }
            lines.Add(current);
        }
        if (lines.Count > room)
        {
            lines.RemoveRange(room, lines.Count - room);
            var last = lines[^1];
            while (font.MeasureText(last + "…") > width && last.LastIndexOf(' ') is var at and > 0) last = last[..at];
            lines[^1] = last + "…";
        }
        for (var i = 0; i < lines.Count; i++)
        {
            Text(weight, size, x, y + line * i + size * 0.62f, Shorten(weight, size, lines[i], width), colour, alpha);
        }
    }
}
