using System.Diagnostics;

namespace CodeLyoko.Setup;

/// <summary>
/// For players without a launcher: one window, drawn like the game's own menu. It asks for the copy and the extras,
/// shows how the game is made and starts it.
/// </summary>
internal sealed partial class Window
{
    private const string Title = "Code Lyoko: Quest for Infinity";
    private const string License = "https://github.com/NVIDIA/DLSS/blob/main/LICENSE.txt";
    private const string FsrLicense = "https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/blob/v2.4.0/docs/license.md";
    private const int W = 960, H = 590;
    private const float L = 392, R = 912; // the page; the tower is to its left

    private static readonly Colour Accent = new(64, 214, 255), Bright = new(226, 243, 250), Dim = new(134, 172, 190), White = new(255, 255, 255),
        Night = new(3, 13, 22), Plate = new(22, 62, 84), Well = new(10, 32, 46), Warning = new(255, 184, 108), Ink = new(4, 24, 36);

    private enum Page { Choose, Making, Ready, Broken }

    private enum Mark { Waiting, Now, Done, Missing }

    private sealed record Step(Stage Stage, string Label)
    {
        internal Mark Mark;
        internal string Note = "";
    }

    private readonly record struct Hot(string Id, float X, float Y, float Width, float Height, Action Act, bool Row)
    {
        internal bool Holds(float x, float y) => x >= X && x < X + Width && y >= Y && y < Y + Height;
    }

    private readonly Layout _layout;
    private readonly Options _options;
    private readonly Canvas _canvas;
    private readonly Stopwatch _clock = Stopwatch.StartNew();
    private readonly Dictionary<string, float> _eased = [];
    private readonly bool _still; // the system is set to show no animations
    private readonly bool _offerDlss, _offerFsr;
    private float _scale = 1;

    private Page _page;
    private string _message = "";
    private bool _wrong; // the message is a problem
    private bool _textures = true, _dlss, _fsr, _play, _closing;
    private List<Step> _steps = [];
    private double _pageSince, _madeSince, _now, _sure = -10;

    private List<Hot> _hot = [], _next = [];
    private string _focus = "image";
    private bool _keyboard;
    private float _mouseX = -1, _mouseY = -1;

    // written by the thread that makes the game
    private readonly object _gate = new();
    private CancellationTokenSource? _cancel;
    private (double Fraction, string Text, Stage Stage) _state;
    private (bool Finished, bool TexturesFailed, Exception? Problem) _outcome;

    private double _spaceAt = -10, _free;

    // ---- from outside -----------------------------------------------------------------------------

    internal static int Run(Layout layout, Options options)
    {
        var kit = File.Exists(Path.Combine(layout.Kit, "kit.json"));
        if (kit && Builder.IsBuilt(layout)) return Program.Play(layout, options.GameArguments);
        var play = Open(layout, options, kit);
        return play ? Program.Play(layout, options.GameArguments) : kit ? 0 : Program.NotReady;
    }

    private Window(Layout layout, Options options, bool kit)
    {
        (_layout, _options) = (layout, options);
        _canvas = new Canvas(Path.Combine(layout.GameFiles, "font"));
        _still = NoAnimations();
        _offerDlss = Streamline.HasNvidia && !Streamline.Present(layout.Streamline);
        _offerFsr = OperatingSystem.IsWindows() && !Streamline.HasNvidia && !Fsr.Present(layout.Fsr); // with an NVIDIA card it can be added in the game's menu
        if (!kit)
        {
            _page = Page.Broken;
            _focus = "close";
        }
        else if (HasDisc && File.Exists(layout.Stamp))
        {
            _textures = false; // an update: what the player has stays as it is
            Make();
        }
        else if (options.Copy is not null || HasDisc)
        {
            _focus = "make";
        }
    }

    private bool HasDisc => File.Exists(Path.Combine(_layout.Disc, "sys", "main.dol"));

    // ---- what it does -----------------------------------------------------------------------------

    private void Go(Page page, string focus)
    {
        (_page, _focus, _pageSince) = (page, focus, _now);
    }

    private void Choose(string? copy)
    {
        if (copy is null) return;
        _options.Copy = copy;
        (_message, _wrong, _focus) = ("", false, "make");
    }

