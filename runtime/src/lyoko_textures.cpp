#include "lyoko_host.h"
#include "lyoko_textures.h"

#include "gx_worker.h"
#include "runtime_config.h"
#include "runtime_log.h"

#include <aurora/texture.hpp>
#include <png.h>
#include <xxhash.h>

#include "../../third_party/bc7enc/bc7enc.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace LyokoTextures {
namespace {

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;
using Clock = std::chrono::steady_clock;

constexpr uint32_t kScale = 4;
constexpr uint32_t kPad = 8;             // context around each texture, so that tiled ones keep matching at the seams
constexpr float kOriginalDetail = 0.5f;  // how much of what the upscaler smoothed away is put back
constexpr size_t kBatch = 48;
constexpr const char* kPackVersion = "lyoko-hd 1";
constexpr const char* kPackFile = "pack.txt";
constexpr uint32_t kFormatRgba8 = 6;
constexpr uint32_t kFormatCmpr = 14;

struct Job {
    std::string name; // what the renderer looks it up by
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t format = 0;
    bool screen = false; // a painted full screen picture: never tiled
    Bytes data;          // base level as the console stores it
};

struct Picture {
    uint32_t width = 0;
    uint32_t height = 0;
    Bytes pixels; // RGBA
};

std::mutex g_mutex;
Status g_status;
std::thread g_builder;
std::atomic<bool> g_cancel{false};
std::atomic<bool> g_finished{false};
aurora::texture::ReplacementGroup g_group;
bool g_registered = false;

fs::path PackDirectory() { return RuntimeConfigFile::ApplicationDataDirectory() / "HDTextures"; }

fs::path UpscalerPath() {
#ifdef _WIN32
    constexpr const char* kProgram = "realesrgan-ncnn-vulkan.exe";
#else
    constexpr const char* kProgram = "realesrgan-ncnn-vulkan";
#endif
    return LyokoHost::ProgramPath().parent_path() / "upscale" / kProgram;
}

bool PackComplete() {
    std::ifstream file(PackDirectory() / kPackFile);
    std::string line;
    return std::getline(file, line) && line == kPackVersion;
}

// ---- the game's files ------------------------------------------------------------------------------

Bytes ReadFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(file), {});
}

