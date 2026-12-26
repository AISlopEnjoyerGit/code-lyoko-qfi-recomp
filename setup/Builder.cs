using System.Diagnostics;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace CodeLyoko.Setup;

/// <summary>What packaging/package.py recorded about the build: everything but the game's own code comes compiled.</summary>
internal sealed record Kit(
    string Version,
    string DolSha256,
    string Precompiled,
    string[] ShardFlags,
    string[] RegistrationFlags,
    string[] DataFlags,
    string[] LinkFlags,
    string[] LinkInputs,
    string[]? BlobFlags = null,
    string? Compiler = null); // in the kit; on macOS there is none, it is Apple's

/// <summary>The parts of the work, in order.</summary>
internal enum Stage { Copy, Translate, Compile, Textures, Dlss, Fsr }

/// <summary>Disc image -> files -> C++ of the game's code -> program.</summary>
internal sealed class Builder(Layout layout, Options options, Action<double, string> progress)
{
    private readonly Kit _kit = JsonSerializer.Deserialize<Kit>(File.ReadAllText(Path.Combine(layout.Kit, "kit.json")))
                                ?? throw new SetupException("kit.json is empty");
    private double _shown;

    internal Stage Now { get; private set; }

    /// <summary>The game is made, but its HD textures could not be.</summary>
    internal bool TexturesFailed { get; private set; }

    internal static bool IsBuilt(Layout layout)
    {
        try
        {
            var version = JsonSerializer.Deserialize<Kit>(File.ReadAllText(Path.Combine(layout.Kit, "kit.json")))!.Version;
            return File.Exists(layout.GameProgram) && File.Exists(layout.Stamp) && File.ReadAllText(layout.Stamp).Trim() == version &&
                   File.Exists(Path.Combine(layout.Disc, "sys", "main.dol"));
        }
        catch (IOException)
        {
            return false;
        }
    }

    private void Report(double fraction, string text)
    {
        // the textures take about as long as all the rest
        if (options.HdTextures) fraction = fraction < 0.95 ? fraction * 0.5 : 0.475 + (fraction - 0.95) * 10.5;
        _shown = Math.Max(_shown, fraction);
        progress(_shown, text);
    }

    internal void Run(CancellationToken cancel)
    {
        var built = IsBuilt(layout);
        if (!built && layout.Game != layout.GameFiles) // the ones of an earlier version go
        {
            Clear(layout.Game);
            Copy(layout.GameFiles, layout.Game);
        }
        if (!built) Compiler(); // before anything long
        var config = Path.Combine(layout.Data, "user", "Config.toml");
        if (!File.Exists(config))
        {
            Directory.CreateDirectory(Path.GetDirectoryName(config)!);
            File.Copy(Path.Combine(layout.Game, "default.toml"), config);
        }
        if (!built)
        {
            Unpack(cancel);
            File.Delete(layout.Stamp);
            Clear(layout.Work);
            Directory.CreateDirectory(layout.Work);
            Now = Stage.Translate;
            Translate(cancel);
            Now = Stage.Compile;
            Compile(cancel);
            Clear(layout.Work);
            File.WriteAllText(layout.Stamp, _kit.Version);
        }
        if (options.HdTextures)
        {
            Now = Stage.Textures;
            TexturesFailed = !MakeTextures(cancel);
            if (!TexturesFailed) TurnOn(config, "hd_textures = false", "hd_textures = true");
        }
        if (options.Streamline) // last: without a connection, everything else is there
        {
            Now = Stage.Dlss;
            var had = Streamline.Present(layout.Streamline);
            Streamline.Fetch(layout.Streamline, options.NvidiaLicense, (fraction, text) => Report(0.985 + 0.014 * fraction, text), cancel);
            if (!had) TurnOn(config, "dlss = \"off\"", "dlss = \"dlaa\"");
        }
        if (options.FetchFsr)
        {
            Now = Stage.Fsr;
            var had = Fsr.Present(layout.Fsr);
            Fsr.Fetch(layout.Fsr, (fraction, text) => Report(0.985 + 0.014 * fraction, text), cancel);
            if (!had) TurnOn(config, "dlss = \"off\"", "dlss = \"dlaa\"");
        }
        Report(1, built ? "Already built" : Say.In("Ready", "Listo", "Prêt", "Pronto"));
    }