    private void Make()
    {
        _options.HdTextures = _textures;
        _options.Streamline = _options.NvidiaLicense = _dlss;
        _options.FetchFsr = _fsr;
        _steps =
        [
            new(Stage.Copy, Say.In("Unpack your copy", "Extraer tu copia", "Extraire votre copie", "Estrarre la tua copia")),
            new(Stage.Translate, Say.In("Translate the game's code", "Traducir el código del juego", "Traduire le code du jeu", "Tradurre il codice del gioco")),
            new(Stage.Compile, Say.In("Compile it for this PC", "Compilarlo para este PC", "Le compiler pour ce PC", "Compilarlo per questo PC")),
        ];
        if (_textures) _steps.Add(new(Stage.Textures, Say.In("Make the HD textures", "Crear las texturas HD", "Créer les textures HD", "Creare le texture HD")));
        if (_dlss) _steps.Add(new(Stage.Dlss, Say.In("Download NVIDIA DLSS", "Descargar NVIDIA DLSS", "Télécharger NVIDIA DLSS", "Scaricare NVIDIA DLSS")));
        if (_fsr) _steps.Add(new(Stage.Fsr, Say.In("Download AMD FSR", "Descargar AMD FSR", "Télécharger AMD FSR", "Scaricare AMD FSR")));
        _cancel = new CancellationTokenSource();
        (_state, _outcome, _madeSince, _message) = ((0, "", Stage.Copy), default, _now, "");
        Go(Page.Making, "cancel");
        var cancel = _cancel.Token;
        new Thread(() =>
        {
            Exception? problem = null;
            var texturesFailed = false;
            try
            {
#if DEMO
                texturesFailed = Demo.Run(_options, state => { lock (_gate) _state = state; }, cancel);
#else
                Builder builder = null!;
                builder = new Builder(_layout, _options, (fraction, text) =>
                {
                    lock (_gate) _state = (fraction, text, builder.Now);
                });
                builder.Run(cancel);
                texturesFailed = builder.TexturesFailed;
#endif
            }
            catch (Exception e)
            {
                problem = e;
            }
            lock (_gate) _outcome = (true, texturesFailed, problem);
        }) { IsBackground = true }.Start();
    }

    private void Follow()
    {
        (double Fraction, string Text, Stage Stage) state;
        (bool Finished, bool TexturesFailed, Exception? Problem) outcome;
        lock (_gate) (state, outcome) = (_state, _outcome);
        foreach (var step in _steps)
        {
            step.Mark = step.Stage < state.Stage ? Mark.Done : step.Stage == state.Stage ? Mark.Now : Mark.Waiting;
            var colon = state.Text.LastIndexOf(": ", StringComparison.Ordinal);
            step.Note = step.Mark == Mark.Now && colon > 0 ? state.Text[(colon + 2)..].Replace("/", " / ") : "";
        }
        if (!outcome.Finished) return;
        _cancel?.Dispose();
        var cancelled = _cancel is null || outcome.Problem is OperationCanceledException || _cancelled;
        (_cancel, _cancelled) = (null, false);
        if (_closing)
        {
            Leave();
            return;
        }
        var later = Say.In("Later, in the menu", "Más tarde, en el menú", "Plus tard, dans le menu", "Più tardi, nel menu");
        foreach (var step in _steps) (step.Mark, step.Note) = (Mark.Done, "");
        if (outcome.TexturesFailed && _steps.Find(s => s.Stage == Stage.Textures) is { } textures) (textures.Mark, textures.Note) = (Mark.Missing, later);
        if (outcome.Problem is null)
        {
            _message = "";
            Go(Page.Ready, "play");
        }
        else if (!cancelled && Made) // only an extra is missing
        {
            if (_steps.Find(s => s.Stage is Stage.Dlss or Stage.Fsr) is { } extra) (extra.Mark, extra.Note) = (Mark.Missing, later);
            _message = Explain(outcome.Problem);
            Go(Page.Ready, "play");
        }
        else
        {
            (_message, _wrong) = cancelled ? ("", false) : (Explain(outcome.Problem), true);
            if (outcome.Problem is WrongCopyException) _options.Copy = null;
            Go(Page.Choose, _options.Copy is null && !HasDisc ? "image" : "make");
        }
    }

    private bool _cancelled;

    private bool Made =>
#if DEMO
        Demo.Made;
#else
        Builder.IsBuilt(_layout);
#endif

    private string Explain(Exception problem)
    {
        var text = problem is SetupException ? problem.Message : problem.ToString();
        if (text.Length <= 260) return text;
        try
        {
            var file = Path.Combine(_layout.Data, "setup-error.txt");
            File.WriteAllText(file, text);
            return Say.In("Something failed. What happened is written in ", "Algo ha fallado. Lo que pasó está escrito en ", "Un problème est survenu. Les détails sont dans ",
                "Qualcosa è andato storto. I dettagli sono in ") + file;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return text[..260];
        }
    }

