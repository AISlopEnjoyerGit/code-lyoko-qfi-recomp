namespace CodeLyoko.Setup;

internal readonly record struct Point(float X, float Y);

internal readonly record struct Colour(byte R, byte G, byte B);

internal enum Weight { Medium, SemiBold, Bold }

// Canvas, what the window is drawn with, is GDI+ on Windows (Canvas.Windows.cs) and Skia elsewhere (Canvas.Skia.cs).
