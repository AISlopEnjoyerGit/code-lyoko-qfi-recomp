using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;

namespace CodeLyoko.Setup;

/// <summary>
/// One program for everything a player does: without arguments it makes the game the first time and
/// starts it; a launcher uses --prepare and --play.
/// </summary>
internal static class Program
{
    internal const int NotReady = 20;
    internal const int CannotStart = 21;

    internal static readonly string Name = OperatingSystem.IsWindows() ? "CodeLyoko.exe" : "Code Lyoko";

    private static int Main(string[] args)
    {
        if (args.Length > 0 && args[0] == "--translator")
        {
            var entry = System.Reflection.Assembly.Load("Translator.Cli").EntryPoint!;
            try
            {
                return (int)(entry.Invoke(null, System.Reflection.BindingFlags.DoNotWrapExceptions, null, [args[1..]], null) ?? 0);
            }
            catch (Exception problem)
            {
                Console.Error.WriteLine(problem);
                return 1;
            }
        }

        var options = Options.Parse(args);
        if (options.Help)
        {
            if (OperatingSystem.IsWindows()) Native.AttachConsole(-1);
            Console.WriteLine(Options.Usage);
            return 0;
        }
        if (options.Prepare || options.AddDlss || options.AddFsr)
        {
            return PrepareInConsole(options);
        }
        var layout = new Layout(options.Data);
        if (options.Play)
        {
            if (Builder.IsBuilt(layout)) return Play(layout, options.GameArguments);
            Console.Error.WriteLine("The game is not set up yet: run it with --prepare --game=<your disc image>");
            return NotReady;
        }
        return Window.Run(layout, options);
    }

    private static int PrepareInConsole(Options options)
    {
        if (OperatingSystem.IsWindows() && !Console.IsOutputRedirected) Native.AttachConsole(-1);
        var output = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { AutoFlush = true };
        Console.SetOut(output);
        var gate = new object();
        var last = "";
        try
        {
            void Report(double fraction, string text)
            {
                var line = $"progress {fraction.ToString("0.000", System.Globalization.CultureInfo.InvariantCulture)} {text}";
                lock (gate)
                {
                    if (line != last) output.WriteLine(line);
                    last = line;
                }
            }
            var layout = new Layout(options.Data);
            if (options.AddDlss)
            {
                Streamline.Fetch(layout.Streamline, options.NvidiaLicense, Report, CancellationToken.None);
                return 0;
            }
            if (options.AddFsr)
            {
                Fsr.Fetch(layout.Fsr, Report, CancellationToken.None);
                return 0;
            }
            new Builder(layout, options, Report).Run(CancellationToken.None);
            return 0;
        }
        catch (WrongCopyException problem)
        {
            output.WriteLine($"wrong-input game {problem.Message}");
            return 2;
        }
        catch (Exception problem)
        {
            output.WriteLine(problem is SetupException ? problem.Message : problem.ToString());
            return 1;
        }
    }

    internal static int Play(Layout layout, IReadOnlyList<string> arguments)
    {
        var start = new ProcessStartInfo(layout.GameProgram) { UseShellExecute = false, WorkingDirectory = layout.Game };
        foreach (var argument in arguments) start.ArgumentList.Add(argument);
        start.Environment["LYOKO_DATA"] = layout.Data;
        try
        {
            using var game = Process.Start(start)!;
            if (OperatingSystem.IsWindows()) Native.AllowSetForegroundWindow(game.Id);
            game.WaitForExit();
            return game.ExitCode;
        }
        catch (Exception problem)
        {
            Console.Error.WriteLine(problem.Message);
            return CannotStart;
        }
    }
}

internal sealed class Options
{
    internal const string Usage = """
        CodeLyoko.exe                      sets the game up the first time, then plays
        CodeLyoko.exe --prepare --game=F   makes the game from F (.wbfs, .iso, .rvz, .wia, .gcz, .ciso or an extracted folder)
              --data=DIR                   where everything is written (default: recompdata next to this program)
              --hd-textures                also makes the HD textures (needs a graphics card with Vulkan)
              --fetch-streamline --accept-nvidia-license
                                           also downloads DLSS and Frame Generation from NVIDIA
              --fetch-fsr                  also downloads FSR and Frame Generation from AMD
        CodeLyoko.exe --add-dlss --accept-nvidia-license
                                           only downloads them, for a game that is already made
        CodeLyoko.exe --add-fsr            the same with FSR
        CodeLyoko.exe --play [-- ...]      plays; what follows -- goes to the game
        """;

    internal bool Help, Prepare, Play, HdTextures, Streamline, NvidiaLicense, AddDlss, FetchFsr, AddFsr;
    internal string? Copy, Data;
    internal List<string> GameArguments = [];

    internal static Options Parse(string[] args)
    {
        var options = new Options();
        for (var i = 0; i < args.Length; i++)
        {
            var (name, value) = args[i].IndexOf('=') is var at and > 0 ? (args[i][..at], args[i][(at + 1)..]) : (args[i], null);
            string Next() => value ?? (i + 1 < args.Length ? args[++i] : throw new SetupException($"{name} needs a value"));
            switch (name)
            {
                case "--prepare": options.Prepare = true; break;
                case "--play": options.Play = true; break;
                case "--game": options.Copy = Next(); break;
                case "--data": options.Data = Next(); break;
                case "--hd-textures": options.HdTextures = true; break;
                case "--fetch-streamline": options.Streamline = true; break;
                case "--add-dlss": options.AddDlss = true; break;
                case "--fetch-fsr": options.FetchFsr = true; break;
                case "--add-fsr": options.AddFsr = true; break;
                case "--accept-nvidia-license": options.NvidiaLicense = true; break;
                case "--help" or "-h" or "/?": options.Help = true; break;
                case "--": options.GameArguments.AddRange(args[(i + 1)..]); return options;
                default: options.GameArguments.Add(args[i]); break;
            }
        }
        return options;
    }
}

