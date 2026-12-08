#include "plugin/sl_tap.h"

#include <windows.h>

#include <d3d12.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>

#include "plugin/log.h"

namespace bf6d::sl_tap {
namespace {

// The game's table of Streamline entry points (build 1.0.387.51411). The routine at
// 0x144B58500 fills it with GetProcAddress at start-up; the callers read their slot on every
// call (slSetTagForFrame from 0x1449320FF and 0x144932A12, slSetConstants from 0x1449326FA,
// slEvaluateFeature from 0x144A8320F).
struct Slot {
  uintptr_t address;
  const char* name;
};
constexpr Slot kTagSlot{0x149F736E8, "slSetTagForFrame"};
constexpr Slot kConstantsSlot{0x149F73708, "slSetConstants"};
constexpr Slot kEvaluateSlot{0x149F736C8, "slEvaluateFeature"};

using TagFn = int (*)(const void* frame, const void* viewport, const uint8_t* tags, uint32_t count, void* list);
using ConstantsFn = int (*)(const uint8_t* constants, const void* frame, const void* viewport);
using EvaluateFn = int (*)(uint32_t feature, const void* frame, const void** inputs, uint32_t count, void* list);

// Streamline 2.x layouts (sl_struct.h, sl_core_types.h, sl_consts.h at v2.9.0). Every
// structure starts with a 0x20-byte header: next, its type's id, its version.
constexpr size_t kTagSize = 0x40;          // ResourceTag
constexpr size_t kTagResource = 0x20;      // Resource*
constexpr size_t kTagType = 0x28;          // BufferType, u32
constexpr size_t kTagLifecycle = 0x2C;     // ResourceLifecycle, u32
constexpr size_t kTagExtent = 0x30;        // Extent: top, left, width, height
constexpr size_t kResourceNative = 0x28;   // the ID3D12Resource
constexpr size_t kResourceState = 0x40;    // u32
constexpr size_t kViewToClip = 0x20;       // Constants: float4x4 cameraViewToClip
constexpr size_t kCameraPos = 0x178;
constexpr size_t kCameraUp = 0x184;
constexpr size_t kCameraRight = 0x190;
constexpr size_t kCameraFwd = 0x19C;
constexpr size_t kCameraNear = 0x1A8;
constexpr size_t kCameraFar = 0x1AC;
constexpr size_t kCameraFov = 0x1B0;
constexpr size_t kCameraAspect = 0x1B4;
constexpr size_t kDepthInverted = 0x1BC;   // Boolean: 0 false, 1 true, 2 invalid
constexpr uint32_t kDepthType = 0;
constexpr uint32_t kMostTags = 8;          // read of one call; the game tags one at a time

bool g_supported = false;
std::mutex g_control;                      // Start and Stop
std::mutex g_data;                         // g_depth, g_camera, g_problem
std::atomic<bool> g_on{false};             // note what passes
std::atomic<bool> g_swapped{false};        // the table holds the plugin's functions
std::atomic<int> g_inside{0};
std::atomic<TagFn> g_tag_original{nullptr};
std::atomic<ConstantsFn> g_constants_original{nullptr};
std::atomic<EvaluateFn> g_evaluate_original{nullptr};
ULONGLONG g_started = 0;
std::string g_problem;
std::atomic<uint64_t> g_tag_calls{0};
std::atomic<uint64_t> g_tags{0};
std::atomic<uint64_t> g_constants{0};
std::atomic<uint64_t> g_evaluations{0};
std::atomic<uint64_t> g_by_type[64] = {};
std::atomic<uint64_t> g_evaluated[8] = {};
Tag g_depth;      // holds a reference on its resource
Camera g_camera;

// --- reading what the game hands over: guarded, it is the game's memory --------------------

struct RawTag {
  uint32_t type;
  uint32_t lifecycle;
  uint32_t extent[4];
  void* native;
  uint32_t state;
};

bool ReadTag(const uint8_t* tag, RawTag* out) {
  __try {
    out->type = *reinterpret_cast<const uint32_t*>(tag + kTagType);
    out->lifecycle = *reinterpret_cast<const uint32_t*>(tag + kTagLifecycle);
    std::memcpy(out->extent, tag + kTagExtent, sizeof(out->extent));
    out->native = nullptr;
    out->state = 0;
    const uint8_t* resource = *reinterpret_cast<const uint8_t* const*>(tag + kTagResource);
    if (resource) {
      out->native = *reinterpret_cast<void* const*>(resource + kResourceNative);
      out->state = *reinterpret_cast<const uint32_t*>(resource + kResourceState);
    }
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Streamline's frame token: an object whose one virtual function gives the frame's index.
uint32_t FrameIndex(const void* token) {
  if (!token) return 0;
  __try {
    using IndexFn = uint32_t (*)(const void*);
    const IndexFn index = (*reinterpret_cast<const IndexFn* const*>(token))[0];
    return index(token);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

bool Describe(void* native, D3D12_RESOURCE_DESC* out) {
  __try {
    *out = static_cast<ID3D12Resource*>(native)->GetDesc();
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

bool Hold(void* native) {
  __try {
    static_cast<IUnknown*>(native)->AddRef();
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

void LetGo(void* native) {
  if (!native) return;
  __try {
    static_cast<IUnknown*>(native)->Release();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

bool ReadCamera(const uint8_t* constants, Camera* out) {
  __try {
    std::memcpy(out->view_to_clip, constants + kViewToClip, sizeof(out->view_to_clip));
    std::memcpy(out->position, constants + kCameraPos, sizeof(out->position));
    std::memcpy(out->forward, constants + kCameraFwd, sizeof(out->forward));
    std::memcpy(out->up, constants + kCameraUp, sizeof(out->up));
    std::memcpy(out->right, constants + kCameraRight, sizeof(out->right));
    out->near_plane = *reinterpret_cast<const float*>(constants + kCameraNear);
    out->far_plane = *reinterpret_cast<const float*>(constants + kCameraFar);
    out->fov = *reinterpret_cast<const float*>(constants + kCameraFov);
    out->aspect = *reinterpret_cast<const float*>(constants + kCameraAspect);
    out->depth_inverted = *reinterpret_cast<const uint8_t*>(constants + kDepthInverted);
    out->valid = true;
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

uintptr_t ReadSlot(uintptr_t address) {
  __try {
    return *reinterpret_cast<const volatile uintptr_t*>(address);
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return 0;
  }
}

// One aligned 8-byte exchange: the slot gets `to` only if it still holds `from`.
bool Swap(uintptr_t address, uintptr_t from, uintptr_t to) {
  __try {
    const LONG64 was = InterlockedCompareExchange64(reinterpret_cast<volatile LONG64*>(address),
                                                    static_cast<LONG64>(to), static_cast<LONG64>(from));
    return static_cast<uintptr_t>(was) == from;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// --- on the game's threads ------------------------------------------------------------------

void NoteTags(const void* frame, const uint8_t* tags, uint32_t count, void* list) {
  g_tag_calls.fetch_add(1, std::memory_order_relaxed);
  if (!tags) return;
  const uint32_t n = count < kMostTags ? count : kMostTags;
  for (uint32_t i = 0; i < n; ++i) {
    RawTag raw{};
    if (!ReadTag(tags + static_cast<size_t>(i) * kTagSize, &raw)) continue;
    g_tags.fetch_add(1, std::memory_order_relaxed);
    if (raw.type < 64) g_by_type[raw.type].fetch_add(1, std::memory_order_relaxed);
    if (raw.type != kDepthType || !raw.native) continue;
    Tag tag;
    tag.type = raw.type;
    tag.state = raw.state;
    tag.lifecycle = raw.lifecycle;
    std::memcpy(tag.extent, raw.extent, sizeof(tag.extent));
    tag.with_list = list != nullptr;
    tag.frame = FrameIndex(frame);
    tag.tagged_at = GetTickCount64();
    D3D12_RESOURCE_DESC desc{};
    if (Describe(raw.native, &desc)) {
      tag.width = desc.Width;
      tag.height = desc.Height;
      tag.format = static_cast<uint32_t>(desc.Format);
    }
    if (!Hold(raw.native)) continue;
    tag.resource = raw.native;
    void* old = nullptr;
    {
      std::lock_guard<std::mutex> lock(g_data);
      old = g_depth.resource;
      g_depth = tag;
    }
    LetGo(old);
  }
}

int TagDetour(const void* frame, const void* viewport, const uint8_t* tags, uint32_t count, void* list) {
  g_inside.fetch_add(1, std::memory_order_acq_rel);
  if (g_on.load(std::memory_order_acquire)) NoteTags(frame, tags, count, list);
  const int result = g_tag_original.load(std::memory_order_acquire)(frame, viewport, tags, count, list);
  g_inside.fetch_sub(1, std::memory_order_acq_rel);
  return result;
}

int ConstantsDetour(const uint8_t* constants, const void* frame, const void* viewport) {
  g_inside.fetch_add(1, std::memory_order_acq_rel);
  if (g_on.load(std::memory_order_acquire) && constants) {
    g_constants.fetch_add(1, std::memory_order_relaxed);
    Camera camera;
    if (ReadCamera(constants, &camera)) {
      camera.frame = FrameIndex(frame);
      camera.at = GetTickCount64();
      std::lock_guard<std::mutex> lock(g_data);
      g_camera = camera;
    }
  }
  const int result = g_constants_original.load(std::memory_order_acquire)(constants, frame, viewport);
  g_inside.fetch_sub(1, std::memory_order_acq_rel);
  return result;
}

int EvaluateDetour(uint32_t feature, const void* frame, const void** inputs, uint32_t count, void* list) {
  g_inside.fetch_add(1, std::memory_order_acq_rel);
  if (g_on.load(std::memory_order_acquire)) {
    g_evaluations.fetch_add(1, std::memory_order_relaxed);
    if (feature < 8) g_evaluated[feature].fetch_add(1, std::memory_order_relaxed);
  }
  const int result = g_evaluate_original.load(std::memory_order_acquire)(feature, frame, inputs, count, list);
  g_inside.fetch_sub(1, std::memory_order_acq_rel);
  return result;
}

struct Entry {
  const Slot* slot;
  uintptr_t detour;
};
const Entry kEntries[] = {
    {&kTagSlot, reinterpret_cast<uintptr_t>(&TagDetour)},
    {&kConstantsSlot, reinterpret_cast<uintptr_t>(&ConstantsDetour)},
    {&kEvaluateSlot, reinterpret_cast<uintptr_t>(&EvaluateDetour)},
};
uintptr_t g_originals[3] = {};

std::string Hex(uintptr_t value) {
  char text[24];
  std::snprintf(text, sizeof(text), "0x%llX", static_cast<unsigned long long>(value));
  return text;
}

}  // namespace

void Init(bool supported_build) { g_supported = supported_build; }

bool Start(std::string* error) {
  std::lock_guard<std::mutex> lock(g_control);
  if (!g_supported) {
    *error = "the tap knows where Streamline's calls are kept in build 1.0.387.51411 only";
    return false;
  }
  if (g_swapped.load()) return true;
  const HMODULE interposer = GetModuleHandleW(L"sl.interposer.dll");
  if (!interposer) {
    *error = "Streamline (sl.interposer.dll) is not loaded in this game";
    return false;
  }
  // Each slot must hold exactly Streamline's own function before anything is changed.
  for (size_t i = 0; i < std::size(kEntries); ++i) {
    const Slot& slot = *kEntries[i].slot;
    const uintptr_t expected = reinterpret_cast<uintptr_t>(GetProcAddress(interposer, slot.name));
    const uintptr_t held = ReadSlot(slot.address);
    if (!expected || held != expected) {
      *error = std::string("the game's slot for ") + slot.name + " holds " + Hex(held) + ", not Streamline's " + Hex(expected);
      return false;
    }
    g_originals[i] = expected;
  }
  g_tag_original.store(reinterpret_cast<TagFn>(g_originals[0]), std::memory_order_release);
  g_constants_original.store(reinterpret_cast<ConstantsFn>(g_originals[1]), std::memory_order_release);
  g_evaluate_original.store(reinterpret_cast<EvaluateFn>(g_originals[2]), std::memory_order_release);
  g_tag_calls.store(0);
  g_tags.store(0);
  g_constants.store(0);
  g_evaluations.store(0);
  for (auto& count : g_by_type) count.store(0);
  for (auto& count : g_evaluated) count.store(0);
  g_started = GetTickCount64();
  g_on.store(true, std::memory_order_release);
  for (size_t i = 0; i < std::size(kEntries); ++i) {
    if (Swap(kEntries[i].slot->address, g_originals[i], kEntries[i].detour)) continue;
    // Changed under us: put back the ones already done and leave the rest alone.
    for (size_t j = 0; j < i; ++j) Swap(kEntries[j].slot->address, kEntries[j].detour, g_originals[j]);
    g_on.store(false, std::memory_order_release);
    *error = std::string("the game's slot for ") + kEntries[i].slot->name + " changed while it was being taken";
    return false;
  }
  g_swapped.store(true, std::memory_order_release);
  {
    std::lock_guard<std::mutex> data(g_data);
    g_problem.clear();
  }
  log::Line("sl tap: on (slSetTagForFrame, slSetConstants, slEvaluateFeature pass through the plugin)");
  return true;
}

bool Stop() {
  std::lock_guard<std::mutex> lock(g_control);
  if (!g_swapped.load()) return true;
  for (size_t i = 0; i < std::size(kEntries); ++i) Swap(kEntries[i].slot->address, kEntries[i].detour, g_originals[i]);
  g_on.store(false, std::memory_order_release);
  // No slot may still lead into the plugin, and no call may still be inside it.
  bool clean = true;
  for (const Entry& entry : kEntries) {
    if (ReadSlot(entry.slot->address) == entry.detour) clean = false;
  }
  if (clean) {
    // A call that read its slot just before the exchange is inside by now, or done.
    Sleep(30);
    const ULONGLONG deadline = GetTickCount64() + 2000;
    while (g_inside.load(std::memory_order_acquire) != 0 && GetTickCount64() < deadline) Sleep(2);
    clean = g_inside.load(std::memory_order_acquire) == 0;
  }
  if (!clean) {
    log::Line("sl tap: a call may still lead into the plugin");
    return false;
  }
  g_swapped.store(false, std::memory_order_release);
  void* held = nullptr;
  {
    std::lock_guard<std::mutex> data(g_data);
    held = g_depth.resource;
    g_depth = Tag{};
    g_camera = Camera{};
  }
  LetGo(held);
  log::Line("sl tap: off, the game's own table is back");
  return true;
}

State Get() {
  State state;
  state.supported = g_supported;
  state.on = g_swapped.load();
  state.seconds = state.on ? static_cast<double>(GetTickCount64() - g_started) / 1000.0 : 0.0;
  state.tag_calls = g_tag_calls.load();
  state.tags = g_tags.load();
  state.constants = g_constants.load();
  state.evaluations = g_evaluations.load();
  for (size_t i = 0; i < std::size(g_by_type); ++i) state.by_type[i] = g_by_type[i].load();
  for (size_t i = 0; i < std::size(g_evaluated); ++i) state.evaluated[i] = g_evaluated[i].load();
  std::lock_guard<std::mutex> lock(g_data);
  state.problem = g_problem;
  state.depth = g_depth;
  state.depth.resource = nullptr;
  state.camera = g_camera;
  return state;
}

bool DrawnCamera(Camera* out, uint64_t max_age_ms) {
  if (!g_swapped.load()) return false;
  std::lock_guard<std::mutex> lock(g_data);
  if (!g_camera.valid || GetTickCount64() - g_camera.at > max_age_ms) return false;
  *out = g_camera;
  return true;
}

bool TakeDepth(Tag* out, Camera* camera, uint64_t max_age_ms) {
  std::lock_guard<std::mutex> lock(g_data);
  if (!g_depth.resource || GetTickCount64() - g_depth.tagged_at > max_age_ms) return false;
  if (!Hold(g_depth.resource)) return false;
  *out = g_depth;
  if (camera) *camera = g_camera;
  return true;
}

}  // namespace bf6d::sl_tap