uint32_t Big32(const uint8_t* p) { return uint32_t{p[0]} << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

// Packed size (0: stored), size, then LZSS with a 4 KiB window (fn_80039CF4).
Bytes Unpack(const Bytes& file) {
    if (file.size() < 8) {
        return {};
    }
    const uint32_t packed = Big32(file.data());
    const uint32_t size = Big32(file.data() + 4);
    if (packed == 0) {
        return Bytes(file.begin() + 8, file.begin() + 8 + std::min<size_t>(size, file.size() - 8));
    }
    const uint8_t* in = file.data() + 8;
    const uint8_t* const end = in + std::min<size_t>(packed, file.size() - 8);
    std::array<uint8_t, 4096> ring;
    ring.fill(0x20);
    uint32_t at = 0xFEE;
    uint32_t flags = 0;
    Bytes out;
    out.reserve(size);
    const auto put = [&](uint8_t value) {
        out.push_back(value);
        ring[at] = value;
        at = (at + 1) & 0xFFF;
    };
    while (in < end && out.size() < size) {
        flags >>= 1;
        if ((flags & 0x100) == 0) {
            flags = *in++ | 0xFF00u;
            if (in == end) {
                break;
            }
        }
        if (flags & 1) {
            put(*in++);
        } else if (in + 1 < end) {
            uint32_t from = in[0] | (in[1] & 0xF0u) << 4;
            for (uint32_t n = (in[1] & 15u) + 3; n > 0; --n) {
                put(ring[from++ & 0xFFF]);
            }
            in += 2;
        } else {
            break;
        }
    }
    return out;
}

void AddJob(std::vector<Job>& jobs, std::set<std::string>& seen, Job job) {
    char name[96];
    std::snprintf(name, sizeof(name), "tex1_%ux%u_%016llx_%u", job.width, job.height,
                  static_cast<unsigned long long>(XXH64(job.data.data(), job.data.size(), 0)), job.format);
    job.name = name;
    if (seen.insert(job.name).second) {
        jobs.push_back(std::move(job));
    }
}

// L<n>tin.pc lists the textures of a level, L<n>gfx.pc holds them.
void AddLevel(std::vector<Job>& jobs, std::set<std::string>& seen, const fs::path& list, const fs::path& data) {
    const Bytes tin = Unpack(ReadFile(list));
    const Bytes gfx = Unpack(ReadFile(data));
    if (tin.size() < 0x20) {
        return;
    }
    const size_t table = 0x20 + size_t{Big32(tin.data() + 8)} * 8 + size_t{Big32(tin.data() + 12)} * 16;
    const uint32_t count = Big32(tin.data() + 16);
    for (uint32_t i = 0; i < count && table + (i + 1) * 16 <= tin.size(); ++i) {
        const uint8_t* entry = tin.data() + table + i * 16;
        const uint32_t kind = Big32(entry) & 0x7FFFFF9Fu;
        const uint32_t size = Big32(entry + 4);
        const uint32_t width = Big32(entry + 8);
        const uint32_t offset = Big32(entry + 12);
        if (offset == 0xFFFFFFFFu || width == 0 || width > 1024 || (width & 7) != 0) {
            continue;
        }
        const bool cmpr = kind == 1 || kind == 0x81;
        const size_t bytes = cmpr ? size_t{width} * width / 2 : size_t{width} * width * 4;
        // the second picture of a pair is the transparency of the first
        for (uint32_t part = 0; part < (kind == 0x81 ? 2u : 1u); ++part) {
            const size_t from = size_t{offset} + part * (size / 2);
            if (from + bytes <= gfx.size()) {
                AddJob(jobs, seen,
                       {.width = width,
                        .height = width,
                        .format = cmpr ? kFormatCmpr : kFormatRgba8,
                        .data = Bytes(gfx.begin() + from, gfx.begin() + from + bytes)});
            }
        }
    }
}

// The game loads these and tiles them itself: 4x4 pixels as 32 bytes of alpha and red, then green and blue.
void AddScreen(std::vector<Job>& jobs, std::set<std::string>& seen, const fs::path& path) {
    const Bytes tga = ReadFile(path);
    if (tga.size() < 18 || tga[2] != 2) {
        return;
    }
    const uint32_t width = tga[12] | tga[13] << 8;
    const uint32_t height = tga[14] | tga[15] << 8;
    const uint32_t step = tga[16] / 8;
    const size_t start = 18 + tga[0];
    if ((step != 3 && step != 4) || (width & 3) || (height & 3) || start + size_t{width} * height * step > tga.size()) {
        return;
    }
    Bytes out(size_t{width} * height * 4);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t* p = tga.data() + start + (size_t{y} * width + x) * step;
            uint8_t* block = out.data() + (size_t{y / 4} * (width / 4) + x / 4) * 64 + ((y & 3) * 4 + (x & 3)) * 2;
            block[0] = step == 4 ? p[3] : 255;
            block[1] = p[2];
            block[32] = p[1];
            block[33] = p[0];
        }
    }
    AddJob(jobs, seen, {.width = width, .height = height, .format = kFormatRgba8, .screen = true, .data = std::move(out)});
}

std::string Lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::vector<Job> ListJobs(const fs::path& disc) {
    std::vector<Job> jobs;
    std::set<std::string> seen;
    std::vector<fs::path> files;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(disc / "files", ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            files.push_back(it->path());
        }
    }
    std::sort(files.begin(), files.end());
    for (const auto& path : files) {
        const std::string name = Lower(RuntimeConfigFile::PathToUtf8(path.filename()));
        if (name.ends_with("tin.pc")) {
            const std::string wanted = name.substr(0, name.size() - 6) + "gfx.pc";
            const auto data = std::find_if(files.begin(), files.end(), [&](const fs::path& other) {
                return other.parent_path() == path.parent_path() &&
                       Lower(RuntimeConfigFile::PathToUtf8(other.filename())) == wanted;
            });
            if (data != files.end()) {
                AddLevel(jobs, seen, path, *data);
            }
        } else if (name.ends_with(".tga")) {
            AddScreen(jobs, seen, path);
        }
    }
    return jobs;
}

// ---- pictures --------------------------------------------------------------------------------------