    private static void TurnOn(string config, string off, string on)
    {
        var lines = File.ReadAllLines(config);
        for (var i = 0; i < lines.Length; i++)
        {
            if (lines[i].Trim() == off) lines[i] = on;
        }
        File.WriteAllText(config, string.Join('\n', lines) + "\n", new UTF8Encoding(false));
    }

    private static void Clear(string folder)
    {
        for (var attempt = 0; Directory.Exists(folder); attempt++)
        {
            try
            {
                Directory.Delete(folder, true);
            }
            catch (Exception problem) when (problem is IOException or UnauthorizedAccessException && attempt < 20)
            {
                Thread.Sleep(150); // an antivirus still looking at the new files
            }
        }
    }

    // ---- the player's copy ------------------------------------------------------------------------

    private bool DiscIsRight(string folder)
    {
        var dol = Path.Combine(folder, "sys", "main.dol");
        if (!File.Exists(dol) || !Directory.Exists(Path.Combine(folder, "files", "data"))) return false;
        using var stream = File.OpenRead(dol);
        return Convert.ToHexString(Translator.Core.Sha256.HashData(stream)).Equals(_kit.DolSha256, StringComparison.OrdinalIgnoreCase);
    }

    private static string WrongGame(string? id) =>
        (id is null
            ? Say.In("This is not a Wii disc image that can be read.", "Esto no es una imagen de disco de Wii que se pueda leer.",
                     "Ce n'est pas une image de disque Wii lisible.", "Questa non è un'immagine di disco Wii leggibile.")
            : Say.In($"This is another game or region ({id}).", $"Este es otro juego u otra región ({id}).",
                     $"C'est un autre jeu ou une autre région ({id}).", $"Questo è un altro gioco o un'altra regione ({id}).")) + " " +
        Say.In("The European Code Lyoko: Quest for Infinity is needed, RLKPFK.", "Hace falta Code Lyoko: Quest for Infinity europeo, RLKPFK.",
               "Il faut Code Lyoko : Quest for Infinity européen, RLKPFK.", "Serve Code Lyoko: Quest for Infinity europeo, RLKPFK.");