    /// <summary>The first press asks, the second one stops.</summary>
    private void Stop()
    {
        if (_cancelled) return;
        if (_now - _sure > 4)
        {
            _sure = _now;
            return;
        }
        _cancelled = true;
        _cancel?.Cancel();
    }

    private void Close()
    {
        if (_page != Page.Making)
        {
            Leave();
            return;
        }
        Stop();
        _closing = _cancelled;
        _focus = "cancel";
    }

    private void Play()
    {
        _play = true;
        Leave();
    }

    private static void Browse(string address)
    {
        try
        {
            Process.Start(new ProcessStartInfo(address) { UseShellExecute = true })?.Dispose();
        }
        catch (System.ComponentModel.Win32Exception)
        {
            // no browser
        }
    }

    // ---- the picture ------------------------------------------------------------------------------

    private float Ease(string id, float to, float speed)
    {
        var from = _eased.GetValueOrDefault(id, to);
        return _eased[id] = from + (to - from) * (1 - MathF.Exp(-speed * _step));
    }

    private float _step;

    private void Draw()
    {
        var before = _now;
        _now = _clock.Elapsed.TotalSeconds;
        _step = (float)Math.Min(0.1, _now - before);
        if (_page == Page.Making) Follow();
        if (!_open) return;
        var title = _page == Page.Making ? $"{Percent} · {Title}" : Title;
        if (title != _title) Name(_title = title);
        var (width, height) = Pixels();
        if (width <= 0 || height <= 0) return;
        _next = [];
        _canvas.Begin(width, height, _scale);
        _canvas.Behind(Backdrop);
        Tower();
        _canvas.Spaced(Weight.Bold, 34, 44, 58, "CODE LYOKO", 2, White);
        _canvas.Spaced(Weight.SemiBold, 13.5f, 45, 88, "QUEST FOR INFINITY", 4.4f, Accent);
        _canvas.Text(Weight.Medium, 13.5f, 44, H - 27, Say.In("Unofficial PC port", "Port no oficial", "Portage PC non officiel", "Port PC non ufficiale") + "  " + Version, Dim, 0.8f);
        Corner("minimise", R - 34, Minimise);
        Corner("quit", R, Close);
        // a page comes in from the right
        var shown = _still ? 1 : 1 - MathF.Pow(1 - (float)Math.Clamp((_now - _pageSince) / 0.28, 0, 1), 3);
        _canvas.Opacity = shown;
        switch (_page)
        {
            case Page.Choose: ChoosePage(); break;
            case Page.Making: MakingPage(); break;
            case Page.Ready: ReadyPage(); break;
            default: BrokenPage(); break;
        }
        _hot = _next;
        if (!_hot.Exists(h => h.Id == _focus)) _focus = _hot.Find(h => h.Row).Id ?? _focus;
        Present();
    }

    private string _title = "";

    private static readonly string Version = typeof(Window).Assembly.GetName().Version?.ToString(3) ?? "";

    private string Percent => $"{(int)(_state.Fraction * 100)} %";

    private float Time => _still ? 0 : (float)_now;

    private void Backdrop()
    {
        _canvas.Box(0, 0, W, H, Night, 1);
        _canvas.Fill([new(0, 0), new(W, 0), new(W, H), new(0, H)], new(0, 0), new(8, 34, 52), 0.9f, new(W * 0.8f, H), Night, 0);
        // the menu's net of hexagons, drifting
        const float radius = 46, across = radius * 1.5f;
        var down = radius * MathF.Sqrt(3);
        var drift = Time * 5 % down;
        Span<Point> hexagon = stackalloc Point[6];
        for (var column = 0; column * across < W + radius; column++)
        {
            for (var line = -1; line * down < H + radius; line++)
            {
                var x = column * across;
                var y = line * down + (column % 2 != 0 ? down / 2 : 0) + drift;
                var wave = 0.5f + 0.5f * MathF.Sin(Time * 0.6f + x * 0.004f + y * 0.007f);
                for (var i = 0; i < 6; i++) hexagon[i] = new(x + MathF.Cos(MathF.PI / 3 * i) * (radius - 2), y + MathF.Sin(MathF.PI / 3 * i) * (radius - 2));
                _canvas.Line(hexagon, Accent, (0.02f + 0.05f * wave) * (0.35f + 0.65f * x / W), 1, true);
            }
        }
    }

