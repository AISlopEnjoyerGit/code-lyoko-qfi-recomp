#include "motion.hpp"

#include "../gfx/recording.hpp"
#include "../gfx/scene_upscale.hpp"

#include <absl/container/flat_hash_map.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace aurora::gx::motion {
namespace {
constexpr uint32_t kRowsWords = 12;
constexpr uint64_t kForgetAfter = 120;

using Rows = std::array<float, 12>; // 3x4, row by row
using Positions = std::vector<uint8_t>;

// Positions as the draws of one frame saw them. The game may refill an array between draws, which shows as a new upload.
struct Snapshot {
  std::shared_ptr<const Positions> bytes;
  HashType hash = 0;
  uint64_t frame = 0;
  uint32_t offset = 0;    // of the upload in this frame's storage
  uint32_t uploads = 0;   // earlier uploads of the same array in this frame
};

struct DrawHistory {
  std::array<Rows, MaxPnMtx> matrices{}; // to clip space without jitter: rows x, y, w
  uint32_t currentMatrix = 0;
  std::shared_ptr<const Positions> positions;
  HashType positionsHash = 0;
  const void* array = nullptr;
  Rows place{};                  // model to view of the first matrix it uses
  std::array<float, 3> moved{};  // since the frame before, in the view space of that frame; 0 for the scenery
  uint32_t followed = 0;         // frames in a row
  bool claimed = false;
};

// Draws with the same vertices. A corridor is one block drawn many times, and which ones are in view changes, so the
// order says nothing: each looks for itself in the last frame by where it was and how it moved.
struct Shape {
  uint64_t frame = 0;
  std::vector<DrawHistory> previous;
  std::vector<DrawHistory> current;
};

struct Uploaded {
  uint64_t frame = 0;
  uint32_t offset = 0;
};

uint64_t s_frame = 0;
absl::flat_hash_map<HashType, Snapshot> s_snapshots;          // by array address and upload number
absl::flat_hash_map<const void*, HashType> s_currentSnapshot; // by array address
absl::flat_hash_map<HashType, Shape> s_shapes;
absl::flat_hash_map<const Positions*, Uploaded> s_previousUploads;
Rows s_previousClip{};   // from the previous view space
Rows s_toPreviousView{}; // from the current view space
// How most of the scene moved. The Skid stands still and its tunnel goes by.
std::array<float, 3> s_common{};
std::array<float, 3> s_vote{};
int s_votes = 0;
bool s_hasPrevious = false;

// rows (3x4) * matrix (3x4 with an implied 0 0 0 1)
template <typename A>
Rows multiply(const A& rows, const float* m) {
  Rows out{};
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 4; ++c) {
      float v = c == 3 ? rows[r * 4 + 3] : 0.f;
      for (int k = 0; k < 3; ++k) {
        v += rows[r * 4 + k] * m[k * 4 + c];
      }
      out[r * 4 + c] = v;
    }
  }
  return out;
}

// x, y and w rows of a projection
Rows clip_rows(const std::array<float, 16>& p) {
  return {p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[12], p[13], p[14], p[15]};
}

// Inverse of a view matrix. The view may carry a scale, so this is the general 3x3 inverse.
std::array<float, 12> invert(const std::array<float, 12>& m) {
  const auto at = [&](int r, int c) { return static_cast<double>(m[r * 4 + c]); };
  const double c00 = at(1, 1) * at(2, 2) - at(1, 2) * at(2, 1);
  const double c01 = at(1, 2) * at(2, 0) - at(1, 0) * at(2, 2);
  const double c02 = at(1, 0) * at(2, 1) - at(1, 1) * at(2, 0);
  const double det = at(0, 0) * c00 + at(0, 1) * c01 + at(0, 2) * c02;
  const double s = det != 0.0 ? 1.0 / det : 0.0;
  const double inv[9] = {c00 * s,
                         (at(0, 2) * at(2, 1) - at(0, 1) * at(2, 2)) * s,
                         (at(0, 1) * at(1, 2) - at(0, 2) * at(1, 1)) * s,
                         c01 * s,
                         (at(0, 0) * at(2, 2) - at(0, 2) * at(2, 0)) * s,
                         (at(0, 2) * at(1, 0) - at(0, 0) * at(1, 2)) * s,
                         c02 * s,
                         (at(0, 1) * at(2, 0) - at(0, 0) * at(2, 1)) * s,
                         (at(0, 0) * at(1, 1) - at(0, 1) * at(1, 0)) * s};
  std::array<float, 12> out{};
  for (int r = 0; r < 3; ++r) {
    double t = 0.0;
    for (int c = 0; c < 3; ++c) {
      out[r * 4 + c] = static_cast<float>(inv[r * 3 + c]);
      t -= inv[r * 3 + c] * at(c, 3);
    }
    out[r * 4 + 3] = static_cast<float>(t);
  }
  return out;
}