    private void Unpack(CancellationToken cancel)
    {
        if (DiscIsRight(layout.Disc))
        {
            Report(0.30, Say.In("Your copy is already unpacked", "Tu copia ya está extraída", "Votre copie est déjà extraite", "La tua copia è già estratta"));
            return;
        }
        if (string.IsNullOrWhiteSpace(options.Copy))
        {
            throw new SetupException(Say.In("Choose your copy of the game.", "Elige tu copia del juego.", "Choisissez votre copie du jeu.", "Scegli la tua copia del gioco."));
        }
        var copy = Path.GetFullPath(options.Copy);
        var text = Say.In("Unpacking your copy", "Extrayendo tu copia", "Extraction de votre copie", "Estrazione della tua copia");
        Report(0.0, text);
        var partial = layout.Disc + ".part";
        Clear(partial);
        Directory.CreateDirectory(layout.Data);
        if (Directory.Exists(copy))
        {
            // extracted already: the folder itself, or one holding it
            var root = new[] { copy, Path.Combine(copy, "DATA") }.FirstOrDefault(DiscIsRight) ??
                       throw new WrongCopyException(WrongGame(DiscId(Path.Combine(copy, "sys", "boot.bin"))));
            var files = new DirectoryInfo(root).GetFiles("*", SearchOption.AllDirectories);
            NeedSpace(files.Sum(f => f.Length));
            long total = Math.Max(1, files.Sum(f => f.Length)), done = 0;
            foreach (var file in files)
            {
                cancel.ThrowIfCancellationRequested();
                var target = Path.Combine(partial, Path.GetRelativePath(root, file.FullName));
                Directory.CreateDirectory(Path.GetDirectoryName(target)!);
                file.CopyTo(target);
                done += file.Length;
                Report(0.30 * done / total, text);
            }
        }
        else
        {
            if (!File.Exists(copy))
            {
                throw new WrongCopyException(Say.In("The file is not there any more.", "El archivo ya no está.", "Le fichier n'est plus là.", "Il file non c'è più."));
            }
            var tool = Path.Combine(layout.Kit, OperatingSystem.IsWindows() ? "nodtool.exe" : "nodtool");
            if (OperatingSystem.IsMacOS())
            {
                Directory.CreateDirectory(layout.Work);
                CopyFile(tool, Path.Combine(layout.Work, "nodtool"));
                tool = Path.Combine(layout.Work, "nodtool");
            }
            var info = Capture(tool, ["--no-color", "info", copy], cancel);
            var id = info.Split('\n').Select(line => line.Trim())
                .Select(line => System.Text.RegularExpressions.Regex.Match(line, @"\b(?:Game ID|ID)\s*:?\s*([A-Z0-9]{6})\b"))
                .FirstOrDefault(match => match.Success)?.Groups[1].Value;
            if (id != "RLKPFK") throw new WrongCopyException(WrongGame(id));
            const long expected = 3_650_000_000;
            NeedSpace(expected);
            using var process = Start(tool, ["--no-color", "extract", "-q", copy, partial], layout.Data, out var output);
            while (!process.WaitForExit(700))
            {
                if (cancel.IsCancellationRequested) Stop(process);
                long size = 0;
                try
                {
                    size = new DirectoryInfo(partial).EnumerateFiles("*", SearchOption.AllDirectories).Sum(f => f.Length);
                }
                catch (IOException)
                {
                }
                Report(0.30 * Math.Min(1.0, (double)size / expected), text);
            }
            process.WaitForExit();
            cancel.ThrowIfCancellationRequested();
            if (process.ExitCode != 0) throw new SetupException(Tail(output));
        }
        if (!DiscIsRight(partial))
        {
            Clear(partial);
            throw new WrongCopyException(Say.In("Its program is not the original one: a modified or damaged copy.",
                "Su programa no es el original: es una copia modificada o dañada.", "Son programme n'est pas l'original : copie modifiée ou endommagée.",
                "Il suo programma non è l'originale: una copia modificata o danneggiata."));
        }
        Clear(layout.Disc);
        Directory.Move(partial, layout.Disc);
    }

    private static string? DiscId(string boot)
    {
        if (!File.Exists(boot)) return null;
        var bytes = File.ReadAllBytes(boot);
        return bytes.Length < 6 ? null : Encoding.ASCII.GetString(bytes, 0, 6);
    }

    private void NeedSpace(long bytes)
    {
        var free = layout.Free();
        if (free < bytes + 1_500_000_000)
        {
            var need = (bytes + 1_500_000_000) / 1_000_000_000.0;
            throw new SetupException(Say.In($"{need:0.0} GB free are needed on the drive of the game.", $"Hacen falta {need:0.0} GB libres en la unidad del juego.",
                $"Il faut {need:0.0} Go libres sur le disque du jeu.", $"Servono {need:0.0} GB liberi sull'unità del gioco."));
        }
    }

    // ---- translating and compiling ----------------------------------------------------------------

    private string Workspace => Path.Combine(layout.Work, "port");