    /// <summary>The tower of the port's icon. It fills with light as the game is made.</summary>
    private void Tower()
    {
        const float x = 176, foot = 486, top = 186, wide = 37, narrow = 24, floor = 446;
        var level = Ease("level", _page switch { Page.Making => (float)_state.Fraction, Page.Ready => 1, _ => 0 }, 3);
        var c = _canvas;
        for (var i = 0; i < 7; i++)
        {
            var y = floor + (H - floor) * MathF.Pow(i / 6f, 1.7f);
            c.Fade(0, y, x, 1.2f, Accent, 0, 0.26f);
            c.Fade(x, y, x, 1.2f, Accent, 0.26f, 0);
        }
        for (var i = -5; i <= 5; i++) c.Line([new(x + i * 20, floor), new(x + i * 62, H)], Accent, 0.17f - 0.025f * Math.Abs(i), 1.2f);

        float Half(float y) => narrow + (wide - narrow) * (y - top) / (foot - top);
        Point[] Body(float from, float grow) =>
            [new(x - Half(from) - grow, from - grow), new(x + Half(from) + grow, from - grow), new(x + wide + grow, foot), new(x - wide - grow, foot)];

        // rings on the floor
        for (var i = 0; i < 2; i++) c.Ring(x, foot, 74 + 34 * i, (74 + 34 * i) * 0.24f, Accent, (0.25f + 0.5f * level) * (1 - 0.4f * i), 3 - i);
        if (_page == Page.Making && !_still)
        {
            var out_ = Time % 2.4f / 2.4f;
            c.Ring(x, foot, 40 + 110 * out_, (40 + 110 * out_) * 0.24f, Accent, 0.55f * (1 - out_), 2);
        }
        var lit = foot - (foot - top) * level;
        if (level > 0.985f) // a beam once it is whole
        {
            var beam = Math.Clamp((level - 0.985f) / 0.012f, 0, 1);
            c.Fill([new(x - narrow, 112), new(x + narrow, 112), new(x + narrow, top), new(x - narrow, top)], new(x, 111), Accent, 0, new(x, top), Accent, 0.55f * beam);
        }
        c.Fill(Body(top, 0), new(12, 42, 62), 0.95f);
        if (level > 0.004f)
        {
            for (var i = 18; i > 0; i--) c.Fill(Body(lit, i * i * 0.09f + i * 0.4f), Accent, 0.013f + 0.007f * level);
            c.Fill(Body(lit, 0), new(x, lit - 1), Accent, 1, new(x, foot), new(222, 248, 255), 1);
        }
        c.Line(Body(top, 0), Accent, 0.55f, 1.4f, true);
        for (var i = 1; i < 6; i++)
        {
            var y = top + (foot - top) * i / 6f;
            var on = y > lit;
            c.Box(x - Half(y) - 5, y - 2.5f, Half(y) * 2 + 10, 5, on ? new Colour(20, 104, 148) : new Colour(28, 84, 110), 1);
        }
        if (_page == Page.Making)
        {
            c.Box(x - Half(lit) - 9, lit - 1.2f, Half(lit) * 2 + 18, 2.4f, White, 0.9f);
            for (var i = 0; i < 14 && !_still; i++) // data on its way up
            {
                var rise = (Time * (0.16f + 0.015f * (i % 5)) + i * 0.37f) % 1;
                var side = MathF.Sin(i * 2.4f) * 66;
                side += MathF.Sign(side) * 24;
                var size = 2.5f + i % 3;
                c.Box(x + side, foot - 10 - 250 * rise, size, size, Accent, 0.75f * MathF.Sin(MathF.PI * rise));
            }
        }
    }

    // ---- its parts --------------------------------------------------------------------------------

    private static Point[] Cut(float x, float y, float width, float height, float cut) =>
        [new(x, y), new(x + width - cut, y), new(x + width, y + cut), new(x + width, y + height), new(x + cut, y + height), new(x, y + height - cut)];

    private bool Focused(string id) => _focus == id && (_keyboard || _hot.Exists(h => h.Id == id && h.Holds(_mouseX, _mouseY)));

    private void Corner(string id, float right, Action act)
    {
        float x = right - 13, y = 30;
        _next.Add(new(id, x - 16, y - 16, 32, 32, act, false));
        var over = _hot.Exists(h => h.Id == id && h.Holds(_mouseX, _mouseY));
        var colour = over ? White : Dim;
        if (over) _canvas.Disc(x, y, 15, Accent, 0.16f);
        if (id == "quit")
        {
            _canvas.Line([new(x - 5, y - 5), new(x + 5, y + 5)], colour, 1, 1.6f, round: true);
            _canvas.Line([new(x + 5, y - 5), new(x - 5, y + 5)], colour, 1, 1.6f, round: true);
        }
        else
        {
            _canvas.Line([new(x - 5, y), new(x + 5, y)], colour, 1, 1.6f, round: true);
        }
    }