Picture DecodeCmpr(const Job& job) {
    Picture out{job.width, job.height, Bytes(size_t{job.width} * job.height * 4)};
    const uint8_t* in = job.data.data();
    for (uint32_t my = 0; my < job.height; my += 8) {
        for (uint32_t mx = 0; mx < job.width; mx += 8) {
            for (uint32_t b = 0; b < 4; ++b, in += 8) {
                const uint32_t c[2] = {uint32_t{in[0]} << 8 | in[1], uint32_t{in[2]} << 8 | in[3]};
                int pal[4][4];
                for (int i = 0; i < 2; ++i) {
                    const int r = c[i] >> 11, g = c[i] >> 5 & 63, bl = c[i] & 31;
                    pal[i][0] = r << 3 | r >> 2;
                    pal[i][1] = g << 2 | g >> 4;
                    pal[i][2] = bl << 3 | bl >> 2;
                    pal[i][3] = 255;
                }
                const bool four = c[0] > c[1];
                for (int k = 0; k < 3; ++k) {
                    pal[2][k] = four ? (pal[0][k] * 5 + pal[1][k] * 3) >> 3 : (pal[0][k] + pal[1][k]) >> 1;
                    pal[3][k] = four ? (pal[0][k] * 3 + pal[1][k] * 5) >> 3 : pal[2][k];
                }
                pal[2][3] = 255;
                pal[3][3] = four ? 255 : 0;
                for (uint32_t y = 0; y < 4; ++y) {
                    for (uint32_t x = 0; x < 4; ++x) {
                        const int* from = pal[in[4 + y] >> (6 - 2 * x) & 3];
                        uint8_t* to =
                            out.pixels.data() + ((size_t{my} + (b >> 1) * 4 + y) * job.width + mx + (b & 1) * 4 + x) * 4;
                        for (int k = 0; k < 4; ++k) {
                            to[k] = static_cast<uint8_t>(from[k]);
                        }
                    }
                }
            }
        }
    }
    return out;
}

Picture DecodeRgba8(const Job& job) {
    Picture out{job.width, job.height, Bytes(size_t{job.width} * job.height * 4)};
    for (uint32_t y = 0; y < job.height; ++y) {
        for (uint32_t x = 0; x < job.width; ++x) {
            const uint8_t* block =
                job.data.data() + (size_t{y / 4} * (job.width / 4) + x / 4) * 64 + ((y & 3) * 4 + (x & 3)) * 2;
            uint8_t* to = out.pixels.data() + (size_t{y} * job.width + x) * 4;
            to[0] = block[1];
            to[1] = block[32];
            to[2] = block[33];
            to[3] = block[0];
        }
    }
    return out;
}

// What goes through the upscaler for one texture
struct Work {
    const Job* job = nullptr;
    Picture source;
    bool mask = false;       // green only: the transparency of another texture
    bool colour = false;     // has something to enlarge besides alpha
    bool alpha = false;
    bool wrapX = false;
    bool wrapY = false;
    uint8_t low[4]{}, high[4]{};
};

// Do opposite edges continue each other?
bool Tiles(const Picture& p, bool horizontal) {
    const uint32_t across = horizontal ? p.width : p.height;
    const uint32_t along = horizontal ? p.height : p.width;
    const auto at = [&](uint32_t a, uint32_t b) {
        return p.pixels.data() + (horizontal ? size_t{b} * p.width + a : size_t{a} * p.width + b) * 4;
    };
    uint64_t seam = 0, inside = 0;
    for (uint32_t b = 0; b < along; ++b) {
        for (int k = 0; k < 4; ++k) {
            seam += std::abs(at(0, b)[k] - at(across - 1, b)[k]);
            inside += std::abs(at(0, b)[k] - at(1, b)[k]) + std::abs(at(across - 2, b)[k] - at(across - 1, b)[k]);
        }
    }
    return seam <= inside + uint64_t{along} * 4;
}