    private void Translate(CancellationToken cancel)
    {
        var text = Say.In("Translating the game's code", "Traduciendo el código del juego", "Traduction du code du jeu", "Traduzione del codice del gioco");
        Report(0.31, text);
        // the translator works inside one tree: its project, the runtime's sources and the player's main.dol
        foreach (var part in new[] { "projects", Path.Combine("runtime", "src"), Path.Combine("runtime", "include") })
        {
            Copy(Path.Combine(layout.Kit, "port", part), Path.Combine(Workspace, part));
        }
        Directory.CreateDirectory(Path.Combine(Workspace, "game-lyoko", "sys"));
        File.Copy(Path.Combine(layout.Disc, "sys", "main.dol"), Path.Combine(Workspace, "game-lyoko", "sys", "main.dol"));
        const string project = "projects/lyoko-rlkpfk/recomp.yml";
        string[][] steps =
        [
            ["translate-recursive", "0x8000403C", "--project", project, "--outdir", "generated/functions", "--output-metadata",
             "generated/base_translation_output.json", "--production-source-bundle", "generated/base_translation_sources.bin", "--no-function-files",
             "--prune-stale", "--threads", Threads().ToString()],
            ["generate-data-init", "--project", project],
            ["emit-build-shards", "--project", project, "--base-metadata", "generated/base_translation_output.json", "--base-functions-dir",
             "generated/functions", "--native-source-dir", "runtime/src", "--out", "generated/build_shards"],
        ];
        for (var i = 0; i < steps.Length; i++)
        {
            Execute(Environment.ProcessPath!, ["--translator", .. steps[i]], Workspace, cancel, () => Report(_shown + 0.0005, text));
            Report(0.36 + 0.02 * i, text);
        }
    }

    private int Threads()
    {
        // the compiler takes up to 1 GB for each file
        var memory = GC.GetGCMemoryInfo().TotalAvailableMemoryBytes / 1_100_000_000;
        return (int)Math.Clamp(Math.Min(Environment.ProcessorCount, memory), 1, 32);
    }

    private string Compiler()
    {
        if (_kit.Compiler is not null) return Path.Combine(layout.Kit, _kit.Compiler);
        if (!OperatingSystem.IsMacOS()) return Path.Combine(layout.Kit, "toolchain", "bin", OperatingSystem.IsWindows() ? "clang++.exe" : "clang++");
        // Apple does not let anybody pass its compiler on. /usr/bin/clang++ is always there, but without the tools it only asks for them.
        using var tools = Start("/usr/bin/xcode-select", ["-p"], "/", out _);
        tools.WaitForExit();
        if (tools.ExitCode == 0) return "/usr/bin/clang++";
        using var install = Start("/usr/bin/xcode-select", ["--install"], "/", out _);
        install.WaitForExit();
        throw new SetupException(Say.In("Apple's command line tools are needed. macOS is offering them now: install them and press the button again.",
            "Hacen falta las herramientas de línea de comandos de Apple. macOS te las ofrece ahora: instálalas y vuelve a pulsar el botón.",
            "Les outils en ligne de commande d'Apple sont nécessaires. macOS les propose : installez-les puis appuyez de nouveau sur le bouton.",
            "Servono gli strumenti da riga di comando di Apple. macOS li propone ora: installali e premi di nuovo il pulsante."));
    }

