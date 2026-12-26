using System.IO.Compression;
using System.Net.Http.Headers;
using System.Security.Cryptography;

namespace CodeLyoko.Setup;

/// <summary>
/// NVIDIA's own files for DLSS and Frame Generation. They may not be in the release, so they come from
/// NVIDIA's download, only the ones needed, after the player accepts the license.
/// </summary>
internal static class Streamline
{
    private const string Archive = "https://github.com/NVIDIA-RTX/Streamline/releases/download/v2.14.16/streamline-sdk-v2.14.16.zip";

    private static readonly Dictionary<string, string> Files = new(StringComparer.OrdinalIgnoreCase)
    {
        ["nvngx_dlss.dll"] = "d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e",
        ["nvngx_dlssg.dll"] = "8d59d49b36410dd6b62fef2503a5871d347415bd85d943fa0848563a95dd50c7",
        ["sl.common.dll"] = "38eea3b4209afc455636ea372b5933d65fcc13becec6c84d101dcfc4d8648f75",
        ["sl.dlss.dll"] = "18871eea87c90345da97d8109faa81ea7d5840e8d99b51b55b0e46cfa177f84e",
        ["sl.dlss_g.dll"] = "3ed9538df724993bea8a050195a6a78b9c8c8a566d5b05ade477aab3c390e90f",
        ["sl.interposer.dll"] = "b1d7395aebd7b9722841d64dcf7433680020b6a8e421f851c16d5ba0c2182edf",
        ["sl.pcl.dll"] = "5698c38e722318681f215c9fe68e45b9bedd51378acc699d8eee26e961e57770",
        ["sl.reflex.dll"] = "443577e869352436ff7ec8f4d9c90418d3e95368436ce219261e0f4f07a38122",
    };

    /// <summary>NVIDIA's driver is there. Whether the card is an RTX is only known once the game runs.</summary>
    internal static bool HasNvidia => OperatingSystem.IsWindows() && File.Exists(Path.Combine(Environment.SystemDirectory, "nvapi64.dll"));

    internal static bool Present(string folder) => Files.Keys.All(name => File.Exists(Path.Combine(folder, name)));

    private static bool Right(string path, string hash)
    {
        if (!File.Exists(path)) return false;
        using var stream = File.OpenRead(path);
        return Convert.ToHexString(Translator.Core.Sha256.HashData(stream)).Equals(hash, StringComparison.OrdinalIgnoreCase);
    }

    internal static void Fetch(string folder, bool accepted, Action<double, string> report, CancellationToken cancel)
    {
        if (!accepted)
        {
            throw new SetupException("DLSS: NVIDIA's license has to be accepted first (--accept-nvidia-license). Nothing was downloaded.");
        }
        var text = Say.In("Downloading DLSS from NVIDIA", "Descargando DLSS de NVIDIA", "Téléchargement du DLSS de NVIDIA", "Download del DLSS da NVIDIA");
        report(0, text);
        if (Files.All(file => Right(Path.Combine(folder, file.Key), file.Value))) return;
        try
        {
            using var remote = new RemoteFile(Archive, cancel);
            using var zip = new ZipArchive(new BufferedStream(remote, 1 << 20), ZipArchiveMode.Read);
            Directory.CreateDirectory(folder);
            // the signed ones for release, not bin/x64/development
            var wanted = zip.Entries.Where(entry => entry.FullName.Replace('\\', '/').Contains("bin/x64/") &&
                                                    !entry.FullName.Contains("development", StringComparison.OrdinalIgnoreCase) &&
                                                    (Files.ContainsKey(entry.Name) || entry.Name.EndsWith(".license.txt", StringComparison.OrdinalIgnoreCase))).ToList();
            double total = wanted.Sum(entry => (double)entry.Length), done = 0;
            foreach (var entry in wanted)
            {
                var target = Path.Combine(folder, entry.Name);
                using (var from = entry.Open())
                using (var to = File.Create(target + ".part"))
                {
                    var buffer = new byte[1 << 20];
                    for (int read; (read = from.Read(buffer)) > 0;)
                    {
                        cancel.ThrowIfCancellationRequested();
                        to.Write(buffer, 0, read);
                        done += read;
                        report(done / total, text);
                    }
                }
                if (Files.TryGetValue(entry.Name, out var hash) && !Right(target + ".part", hash))
                {
                    File.Delete(target + ".part");
                    throw new SetupException($"DLSS: {entry.Name} is not the file that was expected.");
                }
                File.Move(target + ".part", target, true);
            }
        }
        catch (Exception problem) when (problem is HttpRequestException or IOException or InvalidDataException)
        {
            throw new SetupException(Say.In("DLSS could not be downloaded from NVIDIA: ", "No se pudo descargar DLSS de NVIDIA: ",
                "Le DLSS n'a pas pu être téléchargé : ", "Impossibile scaricare il DLSS da NVIDIA: ") + problem.Message);
        }
        if (!Present(folder)) throw new SetupException("DLSS: some of NVIDIA's files were not in the download.");
    }