// Some characters carry a stray pixel of pure magenta or green in the disc's own textures. On a television nobody
// saw it; enlarged it is a dot on the face.
void RemoveMarks(Picture& picture) {
    const int w = static_cast<int>(picture.width), h = static_cast<int>(picture.height);
    const Bytes source = picture.pixels;
    // Green alone is a light mask: every lit pixel looks like a strong color there, and its small sparks are wanted.
    bool mask = true;
    for (size_t i = 0; i + 3 < source.size() && mask; i += 4) {
        mask = source[i] == 0 && source[i + 2] == 0;
    }
    if (mask) {
        return;
    }
    const auto at = [&](int x, int y) { return source.data() + (static_cast<size_t>(y) * w + x) * 4; };
    const auto apart = [](const uint8_t* a, const uint8_t* b) {
        return std::max({std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2])});
    };
    for (int y = 1; y + 1 < h; ++y) {
        for (int x = 1; x + 1 < w; ++x) {
            const uint8_t* p = at(x, y);
            if (p[3] == 0 || std::max({p[0], p[1], p[2]}) - std::min({p[0], p[1], p[2]}) < 170) {
                continue;
            }
            bool alone = true;
            for (int j = std::max(y - 3, 0); j <= std::min(y + 3, h - 1) && alone; ++j) {
                for (int i = std::max(x - 3, 0); i <= std::min(x + 3, w - 1) && alone; ++i) {
                    alone = (i == x && j == y) || apart(at(i, j), p) >= 70;
                }
            }
            if (!alone) {
                continue;
            }
            std::array<uint8_t, 4> middle{0, 0, 0, p[3]};
            for (int k = 0; k < 3; ++k) {
                std::array<uint8_t, 8> around{};
                size_t n = 0;
                for (int j = -1; j <= 1; ++j) {
                    for (int i = -1; i <= 1; ++i) {
                        if (i != 0 || j != 0) around[n++] = at(x + i, y + j)[k];
                    }
                }
                std::sort(around.begin(), around.end());
                middle[static_cast<size_t>(k)] = static_cast<uint8_t>((around[3] + around[4]) / 2);
            }
            int close = 0;
            for (int j = -1; j <= 1; ++j) {
                for (int i = -1; i <= 1; ++i) {
                    close += (i != 0 || j != 0) && apart(at(x + i, y + j), middle.data()) < 60 ? 1 : 0;
                }
            }
            if (close >= 7) { // on a plain area, not part of a drawing
                std::copy(middle.begin(), middle.end(), picture.pixels.begin() + (static_cast<ptrdiff_t>(y) * w + x) * 4);
            }
        }
    }
}

Work Prepare(const Job& job) {
    Work work{.job = &job, .source = job.format == kFormatCmpr ? DecodeCmpr(job) : DecodeRgba8(job)};
    RemoveMarks(work.source);
    std::fill(std::begin(work.low), std::end(work.low), uint8_t{255});
    for (size_t i = 0; i < work.source.pixels.size(); ++i) {
        work.low[i & 3] = std::min(work.low[i & 3], work.source.pixels[i]);
        work.high[i & 3] = std::max(work.high[i & 3], work.source.pixels[i]);
    }
    work.alpha = work.low[3] != work.high[3];
    work.colour = work.low[0] != work.high[0] || work.low[1] != work.high[1] || work.low[2] != work.high[2];
    work.mask = work.high[0] == 0 && work.high[2] == 0 && work.colour;
    work.wrapX = !job.screen && Tiles(work.source, true);
    work.wrapY = !job.screen && Tiles(work.source, false);
    return work;
}

uint32_t Edge(int at, uint32_t size, bool wrap) {
    const int n = static_cast<int>(size);
    return static_cast<uint32_t>(wrap ? (at % n + n) % n : std::clamp(at, 0, n - 1));
}

FILE* Open(const fs::path& path, const char* mode) {
#ifdef _WIN32
    const std::wstring wide(mode, mode + std::strlen(mode));
    return _wfopen(path.c_str(), wide.c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}

bool WritePng(const fs::path& path, uint32_t width, uint32_t height, const Bytes& rgb) {
    FILE* file = Open(path, "wb");
    if (file == nullptr) {
        return false;
    }
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = width;
    image.height = height;
    image.format = PNG_FORMAT_RGB;
    image.flags = PNG_IMAGE_FLAG_FAST;
    const bool ok = png_image_write_to_stdio(&image, file, 0, rgb.data(), 0, nullptr) != 0;
    return std::fclose(file) == 0 && ok;
}

bool ReadPng(const fs::path& path, uint32_t width, uint32_t height, Bytes& rgb) {
    FILE* file = Open(path, "rb");
    if (file == nullptr) {
        return false;
    }
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    bool ok = png_image_begin_read_from_stdio(&image, file) != 0;
    if (ok && image.width == width && image.height == height) {
        image.format = PNG_FORMAT_RGB;
        rgb.resize(PNG_IMAGE_SIZE(image));
        ok = png_image_finish_read(&image, nullptr, rgb.data(), 0, nullptr) != 0;
    } else {
        ok = false;
    }
    png_image_free(&image);
    std::fclose(file);
    return ok;
}

bool WriteInput(const Work& work, bool alpha, const fs::path& path) {
    const uint32_t width = work.source.width + kPad * 2, height = work.source.height + kPad * 2;
    Bytes rgb(size_t{width} * height * 3);
    uint8_t* to = rgb.data();
    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t sy = Edge(static_cast<int>(y) - static_cast<int>(kPad), work.source.height, work.wrapY);
        for (uint32_t x = 0; x < width; ++x, to += 3) {
            const uint32_t sx = Edge(static_cast<int>(x) - static_cast<int>(kPad), work.source.width, work.wrapX);
            const uint8_t* p = work.source.pixels.data() + (size_t{sy} * work.source.width + sx) * 4;
            for (int k = 0; k < 3; ++k) {
                to[k] = alpha ? p[3] : work.mask ? p[1] : p[k];
            }
        }
    }
    return WritePng(path, width, height, rgb);
}