/// <summary>Where things are. Everything that is written goes to Data, except the program made for this PC.</summary>
internal sealed class Layout
{
    internal readonly string Install = Path.TrimEndingDirectorySeparator(AppContext.BaseDirectory);
    internal readonly string Data;

    // On Windows the game is made next to this program. An AppImage and an app of macOS cannot be written to: there it goes to Data.
    private readonly string _resources;

    internal Layout(string? data)
    {
        data ??= Environment.GetEnvironmentVariable("RECOMPLAUNCHER_DATA");
        var resources = Path.Combine(Path.GetDirectoryName(Install) ?? Install, "Resources");
        _resources = OperatingSystem.IsMacOS() && Directory.Exists(Path.Combine(resources, "kit")) ? resources : Install;
        var home = Environment.GetEnvironmentVariable("HOME") ?? "/";
        var usual = OperatingSystem.IsWindows() ? Path.Combine(Install, "recompdata")
            : OperatingSystem.IsMacOS() ? Path.Combine(home, "Library", "Application Support", "CodeLyokoQFI")
            : Path.Combine(Environment.GetEnvironmentVariable("XDG_DATA_HOME") is { Length: > 0 } given ? given : Path.Combine(home, ".local", "share"), "CodeLyokoQFI");
        Data = Path.GetFullPath(string.IsNullOrWhiteSpace(data) ? usual : data);
    }

    /// <summary>Bytes that can still be written where the game goes.</summary>
    internal long Free()
    {
        if (OperatingSystem.IsWindows()) return new DriveInfo(Path.GetPathRoot(Data)!).AvailableFreeSpace;
        var folder = Data;
        while (!Directory.Exists(folder)) folder = Path.GetDirectoryName(folder) ?? "/";
        return new DriveInfo(folder).AvailableFreeSpace;
    }

    internal string Kit => Path.Combine(_resources, "kit");
    internal string GameFiles => Path.Combine(_resources, "Game"); // as they come
    internal string Game => OperatingSystem.IsWindows() ? GameFiles : Path.Combine(Data, "Game");
    internal string GameProgram => Path.Combine(Game, OperatingSystem.IsWindows() ? "CodeLyokoQFI.exe" : "CodeLyokoQFI");
    internal string Stamp => Path.Combine(Game, "built.txt");
    internal string Streamline => Path.Combine(Game, "streamline");
    internal string Fsr => Path.Combine(Game, "fsr");
    internal string Disc => Path.Combine(Data, "disc");
    internal string Work => Path.Combine(Data, "cache", "build");
}

/// <summary>Something the player can act on.</summary>
internal class SetupException(string message) : Exception(message);

/// <summary>The file the player chose is not this game.</summary>
internal sealed class WrongCopyException(string message) : SetupException(message);

/// <summary>Texts in the languages the game has.</summary>
internal static class Say
{
    // LYOKO_SETUP_LANGUAGE is for looking at the others
    private static readonly int Language = Environment.GetEnvironmentVariable("LYOKO_SETUP_LANGUAGE") switch
    {
        "en" => 0, "es" => 1, "fr" => 2, "it" => 3,
        _ => OperatingSystem.IsWindows() ? (Native.GetUserDefaultUILanguage() & 0x3FF) switch { 0x0A => 1, 0x0C => 2, 0x10 => 3, _ => 0 } : Unix(),
    };

    private static int Unix()
    {
        var name = new[] { "LC_ALL", "LC_MESSAGES", "LANG" }.Select(Environment.GetEnvironmentVariable).FirstOrDefault(value => !string.IsNullOrEmpty(value)) ?? "";
        if (OperatingSystem.IsMacOS()) // programs opened from the Finder have no LANG
        {
            try
            {
                using var process = Process.Start(new ProcessStartInfo("/usr/bin/defaults", ["read", "-g", "AppleLanguages"]) { RedirectStandardOutput = true, RedirectStandardError = true });
                var text = process!.StandardOutput.ReadToEnd();
                if (text.IndexOf('"') is var at and >= 0) name = text[(at + 1)..];
            }
            catch (System.ComponentModel.Win32Exception)
            {
            }
        }
        return name.Length < 2 ? 0 : name[..2] switch { "es" => 1, "fr" => 2, "it" => 3, _ => 0 };
    }

    internal static string In(string english, string spanish, string french, string italian)
    {
        var text = Language switch { 1 => spanish, 2 => french, 3 => italian, _ => english };
        if (!OperatingSystem.IsMacOS()) return text;
        foreach (var word in new[] { "this", "este", "ce", "questo" }) text = text.Replace(word + " PC", word + " Mac");
        return text;
    }
}

internal static partial class Native
{
    [LibraryImport("kernel32.dll")]
    internal static partial ushort GetUserDefaultUILanguage();

    [LibraryImport("kernel32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    internal static partial bool AttachConsole(int process);

    [LibraryImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    internal static partial bool AllowSetForegroundWindow(int process);
}