    private void Head(string title, string text, bool problem = false)
    {
        _canvas.Text(Weight.Bold, 31, L, 84, title, White);
        _canvas.Paragraph(Weight.Medium, 17, L, 108, R - L, 68, text, problem ? Warning : new Colour(176, 206, 220));
    }

    private void Section(float y, string label)
    {
        _canvas.Text(Weight.SemiBold, 14.5f, L, y, label, Accent, 0.95f);
        var x = L + _canvas.Width(Weight.SemiBold, 14.5f, label) + 12;
        _canvas.Fade(x, y, R - x, 1, Accent, 0.4f, 0);
    }

    /// <summary>The plate of a row, lit when it is the chosen one.</summary>
    private float Back(string id, float y, float height, Action act)
    {
        _next.Add(new(id, L, y, R - L, height, act, true));
        var glow = Ease(id, Focused(id) ? 1 : 0, 16);
        var shape = Cut(L, y, R - L, height, 9);
        _canvas.Fill(shape, Plate, 0.42f + 0.10f * glow);
        if (glow > 0.01f)
        {
            _canvas.Fill(shape, new(L, y), Accent, 0.28f * glow, new(R, y), Accent, 0.02f * glow);
            _canvas.Line(shape, Accent, 0.85f * glow, 1.4f, true);
        }
        return glow;
    }

    private void Pick(string id, float y, bool chosen, string label, string value, Action act)
    {
        const float height = 42;
        var glow = Back(id, y, height, act);
        var middle = y + height / 2;
        var x = L + 18;
        if (chosen)
        {
            Tick(x + 6, middle, Accent);
            x += 24;
        }
        var end = R - 38;
        _canvas.TextRight(Weight.Medium, 15, end, middle, value, chosen ? Accent : Dim);
        var room = end - _canvas.Width(Weight.Medium, 15, value) - 16 - x;
        _canvas.Text(Weight.Medium, 18, x, middle, _canvas.Shorten(Weight.Medium, 18, label, room), glow > 0.5f ? White : Bright);
        _canvas.Line([new(R - 23, middle - 5), new(R - 18, middle), new(R - 23, middle + 5)], Accent, 0.45f + 0.55f * glow, 2, round: true);
    }

    private void Switch(string id, float y, bool on, string label, string text, Action act)
    {
        const float height = 60;
        var glow = Back(id, y, height, act);
        _canvas.Text(Weight.Medium, 18, L + 18, y + 20, label, glow > 0.5f ? White : Bright);
        _canvas.Text(Weight.Medium, 15, L + 18, y + 42, text, Dim);
        var knob = Ease(id + " knob", on ? 1 : 0, 20);
        float right = R - 30, left = right - 26, middle = y + height / 2;
        _canvas.Line([new(left, middle), new(right, middle)], knob > 0.5f ? Accent : Dim, 1, 22, round: true);
        _canvas.Line([new(left, middle), new(right, middle)], Well, 1, 19.4f, round: true);
        _canvas.Line([new(left, middle), new(right, middle)], Accent, 0.75f * knob, 19.4f, round: true);
        _canvas.Disc(left + (right - left) * knob, middle, 6.6f, knob > 0.5f ? White : Dim, 1);
    }

    private void Tick(float x, float y, Colour colour) => _canvas.Line([new(x - 6, y), new(x - 1.5f, y + 4.5f), new(x + 6, y - 5)], colour, 1, 2.2f, round: true);

    private void Button(string id, float right, float width, string label, bool main, bool enabled, Action act)
    {
        const float y = 512, height = 44;
        if (enabled) _next.Add(new(id, right - width, y, width, height, act, true));
        var glow = Ease(id, enabled && Focused(id) ? 1 : 0, 16);
        var shape = Cut(right - width, y, width, height, 11);
        if (main && enabled)
        {
            for (var i = 3; i > 0; i--) _canvas.Fill(Cut(right - width - i * 3, y - i * 3, width + i * 6, height + i * 6, 11 + i * 2), Accent, 0.07f * glow);
            _canvas.Fill(shape, Accent, 0.88f + 0.12f * glow);
            if (glow > 0.01f) _canvas.Line(shape, White, 0.9f * glow, 1.6f, true);
            _canvas.TextCentred(Weight.Bold, 19, right - width / 2, y + height / 2, label, Ink);
        }
        else
        {
            _canvas.Fill(shape, Plate, enabled ? 0.45f + 0.35f * glow : 0.25f);
            _canvas.Line(shape, enabled ? Accent : Dim, enabled ? 0.45f + 0.5f * glow : 0.3f, 1.4f, true);
            _canvas.TextCentred(Weight.SemiBold, 18, right - width / 2, y + height / 2, label, enabled ? Bright : Dim, enabled ? 1 : 0.7f);
        }
    }