// Reads one enlarged picture into some channels of the result, putting back part of the lost detail.
bool Merge(const Work& work, const fs::path& path, Picture& out, bool alpha) {
    const uint32_t w = work.source.width, h = work.source.height;
    const uint32_t bigWidth = (w + kPad * 2) * kScale;
    Bytes rgb;
    if (!ReadPng(path, bigWidth, (h + kPad * 2) * kScale, rgb)) {
        return false;
    }
    // Catmull-Rom at the four positions a pixel is split into
    static const auto kernel = [] {
        std::array<std::array<float, 4>, kScale> k{};
        for (uint32_t i = 0; i < kScale; ++i) {
            float t = (static_cast<float>(i) + 0.5f) / kScale - 0.5f;
            t = t < 0 ? t + 1 : t;
            k[i] = {-0.5f * t + t * t - 0.5f * t * t * t, 1 - 2.5f * t * t + 1.5f * t * t * t,
                    0.5f * t + 2 * t * t - 1.5f * t * t * t, -0.5f * t * t + 0.5f * t * t * t};
        }
        return k;
    }();
    const bool grey = alpha || work.mask;
    const float detail = grey ? 0.0f : kOriginalDetail;
    std::vector<float> lost(size_t{w} * h), rows(size_t{w} * kScale * h);
    for (int k = 0; k < (grey ? 1 : 3); ++k) {
        const int source = alpha ? 3 : work.mask ? 1 : k;
        const auto big = [&](uint32_t x, uint32_t y) {
            const uint8_t* p = rgb.data() + (size_t{y + kPad * kScale} * bigWidth + x + kPad * kScale) * 3;
            return grey ? (p[0] + p[1] + p[2]) / 3.0f : static_cast<float>(p[k]);
        };
        if (detail > 0) {
            for (uint32_t y = 0; y < h; ++y) {
                for (uint32_t x = 0; x < w; ++x) {
                    float sum = 0;
                    for (uint32_t j = 0; j < kScale; ++j) {
                        for (uint32_t i = 0; i < kScale; ++i) {
                            sum += big(x * kScale + i, y * kScale + j);
                        }
                    }
                    lost[size_t{y} * w + x] =
                        work.source.pixels[(size_t{y} * w + x) * 4 + source] - sum / (kScale * kScale);
                }
            }
            for (uint32_t y = 0; y < h; ++y) {
                for (uint32_t x = 0; x < w * kScale; ++x) {
                    const int first = static_cast<int>(x / kScale) - (x % kScale < kScale / 2 ? 2 : 1);
                    float sum = 0;
                    for (int i = 0; i < 4; ++i) {
                        sum += kernel[x % kScale][i] * lost[size_t{y} * w + Edge(first + i, w, work.wrapX)];
                    }
                    rows[size_t{y} * w * kScale + x] = sum;
                }
            }
        }
        for (uint32_t y = 0; y < h * kScale; ++y) {
            const int first = static_cast<int>(y / kScale) - (y % kScale < kScale / 2 ? 2 : 1);
            for (uint32_t x = 0; x < w * kScale; ++x) {
                float value = big(x, y);
                if (detail > 0) {
                    float sum = 0;
                    for (int i = 0; i < 4; ++i) {
                        sum += kernel[y % kScale][i] * rows[size_t{Edge(first + i, h, work.wrapY)} * w * kScale + x];
                    }
                    value += sum * detail;
                }
                // solid stays solid: the upscaler returns 1 or 254 for flat areas
                if (grey && value < 4) value = 0;
                if (grey && value > 251) value = 255;
                out.pixels[(size_t{y} * out.width + x) * 4 + source] =
                    static_cast<uint8_t>(std::clamp(value + 0.5f, 0.0f, 255.0f));
            }
        }
    }
    return true;
}

