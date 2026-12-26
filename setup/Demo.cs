#if DEMO // dotnet publish -p:DefineConstants=DEMO: the window with a pretended build, to look at its pages
namespace CodeLyoko.Setup;

internal static class Demo
{
    internal static bool Made;

    internal static bool Run(Options options, Action<(double, string, Stage)> report, CancellationToken cancel)
    {
        var mode = Environment.GetEnvironmentVariable("LYOKO_DEMO") ?? "";
        var seconds = double.Parse(Environment.GetEnvironmentVariable("LYOKO_DEMO_SECONDS") ?? "8", System.Globalization.CultureInfo.InvariantCulture);
        Made = false;
        if (mode == "wrong") throw new WrongCopyException(Say.In("This is another game or region (RMCP01). The European Code Lyoko: Quest for Infinity is needed, RLKPFK.", "Este es otro juego u otra región (RMCP01). Hace falta Code Lyoko: Quest for Infinity europeo, RLKPFK.", "C'est un autre jeu ou une autre région (RMCP01). Il faut Code Lyoko : Quest for Infinity européen, RLKPFK.", "Questo è un altro gioco o un'altra regione (RMCP01). Serve Code Lyoko: Quest for Infinity europeo, RLKPFK."));
        for (var f = 0.0; f < 1; f += 0.04 / seconds)
        {
            cancel.ThrowIfCancellationRequested();
            var stage = f < 0.15 ? Stage.Copy : f < 0.2 ? Stage.Translate : f < 0.48 ? Stage.Compile : options.HdTextures && (f < 0.9 || !options.Streamline) ? Stage.Textures : options.Streamline ? Stage.Dlss : Stage.Compile;
            report((f, stage == Stage.Textures ? $"x: {(int)Math.Min(1296, (f - 0.48) / 0.42 * 1296)}/1296" : "x", stage));
            Thread.Sleep(40);
        }
        Made = true;
        if (mode == "nodlss") throw new SetupException(Say.In("DLSS could not be downloaded from NVIDIA: no connection.", "No se pudo descargar DLSS de NVIDIA: no hay conexión.", "Le DLSS n'a pas pu être téléchargé : pas de connexion.", "Impossibile scaricare il DLSS da NVIDIA: nessuna connessione."));
        return mode == "nohd";
    }
}
#endif