    private float Wide(string label) => Math.Max(170, _canvas.Width(Weight.Bold, 19, label) + 56);

    private static string Gigabytes(double value) =>
        value.ToString(value < 100 ? "0.0" : "0").Replace('.', Say.In(".", ",", ",", ",")[0]) + Say.In(" GB", " GB", " Go", " GB");

    // ---- pages ------------------------------------------------------------------------------------

    private void ChoosePage()
    {
        Head(_wrong ? Say.In("The game could not be made", "No se pudo crear el juego", "Le jeu n'a pas pu être créé", "Impossibile creare il gioco")
                    : Say.In("Make your game", "Crea tu juego", "Créez votre jeu", "Crea il tuo gioco"),
            _wrong ? _message
                   : Say.In("Nothing of the game comes with this port. It is made on this PC from your own European Wii disc, just once.",
                       "Este port no trae nada del juego. Se crea en este PC a partir de tu propio disco europeo de Wii, una sola vez.",
                       "Ce portage ne contient rien du jeu. Il est créé sur ce PC à partir de votre propre disque Wii européen, une seule fois.",
                       "Questo port non contiene nulla del gioco. Viene creato su questo PC dal tuo disco Wii europeo, una sola volta."), _wrong);
        Section(184, Say.In("YOUR COPY  (you can drop it here)", "TU COPIA  (puedes arrastrarla aquí)", "VOTRE COPIE  (vous pouvez la déposer ici)", "LA TUA COPIA  (puoi trascinarla qui)"));
        var copy = _options.Copy;
        var folder = copy is not null && Directory.Exists(copy);
        var image = copy is not null && !folder;
        var unpacked = copy is null && HasDisc;
        var change = Say.In("Change", "Cambiar", "Changer", "Cambia");
        Pick("image", 200, image || unpacked,
            image ? Path.GetFileName(copy)! : unpacked ? Say.In("Already unpacked", "Ya está extraída", "Déjà extraite", "Già estratta")
                                                       : Say.In("Disc image", "Imagen del disco", "Image du disque", "Immagine del disco"),
            image || unpacked ? change : ".wbfs  .iso  .rvz  .wia  .gcz  .ciso", () => Ask(false));
        Pick("folder", 247, folder, folder ? Path.GetFileName(Path.TrimEndingDirectorySeparator(copy!)) : Say.In("Extracted folder", "Carpeta extraída", "Dossier extrait", "Cartella estratta"),
            folder ? change : "sys + files", () => Ask(true));

        Section(310, Say.In("EXTRAS", "EXTRAS", "EXTRAS", "EXTRA"));
        Switch("textures", 326, _textures, Say.In("HD textures", "Texturas HD", "Textures HD", "Texture HD"),
            Say.In("An AI enlarges the ones of your disc. A few more minutes.", "Una IA amplía las de tu disco. Tarda unos minutos más.",
                "Une IA agrandit celles de votre disque. Quelques minutes de plus.", "Un'IA ingrandisce quelle del tuo disco. Qualche minuto in più."),
            () => _textures = !_textures);
        if (_offerDlss)
        {
            Switch("dlss", 391, _dlss, Say.In("NVIDIA DLSS and Frame Generation", "NVIDIA DLSS y Frame Generation", "NVIDIA DLSS et Frame Generation", "NVIDIA DLSS e Frame Generation"),
                Say.In("For GeForce RTX, 70 MB. Turning it on accepts", "Para GeForce RTX, 70 MB. Al activarlo aceptas", "Pour GeForce RTX, 70 Mo. L'activer, c'est accepter",
                    "Per GeForce RTX, 70 MB. Attivandolo accetti"), () => _dlss = !_dlss);
            var before = Say.In("For GeForce RTX, 70 MB. Turning it on accepts ", "Para GeForce RTX, 70 MB. Al activarlo aceptas ", "Pour GeForce RTX, 70 Mo. L'activer, c'est accepter ",
                "Per GeForce RTX, 70 MB. Attivandolo accetti ");
            var link = Say.In("NVIDIA's license", "la licencia de NVIDIA", "la licence de NVIDIA", "la licenza di NVIDIA");
            float x = L + 18 + _canvas.Width(Weight.Medium, 15, before), middle = 391 + 42;
            var end = _canvas.Text(Weight.Medium, 15, x, middle, link, Accent);
            _canvas.Box(x, middle + 8, end - x, 1, Accent, Focused("license") ? 1 : 0.45f);
            _next.Add(new("license", x - 3, middle - 11, end - x + 6, 22, () => Browse(License), true));
        }
        else if (_offerFsr)
        {
            var before = Say.In("For any recent card, 87 MB. ", "Para cualquier tarjeta reciente, 87 MB. ", "Pour toute carte récente, 87 Mo. ", "Per qualsiasi scheda recente, 87 MB. ");
            Switch("fsr", 391, _fsr, Say.In("AMD FSR and Frame Generation", "AMD FSR y Frame Generation", "AMD FSR et Frame Generation", "AMD FSR e Frame Generation"),
                before.TrimEnd(), () => _fsr = !_fsr);
            var link = Say.In("AMD's license", "Licencia de AMD", "Licence d'AMD", "Licenza di AMD");
            float x = L + 18 + _canvas.Width(Weight.Medium, 15, before), middle = 391 + 42;
            var end = _canvas.Text(Weight.Medium, 15, x, middle, link, Accent);
            _canvas.Box(x, middle + 8, end - x, 1, Accent, Focused("license") ? 1 : 0.45f);
            _next.Add(new("license", x - 3, middle - 11, end - x + 6, 22, () => Browse(FsrLicense), true));
        }

        if (_now - _spaceAt > 2)
        {
            _spaceAt = _now;
            try
            {
                _free = _layout.Free() / 1e9;
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException)
            {
                _free = 0;
            }
        }
        var need = 5.0 + (_textures ? 1.4 : 0);
        if (_free > 0)
        {
            _canvas.Text(Weight.Medium, 16, L, 524, Say.In("It takes ", "Ocupará ", "Il occupera ", "Occuperà ") + Gigabytes(need), Bright);
            _canvas.Text(Weight.Medium, 14.5f, L, 545, Gigabytes(_free) + (OperatingSystem.IsWindows()
                    ? Say.In(" free on ", " libres en ", " libres sur ", " liberi su ") + Path.GetPathRoot(_layout.Data)!.TrimEnd('\\')
                    : Say.In(" free", " libres", " libres", " liberi")),
                _free < need ? Warning : Dim);
        }
        var label = Say.In("Make the game", "Crear el juego", "Créer le jeu", "Crea il gioco");
        Button("make", R, Wide(label), label, true, copy is not null || unpacked, Make);
    }