    private void Compile(CancellationToken cancel)
    {
        var compiler = Compiler();
        var generated = Path.Combine(Workspace, "generated");
        var objects = Path.Combine(layout.Work, "obj");
        Directory.CreateDirectory(objects);
        // kit.json writes its own folder and the workspace as names
        string Fill(string flag) => flag.Replace("{kit}", layout.Kit.Replace('\\', '/')).Replace("{work}", Workspace.Replace('\\', '/'));
        var precompiled = Path.Combine(objects, "translated.pch");
        var text = Say.In("Compiling the game for this PC", "Compilando el juego para este PC", "Compilation du jeu pour ce PC", "Compilazione del gioco per questo PC");
        Report(0.41, text);
        Execute(compiler, [.. _kit.ShardFlags.Select(Fill), "-fpch-instantiate-templates", "-x", "c++-header", Fill(_kit.Precompiled), "-o", precompiled], objects, cancel);

        var jobs = new List<(string Source, string Object, string[] Arguments)>();
        void Add(IEnumerable<string> sources, string[] flags, bool usesPrecompiled)
        {
            foreach (var source in sources.Order(StringComparer.Ordinal))
            {
                var target = Path.Combine(objects, Path.GetFileName(source) + ".obj");
                string[] arguments = [.. flags.Select(Fill), .. usesPrecompiled ? new[] { "-include-pch", precompiled } : [], "-c", source, "-o", target];
                jobs.Add((source, target, arguments));
            }
        }
        var shards = Path.Combine(generated, "build_shards");
        Add(Directory.EnumerateFiles(Path.Combine(shards, "base_common"), "*.cpp"), _kit.ShardFlags, true);
        Add(Directory.EnumerateFiles(Path.Combine(shards, "base_dispatch"), "*.cpp"), _kit.RegistrationFlags, false);
        Add(Directory.EnumerateFiles(Path.Combine(shards, "base_registration"), "*.cpp"), _kit.RegistrationFlags, false);
        Add([Path.Combine(generated, "data_sections_init.cpp"), Path.Combine(generated, "guest_symbol_table.cpp")], _kit.DataFlags, false);
        Add([Path.Combine(generated, "data_sections_init_blobs.S")], _kit.BlobFlags ?? [], false);

        double total = jobs.Sum(job => (double)new FileInfo(job.Source).Length), done = 0;
        var gate = new object();
        using var stop = CancellationTokenSource.CreateLinkedTokenSource(cancel);
        try
        {
            Parallel.ForEach(jobs.OrderByDescending(job => new FileInfo(job.Source).Length),
                new ParallelOptions { MaxDegreeOfParallelism = Threads(), CancellationToken = stop.Token }, job =>
                {
                    try
                    {
                        Execute(compiler, job.Arguments, objects, stop.Token);
                    }
                    catch
                    {
                        stop.Cancel();
                        throw;
                    }
                    lock (gate)
                    {
                        done += new FileInfo(job.Source).Length;
                        Report(0.42 + 0.50 * done / total, text);
                    }
                });
        }
        catch (AggregateException problems)
        {
            throw problems.Flatten().InnerExceptions.FirstOrDefault(e => e is SetupException) ?? problems;
        }

        Report(0.93, Say.In("Putting the game together", "Montando el juego", "Assemblage du jeu", "Assemblaggio del gioco"));
        var response = Path.Combine(objects, "link.rsp");
        var made = jobs.Where(job => !job.Source.Contains("base_common")).Select(job => job.Object).ToArray();
        var library = jobs.Where(job => job.Source.Contains("base_common")).Select(job => job.Object).ToArray();
        var target = Path.Combine(objects, Path.GetFileName(layout.GameProgram));
        var inputs = _kit.LinkInputs.SelectMany(input => input switch
        {
            "{translated}" => library,
            "{registration}" => made,
            _ => new[] { Fill(input) },
        });
        File.WriteAllLines(response, inputs.Append("-o").Append(target).Select(line => line.StartsWith('-') ? line : $"\"{line.Replace('\\', '/')}\""),
            new UTF8Encoding(false));
        Execute(compiler, [.. _kit.LinkFlags.Select(Fill), "@" + response], objects, cancel);
        for (var attempt = 0; ; attempt++)
        {
            try
            {
                File.Move(target, layout.GameProgram, true);
                break;
            }
            catch (Exception problem) when (problem is IOException or UnauthorizedAccessException)
            {
                if (attempt >= 20)
                {
                    throw new SetupException(Say.In("The game is running: close it and try again.", "El juego está abierto: ciérralo y vuelve a intentarlo.",
                        "Le jeu est ouvert : fermez-le et réessayez.", "Il gioco è aperto: chiudilo e riprova."));
                }
                Thread.Sleep(200);
            }
        }
    }

    // ---- extras -----------------------------------------------------------------------------------

    private bool MakeTextures(CancellationToken cancel)
    {
        var text = Say.In("Making the HD textures", "Creando las texturas HD", "Création des textures HD", "Creazione delle texture HD");
        Report(0.95, text);
        var start = StartInfo(layout.GameProgram, ["--make-hd-textures"], layout.Game);
        start.Environment["LYOKO_DATA"] = layout.Data;
        var output = new List<string>();
        using var process = Run(start, output, line =>
        {
            var match = System.Text.RegularExpressions.Regex.Match(line, @"^HD textures: (\d+)/(\d+)");
            if (match.Success)
            {
                Report(0.95 + 0.035 * int.Parse(match.Groups[1].Value) / int.Parse(match.Groups[2].Value), $"{text}: {match.Groups[1].Value}/{match.Groups[2].Value}");
            }
        });
        Wait(process, cancel, null);
        // the game plays without them, and the menu can make them later
        if (process.ExitCode != 0) Console.WriteLine(Tail(output));
        return process.ExitCode == 0;
    }