    /// <summary>A file on a server, read in pieces, so that 70 MB of a 276 MB archive are enough.</summary>
    private sealed class RemoteFile : Stream
    {
        private const int Piece = 4 << 20;
        private readonly HttpClient _client = new() { Timeout = TimeSpan.FromMinutes(5) };
        private readonly string _address;
        private readonly CancellationToken _cancel;
        private byte[] _piece = [];
        private long _pieceStart = -1;

        internal RemoteFile(string address, CancellationToken cancel)
        {
            _address = address;
            _cancel = cancel;
            _client.DefaultRequestHeaders.UserAgent.ParseAdd("CodeLyokoSetup/1.0");
            using var response = Ask(0, 0);
            Length = response.Content.Headers.ContentRange?.Length ?? throw new IOException("the server does not send parts of a file");
        }

        private HttpResponseMessage Ask(long from, long to)
        {
            for (var attempt = 0; ; attempt++)
            {
                try
                {
                    var request = new HttpRequestMessage(HttpMethod.Get, _address);
                    request.Headers.Range = new RangeHeaderValue(from, to);
                    var response = _client.Send(request, HttpCompletionOption.ResponseContentRead, _cancel);
                    response.EnsureSuccessStatusCode();
                    return response;
                }
                catch (HttpRequestException) when (attempt < 3)
                {
                    Thread.Sleep(1000 << attempt);
                }
            }
        }

        public override int Read(byte[] buffer, int offset, int count)
        {
            if (Position >= Length) return 0;
            var start = Position / Piece * Piece;
            if (start != _pieceStart)
            {
                using var response = Ask(start, Math.Min(start + Piece, Length) - 1);
                using var body = response.Content.ReadAsStream(_cancel);
                using var memory = new MemoryStream();
                body.CopyTo(memory);
                _piece = memory.ToArray();
                _pieceStart = start;
            }
            var at = (int)(Position - start);
            var take = Math.Min(count, _piece.Length - at);
            Array.Copy(_piece, at, buffer, offset, take);
            Position += take;
            return take;
        }

        public override long Seek(long offset, SeekOrigin origin) =>
            Position = origin switch { SeekOrigin.Begin => offset, SeekOrigin.Current => Position + offset, _ => Length + offset };

        public override bool CanRead => true;
        public override bool CanSeek => true;
        public override bool CanWrite => false;
        public override long Length { get; }
        public override long Position { get; set; }
        public override void Flush() { }
        public override void SetLength(long value) => throw new NotSupportedException();
        public override void Write(byte[] buffer, int offset, int count) => throw new NotSupportedException();

        protected override void Dispose(bool disposing)
        {
            if (disposing) _client.Dispose();
            base.Dispose(disposing);
        }
    }
}