Picture Half(const Picture& in) {
    Picture out{std::max(in.width / 2, 1u), std::max(in.height / 2, 1u), {}};
    out.pixels.resize(size_t{out.width} * out.height * 4);
    for (uint32_t y = 0; y < out.height; ++y) {
        for (uint32_t x = 0; x < out.width; ++x) {
            uint32_t sum[4]{}, weight = 0;
            for (uint32_t j = 0; j < 2; ++j) {
                for (uint32_t i = 0; i < 2; ++i) {
                    const uint8_t* p = in.pixels.data() + (size_t{std::min(y * 2 + j, in.height - 1)} * in.width +
                                                           std::min(x * 2 + i, in.width - 1)) * 4;
                    const uint32_t a = p[3] + 1u; // colours count by how visible they are
                    for (int k = 0; k < 3; ++k) {
                        sum[k] += p[k] * a;
                    }
                    sum[3] += p[3];
                    weight += a;
                }
            }
            uint8_t* to = out.pixels.data() + (size_t{y} * out.width + x) * 4;
            for (int k = 0; k < 3; ++k) {
                to[k] = static_cast<uint8_t>((sum[k] + weight / 2) / weight);
            }
            to[3] = static_cast<uint8_t>((sum[3] + 2) / 4);
        }
    }
    return out;
}

// DDS with a DX10 header, BC7, all the smaller levels
bool WriteDds(const fs::path& path, Picture picture) {
    static std::once_flag once;
    std::call_once(once, [] { bc7enc_compress_block_init(); });
    bc7enc_compress_block_params params;
    bc7enc_compress_block_params_init(&params);
    bc7enc_compress_block_params_init_linear_weights(&params);
    params.m_max_partitions_mode = 16;
    params.m_uber_level = 0;

    const uint32_t width = picture.width, height = picture.height;
    Bytes blocks;
    uint32_t levels = 0;
    for (;; picture = Half(picture)) {
        ++levels;
        for (uint32_t y = 0; y < picture.height; y += 4) {
            for (uint32_t x = 0; x < picture.width; x += 4) {
                uint8_t texels[64];
                for (uint32_t i = 0; i < 16; ++i) {
                    const uint32_t sx = std::min(x + (i & 3), picture.width - 1), sy = std::min(y + i / 4, picture.height - 1);
                    std::memcpy(texels + i * 4, picture.pixels.data() + (size_t{sy} * picture.width + sx) * 4, 4);
                }
                uint8_t block[BC7ENC_BLOCK_SIZE];
                bc7enc_compress_block(block, texels, &params);
                blocks.insert(blocks.end(), block, block + sizeof(block));
            }
        }
        if (picture.width == 1 && picture.height == 1) {
            break;
        }
    }
    std::array<uint32_t, 37> header{};
    header[0] = 0x20534444;                                  // "DDS "
    header[1] = 124;
    header[2] = 0x1 | 0x2 | 0x4 | 0x1000 | 0x20000 | 0x80000; // caps, height, width, format, levels, linear size
    header[3] = height;
    header[4] = width;
    header[5] = ((width + 3) / 4) * ((height + 3) / 4) * 16;
    header[7] = levels;
    header[19] = 32;
    header[20] = 0x4;        // four character code
    header[21] = 0x30315844; // "DX10"
    header[27] = 0x1000 | 0x400000 | 0x8;
    header[32] = 98; // DXGI_FORMAT_BC7_UNORM
    header[33] = 3;  // 2D
    header[35] = 1;
    fs::path partial = path;
    partial += ".part";
    {
        std::ofstream file(partial, std::ios::binary);
        file.write(reinterpret_cast<const char*>(header.data()), sizeof(header));
        file.write(reinterpret_cast<const char*>(blocks.data()), static_cast<std::streamsize>(blocks.size()));
        if (!file.flush()) {
            return false;
        }
    }
    std::error_code ec;
    fs::rename(partial, path, ec);
    return !ec;
}

// ---- building --------------------------------------------------------------------------------------