    // ---- processes --------------------------------------------------------------------------------

    private static ProcessStartInfo StartInfo(string program, IEnumerable<string> arguments, string folder)
    {
        var start = new ProcessStartInfo(program)
        {
            UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = folder, RedirectStandardOutput = true, RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8,
        };
        foreach (var argument in arguments) start.ArgumentList.Add(argument);
        return start;
    }

    private static Process Run(ProcessStartInfo start, List<string> output, Action<string>? line = null)
    {
        var process = new Process { StartInfo = start };
        void Take(object sender, DataReceivedEventArgs data)
        {
            if (data.Data is null) return;
            lock (output) output.Add(data.Data);
            line?.Invoke(data.Data);
        }
        process.OutputDataReceived += Take;
        process.ErrorDataReceived += Take;
        try
        {
            process.Start();
        }
        catch (System.ComponentModel.Win32Exception problem)
        {
            throw new SetupException(Say.In($"{Path.GetFileName(start.FileName)} could not be started; an antivirus may have blocked it. ",
                $"No se pudo iniciar {Path.GetFileName(start.FileName)}; quizá lo ha bloqueado un antivirus. ",
                $"{Path.GetFileName(start.FileName)} n'a pas pu démarrer ; un antivirus l'a peut-être bloqué. ",
                $"Impossibile avviare {Path.GetFileName(start.FileName)}; forse un antivirus l'ha bloccato. ") + problem.Message);
        }
        try
        {
            if (OperatingSystem.IsWindows()) process.PriorityClass = ProcessPriorityClass.BelowNormal;
        }
        catch (Exception)
        {
            // it already ended
        }
        process.BeginOutputReadLine();
        process.BeginErrorReadLine();
        return process;
    }

    private static Process Start(string program, IEnumerable<string> arguments, string folder, out List<string> output)
    {
        output = [];
        return Run(StartInfo(program, arguments, folder), output);
    }

    private static void Stop(Process process)
    {
        try
        {
            process.Kill(true);
        }
        catch (InvalidOperationException)
        {
        }
    }

    private static void Wait(Process process, CancellationToken cancel, Action? tick)
    {
        while (!process.WaitForExit(300))
        {
            if (cancel.IsCancellationRequested) Stop(process);
            tick?.Invoke();
        }
        process.WaitForExit();
        cancel.ThrowIfCancellationRequested();
    }

    private static void Execute(string program, IEnumerable<string> arguments, string folder, CancellationToken cancel, Action? tick = null)
    {
        using var process = Start(program, arguments, folder, out var output);
        Wait(process, cancel, tick);
        if (process.ExitCode != 0)
        {
            throw new SetupException($"{Tail(output)}\n{Path.GetFileName(program)}: {process.ExitCode}");
        }
    }

    private static string Capture(string program, IEnumerable<string> arguments, CancellationToken cancel)
    {
        using var process = Start(program, arguments, Path.GetDirectoryName(program)!, out var output);
        Wait(process, cancel, null);
        lock (output) return string.Join('\n', output);
    }

    private static string Tail(List<string> output)
    {
        lock (output) return string.Join('\n', output.Where(line => line.Trim().Length > 0).TakeLast(8));
    }

    private static void CopyFile(string from, string to)
    {
        if (!OperatingSystem.IsMacOS())
        {
            File.Copy(from, to, true); // with its permissions
            return;
        }
        // A copy would keep macOS's mark of a download, and it asks again for each program that has it. The player already allowed this one.
        File.Delete(to);
        File.WriteAllBytes(to, File.ReadAllBytes(from));
        File.SetUnixFileMode(to, File.GetUnixFileMode(from) | UnixFileMode.UserWrite);
    }

    private static void Copy(string from, string to)
    {
        foreach (var file in Directory.EnumerateFiles(from, "*", SearchOption.AllDirectories))
        {
            var target = Path.Combine(to, Path.GetRelativePath(from, file));
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            CopyFile(file, target);
        }
    }
}