    private void Steps()
    {
        for (var i = 0; i < _steps.Count; i++)
        {
            var step = _steps[i];
            float y = 208 + i * 43, x = L + 13;
            if (i + 1 < _steps.Count) _canvas.Box(x - 0.6f, y + 14, 1.2f, 15, Accent, step.Mark is Mark.Done ? 0.5f : 0.18f);
            switch (step.Mark)
            {
                case Mark.Done:
                    _canvas.Disc(x, y, 11, Accent, 0.16f);
                    Tick(x, y, Accent);
                    break;
                case Mark.Now:
                    _canvas.Ring(x, y, 9.5f, 9.5f, Accent, 0.25f, 2.4f);
                    _canvas.Arc(x, y, 9.5f, Time * 260 % 360, 100, Accent, 1, 2.4f);
                    break;
                case Mark.Missing:
                    _canvas.Disc(x, y, 11, Warning, 0.16f);
                    _canvas.Box(x - 1.1f, y - 6, 2.2f, 7.5f, Warning, 1);
                    _canvas.Disc(x, y + 5, 1.5f, Warning, 1);
                    break;
                default:
                    _canvas.Disc(x, y, 3, Dim, 0.6f);
                    break;
            }
            var colour = step.Mark switch { Mark.Now => White, Mark.Waiting => Dim, _ => Bright };
            _canvas.Text(step.Mark == Mark.Now ? Weight.SemiBold : Weight.Medium, 19, L + 38, y, step.Label, colour);
            if (step.Note.Length > 0) _canvas.TextRight(Weight.Medium, 16, R, y, step.Note, step.Mark == Mark.Missing ? Warning : Accent);
        }
    }