void Parallel(size_t count, const std::function<void(size_t)>& run) {
    const size_t threads = std::clamp<size_t>(std::thread::hardware_concurrency() * 3 / 4, 1, count ? count : 1);
    std::atomic<size_t> next{0};
    std::vector<std::thread> pool;
    for (size_t t = 0; t < threads; ++t) {
        pool.emplace_back([&] {
#ifdef _WIN32
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
            for (size_t i; !g_cancel && (i = next++) < count;) {
                run(i);
            }
        });
    }
    for (auto& thread : pool) {
        thread.join();
    }
}

// Enlarges every picture of a folder. Returns an error, or nothing when it went well.
std::string RunUpscaler(const fs::path& in, const fs::path& out) {
    const std::string problem = LyokoHost::RunHidden(UpscalerPath(),
                                                     {"-i", RuntimeConfigFile::PathToUtf8(in), "-o", RuntimeConfigFile::PathToUtf8(out), "-n",
                                                      "realesr-animevideov3", "-s", "4", "-f", "png", "-j", "2:2:4"},
                                                     g_cancel);
    return problem.empty() ? "" : "the upscaler: " + problem;
}

std::string RunBuild() {
    const auto start = Clock::now();
    const fs::path pack = PackDirectory();
    const fs::path temporary = pack / "work";
    std::error_code ec;
    fs::create_directories(pack, ec);
    if (ec) {
        return "cannot write to " + RuntimeConfigFile::PathToUtf8(pack);
    }
    const std::vector<Job> jobs = ListJobs(RuntimeConfigFile::ResolvedDvdRoot());
    if (jobs.empty()) {
        return "no textures found in the game files";
    }
    std::vector<const Job*> pending;
    for (const auto& job : jobs) {
        if (!fs::exists(pack / (job.name + ".dds"), ec)) {
            pending.push_back(&job);
        }
    }
    uint64_t work = 0, workDone = 0;
    for (const auto* job : pending) {
        work += job->data.size();
    }
    const auto advance = [&](size_t done) {
        std::lock_guard lock(g_mutex);
        g_status.total = static_cast<uint32_t>(jobs.size());
        g_status.done = static_cast<uint32_t>(done);
        const float seconds = std::chrono::duration<float>(Clock::now() - start).count();
        g_status.secondsLeft = workDone ? seconds * static_cast<float>(work - workDone) / static_cast<float>(workDone) : 0.0f;
    };
    const size_t before = jobs.size() - pending.size();
    advance(before);
    RT_LOG(RT_TAG_RUNTIME) << "[textures] " << jobs.size() << " in the disc, " << pending.size() << " to make" << std::endl;

    std::mutex errorMutex;
    std::string error;
    const auto fail = [&](const std::string& text) {
        std::lock_guard lock(errorMutex);
        if (error.empty()) {
            error = text;
        }
    };
    for (size_t first = 0; first < pending.size() && !g_cancel && error.empty(); first += kBatch) {
        const size_t count = std::min(kBatch, pending.size() - first);
        fs::remove_all(temporary, ec);
        fs::create_directories(temporary / "in", ec);
        fs::create_directories(temporary / "out", ec);
        std::vector<Work> batch(count);
        const auto file = [&](const char* folder, size_t i, bool alpha) {
            return temporary / folder / (std::to_string(i) + (alpha ? "a.png" : "c.png"));
        };
        std::atomic<bool> any{false};
        Parallel(count, [&](size_t i) {
            batch[i] = Prepare(*pending[first + i]);
            any = any || batch[i].colour || batch[i].alpha;
            if ((batch[i].colour && !WriteInput(batch[i], false, file("in", i, false))) ||
                (batch[i].alpha && !WriteInput(batch[i], true, file("in", i, true)))) {
                fail("cannot write to " + RuntimeConfigFile::PathToUtf8(temporary));
            }
        });
        if (error.empty() && any && !g_cancel) {
            if (const std::string text = RunUpscaler(temporary / "in", temporary / "out"); !text.empty()) {
                fail(text);
            }
        }
        if (!error.empty() || g_cancel) {
            break;
        }
        Parallel(count, [&](size_t i) {
            const Work& item = batch[i];
            Picture out{item.source.width * kScale, item.source.height * kScale, {}};
            out.pixels.resize(size_t{out.width} * out.height * 4);
            for (size_t p = 0; p < out.pixels.size(); ++p) {
                out.pixels[p] = item.low[p & 3];
            }
            if ((item.colour && !Merge(item, file("out", i, false), out, false)) ||
                (item.alpha && !Merge(item, file("out", i, true), out, true))) {
                fail("the upscaler gave no picture; it needs a graphics card with Vulkan");
                return;
            }
            // one flat colour: nothing to gain
            if (!item.colour && !item.alpha) {
                out = Picture{4, 4, Bytes(out.pixels.begin(), out.pixels.begin() + 64)};
            }
            if (!WriteDds(pack / (item.job->name + ".dds"), std::move(out))) {
                fail("cannot write to " + RuntimeConfigFile::PathToUtf8(pack));
            }
        });
        for (size_t i = 0; i < count; ++i) {
            workDone += pending[first + i]->data.size();
        }
        advance(before + first + count);
    }
    fs::remove_all(temporary, ec);
    if (!error.empty() || g_cancel) {
        return error;
    }
    std::ofstream(pack / kPackFile) << kPackVersion << "\n" << jobs.size() << " textures\n";
    RT_LOG(RT_TAG_RUNTIME) << "[textures] made in "
                           << std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - start).count() << " s"
                           << std::endl;
    return {};
}