const float* matrix_data(const Mat3x4<float>& m) { return reinterpret_cast<const float*>(&m); }

const Snapshot* snapshot_positions(const AttrArray& array) {
  auto [current, isNew] = s_currentSnapshot.try_emplace(array.data, 0);
  uint32_t uploads = 0;
  if (!isNew) {
    if (const auto it = s_snapshots.find(current->second); it != s_snapshots.end() && it->second.frame == s_frame) {
      if (it->second.offset == array.cachedRange.offset) {
        return &it->second;
      }
      uploads = it->second.uploads + 1;
    }
  }
  const auto key = xxh3_hash(array.data, static_cast<HashType>(uploads));
  current->second = key;
  auto& snapshot = s_snapshots[key];
  const auto* bytes = static_cast<const uint8_t*>(array.data);
  const auto hash = static_cast<HashType>(xxh3_hash_s(bytes, array.size));
  if (!snapshot.bytes || snapshot.hash != hash || snapshot.bytes->size() != array.size) {
    snapshot.bytes = std::make_shared<const Positions>(bytes, bytes + array.size);
    snapshot.hash = hash;
  }
  snapshot.frame = s_frame;
  snapshot.offset = array.cachedRange.offset;
  snapshot.uploads = uploads;
  return &snapshot;
}

// LYOKO_MOTION_LOG=1: per scene, what was followed and what the order alone would have got wrong
struct Tally {
  uint32_t draws = 0, repeated = 0, still = 0, fresh = 0, crossed = 0;
} s_tally;
const bool s_log = std::getenv("LYOKO_MOTION_LOG") != nullptr;

void count(const Shape& shape, const DrawHistory* found, const DrawHistory& now) {
  if (!s_log) {
    return;
  }
  ++s_tally.draws;
  s_tally.repeated += shape.previous.size() > 1 ? 1 : 0;
  s_tally.fresh += found == nullptr ? 1 : 0;
  s_tally.still += found != nullptr && std::abs(now.moved[0]) + std::abs(now.moved[1]) + std::abs(now.moved[2]) < 0.01f ? 1 : 0;
  const size_t order = shape.current.size();
  s_tally.crossed += order < shape.previous.size() && &shape.previous[order] != found ? 1 : 0;
}

void report() {
  if (s_log && s_tally.draws != 0) {
    std::fprintf(stderr, "[motion] scene %llu draws %u repeated %u still %u new %u crossed %u\n",
                 static_cast<unsigned long long>(s_frame), s_tally.draws, s_tally.repeated, s_tally.still, s_tally.fresh,
                 s_tally.crossed);
  }
  s_tally = {};
}

// Majority vote, in one pass
void vote(const std::array<float, 3>& moved) {
  float apart = 0.f, size = 0.f;
  for (int r = 0; r < 3; ++r) {
    apart += std::abs(moved[r] - s_vote[r]);
    size += std::abs(moved[r]);
  }
  if (apart <= 0.05f * size + 1e-3f) {
    ++s_votes;
  } else if (s_votes > 0) {
    --s_votes;
  } else {
    s_vote = moved;
    s_votes = 1;
  }
}

