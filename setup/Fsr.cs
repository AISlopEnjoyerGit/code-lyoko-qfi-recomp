using System.Security.Cryptography;

namespace CodeLyoko.Setup;

/// <summary>
/// AMD's own files for FSR and its Frame Generation, from the release of its SDK. AMD lets anybody pass them on, but under terms
/// of its own, so they do not come with the port either: they are downloaded when the player asks for them.
/// </summary>
internal static class Fsr
{
    private const string Folder = "https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/v2.4.0/";

    private sealed record Item(string Name, string Address, long Size, string Hash);

    private static readonly Item[] Files =
    [
        new("amd_fidelityfx_loader_dx12.dll", "Kits/FidelityFX/signedbin/amd_fidelityfx_loader_dx12.dll", 39184,
            "e2191d3c0828be45eb8affd4e3ec0378f2293adc345b772a7170edcf3b021ecb"),
        new("amd_fidelityfx_upscaler_dx12.dll", "Kits/FidelityFX/signedbin/amd_fidelityfx_upscaler_dx12.dll", 57664272,
            "aad4fccccb29084a655f9a4f9f613bd22c8c03fb4a0f8840148cc6543b4ccace"),
        new("amd_fidelityfx_framegeneration_dx12.dll", "Kits/FidelityFX/signedbin/amd_fidelityfx_framegeneration_dx12.dll", 29679376,
            "e6843252f58b0341a0d80f6a20bc0d840643ee95bc48c22cac08745344577bb6"),
    ];

    internal static bool Present(string folder) => Files.All(file => File.Exists(Path.Combine(folder, file.Name)));

    private static bool Right(string path, string hash)
    {
        if (!File.Exists(path)) return false;
        using var stream = File.OpenRead(path);
        return Convert.ToHexString(Translator.Core.Sha256.HashData(stream)).Equals(hash, StringComparison.OrdinalIgnoreCase);
    }

    internal static void Fetch(string folder, Action<double, string> report, CancellationToken cancel)
    {
        var text = Say.In("Downloading FSR from AMD", "Descargando FSR de AMD", "Téléchargement du FSR d'AMD", "Download di FSR da AMD");
        report(0, text);
        double total = Files.Sum(file => (double)file.Size), done = 0;
        using var client = new HttpClient { Timeout = TimeSpan.FromMinutes(30) };
        client.DefaultRequestHeaders.UserAgent.ParseAdd("CodeLyokoSetup/1.0");
        Directory.CreateDirectory(folder);
        try
        {
            foreach (var file in Files)
            {
                var target = Path.Combine(folder, file.Name);
                if (!Right(target, file.Hash)) Fetch(client, file, target, bytes => report((done + bytes) / total, text), cancel);
                done += file.Size;
                report(done / total, text);
            }
            File.WriteAllBytes(Path.Combine(folder, "AMD-license.md"), Get(client, Folder + "docs/license.md", cancel));
        }
        catch (Exception problem) when (problem is HttpRequestException or IOException)
        {
            throw new SetupException(Say.In("FSR could not be downloaded from AMD: ", "No se pudo descargar FSR de AMD: ",
                "Le FSR n'a pas pu être téléchargé : ", "Impossibile scaricare FSR da AMD: ") + problem.Message);
        }
    }

    private static void Fetch(HttpClient client, Item file, string target, Action<long> report, CancellationToken cancel)
    {
        for (var attempt = 0; ; attempt++)
        {
            try
            {
                using (var response = client.Send(new HttpRequestMessage(HttpMethod.Get, Folder + file.Address), HttpCompletionOption.ResponseHeadersRead, cancel))
                {
                    response.EnsureSuccessStatusCode();
                    using var from = response.Content.ReadAsStream(cancel);
                    using var to = File.Create(target + ".part");
                    var buffer = new byte[1 << 20];
                    long done = 0;
                    for (int read; (read = from.Read(buffer)) > 0;)
                    {
                        cancel.ThrowIfCancellationRequested();
                        to.Write(buffer, 0, read);
                        report(done += read);
                    }
                }
                break;
            }
            catch (Exception problem) when (problem is HttpRequestException or IOException && attempt < 3)
            {
                Thread.Sleep(1000 << attempt);
            }
        }
        if (!Right(target + ".part", file.Hash))
        {
            File.Delete(target + ".part");
            throw new SetupException($"FSR: {file.Name} is not the file that was expected.");
        }
        File.Move(target + ".part", target, true);
    }

    private static byte[] Get(HttpClient client, string address, CancellationToken cancel)
    {
        using var response = client.Send(new HttpRequestMessage(HttpMethod.Get, address), HttpCompletionOption.ResponseContentRead, cancel);
        response.EnsureSuccessStatusCode();
        using var memory = new MemoryStream();
        response.Content.ReadAsStream(cancel).CopyTo(memory);
        return memory.ToArray();
    }
}
