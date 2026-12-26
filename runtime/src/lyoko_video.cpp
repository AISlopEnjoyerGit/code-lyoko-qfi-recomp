#include "lyoko_video.h"

#include "aurora_events.h"
#include "guest_abi/guest_region.h"
#include "guest_abi/memory_access.h"
#include "guest_hook_api.h"
#include "runtime_log.h"

#include <dolphin/vi.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <ranges>
#include <utility>
#include <vector>

namespace LyokoVideo {
namespace {

constexpr float kGameAspect = 4.0f / 3.0f;
// 32:9, two 16:9 monitors side by side
constexpr float kMaxWidening = (32.0f / 9.0f) / kGameAspect;

std::atomic<float> g_widening{1.0f};
std::atomic<bool> g_widescreen{true};
std::atomic<bool> g_hudInCorners{true};
// Kadic, the factory and the talks are paintings that end where the 4:3 picture ends
std::atomic<bool> g_paintedScene{false};

// Renderer globals: the view being drawn, then per view a 0x20 rectangle record and a 0x5C camera.
constexpr uint32_t kRenderer = 0x8025E090u;
constexpr uint32_t kCurrentView = kRenderer + 0x25Cu;
constexpr uint32_t kViewRecordSize = 0x20u;
constexpr uint32_t kViewCameraSize = 0x5Cu;
constexpr uint32_t kLevel = kRenderer + 0x168u; // u16
constexpr uint32_t kViewAspect = kRenderer + 0x270u;
constexpr uint32_t kViewFocal = kRenderer + 0x3FCu;
// set for the views that hold the HUD and the drawn scenes: a fixed square projection, no camera
constexpr uint32_t kViewIs2d = kRenderer + 0x73Cu;

// fn_80041844 builds the 4x4 projection of the current view here, one per view
constexpr uint32_t kSetupCamera = 0x80041844u;
constexpr uint32_t kViewProjection = 0x804236C0u;
// ... and its 3x4 view matrix here
constexpr uint32_t kViewMatrix = 0x80423940u;
// fn_80029798, builds the planes that objects and level sectors are culled against
constexpr uint32_t kSetupCulling = 0x80029798u;
// The level of the real world, drawn with focal 2; its holomap is 3D and uses 3
constexpr uint32_t kRealWorldLevel = 249;
constexpr float kPaintedMaxFocal = 2.5f;
// Drawn with the 2D projection but over the whole picture, so they stay stretched over it
constexpr uint32_t kBloom = 0x8003CE74u;
constexpr uint32_t kScreenTint = 0x8003EAA4u;
// ... except in fn_80044658, which draws the wrist strap warning with the same function
constexpr uint32_t kWarningScreen = 0x80044658u;
constexpr uint32_t kWarningScreenEnd = 0x8004511Cu;
// 2D canvas: 640 wide, 608 for system dialogs and the HOME menu
constexpr float kCanvasWidths[] = {640.0f, 608.0f};
// The HUD and most menus are quads in front of a fixed 4:3 camera that fn_8003FC2C sets up once
constexpr float kHudScaleX = 1.25f;
constexpr float kHudScaleY = 5.0f / 3.0f;

bool g_fullPicture = false;

float ReadF32(uint32_t address) {
    return std::bit_cast<float>(MemoryInline::FlatRead32(address));
}

void WriteF32(uint32_t address, float value) {
    MemoryInline::FlatWrite32(address, std::bit_cast<uint32_t>(value));
}

bool OnCameraReady(CpuContext*, const GuestHooks::HookCall&, void*) {
    const uint32_t view = MemoryInline::FlatRead32(kCurrentView);
    if (view == 0) {
        const uint32_t level = MemoryInline::FlatRead32(kLevel) >> 16;
        g_paintedScene.store(level == kRealWorldLevel && ReadF32(kViewFocal) < kPaintedMaxFocal, std::memory_order_relaxed);
    }
    // Camera views show more to the sides, 2D views keep their shape: the same scale does both
    const uint32_t horizontalScale = kViewProjection + view * 0x40u;
    WriteF32(horizontalScale, ReadF32(horizontalScale) / Widening());
    return true;
}

bool OnFullPictureBegin(CpuContext*, const GuestHooks::HookCall& call, void*) {
    g_fullPicture = call.lr < kWarningScreen || call.lr >= kWarningScreenEnd;
    return true;
}

bool OnFullPictureEnd(CpuContext*, const GuestHooks::HookCall&, void*) {
    g_fullPicture = false;
    return true;
}

// The culling corners are (+-256, +-256/aspect, 256*focal). A shorter focal and a larger aspect by
// the same factor describe the widened view with those constants.
struct CullingPatch {
    bool active = false;
    uint32_t aspectAddress = 0;
    uint32_t focalAddress = 0;
    uint32_t aspect = 0;
    uint32_t focal = 0;
} g_culling;

bool OnSetupCulling(CpuContext*, const GuestHooks::HookCall&, void*) {
    const float widening = Widening();
    const uint32_t view = MemoryInline::FlatRead32(kCurrentView);
    if (widening <= 1.0f || MemoryInline::FlatRead32(kViewIs2d + view * 4) != 0) {
        return true;
    }
    g_culling.active = true;
    g_culling.aspectAddress = kViewAspect + view * kViewRecordSize;
    g_culling.focalAddress = kViewFocal + view * kViewCameraSize;
    g_culling.aspect = MemoryInline::FlatRead32(g_culling.aspectAddress);
    g_culling.focal = MemoryInline::FlatRead32(g_culling.focalAddress);
    WriteF32(g_culling.aspectAddress, ReadF32(g_culling.aspectAddress) * widening);
    WriteF32(g_culling.focalAddress, ReadF32(g_culling.focalAddress) / widening);
    return true;
}

bool OnCullingReady(CpuContext*, const GuestHooks::HookCall&, void*) {
    if (g_culling.active) {
        MemoryInline::FlatWrite32(g_culling.aspectAddress, g_culling.aspect);
        MemoryInline::FlatWrite32(g_culling.focalAddress, g_culling.focal);
        g_culling.active = false;
    }
    return true;
}

// The flat pieces of the picture (HUD, texts, menus) wait here until fn_80040C7C draws the view: eight layers of up to 64
// chains, each a list of quads of one texture.
constexpr uint32_t kDrawView = 0x80040C7Cu;
constexpr uint32_t kChainHeads = 0x80473B80u;
constexpr uint32_t kChainCounts = 0x80474480u;
constexpr uint32_t kLayerChains = 0x80474D80u;
constexpr uint32_t kQuadPool = 0x80247F78u;
constexpr uint32_t kQuadSize = 0x58u;

template <typename F>
void ForEachQuad(F&& f) {
    for (uint32_t layer = 0; layer < 8; ++layer) {
        const uint32_t chains = std::min(MemoryInline::FlatRead32(kLayerChains + layer * 4), 64u);
        for (uint32_t chain = 0; chain < chains; ++chain) {
            uint32_t quad = MemoryInline::FlatRead32(kChainHeads + layer * 0x100u + chain * 4);
            const uint32_t count = std::min(MemoryInline::FlatRead32(kChainCounts + layer * 0x100u + chain * 4), 4096u);
            for (uint32_t i = 0; i < count && quad >= 0x80000000u && quad < 0x81800000u; ++i) {
                f(quad);
                const uint32_t next = MemoryInline::FlatRead32(quad + 0x54u);
                if (next != UINT32_MAX) {
                    quad = kQuadPool + next * kQuadSize;
                }
            }
        }
    }
}

constexpr uint32_t kQuadX[] = {0x04u, 0x10u, 0x1Cu, 0x28u};
constexpr uint32_t kQuadTexture = 0x34u; // s16 s, t, width, height

// Corners of the 4:3 picture are at +-1; the HUD camera has focal 2 and 8/3.
struct Box {
    float left = 2.0f, right = -2.0f, top = 2.0f, bottom = -2.0f;