// The draw of the last frame that is this one, or nothing if it was not in view. Then `moved` is a guess.
DrawHistory* find_previous(Shape& shape, const Rows& place, const void* array, std::array<float, 3>& moved) {
  moved = s_common;
  // where it is now, seen from the last camera
  const Rows now = multiply(s_toPreviousView, place.data());
  const float distance = std::sqrt(now[3] * now[3] + now[7] * now[7] + now[11] * now[11]);
  DrawHistory* best = nullptr;
  float bestCost = 0.f;
  for (auto& candidate : shape.previous) {
    if (candidate.claimed) {
      continue;
    }
    // Fixed to the camera: the sky, effects made of vertices already in view space.
    float drift = 0.f;
    for (size_t i = 0; i < place.size(); ++i) {
      drift += std::abs(place[i] - candidate.place[i]);
    }
    if (drift <= 1e-4f * (1.f + distance) && candidate.array == array) {
      best = &candidate;
      bestCost = 0.f;
      break;
    }
    float cost = 0.f, turn = 0.f;
    for (int r = 0; r < 3; ++r) {
      cost += std::abs(now[r * 4 + 3] - candidate.place[r * 4 + 3] - candidate.moved[r]);
      for (int c = 0; c < 3; ++c) {
        turn += std::abs(now[r * 4 + c] - candidate.place[r * 4 + c]);
      }
    }
    cost += turn * 0.02f * distance + (candidate.array != array ? 0.01f * distance : 0.f);
    if (best == nullptr || cost < bestCost) {
      best = &candidate;
      bestCost = cost;
    }
  }
  if (best == nullptr) {
    return nullptr;
  }
  float speed = 0.f;
  for (int r = 0; r < 3; ++r) {
    moved[r] = now[r * 4 + 3] - best->place[r * 4 + 3];
    speed += std::abs(best->moved[r]);
  }
  // Something alone may do as it likes. Among many, a jump is another copy.
  const bool alone = shape.previous.size() == 1 && shape.current.empty();
  const float allowed = distance * (alone ? 0.25f : best->followed > 1 ? 0.02f : 0.05f) + speed * 0.5f;
  if (bestCost > allowed) {
    moved = best->followed > 1 ? best->moved : s_common;
    return nullptr;
  }
  best->claimed = true;
  vote(moved);
  return best;
}

// Where something that moved like this was in the last camera
Rows last_place(const float* place, const std::array<float, 3>& moved) {
  Rows out = multiply(s_toPreviousView, place);
  for (int r = 0; r < 3; ++r) {
    out[r * 4 + 3] -= moved[r];
  }
  return out;
}

uint32_t upload_previous(const std::shared_ptr<const Positions>& positions) {
  auto& upload = s_previousUploads[positions.get()];
  if (upload.frame != s_frame) {
    upload = {.frame = s_frame, .offset = gfx::push_storage(positions->data(), positions->size()).offset};
  }
  return upload.offset;
}
} // namespace

void begin_scene(uint64_t frame) noexcept {
  s_frame = frame;
  report();
  s_currentSnapshot.clear();
  s_previousUploads.clear();
  const auto& camera = gfx::scene::camera();
  const auto& previous = gfx::scene::previous_camera();
  s_hasPrevious = gfx::scene::has_previous_camera();
  s_toPreviousView = multiply(previous.view, invert(camera.view).data());
  s_previousClip = clip_rows(previous.projection);
  s_common = s_vote;
  s_vote = {};
  s_votes = 0;
  if (frame % kForgetAfter == 0) {
    absl::erase_if(s_shapes, [](const auto& entry) { return entry.second.frame + kForgetAfter < s_frame; });
    absl::erase_if(s_snapshots, [](const auto& entry) { return entry.second.frame + kForgetAfter < s_frame; });
  }
}