void Launch() {
    if (g_builder.joinable()) {
        g_builder.join();
    }
    g_cancel = false;
    g_finished = false;
    {
        std::lock_guard lock(g_mutex);
        g_status.state = State::Building;
        g_status.done = g_status.total = 0;
        g_status.secondsLeft = 0;
        g_status.error.clear();
    }
    g_builder = std::thread([] {
        const std::string error = RunBuild();
        if (!error.empty()) {
            RT_LOG(RT_TAG_RUNTIME) << "[textures] failed: " << error << std::endl;
        }
        std::lock_guard lock(g_mutex);
        g_status.error = error;
        g_status.state = PackComplete() ? State::Ready : State::Missing;
        g_finished = true;
    });
}

void Register(bool wanted) {
    if (wanted == g_registered) {
        return;
    }
    GX_SYNC_INLINE(); // the worker looks textures up
    if (wanted) {
        // packs in texture_replacements/ go first
        g_group = aurora::texture::load_replacement_directory(PackDirectory(), {.priority = -1000});
    } else {
        aurora::texture::unregister_replacements(g_group);
        g_group = {};
    }
    g_registered = wanted;
}

} // namespace

void Initialize() {
    {
        std::lock_guard lock(g_mutex);
        std::error_code ec;
        g_status.canBuild = fs::exists(UpscalerPath(), ec);
        g_status.state = PackComplete() ? State::Ready : State::Missing;
        g_status.enabled = RuntimeConfigFile::HdTextures(false);
    }
    Update();
}

void Update() {
    bool wanted;
    {
        std::lock_guard lock(g_mutex);
        wanted = g_status.enabled && g_status.state == State::Ready;
    }
    Register(wanted);
}

void SetEnabled(bool enabled) {
    {
        std::lock_guard lock(g_mutex);
        g_status.enabled = enabled;
    }
    RuntimeConfigFile::SetHdTextures(enabled);
    Update();
}

void Build() {
    if (GetStatus().state != State::Building) {
        Launch();
    }
}

void Cancel() { g_cancel = true; }

Status GetStatus() {
    std::lock_guard lock(g_mutex);
    return g_status;
}

void Shutdown() {
    g_cancel = true;
    if (g_builder.joinable()) {
        g_builder.join();
    }
}

int BuildFromCommandLine() {
    std::error_code ec;
    if (PackComplete()) {
        std::printf("HD textures: already made\n");
        return 0;
    }
    if (!fs::exists(UpscalerPath(), ec)) {
        std::fprintf(stderr, "HD textures: upscale/ is missing next to the game\n");
        return 2;
    }
    Launch();
    uint32_t shown = ~0u;
    while (!g_finished) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const Status status = GetStatus();
        if (status.total && status.done != shown) {
            shown = status.done;
            std::printf("HD textures: %u/%u\n", status.done, status.total);
            std::fflush(stdout);
        }
    }
    g_builder.join();
    const Status status = GetStatus();
    if (status.state != State::Ready) {
        std::fprintf(stderr, "HD textures: %s\n", status.error.c_str());
        return 1;
    }
    std::printf("HD textures: done\n");
    return 0;
}

} // namespace LyokoTextures