    void Add(const Box& other) {
        left = std::min(left, other.left), right = std::max(right, other.right);
        top = std::min(top, other.top), bottom = std::max(bottom, other.bottom);
    }
    // On this plate or further out towards its side of the screen, where the name of a new character slides in from
    bool Carries(const Box& other, float marginX, float marginY) const {
        const bool across = right < 0.0f ? other.right <= right + marginX : other.left >= left - marginX;
        return across && other.top >= top - marginY && other.bottom <= bottom + marginY;
    }
};

float ReadFixed(uint32_t address) {
    return static_cast<float>(static_cast<int32_t>(MemoryInline::FlatRead32(address)));
}

Box QuadBox(uint32_t quad, float depth) {
    Box box;
    for (const uint32_t x : kQuadX) {
        const float px = 2.0f * ReadFixed(quad + x) / depth;
        const float py = 8.0f / 3.0f * ReadFixed(quad + x + 4) / depth;
        box.Add({px, px, py, py});
    }
    return box;
}

// The plate behind life and energy, and the three parts of the one behind the points: the same cut of the HUD sheet in
// every mission. What lies on them (bars, name, letters) goes along; menus and dialogs have neither.
constexpr uint64_t kLifePlate = 0x00200B400B0004A0u;
constexpr uint64_t kPointsPlate[] = {0x00900CF001300230u, 0x01C00CF000100230u, 0x01D00CF001300230u};
constexpr float kNearestHudPiece = 200.0f * 4096.0f; // the sight is drawn closer and can pass over the plates

std::vector<std::pair<uint32_t, uint32_t>> g_movedHud; // address, value of the game

void MoveHudToCorners() {
    const float extra = Widening() - 1.0f;
    if (extra <= 0.01f || !g_hudInCorners.load(std::memory_order_relaxed) || MemoryInline::FlatRead32(kCurrentView) == 0) {
        return;
    }
    Box life, points;
    ForEachQuad([&](uint32_t quad) {
        const uint64_t cut = static_cast<uint64_t>(MemoryInline::FlatRead32(quad + kQuadTexture)) << 32 | MemoryInline::FlatRead32(quad + kQuadTexture + 4);
        const float depth = std::fabs(ReadFixed(quad + 0x0Cu));
        if (depth < kNearestHudPiece) {
            return;
        }
        if (cut == kLifePlate) {
            life.Add(QuadBox(quad, depth));
        } else if (std::ranges::find(kPointsPlate, cut) != std::end(kPointsPlate)) {
            points.Add(QuadBox(quad, depth));
        }
    });
    // Only where the game puts them; anything else with the same cut stays
    const bool hasLife = life.right > life.left && life.right < 0.0f && life.bottom < 0.0f;
    const bool hasPoints = points.right > points.left && points.left > 0.0f && points.bottom < 0.0f;
    if (!hasLife && !hasPoints) {
        return;
    }
    ForEachQuad([&](uint32_t quad) {
        const float depth = std::fabs(ReadFixed(quad + 0x0Cu));
        if (depth < kNearestHudPiece) {
            return;
        }
        const Box box = QuadBox(quad, depth);
        const int side = hasLife && life.Carries(box, 0.03f, 0.1f) ? -1 : hasPoints && points.Carries(box, 0.03f, 0.06f) ? 1 : 0;
        if (side == 0) {
            return;
        }
        const auto move = static_cast<int32_t>(std::lround(extra * depth * 0.5f)) * side;
        for (const uint32_t x : kQuadX) {
            const uint32_t value = MemoryInline::FlatRead32(quad + x);
            g_movedHud.emplace_back(quad + x, value);
            MemoryInline::FlatWrite32(quad + x, value + static_cast<uint32_t>(move));
        }
    });
}

bool OnViewDrawn(CpuContext*, const GuestHooks::HookCall&, void*) {
    // backwards: a piece reached twice gets its first value back
    for (auto it = g_movedHud.rbegin(); it != g_movedHud.rend(); ++it) {
        MemoryInline::FlatWrite32(it->first, it->second);
    }
    g_movedHud.clear();
    return true;
}

bool OnDrawView(CpuContext*, const GuestHooks::HookCall&, void*) {
    MoveHudToCorners();
    return true;
}

} // namespace

float Widening() noexcept {
    return g_widening.load(std::memory_order_relaxed);
}

void AdjustProjection(float* matrix, bool orthographic) noexcept {
    if (g_fullPicture || Widening() <= 1.0f) {
        return;
    }
    if (!orthographic) {
        if (std::fabs(matrix[0] - kHudScaleX) < 1e-4f && std::fabs(matrix[5] - kHudScaleY) < 1e-4f) {
            matrix[0] /= Widening();
        }
        return;
    }
    for (const float width : kCanvasWidths) {
        if (std::fabs(matrix[0] * width * 0.5f - 1.0f) < 1e-4f) {
            matrix[0] /= Widening();
            matrix[3] /= Widening();
            return;
        }
    }
}

Camera CurrentCamera(bool orthographic) noexcept {
    Camera camera;
    if (orthographic || ::GuestRegion::Current() != ::GuestRegion::Id::Lyoko ||
        g_paintedScene.load(std::memory_order_relaxed)) {
        return camera;
    }
    const uint32_t view = MemoryInline::FlatRead32(kCurrentView);
    if (view != 0 || MemoryInline::FlatRead32(kViewIs2d) != 0) {
        return camera;
    }
    camera.scene = true;
    for (uint32_t i = 0; i < camera.view.size(); ++i) {
        camera.view[i] = ReadF32(kViewMatrix + i * 4);
    }
    return camera;
}

void SetWidescreen(bool enabled) noexcept {
    g_widescreen.store(enabled, std::memory_order_relaxed);
}

void SetHudInCorners(bool enabled) noexcept {
    g_hudInCorners.store(enabled, std::memory_order_relaxed);
}

void SetSurface(uint32_t width, uint32_t height) {
    static uint32_t lastWidth = 0, lastHeight = 0;
    static bool lastFill = false;
    const bool fill = g_widescreen.load(std::memory_order_relaxed) && !g_paintedScene.load(std::memory_order_relaxed);
    if (width == 0 || height == 0 || (width == lastWidth && height == lastHeight && fill == lastFill)) {
        return;
    }
    lastWidth = width;
    lastHeight = height;
    lastFill = fill;
    const float widening = static_cast<float>(width) / static_cast<float>(height) / kGameAspect;
    // half a pixel column of 4:3 is still 4:3
    const bool wide = fill && widening > 1.002f && widening <= kMaxWidening;
    if (wide) {
        AuroraSetViewportPolicy(AURORA_VIEWPORT_STRETCH);
        VIUnlockAspectRatio();
    } else {
        AuroraSetViewportPolicy(AURORA_VIEWPORT_FIT);
        VILockAspectRatio(4, 3);
    }
    g_widening.store(wide ? widening : 1.0f, std::memory_order_relaxed);
    RT_LOG(RT_TAG_CONFIG) << "picture " << width << "x" << height << ", camera widened x" << Widening() << std::endl;
}

void Install() {
    using GuestHooks::HookKind;
    if (::GuestRegion::Current() != ::GuestRegion::Id::Lyoko) {
        return;
    }
    bool ok = GuestHooks::AddHook(kSetupCamera, HookKind::Post, OnCameraReady) != 0;
    ok &= GuestHooks::AddHook(kSetupCulling, HookKind::Pre, OnSetupCulling) != 0;
    ok &= GuestHooks::AddHook(kSetupCulling, HookKind::Post, OnCullingReady) != 0;
    for (const uint32_t function : {kBloom, kScreenTint}) {
        ok &= GuestHooks::AddHook(function, HookKind::Pre, OnFullPictureBegin) != 0;
        ok &= GuestHooks::AddHook(function, HookKind::Post, OnFullPictureEnd) != 0;
    }
    ok &= GuestHooks::AddHook(kDrawView, HookKind::Pre, OnDrawView) != 0;
    ok &= GuestHooks::AddHook(kDrawView, HookKind::Post, OnViewDrawn) != 0;
    if (!ok) {
        RT_LOG(RT_TAG_RUNTIME) << "[lyoko] widescreen hooks missing" << std::endl;
    }
}

} // namespace LyokoVideo