    private void MakingPage()
    {
        Head(Say.In("Making your game", "Creando tu juego", "Création de votre jeu", "Creazione del tuo gioco"),
            Say.In("This happens only once. You can minimise this window and do something else.", "Esto solo ocurre una vez. Puedes minimizar esta ventana y hacer otra cosa.",
                "Cela n'arrive qu'une fois. Vous pouvez réduire cette fenêtre et faire autre chose.", "Succede una sola volta. Puoi ridurre questa finestra e fare altro."));
        Steps();
        var fraction = Ease("bar", (float)_state.Fraction, 5);
        const float bar = 474;
        _canvas.Text(Weight.Bold, 40, L, bar - 32, Percent, White);
        var time = TimeSpan.FromSeconds(_now - _madeSince);
        _canvas.TextRight(Weight.Medium, 17, R, bar - 22, $"{(int)time.TotalMinutes}:{time.Seconds:00}", Dim);
        _canvas.Box(L, bar, R - L, 6, Well, 1);
        _canvas.Fade(L, bar, Math.Max(1, (R - L) * fraction), 6, Accent, 0.45f, 1);
        var label = _cancelled ? Say.In("Stopping…", "Cancelando…", "Annulation…", "Annullamento…")
            : _now - _sure < 4 ? Say.In("Press again to stop", "Pulsa otra vez para cancelar", "Appuyez encore pour annuler", "Premi ancora per annullare")
            : Say.In("Cancel", "Cancelar", "Annuler", "Annulla");
        Button("cancel", R, Wide(label), label, false, !_cancelled, Stop);
    }

    private void ReadyPage()
    {
        Head(Say.In("Your game is ready", "Tu juego está listo", "Votre jeu est prêt", "Il tuo gioco è pronto"),
            _message.Length > 0 ? _message
                : Say.In($"From now on {Program.Name} opens it at once. In the game, F10 or both sticks pressed open the menu.",
                    $"A partir de ahora, {Program.Name} lo abre directamente. En el juego, F10 o pulsar los dos sticks abre el menú.",
                    $"Désormais, {Program.Name} l'ouvre directement. En jeu, F10 ou les deux sticks enfoncés ouvrent le menu.",
                    $"D'ora in poi {Program.Name} lo apre subito. Nel gioco, F10 o premere i due stick apre il menu."), _message.Length > 0);
        Steps();
        var label = Say.In("Play", "Jugar", "Jouer", "Gioca");
        Button("play", R, 220, label, true, true, Play);
    }

    private void BrokenPage()
    {
        Head(Say.In("Unpack the whole zip first", "Descomprime antes todo el zip", "Décompressez d'abord tout le zip", "Estrai prima tutto lo zip"),
            Say.In($"The kit folder is missing next to {Program.Name}. Unpack everything in a folder of your own and open it from there.",
                $"Falta la carpeta kit junto a {Program.Name}. Descomprímelo todo en una carpeta tuya y ábrelo desde ahí.",
                $"Le dossier kit manque à côté de {Program.Name}. Décompressez tout dans un dossier à vous et ouvrez-le de là.",
                $"Manca la cartella kit accanto a {Program.Name}. Estrai tutto in una tua cartella e aprilo da lì."), true);
        var label = Say.In("Close", "Cerrar", "Fermer", "Chiudi");
        Button("close", R, Wide(label), label, true, true, Close);
    }

    // ---- keys -------------------------------------------------------------------------------------

    private string? _pressed;

    private double _used; // when something was last moved or pressed

    /// <summary>Keys by the numbers Windows gives them.</summary>
    private bool Key(int key, bool repeated, bool shift)
    {
        _used = _clock.Elapsed.TotalSeconds;
        var rows = _hot.FindAll(h => h.Row);
        var at = rows.FindIndex(h => h.Id == _focus);
        var step = key switch { 0x26 or 0x25 => -1, 0x28 or 0x27 => 1, 0x09 => shift ? -1 : 1, _ => 0 };
        if (step != 0 && rows.Count > 0)
        {
            // the first press only shows where it is
            if (_keyboard) at = (at + step + rows.Count) % rows.Count;
            _focus = rows[Math.Max(0, at)].Id;
            _keyboard = true;
            return true;
        }
        if (key is 0x0D or 0x20)
        {
            _keyboard = true;
            if (!repeated && at >= 0) rows[at].Act();
            return true;
        }
        if (key != 0x1B) return false;
        if (!repeated) Close();
        return true;
    }

    private bool _open;

    // Each system has its own: Open, NoAnimations, Name, Pixels, Present, Minimise, Leave and Ask.
}