uint32_t record_draw(GXPrimitive primitive, GXVtxFmt format, uint16_t vertexCount, const uint8_t* vertices,
                     uint32_t stride) noexcept {
  const auto& state = g_gxState;
  const bool indexedMatrices = state.vtxDesc[GX_VA_PNMTXIDX] != GX_NONE;
  const auto positionType = state.vtxDesc[GX_VA_POS];
  const bool indexedPositions = positionType == GX_INDEX8 || positionType == GX_INDEX16;
  const auto& array = state.arrays[GX_VA_POS];

  uint32_t prefix = 0;
  for (int i = GX_VA_PNMTXIDX; i < GX_VA_POS; ++i) {
    prefix += state.vtxDesc[i] != GX_NONE ? 1 : 0;
  }
  Hasher hasher{};
  hasher.update(static_cast<uint32_t>(primitive));
  hasher.update(static_cast<uint32_t>(format));
  hasher.update(vertexCount);
  hasher.update(stride);
  if (prefix == 0 || prefix >= stride) {
    hasher.update(vertices, static_cast<size_t>(vertexCount) * stride);
  } else {
    for (uint32_t i = 0; i < vertexCount; ++i) {
      hasher.update(vertices + static_cast<size_t>(i) * stride + prefix, stride - prefix);
    }
  }
  auto& shape = s_shapes[static_cast<HashType>(hasher.digest())];
  if (shape.frame != s_frame) {
    shape.previous.clear();
    if (shape.frame + 1 == s_frame) {
      std::swap(shape.previous, shape.current);
    }
    shape.current.clear();
    shape.frame = s_frame;
  }

  const uint32_t currentMatrix = std::min<uint32_t>(state.currentPnMtx, MaxPnMtx - 1);
  const uint32_t firstMatrix =
      indexedMatrices && vertexCount != 0 ? std::min<uint32_t>(vertices[0] / 3, MaxPnMtx - 1) : currentMatrix;
  DrawHistory history;
  std::memcpy(history.place.data(), matrix_data(state.pnMtx[firstMatrix].pos), sizeof(history.place));
  history.array = indexedPositions ? array.data : nullptr;
  const DrawHistory* before = s_hasPrevious ? find_previous(shape, history.place, history.array, history.moved) : nullptr;
  const bool known = before != nullptr;
  history.followed = known ? before->followed + 1 : 0;
  count(shape, before, history);
  const uint32_t matrixCount = indexedMatrices ? MaxPnMtx : 1;
  const Snapshot* snapshot = indexedPositions && array.size != 0 ? snapshot_positions(array) : nullptr;

  std::array<uint32_t, 4 + kRowsWords * MaxPnMtx> block;
  const auto jitter = gfx::scene::jitter_ndc();
  block[0] = std::bit_cast<uint32_t>(jitter.x);
  block[1] = std::bit_cast<uint32_t>(jitter.y);
  block[2] = array.cachedRange.offset;
  block[3] = indexedMatrices ? kRowsWords : 0;
  if (known && snapshot != nullptr && before->positions && before->positionsHash != snapshot->hash &&
      before->positions->size() >= snapshot->bytes->size()) {
    block[2] = upload_previous(before->positions);
  }
  for (uint32_t i = 0; i < matrixCount; ++i) {
    const uint32_t matrix = indexedMatrices ? i : currentMatrix;
    const Rows rows = known ? before->matrices[indexedMatrices ? i : before->currentMatrix]
                            : multiply(s_previousClip, last_place(matrix_data(state.pnMtx[matrix].pos), history.moved).data());
    std::memcpy(&block[4 + i * kRowsWords], rows.data(), sizeof(rows));
  }

  history.currentMatrix = currentMatrix;
  const auto clip = clip_rows(gfx::scene::camera().projection);
  for (uint32_t i = 0; i < matrixCount; ++i) {
    const uint32_t matrix = indexedMatrices ? i : currentMatrix;
    history.matrices[matrix] = multiply(clip, matrix_data(state.pnMtx[matrix].pos));
  }
  history.positions = snapshot != nullptr ? snapshot->bytes : nullptr;
  history.positionsHash = snapshot != nullptr ? snapshot->hash : 0;
  shape.current.push_back(std::move(history));

  const auto range = gfx::push_storage(reinterpret_cast<const uint8_t*>(block.data()),
                                       (4 + kRowsWords * matrixCount) * sizeof(uint32_t));
  return range.offset / sizeof(uint32_t);
}

void shutdown() noexcept {
  s_snapshots.clear();
  s_currentSnapshot.clear();
  s_shapes.clear();
  s_previousUploads.clear();
}

} // namespace aurora::gx::motion
