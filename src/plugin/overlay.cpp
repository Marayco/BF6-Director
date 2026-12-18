#include "plugin/overlay.h"

#include <windows.h>

#include <d3d12.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

#include "backends/imgui_impl_dx12.h"
#include "core/director_keys.h"
#include "core/export_settings.h"
#include "core/portrait.h"
#include "core/portrait_pack.h"
#include "core/ram_preview.h"
#include "core/screen_pointer.h"
#include "core/ui_layout.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "plugin/commands.h"
#include "plugin/director.h"
#include "plugin/fly.h"
#include "plugin/game_window.h"
#include "plugin/keys.h"
#include "plugin/log.h"
#include "plugin/native_cursor.h"
#include "plugin/record.h"
#include "plugin/sl_tap.h"
#include "ui/key_codes.h"
#include "ui/record_badge.h"
#include "ui/ui_style.h"
#include "kinhook/core/memory.hpp"
#include "kinhook/core/target.hpp"
#include "kinhook/core/types.hpp"
#include "kinhook/hooks/hook_engine.hpp"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dxguid.lib")

namespace bf6d::overlay {
namespace {

constexpr size_t kPresentSlot = 8;     // IDXGISwapChain::Present
constexpr size_t kPresent1Slot = 22;   // IDXGISwapChain1::Present1
constexpr UINT kMaxBuffers = 8;
constexpr UINT kTextures = 8;          // room in the texture heap; the font takes the first
constexpr UINT kPathSlot = 4;
constexpr UINT kRamPreviewSlot = 5;       // cached RAM Preview frame for instant 60 fps scrubbing
constexpr UINT kPictureSlot = 1;          // the copy of the game's frame
constexpr UINT kPortraitSlot = 2;         // the sheet of the soldiers' portraits (core/portrait.h)
constexpr UINT kVehiclePreviewSlot = 3;   // the sheet of the vehicles' studio previews (core/portrait.h)
constexpr size_t kQueueSearchWords = 0x100;   // how far into a swap chain its queue is looked for
constexpr DWORD kDrainMs = 3000;
constexpr DWORD kGraceMs = 50;
// How long the picture's size has to hold still before the interface's scale follows it
// (FollowScale): a drag of a side passes through many sizes on its way.
constexpr ULONGLONG kScaleRestMs = 250;

using PresentFn =HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);

template <typename T>
void Release(T*& pointer) {
  if (pointer) pointer->Release();
  pointer = nullptr;
}

// The DPI Windows gives the game's window: its screen's (Display > Scale: 96 at 100 percent, 144
// at 150) when the game is aware of DPI per screen, 96 when it is not and Windows stretches the
// window instead. GetDpiForWindow is Windows 10's (1607); without it, or without a window, 96.
UINT WindowDpi(HWND window) {
  using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
  static const auto get = reinterpret_cast<GetDpiForWindowFn>(
      reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow")));
  const UINT dpi = get && window ? get(window) : 0;
  return dpi != 0 ? dpi : kBaseDpi;
}

// The editor's scale for the renderer's picture on its window's screen (core/settings_io.h
// EditorScaleFor): the DPI's, times the person's editor size, held to what the window holds.
float WantedScale(UINT width, UINT height, UINT dpi) {
  return EditorScaleFor(dpi, keys::InterfaceSize(), static_cast<float>(width), static_cast<float>(height));
}

// What a frame is drawn with for one of the swap chain's buffers. Its commands may still be
// running on the graphics card when the buffer comes round again, hence the fence value.
struct FrameSlot {
  ID3D12CommandAllocator* allocator = nullptr;
  ID3D12Resource* ram_preview_upload = nullptr;
  ID3D12Resource* scrub_readback = nullptr;
  bool scrub_pending = false;
  ScrubCaptureMeta scrub_meta{};
  UINT64 fence_value = 0;
};

// Everything the interface draws with. Made on the presenting thread when the first frame
// goes by after the interface is shown, and used there only, under g_draw.
struct Renderer {
  uintptr_t swap_chain = 0;
  ID3D12Device* device = nullptr;
  ID3D12CommandQueue* queue = nullptr;
  ID3D12DescriptorHeap* target_heap = nullptr;
  ID3D12DescriptorHeap* texture_heap = nullptr;
  ID3D12GraphicsCommandList* list = nullptr;
  ID3D12Fence* fence = nullptr;
  HANDLE event = nullptr;
  UINT64 fence_value = 0;
  FrameSlot slots[kMaxBuffers];
  UINT target_size = 0;
  UINT buffers = 0;
  DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
  UINT width = 0;
  UINT height = 0;
  HWND window = nullptr;
  bool imgui = false;
  LARGE_INTEGER last_time{};
  ULONGLONG last_present = 0;
  UINT texture_size = 0;                 // from one descriptor of the texture heap to the next
  // The game's frame as it was before the editor was drawn over it: the editor shows it in
  // its monitor. Kept in the COPY_DEST state between frames.
  ID3D12Resource* path_sheet = nullptr;
  PathPreview path_frames;
  D3D12_CPU_DESCRIPTOR_HANDLE back_target{};
  ID3D12Resource* picture = nullptr;
  bool picture_ready = false;
  UINT picture_width = 0;
  UINT picture_height = 0;
  DXGI_FORMAT picture_format = DXGI_FORMAT_UNKNOWN;
  // The soldiers' portraits, side by side in one sheet (core/portrait.h), made when the first
  // portrait comes; kept in the PIXEL_SHADER_RESOURCE state between frames. A cell goes into it
  // through `portrait_upload`, a buffer the size of one cell.
  ID3D12Resource* portraits = nullptr;
  ID3D12Resource* portrait_upload = nullptr;
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT portrait_footprint{};
  bool portraits_failed = false;
  ID3D12Resource* vehicle_previews = nullptr;
  ID3D12Resource* vehicle_preview_upload = nullptr;
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT vehicle_preview_footprint{};
  bool vehicle_previews_failed = false;
  ID3D12Resource* ram_preview = nullptr;
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT ram_preview_footprint{};
  UINT ram_preview_rows = 0;
  UINT64 ram_preview_row_bytes = 0;
  UINT ram_preview_width = 0;
  UINT ram_preview_height = 0;
  uint64_t ram_preview_tag = 0;
  // Passive BC1 scrub capture: downscaled render target matching the swap chain's format, copied
  // into per-backbuffer readback slots (zero GPU stalls).
  ID3D12Resource* scrub_rt = nullptr;
  UINT scrub_w = 0;
  UINT scrub_h = 0;
  DXGI_FORMAT scrub_format = DXGI_FORMAT_UNKNOWN;
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT scrub_footprint{};
  UINT64 scrub_readback_bytes = 0;
  FrameSlot* scrub_active_slot = nullptr;
  ui::Fonts fonts;
  float scale = 0;
  // The picture's size and the window's DPI as FollowScale saw them last, and since when they
  // have been those.
  UINT sized_width = 0;
  UINT sized_height = 0;
  UINT sized_dpi = 0;
  ULONGLONG sized_at = 0;
  // The keyboard, as last read: for edges, and to repeat a held key's character.
  bool down[256] = {};
  double repeat_at[256] = {};
  // Whether the editor hears the pointer and the keys this frame (core/screen_pointer.h).
  PointerGate gate;
};

// A measurement of the game's frame, asked for by a command and taken on the presenting
// thread. 0 nothing asked, 1 asked, 2 done, 3 failed.
std::mutex g_measure_mutex;
std::condition_variable g_measure_done;
int g_measure_phase = 0;
Stats g_measure;
std::string g_measure_error;
std::atomic<bool> g_measure_wanted{false};
// With a measurement, asked for by `frame save`: the frame's pixels too (8 bits a channel,
// red, green, blue, rows top to bottom), and whether the frame is taken after the editor has
// been drawn over the game's picture rather than before.
std::vector<uint8_t> g_measure_pixels;
std::atomic<bool> g_measure_keep{false};
std::atomic<bool> g_measure_editor{false};
// Or, for a still or a video's frames at their best (MeasureDeep): 16 bits a channel, the
// picture's own 10 bits widened, instead of the 8-bit pixels.
std::vector<uint16_t> g_measure_deep_pixels;
std::atomic<bool> g_measure_deep{false};
// Or, asked for by `frame save <name> depth`: the frame's depth instead of its colour.
std::atomic<bool> g_measure_depth{false};
DepthStats g_depth_stats;
// The brightness of the picture measured last, every fourth pixel of every fourth row, for
// the next measurement's `change`. Touched on the presenting thread only.
std::vector<float> g_last_grid;
uint32_t g_last_width = 0;
uint32_t g_last_height = 0;

// The editor's pointer as it was in the last frame drawn, for `ui state`.
enum class PointerMode { Away = 0, Cursor, Flying };
constexpr const char* kPointerNames[] = {"away", "cursor", "flying"};
std::atomic<int> g_pointer_mode{0};
std::atomic<float> g_pointer_x{0.0f};
std::atomic<float> g_pointer_y{0.0f};

std::mutex g_mutex;   // Show and Shutdown
std::mutex g_draw;    // the renderer, while a frame is drawn or it is taken apart
std::mutex g_text;    // g_problem
std::string g_problem;
Renderer g_renderer;
ULONGLONG g_retry_at = 0;

kinhook::hooks::InlineHook g_present_hook;
kinhook::hooks::InlineHook g_present1_hook;
uintptr_t g_present_target = 0;
uintptr_t g_present1_target = 0;
uintptr_t g_queue_table = 0;          // the function table every Direct3D 12 command queue carries
DWORD g_tls = TLS_OUT_OF_INDEXES;
std::atomic<bool> g_hooked{false};
std::atomic<bool> g_gone{false};      // the detours are out: both calls start with their own bytes
std::atomic<int> g_inside{0};

std::atomic<bool> g_visible{false};
// Counts up each time the editor is shown, before g_visible says so (Show): a hidden editor draws no
// frame, and its pointer gate is told by the first frame of a new showing (PointerGate::Showing).
std::atomic<uint64_t> g_showings{0};
std::atomic<bool> g_recording{false};   // record mode (SetRecording)
std::atomic<bool> g_closing{false};
std::atomic<bool> g_broken{false};    // drawing faulted once: it is never tried again
// The editor faulted inside its frame (director::Frame): a new editor is drawn the next frame,
// up to kEditorFaultsAllowed times; then the drawing is switched off like any other fault.
constexpr uint32_t kEditorFaultsAllowed = 3;
std::atomic<uint32_t> g_editor_faults{0};
std::atomic<uint32_t> g_editor_fault{0};   // the last one's code
std::atomic<uint64_t> g_presents{0};
std::atomic<uint64_t> g_frames{0};
std::atomic<uint64_t> g_skipped{0};
std::atomic<uint32_t> g_thread{0};
std::atomic<uintptr_t> g_bound{0};
std::atomic<uintptr_t> g_queue{0};
std::atomic<uint32_t> g_width{0};
std::atomic<uint32_t> g_height{0};
std::atomic<uint32_t> g_dpi{0};
std::atomic<float> g_ui_scale{0};
std::atomic<uint32_t> g_buffers{0};
std::atomic<uint32_t> g_format{0};

void SetProblem(const std::string& text) {
  std::lock_guard<std::mutex> lock(g_text);
  if (text == g_problem) return;
  g_problem = text;
  if (!text.empty()) log::Line("interface: %s", text.c_str());
}

std::string StatusText(const kinhook::Status& status) {
  return std::string(kinhook::StatusCodeName(status.code)) + (status.detail.empty() ? "" : " (" + status.detail + ")");
}

// --- what the editor's work costs -----------------------------------------------------------

// One part's times, kept in windows of a second: the window now running and the one before
// it, so that a reading taken at any moment covers about the last second.
struct Clock {
  int64_t window_at = 0;     // QueryPerformanceCounter's count when the window now running began
  double sum = 0;            // milliseconds, in the window now running
  double worst = 0;
  uint64_t runs = 0;
  double sum_before = 0;     // in the window before it; nothing when that one is not the last second
  double worst_before = 0;
  uint64_t runs_before = 0;
  double last = 0;
  uint64_t total = 0;
};

constexpr size_t kCosts = static_cast<size_t>(Cost::Count);
std::mutex g_cost_mutex;   // g_costs; taken under any other lock, and never held while taking one
Clock g_costs[kCosts];
std::atomic<uint64_t> g_ticks_skipped{0};

int64_t CountsPerSecond() {
  LARGE_INTEGER frequency{};
  QueryPerformanceFrequency(&frequency);
  return frequency.QuadPart > 0 ? frequency.QuadPart : 1;
}

double Milliseconds(int64_t from, int64_t to) {
  return static_cast<double>(to - from) * 1000.0 / static_cast<double>(CountsPerSecond());
}

// Moves a part's clock on to the window `now` is in. The window that ended is kept as the one
// before when it is the second just gone; after a longer quiet, nothing is.
void Roll(Clock& part, int64_t now) {
  const int64_t second = CountsPerSecond();
  if (part.window_at == 0) part.window_at = now;
  const int64_t gone = now - part.window_at;
  if (gone < second) return;
  const bool adjoining = gone < 2 * second;
  part.sum_before = adjoining ? part.sum : 0.0;
  part.worst_before = adjoining ? part.worst : 0.0;
  part.runs_before = adjoining ? part.runs : 0;
  part.sum = 0;
  part.worst = 0;
  part.runs = 0;
  part.window_at += gone / second * second;
}

void AddTime(Cost cost, double ms) {
  const size_t i = static_cast<size_t>(cost);
  if (i >= kCosts) return;
  const int64_t now = Now();
  std::lock_guard<std::mutex> lock(g_cost_mutex);
  Clock& part = g_costs[i];
  Roll(part, now);
  part.sum += ms;
  part.worst = std::max(part.worst, ms);
  ++part.runs;
  part.last = ms;
  ++part.total;
}

// What a part's clock says now. Under g_cost_mutex.
Timing TimingOf(Clock& part, int64_t now) {
  Roll(part, now);
  Timing timing;
  const uint64_t runs = part.runs + part.runs_before;
  timing.average_ms = runs ? (part.sum + part.sum_before) / static_cast<double>(runs) : 0.0;
  timing.worst_ms = std::max(part.worst, part.worst_before);
  timing.last_ms = part.last;
  timing.runs = part.total;
  return timing;
}

// --- finding the present call ---------------------------------------------------------------

struct PresentCalls {
  uintptr_t present = 0;
  uintptr_t present1 = 0;
  uintptr_t queue_table = 0;
  bool wrapped = false;   // found behind Streamline's wrappers
};

bool InDxgi(uintptr_t address, std::string* owner) {
  kinhook::target::ModuleInfo module;
  if (!kinhook::target::QueryModuleByAddress(address, &module)) {
    *owner = "no module";
    return false;
  }
  *owner = module.name;
  return _stricmp(module.name.c_str(), "dxgi.dll") == 0;
}

// The real object behind a wrapper. In a host that uses NVIDIA Streamline (DLSS), DXGI and
// Direct3D 12 hand out Streamline's wrappers, to this plugin as much as to the host; the
// frames themselves are presented by the real swap chain underneath. Streamline gives the
// real object out through slGetNativeInterface, which is part of its public interface.
struct Behind {
  IUnknown* object = nullptr;
  bool counted = false;   // asking took a reference, which has to be given back
};

Behind BehindWrapper(IUnknown* wrapper) {
  Behind behind;
  const HMODULE streamline = GetModuleHandleW(L"sl.interposer.dll");
  if (!streamline) return behind;
  using GetNative = int (*)(void* wrapper, void** native);
  const auto get = reinterpret_cast<GetNative>(GetProcAddress(streamline, "slGetNativeInterface"));
  void* first = nullptr;
  if (!get || get(wrapper, &first) != 0 || !first) return behind;
  behind.object = static_cast<IUnknown*>(first);
  // Whether asking takes a reference is found out, not assumed: ask again and see whether
  // the count went up.
  behind.object->AddRef();
  const ULONG before = behind.object->Release();
  void* second = nullptr;
  if (get(wrapper, &second) == 0 && second == first) {
    behind.object->AddRef();
    const ULONG after = behind.object->Release();
    behind.counted = after > before;
    if (behind.counted) behind.object->Release();   // the second asking's
  }
  return behind;
}

void GiveBack(Behind* behind) {
  if (behind->object && behind->counted) behind->object->Release();
  behind->object = nullptr;
}

// Every DXGI swap chain is the same class, so the present call of one made here is the
// present call of the host's. The swap chain, its window and its queue live for the length
// of this function; the device is the host's own (Direct3D 12 keeps one per adapter).
bool FindPresentCalls(PresentCalls* calls, std::string* error) {
  const HINSTANCE instance = GetModuleHandleW(nullptr);
  WNDCLASSEXW cls{};
  cls.cbSize = sizeof(cls);
  cls.lpfnWndProc = DefWindowProcW;
  cls.hInstance = instance;
  cls.lpszClassName = L"Bf6dPictureProbe";
  RegisterClassExW(&cls);
  const HWND window = CreateWindowExW(0, cls.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr,
                                      instance, nullptr);
  IDXGIFactory2* factory = nullptr;
  ID3D12Device* device = nullptr;
  ID3D12CommandQueue* queue = nullptr;
  IDXGISwapChain1* swap = nullptr;
  bool ok = false;
  do {
    if (!window) {
      *error = "cannot make a window to find the present call with";
      break;
    }
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
      *error = "DXGI gives no factory";
      break;
    }
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
      *error = "Direct3D 12 gives no device";
      break;
    }
    D3D12_COMMAND_QUEUE_DESC queue_desc{};
    queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)))) {
      *error = "Direct3D 12 gives no command queue";
      break;
    }
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = 64;
    desc.Height = 64;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED(factory->CreateSwapChainForHwnd(queue, window, &desc, nullptr, nullptr, &swap))) {
      *error = "DXGI gives no swap chain to find the present call with";
      break;
    }
    Behind real_swap = BehindWrapper(swap);
    Behind real_queue = BehindWrapper(queue);
    void** table = *reinterpret_cast<void***>(real_swap.object ? real_swap.object : swap);
    calls->present = reinterpret_cast<uintptr_t>(table[kPresentSlot]);
    calls->present1 = reinterpret_cast<uintptr_t>(table[kPresent1Slot]);
    calls->queue_table = *reinterpret_cast<uintptr_t*>(real_queue.object ? real_queue.object : queue);
    calls->wrapped = real_swap.object != nullptr;
    GiveBack(&real_swap);
    GiveBack(&real_queue);
    std::string owner;
    if (!InDxgi(calls->present, &owner) || !InDxgi(calls->present1, &owner)) {
      // Something else stands in front of DXGI (another wrapper, an overlay that swaps
      // tables). Its code is not ours to patch.
      *error = "the present call is not in dxgi.dll but in " + owner;
      break;
    }
    ok = true;
  } while (false);
  Release(swap);
  Release(queue);
  Release(device);
  Release(factory);
  if (window) DestroyWindow(window);
  UnregisterClassW(cls.lpszClassName, instance);
  return ok;
}

// --- drawing --------------------------------------------------------------------------------

void Transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                D3D12_RESOURCE_STATES after) {
  D3D12_RESOURCE_BARRIER barrier{};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition.pResource = resource;
  barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  barrier.Transition.StateBefore = before;
  barrier.Transition.StateAfter = after;
  list->ResourceBarrier(1, &barrier);
}

// The soldiers' portraits as they were given (SetPortrait), and which of them the sheet on the
// graphics card does not have yet. Under a lock of its own, taken last.
std::mutex g_portrait_mutex;
std::vector<uint8_t> g_portrait_pixels[kPortraitCells];
bool g_portrait_waiting[kPortraitCells] = {};
std::atomic<int> g_portraits_waiting{0};

void ForgetPortraitUploads() {
  std::lock_guard<std::mutex> lock(g_portrait_mutex);
  int waiting = 0;
  for (int i = 0; i < kPortraitCells; ++i) {
    g_portrait_waiting[i] = !g_portrait_pixels[i].empty();
    waiting += g_portrait_waiting[i] ? 1 : 0;
  }
  g_portraits_waiting.store(waiting);
}

// Vehicle studio previews (SetVehiclePreview), mirrored from portraits above.
std::mutex g_vehicle_preview_mutex;
std::vector<uint8_t> g_vehicle_preview_pixels[kVehiclePreviewCells];
bool g_vehicle_preview_waiting[kVehiclePreviewCells] = {};
std::atomic<int> g_vehicle_previews_waiting{0};

void ForgetVehiclePreviewUploads() {
  std::lock_guard<std::mutex> lock(g_vehicle_preview_mutex);
  int waiting = 0;
  for (int i = 0; i < kVehiclePreviewCells; ++i) {
    g_vehicle_preview_waiting[i] = !g_vehicle_preview_pixels[i].empty();
    waiting += g_vehicle_preview_waiting[i] ? 1 : 0;
  }
  g_vehicle_previews_waiting.store(waiting);
}

// Staged BC1 scrub frame shared zero-copy from director's RamPreviewStore.
struct PendingRamPreview {
  std::shared_ptr<const std::vector<uint8_t>> pixels;
  uint32_t width = 0;
  uint32_t height = 0;
  uint64_t tag = 0;
};
std::mutex g_ram_preview_mutex;
PendingRamPreview g_ram_preview_pending;
std::atomic<ScrubCaptureCallback> g_scrub_capture_cb{nullptr};

bool WaitForFence(Renderer& r, UINT64 value, DWORD timeout_ms) {
  if (r.fence->GetCompletedValue() >= value) return true;
  if (FAILED(r.fence->SetEventOnCompletion(value, r.event))) return false;
  return WaitForSingleObject(r.event, timeout_ms) == WAIT_OBJECT_0;
}

// Lets go of everything the interface draws with. The graphics card finishes what it was
// given first.
void ReleaseRenderer() {
  Renderer& r = g_renderer;
  if (r.queue && r.fence && r.event) {
    ++r.fence_value;
    if (SUCCEEDED(r.queue->Signal(r.fence, r.fence_value))) WaitForFence(r, r.fence_value, 2000);
  }
  if (r.imgui) {
    ImGui_ImplDX12_Shutdown();
    ImGui::DestroyContext();
  }
  for (FrameSlot& slot : r.slots) {
    Release(slot.allocator);
    Release(slot.ram_preview_upload);
    Release(slot.scrub_readback);
    slot.scrub_pending = false;
  }
  Release(r.scrub_rt);
  r.scrub_w = r.scrub_h = 0;
  r.scrub_format = DXGI_FORMAT_UNKNOWN;
  r.scrub_readback_bytes = 0;
  r.scrub_active_slot = nullptr;
  Release(r.ram_preview);
  r.ram_preview_rows = 0;
  r.ram_preview_row_bytes = 0;
  r.ram_preview_width = r.ram_preview_height = 0;
  r.ram_preview_tag = 0;
  Release(r.path_sheet);
  Release(r.picture);
  r.picture_ready = false;
  Release(r.portraits);
  Release(r.portrait_upload);
  ForgetPortraitUploads();   // a renderer made later starts with an empty sheet
  Release(r.vehicle_previews);
  Release(r.vehicle_preview_upload);
  ForgetVehiclePreviewUploads();
  Release(r.list);
  Release(r.fence);
  if (r.event) CloseHandle(r.event);
  Release(r.texture_heap);
  Release(r.target_heap);
  Release(r.queue);
  Release(r.device);
  r = Renderer{};
  g_bound.store(0);
  g_queue.store(0);
}

// The command queue a swap chain presents with. A frame has to be drawn on exactly that
// queue, and DXGI does not hand it out: it keeps a pointer to it inside the swap chain. Every
// command queue carries the same function table (read off one made here, in
// FindPresentCalls), so the queue is the first thing the swap chain points at that carries it.
ID3D12CommandQueue* FindQueue(IDXGISwapChain* swap) {
  ID3D12CommandQueue* queue = nullptr;
  if (SUCCEEDED(swap->GetDevice(IID_PPV_ARGS(&queue))) && queue) return queue;
  if (!g_queue_table) return nullptr;
  const uintptr_t base = reinterpret_cast<uintptr_t>(swap);
  for (size_t i = 1; i < kQueueSearchWords; ++i) {
    uintptr_t value = 0;
    if (!kinhook::memory::ReadValue(base + i * sizeof(uintptr_t), &value)) break;
    if (value < 0x10000 || value > 0x7FFFFFFFFFFFull || (value & 7) != 0) continue;
    uintptr_t table = 0;
    if (!kinhook::memory::ReadValue(value, &table) || table != g_queue_table) continue;
    if (SUCCEEDED(reinterpret_cast<IUnknown*>(value)->QueryInterface(IID_PPV_ARGS(&queue))) && queue) return queue;
  }
  return nullptr;
}

bool Bind(IDXGISwapChain* swap, const DXGI_SWAP_CHAIN_DESC& desc, std::string* problem) {
  Renderer& r = g_renderer;
  if (desc.BufferCount == 0 || desc.BufferCount > kMaxBuffers) {
    *problem = "the swap chain has " + std::to_string(desc.BufferCount) + " buffers";
    return false;
  }
  r.queue = FindQueue(swap);
  if (!r.queue) {
    *problem = "the swap chain's Direct3D 12 command queue was not found";
    return false;
  }
  if (r.queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT || FAILED(r.queue->GetDevice(IID_PPV_ARGS(&r.device)))) {
    *problem = "the swap chain's command queue cannot be drawn with";
    return false;
  }

  D3D12_DESCRIPTOR_HEAP_DESC targets{};
  targets.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
  targets.NumDescriptors = kMaxBuffers + 2;   // backbuffers + PathSheet + passive scrub RT
  D3D12_DESCRIPTOR_HEAP_DESC textures{};
  textures.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
  textures.NumDescriptors = kTextures;
  textures.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
  if (FAILED(r.device->CreateDescriptorHeap(&targets, IID_PPV_ARGS(&r.target_heap))) ||
      FAILED(r.device->CreateDescriptorHeap(&textures, IID_PPV_ARGS(&r.texture_heap)))) {
    *problem = "Direct3D 12 gives no descriptor heap";
    return false;
  }
  r.target_size = r.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
  for (UINT i = 0; i < desc.BufferCount; ++i) {
    if (FAILED(r.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&r.slots[i].allocator)))) {
      *problem = "Direct3D 12 gives no command allocator";
      return false;
    }
  }
  if (FAILED(r.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, r.slots[0].allocator, nullptr,
                                         IID_PPV_ARGS(&r.list))) ||
      FAILED(r.list->Close())) {
    *problem = "Direct3D 12 gives no command list";
    return false;
  }
  if (FAILED(r.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&r.fence)))) {
    *problem = "Direct3D 12 gives no fence";
    return false;
  }
  r.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (!r.event) {
    *problem = "Windows gives no event";
    return false;
  }

  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  r.imgui = true;
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;   // nothing is written into the host's folder
  io.LogFilename = nullptr;
  // The editor's pointer shapes are the system cursor's (plugin/native_cursor.h): Dear ImGui says
  // which one it wants, and, as with any backend that shows them, windows resize by their edges.
  io.BackendFlags |= ImGuiBackendFlags_HasMouseCursors;
  io.BackendPlatformName = "bf6director";
  r.texture_size = r.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  {
    D3D12_SHADER_RESOURCE_VIEW_DESC null_srv{};
    null_srv.Format = DXGI_FORMAT_BC1_UNORM;
    null_srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    null_srv.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(
        D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_0, D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_1,
        D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_2, D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);
    null_srv.Texture2D.MipLevels = 1;
    D3D12_CPU_DESCRIPTOR_HANDLE slot_cpu = r.texture_heap->GetCPUDescriptorHandleForHeapStart();
    slot_cpu.ptr += static_cast<SIZE_T>(kRamPreviewSlot) * r.texture_size;
    r.device->CreateShaderResourceView(nullptr, &null_srv, slot_cpu);
  }
  r.sized_dpi = WindowDpi(desc.OutputWindow);
  r.scale = WantedScale(desc.BufferDesc.Width, desc.BufferDesc.Height, r.sized_dpi);
  g_dpi.store(r.sized_dpi);
  g_ui_scale.store(r.scale);
  r.fonts = ui::LoadFonts(io, r.scale);
  ui::ApplyStyle(r.scale);
  if (!ImGui_ImplDX12_Init(r.device, static_cast<int>(desc.BufferCount), desc.BufferDesc.Format, r.texture_heap,
                           r.texture_heap->GetCPUDescriptorHandleForHeapStart(),
                           r.texture_heap->GetGPUDescriptorHandleForHeapStart())) {
    *problem = "Dear ImGui cannot start on Direct3D 12";
    return false;
  }

  r.swap_chain = reinterpret_cast<uintptr_t>(swap);
  r.buffers = desc.BufferCount;
  r.format = desc.BufferDesc.Format;
  r.window = desc.OutputWindow;
  QueryPerformanceCounter(&r.last_time);
  g_bound.store(r.swap_chain);
  g_queue.store(reinterpret_cast<uintptr_t>(r.queue));
  g_buffers.store(r.buffers);
  g_format.store(static_cast<uint32_t>(r.format));
  log::Line("interface: drawing on swap chain 0x%llX with queue 0x%llX (%ux%u, %u buffers, format %u), presented by "
            "thread %lu",
            static_cast<unsigned long long>(r.swap_chain),
            static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(r.queue)), desc.BufferDesc.Width,
            desc.BufferDesc.Height, desc.BufferCount, static_cast<unsigned>(desc.BufferDesc.Format),
            GetCurrentThreadId());
  return true;
}

// Waits until the graphics card has done everything given to it on the queue so far.
bool Drain(Renderer& r) {
  ++r.fence_value;
  if (FAILED(r.queue->Signal(r.fence, r.fence_value))) return false;
  return WaitForFence(r, r.fence_value, 2000);
}

// The interface's scale follows the window's DPI (a window taken to a screen of another scale),
// the person's editor size, and the picture's size where the window is too small to hold the
// editor at its own. A new scale makes the fonts and the renderer's device objects again (its
// shaders, pipeline and font texture), which takes a while, so it waits until the size and the
// DPI have held still for kScaleRestMs and no side or title bar of the window is being dragged: a
// drag across sizes or screens makes them once, where it ends, rather than at every step of the
// scale it passes. True when they were made.
bool FollowScale(Renderer& r) {
  const ULONGLONG now = GetTickCount64();
  const UINT dpi = WindowDpi(r.window);
  if (r.width != r.sized_width || r.height != r.sized_height || dpi != r.sized_dpi) {
    r.sized_width = r.width;
    r.sized_height = r.height;
    r.sized_dpi = dpi;
    r.sized_at = now;
    g_dpi.store(dpi);
  }
  const float wanted = WantedScale(r.width, r.height, dpi);
  if (wanted == r.scale || now - r.sized_at < kScaleRestMs) return false;
  const game_window::State window = game_window::Get();
  if (window.dragging || window.resizing) return false;
  Drain(r);
  ImGui_ImplDX12_InvalidateDeviceObjects();   // the font texture among them
  ImGuiIO& io = ImGui::GetIO();
  io.Fonts->Clear();
  r.scale = wanted;
  g_ui_scale.store(r.scale);
  r.fonts = ui::LoadFonts(io, r.scale);
  ui::ApplyStyle(r.scale);
  // Made here rather than by the next ImGui_ImplDX12_NewFrame, so that the time they take is
  // all in the scale's timer. Should it fail, ImGui_ImplDX12_NewFrame tries again.
  ImGui_ImplDX12_CreateDeviceObjects();
  return true;
}

// A texture to copy the game's frame into, the same size and format as its buffers, with a
// view for the editor to show it through. The view takes red, green and blue and leaves the
// buffer's alpha out: what the game leaves there is not meant to be seen.
bool EnsurePicture(Renderer& r, ID3D12Resource* buffer) {
  const D3D12_RESOURCE_DESC desc = buffer->GetDesc();
  if (r.picture && r.picture_width == desc.Width && r.picture_height == desc.Height && r.picture_format == desc.Format) {
    return true;
  }
  if (r.picture) {
    Drain(r);
    Release(r.picture);
    r.picture_ready = false;
  }
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC texture{};
  texture.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  texture.Width = desc.Width;
  texture.Height = desc.Height;
  texture.DepthOrArraySize = 1;
  texture.MipLevels = 1;
  texture.Format = desc.Format;
  texture.SampleDesc.Count = 1;
  texture.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
  if (FAILED(r.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &texture, D3D12_RESOURCE_STATE_COPY_DEST,
                                               nullptr, IID_PPV_ARGS(&r.picture)))) {
    return false;
  }
  D3D12_SHADER_RESOURCE_VIEW_DESC view{};
  view.Format = desc.Format;
  view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
  view.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(
      D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_0, D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_1,
      D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_2, D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);
  view.Texture2D.MipLevels = 1;
  D3D12_CPU_DESCRIPTOR_HANDLE slot = r.texture_heap->GetCPUDescriptorHandleForHeapStart();
  slot.ptr += static_cast<SIZE_T>(kPictureSlot) * r.texture_size;
  r.device->CreateShaderResourceView(r.picture, &view, slot);
  r.picture_width = static_cast<UINT>(desc.Width);
  r.picture_height = desc.Height;
  r.picture_format = desc.Format;
  return true;
}

// Render the clean picture into a single tile using the existing ImGui
// image pipeline. No CPU readback, second Present, or scene camera change.
ImTextureID PathSheet(Renderer& r) {
  if (!r.path_sheet) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    auto desc = r.picture->GetDesc();
    desc.Width = PathPreview::width * PathPreview::columns;
    desc.Height = PathPreview::height * PathPreview::rows;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    if (FAILED(r.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&r.path_sheet)))) return nullptr;
    auto target = r.target_heap->GetCPUDescriptorHandleForHeapStart();
    target.ptr += static_cast<SIZE_T>(kMaxBuffers) * r.target_size;
    r.device->CreateRenderTargetView(r.path_sheet, nullptr, target);
    auto slot = r.texture_heap->GetCPUDescriptorHandleForHeapStart();
    slot.ptr += static_cast<SIZE_T>(kPathSlot) * r.texture_size;
    r.device->CreateShaderResourceView(r.path_sheet, nullptr, slot);
  }
  auto handle = r.texture_heap->GetGPUDescriptorHandleForHeapStart();
  handle.ptr += static_cast<UINT64>(kPathSlot) * r.texture_size;
  return reinterpret_cast<ImTextureID>(handle.ptr);
}

void BeginTile(const ImDrawList*, const ImDrawCmd* cmd) {
  Renderer& r = *static_cast<Renderer*>(cmd->UserCallbackData);
  Transition(r.list, r.path_sheet, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
  auto target = r.target_heap->GetCPUDescriptorHandleForHeapStart();
  target.ptr += static_cast<SIZE_T>(kMaxBuffers) * r.target_size;
  r.list->OMSetRenderTargets(1, &target, FALSE, nullptr);
  const int slot = r.path_frames.pending;
  D3D12_VIEWPORT tile{static_cast<float>((slot % PathPreview::columns) * PathPreview::width),
                      static_cast<float>((slot / PathPreview::columns) * PathPreview::height),
                      PathPreview::width, PathPreview::height, 0.0f, 1.0f};
  r.list->RSSetViewports(1, &tile);
}

void EndTile(const ImDrawList*, const ImDrawCmd* cmd) {
  Renderer& r = *static_cast<Renderer*>(cmd->UserCallbackData);
  Transition(r.list, r.path_sheet, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
  r.list->OMSetRenderTargets(1, &r.back_target, FALSE, nullptr);
}

bool IsSupportedScrubFormat(DXGI_FORMAT fmt) {
  switch (fmt) {
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
      return true;
    default:
      return false;
  }
}

bool EnsureScrubCapture(Renderer& r, UINT width, UINT height, DXGI_FORMAT fmt) {
  if (width == 0 || height == 0 || (width & 3u) != 0 || (height & 3u) != 0) return false;
  if (fmt != r.format || !IsSupportedScrubFormat(fmt)) return false;
  if (r.scrub_rt && r.scrub_w == width && r.scrub_h == height && r.scrub_format == fmt) return true;
  if (r.scrub_rt) {
    Drain(r);
    Release(r.scrub_rt);
    for (FrameSlot& slot : r.slots) {
      Release(slot.scrub_readback);
      slot.scrub_pending = false;
    }
    r.scrub_w = r.scrub_h = 0;
    r.scrub_format = DXGI_FORMAT_UNKNOWN;
    r.scrub_readback_bytes = 0;
  }
  D3D12_HEAP_PROPERTIES def_heap{};
  def_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC rt{};
  rt.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  rt.Width = width;
  rt.Height = height;
  rt.DepthOrArraySize = 1;
  rt.MipLevels = 1;
  rt.Format = fmt;
  rt.SampleDesc.Count = 1;
  rt.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
  rt.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
  if (FAILED(r.device->CreateCommittedResource(&def_heap, D3D12_HEAP_FLAG_NONE, &rt,
                                               D3D12_RESOURCE_STATE_COPY_SOURCE, nullptr,
                                               IID_PPV_ARGS(&r.scrub_rt)))) {
    return false;
  }
  D3D12_CPU_DESCRIPTOR_HANDLE rtv = r.target_heap->GetCPUDescriptorHandleForHeapStart();
  rtv.ptr += static_cast<SIZE_T>(kMaxBuffers + 1) * r.target_size;
  r.device->CreateRenderTargetView(r.scrub_rt, nullptr, rtv);

  UINT64 total_bytes = 0;
  r.device->GetCopyableFootprints(&rt, 0, 1, 0, &r.scrub_footprint, nullptr, nullptr, &total_bytes);
  D3D12_HEAP_PROPERTIES rb_heap{};
  rb_heap.Type = D3D12_HEAP_TYPE_READBACK;
  D3D12_RESOURCE_DESC buf{};
  buf.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  buf.Width = total_bytes;
  buf.Height = 1;
  buf.DepthOrArraySize = 1;
  buf.MipLevels = 1;
  buf.Format = DXGI_FORMAT_UNKNOWN;
  buf.SampleDesc.Count = 1;
  buf.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  for (UINT i = 0; i < r.buffers && i < kMaxBuffers; ++i) {
    if (FAILED(r.device->CreateCommittedResource(&rb_heap, D3D12_HEAP_FLAG_NONE, &buf,
                                                 D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                 IID_PPV_ARGS(&r.slots[i].scrub_readback)))) {
      Release(r.scrub_rt);
      for (FrameSlot& slot : r.slots) {
        Release(slot.scrub_readback);
        slot.scrub_pending = false;
      }
      return false;
    }
  }
  r.scrub_w = width;
  r.scrub_h = height;
  r.scrub_format = fmt;
  r.scrub_readback_bytes = total_bytes;
  return true;
}

void BeginScrubRt(const ImDrawList*, const ImDrawCmd* cmd) {
  Renderer& r = *static_cast<Renderer*>(cmd->UserCallbackData);
  Transition(r.list, r.scrub_rt, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
  D3D12_CPU_DESCRIPTOR_HANDLE target = r.target_heap->GetCPUDescriptorHandleForHeapStart();
  target.ptr += static_cast<SIZE_T>(kMaxBuffers + 1) * r.target_size;
  r.list->OMSetRenderTargets(1, &target, FALSE, nullptr);
  D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(r.scrub_w), static_cast<float>(r.scrub_h), 0.0f, 1.0f};
  r.list->RSSetViewports(1, &vp);
}

void EndScrubRt(const ImDrawList*, const ImDrawCmd* cmd) {
  Renderer& r = *static_cast<Renderer*>(cmd->UserCallbackData);
  Transition(r.list, r.scrub_rt, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
  if (r.scrub_active_slot && r.scrub_active_slot->scrub_readback) {
    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource = r.scrub_active_slot->scrub_readback;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint = r.scrub_footprint;
    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = r.scrub_rt;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;
    r.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
  }
  r.list->OMSetRenderTargets(1, &r.back_target, FALSE, nullptr);
}

void HarvestScrubCapture(Renderer& r, FrameSlot& slot) {
  if (!slot.scrub_pending) return;
  slot.scrub_pending = false;
  const ScrubCaptureCallback cb = g_scrub_capture_cb.load(std::memory_order_acquire);
  if (!cb || !slot.scrub_readback || r.scrub_w == 0 || r.scrub_h == 0 || r.scrub_readback_bytes == 0) return;
  if (slot.scrub_meta.width != r.scrub_w || slot.scrub_meta.height != r.scrub_h ||
      slot.scrub_meta.dxgi_format != static_cast<uint32_t>(r.scrub_format)) {
    return;
  }
  const D3D12_RANGE read_range{0, static_cast<SIZE_T>(r.scrub_readback_bytes)};
  void* mapped = nullptr;
  if (FAILED(slot.scrub_readback->Map(0, &read_range, &mapped)) || !mapped) return;
  const size_t row_bytes = static_cast<size_t>(r.scrub_w) * 4u;
  const size_t src_pitch = r.scrub_footprint.Footprint.RowPitch;
  std::vector<uint8_t> raw(row_bytes * r.scrub_h);
  const uint8_t* src = static_cast<const uint8_t*>(mapped) + r.scrub_footprint.Offset;
  for (UINT y = 0; y < r.scrub_h; ++y) {
    std::memcpy(raw.data() + static_cast<size_t>(y) * row_bytes, src + static_cast<size_t>(y) * src_pitch, row_bytes);
  }
  const D3D12_RANGE written{0, 0};
  slot.scrub_readback->Unmap(0, &written);
  cb(slot.scrub_meta, std::move(raw), row_bytes);
}

ImTextureID PictureId(const Renderer& r) {
  D3D12_GPU_DESCRIPTOR_HANDLE handle = r.texture_heap->GetGPUDescriptorHandleForHeapStart();
  handle.ptr += static_cast<UINT64>(kPictureSlot) * r.texture_size;
  return reinterpret_cast<ImTextureID>(handle.ptr);
}

// The sheet of the soldiers' portraits, with a view for the editor to draw its cards through, and
// the buffer a cell's pixels go to the graphics card in. Made when the first portrait is there.
bool EnsurePortraits(Renderer& r) {
  if (r.portraits) return true;
  if (r.portraits_failed) return false;
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC sheet{};
  sheet.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  sheet.Width = kPortraitSheetWidth;
  sheet.Height = kPortraitSheetHeight;
  sheet.DepthOrArraySize = 1;
  sheet.MipLevels = 1;
  sheet.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  sheet.SampleDesc.Count = 1;
  sheet.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
  D3D12_RESOURCE_DESC cell = sheet;
  cell.Width = kPortraitWidth;
  cell.Height = kPortraitHeight;
  UINT64 bytes = 0;
  r.device->GetCopyableFootprints(&cell, 0, 1, 0, &r.portrait_footprint, nullptr, nullptr, &bytes);
  D3D12_HEAP_PROPERTIES upload{};
  upload.Type = D3D12_HEAP_TYPE_UPLOAD;
  D3D12_RESOURCE_DESC buffer{};
  buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  buffer.Width = bytes;
  buffer.Height = 1;
  buffer.DepthOrArraySize = 1;
  buffer.MipLevels = 1;
  buffer.Format = DXGI_FORMAT_UNKNOWN;
  buffer.SampleDesc.Count = 1;
  buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  if (bytes == 0 ||
      FAILED(r.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &sheet,
                                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
                                               IID_PPV_ARGS(&r.portraits))) ||
      FAILED(r.device->CreateCommittedResource(&upload, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_GENERIC_READ,
                                               nullptr, IID_PPV_ARGS(&r.portrait_upload)))) {
    Release(r.portraits);
    Release(r.portrait_upload);
    r.portraits_failed = true;   // not tried again on every frame
    return false;
  }
  D3D12_SHADER_RESOURCE_VIEW_DESC view{};
  view.Format = sheet.Format;
  view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
  view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
  view.Texture2D.MipLevels = 1;
  D3D12_CPU_DESCRIPTOR_HANDLE slot = r.texture_heap->GetCPUDescriptorHandleForHeapStart();
  slot.ptr += static_cast<SIZE_T>(kPortraitSlot) * r.texture_size;
  r.device->CreateShaderResourceView(r.portraits, &view, slot);
  return true;
}

ImTextureID PortraitsId(const Renderer& r) {
  D3D12_GPU_DESCRIPTOR_HANDLE handle = r.texture_heap->GetGPUDescriptorHandleForHeapStart();
  handle.ptr += static_cast<UINT64>(kPortraitSlot) * r.texture_size;
  return reinterpret_cast<ImTextureID>(handle.ptr);
}

// One portrait that the sheet does not have yet goes into it with this frame's commands. True when
// commands were added: the frame's work must then be done before the buffer is used again.
bool UploadPortrait(Renderer& r) {
  if (g_portraits_waiting.load(std::memory_order_acquire) <= 0 || !EnsurePortraits(r)) return false;
  void* mapped = nullptr;
  const D3D12_RANGE none{0, 0};
  if (FAILED(r.portrait_upload->Map(0, &none, &mapped)) || !mapped) return false;
  int cell = -1;
  {
    std::lock_guard<std::mutex> lock(g_portrait_mutex);
    for (int i = 0; i < kPortraitCells && cell < 0; ++i) {
      if (g_portrait_waiting[i]) cell = i;
    }
    if (cell >= 0) {
      const size_t row = static_cast<size_t>(kPortraitWidth) * 4;
      const uint8_t* from = g_portrait_pixels[cell].data();
      uint8_t* to = static_cast<uint8_t*>(mapped) + r.portrait_footprint.Offset;
      for (int y = 0; y < kPortraitHeight; ++y) {
        std::memcpy(to + static_cast<size_t>(y) * r.portrait_footprint.Footprint.RowPitch, from + static_cast<size_t>(y) * row, row);
      }
      g_portrait_waiting[cell] = false;
      g_portraits_waiting.fetch_sub(1);
    }
  }
  r.portrait_upload->Unmap(0, nullptr);
  int x = 0, y = 0;
  if (cell < 0 || !PortraitCellOrigin(cell, &x, &y)) return false;
  Transition(r.list, r.portraits, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
  D3D12_TEXTURE_COPY_LOCATION to{};
  to.pResource = r.portraits;
  to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  to.SubresourceIndex = 0;
  D3D12_TEXTURE_COPY_LOCATION from{};
  from.pResource = r.portrait_upload;
  from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
  from.PlacedFootprint = r.portrait_footprint;
  r.list->CopyTextureRegion(&to, static_cast<UINT>(x), static_cast<UINT>(y), 0, &from, nullptr);
  Transition(r.list, r.portraits, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
  return true;
}

bool EnsureVehiclePreviews(Renderer& r) {
  if (r.vehicle_previews) return true;
  if (r.vehicle_previews_failed) return false;
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC sheet{};
  sheet.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  sheet.Width = kVehiclePreviewSheetWidth;
  sheet.Height = kVehiclePreviewSheetHeight;
  sheet.DepthOrArraySize = 1;
  sheet.MipLevels = 1;
  sheet.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  sheet.SampleDesc.Count = 1;
  sheet.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
  D3D12_RESOURCE_DESC cell = sheet;
  cell.Width = kVehiclePreviewWidth;
  cell.Height = kVehiclePreviewHeight;
  UINT64 bytes = 0;
  r.device->GetCopyableFootprints(&cell, 0, 1, 0, &r.vehicle_preview_footprint, nullptr, nullptr, &bytes);
  D3D12_HEAP_PROPERTIES upload{};
  upload.Type = D3D12_HEAP_TYPE_UPLOAD;
  D3D12_RESOURCE_DESC buffer{};
  buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  buffer.Width = bytes;
  buffer.Height = 1;
  buffer.DepthOrArraySize = 1;
  buffer.MipLevels = 1;
  buffer.Format = DXGI_FORMAT_UNKNOWN;
  buffer.SampleDesc.Count = 1;
  buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  if (bytes == 0 ||
      FAILED(r.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &sheet,
                                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
                                               IID_PPV_ARGS(&r.vehicle_previews))) ||
      FAILED(r.device->CreateCommittedResource(&upload, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_GENERIC_READ,
                                               nullptr, IID_PPV_ARGS(&r.vehicle_preview_upload)))) {
    Release(r.vehicle_previews);
    Release(r.vehicle_preview_upload);
    r.vehicle_previews_failed = true;
    return false;
  }
  D3D12_SHADER_RESOURCE_VIEW_DESC view{};
  view.Format = sheet.Format;
  view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
  view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
  view.Texture2D.MipLevels = 1;
  D3D12_CPU_DESCRIPTOR_HANDLE slot = r.texture_heap->GetCPUDescriptorHandleForHeapStart();
  slot.ptr += static_cast<SIZE_T>(kVehiclePreviewSlot) * r.texture_size;
  r.device->CreateShaderResourceView(r.vehicle_previews, &view, slot);
  return true;
}

ImTextureID VehiclePreviewsId(const Renderer& r) {
  D3D12_GPU_DESCRIPTOR_HANDLE handle = r.texture_heap->GetGPUDescriptorHandleForHeapStart();
  handle.ptr += static_cast<UINT64>(kVehiclePreviewSlot) * r.texture_size;
  return reinterpret_cast<ImTextureID>(handle.ptr);
}

ImTextureID RamPreviewId(const Renderer& r) {
  D3D12_GPU_DESCRIPTOR_HANDLE handle = r.texture_heap->GetGPUDescriptorHandleForHeapStart();
  handle.ptr += static_cast<UINT64>(kRamPreviewSlot) * r.texture_size;
  return reinterpret_cast<ImTextureID>(handle.ptr);
}

bool EnsureRamPreview(Renderer& r, UINT width, UINT height) {
  if (width == 0 || height == 0 || (width & 3u) != 0 || (height & 3u) != 0) return false;
  if (r.ram_preview && r.ram_preview_width == width && r.ram_preview_height == height) return true;
  if (r.ram_preview) {
    if (r.queue && r.fence && r.event) {
      ++r.fence_value;
      if (SUCCEEDED(r.queue->Signal(r.fence, r.fence_value))) WaitForFence(r, r.fence_value, 2000);
    }
    Release(r.ram_preview);
    for (FrameSlot& slot : r.slots) Release(slot.ram_preview_upload);
    r.ram_preview_rows = 0;
    r.ram_preview_row_bytes = 0;
    r.ram_preview_width = r.ram_preview_height = 0;
    r.ram_preview_tag = 0;
  }
  D3D12_HEAP_PROPERTIES def_heap{};
  def_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC tex{};
  tex.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  tex.Width = width;
  tex.Height = height;
  tex.DepthOrArraySize = 1;
  tex.MipLevels = 1;
  tex.Format = DXGI_FORMAT_BC1_UNORM;
  tex.SampleDesc.Count = 1;
  tex.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
  if (FAILED(r.device->CreateCommittedResource(&def_heap, D3D12_HEAP_FLAG_NONE, &tex,
                                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
                                               IID_PPV_ARGS(&r.ram_preview)))) {
    return false;
  }
  UINT num_rows = 0;
  UINT64 row_bytes = 0;
  UINT64 upload_bytes = 0;
  r.device->GetCopyableFootprints(&tex, 0, 1, 0, &r.ram_preview_footprint, &num_rows, &row_bytes, &upload_bytes);
  D3D12_HEAP_PROPERTIES up_heap{};
  up_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
  D3D12_RESOURCE_DESC buf{};
  buf.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  buf.Width = upload_bytes;
  buf.Height = 1;
  buf.DepthOrArraySize = 1;
  buf.MipLevels = 1;
  buf.Format = DXGI_FORMAT_UNKNOWN;
  buf.SampleDesc.Count = 1;
  buf.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  for (UINT i = 0; i < r.buffers && i < kMaxBuffers; ++i) {
    if (FAILED(r.device->CreateCommittedResource(&up_heap, D3D12_HEAP_FLAG_NONE, &buf,
                                                 D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                 IID_PPV_ARGS(&r.slots[i].ram_preview_upload)))) {
      Release(r.ram_preview);
      for (FrameSlot& slot : r.slots) Release(slot.ram_preview_upload);
      return false;
    }
  }
  D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
  srv.Format = DXGI_FORMAT_BC1_UNORM;
  srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
  srv.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(
      D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_0, D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_1,
      D3D12_SHADER_COMPONENT_MAPPING_FROM_MEMORY_COMPONENT_2, D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1);
  srv.Texture2D.MipLevels = 1;
  D3D12_CPU_DESCRIPTOR_HANDLE slot_cpu = r.texture_heap->GetCPUDescriptorHandleForHeapStart();
  slot_cpu.ptr += static_cast<SIZE_T>(kRamPreviewSlot) * r.texture_size;
  r.device->CreateShaderResourceView(r.ram_preview, &srv, slot_cpu);
  r.ram_preview_rows = num_rows;
  r.ram_preview_row_bytes = row_bytes;
  r.ram_preview_width = width;
  r.ram_preview_height = height;
  r.ram_preview_tag = 0;
  return true;
}

void UploadRamPreview(Renderer& r, FrameSlot& slot) {
  PendingRamPreview pending;
  {
    std::lock_guard<std::mutex> lock(g_ram_preview_mutex);
    pending = g_ram_preview_pending;
  }
  if (!pending.pixels || pending.width == 0 || pending.height == 0 || pending.tag == 0) return;
  const size_t expected = Bc1ByteSize(pending.width, pending.height);
  if (expected == 0 || pending.pixels->size() < expected) return;
  if (!EnsureRamPreview(r, pending.width, pending.height) || !slot.ram_preview_upload) return;
  if (pending.tag == r.ram_preview_tag) return;

  void* mapped = nullptr;
  const D3D12_RANGE none{0, 0};
  if (FAILED(slot.ram_preview_upload->Map(0, &none, &mapped)) || !mapped) return;
  const size_t src_row = static_cast<size_t>(r.ram_preview_row_bytes);
  const uint8_t* from = pending.pixels->data();
  uint8_t* to = static_cast<uint8_t*>(mapped) + r.ram_preview_footprint.Offset;
  const size_t dst_pitch = r.ram_preview_footprint.Footprint.RowPitch;
  for (UINT y = 0; y < r.ram_preview_rows; ++y) {
    std::memcpy(to + static_cast<size_t>(y) * dst_pitch, from + static_cast<size_t>(y) * src_row, src_row);
  }
  slot.ram_preview_upload->Unmap(0, nullptr);

  Transition(r.list, r.ram_preview, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
  D3D12_TEXTURE_COPY_LOCATION dst_loc{};
  dst_loc.pResource = r.ram_preview;
  dst_loc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  dst_loc.SubresourceIndex = 0;
  D3D12_TEXTURE_COPY_LOCATION src_loc{};
  src_loc.pResource = slot.ram_preview_upload;
  src_loc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
  src_loc.PlacedFootprint = r.ram_preview_footprint;
  r.list->CopyTextureRegion(&dst_loc, 0, 0, 0, &src_loc, nullptr);
  Transition(r.list, r.ram_preview, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
  r.ram_preview_tag = pending.tag;
}

bool UploadVehiclePreview(Renderer& r) {
  if (g_vehicle_previews_waiting.load(std::memory_order_acquire) <= 0 || !EnsureVehiclePreviews(r)) return false;
  void* mapped = nullptr;
  const D3D12_RANGE none{0, 0};
  if (FAILED(r.vehicle_preview_upload->Map(0, &none, &mapped)) || !mapped) return false;
  int cell = -1;
  {
    std::lock_guard<std::mutex> lock(g_vehicle_preview_mutex);
    for (int i = 0; i < kVehiclePreviewCells && cell < 0; ++i) {
      if (g_vehicle_preview_waiting[i]) cell = i;
    }
    if (cell >= 0) {
      const size_t row = static_cast<size_t>(kVehiclePreviewWidth) * 4;
      const uint8_t* from = g_vehicle_preview_pixels[cell].data();
      uint8_t* to = static_cast<uint8_t*>(mapped) + r.vehicle_preview_footprint.Offset;
      for (int y = 0; y < kVehiclePreviewHeight; ++y) {
        std::memcpy(to + static_cast<size_t>(y) * r.vehicle_preview_footprint.Footprint.RowPitch,
                    from + static_cast<size_t>(y) * row, row);
      }
      g_vehicle_preview_waiting[cell] = false;
      g_vehicle_previews_waiting.fetch_sub(1);
    }
  }
  r.vehicle_preview_upload->Unmap(0, nullptr);
  int x = 0, y = 0;
  if (cell < 0 || !VehiclePreviewCellOrigin(cell, &x, &y)) return false;
  Transition(r.list, r.vehicle_previews, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
  D3D12_TEXTURE_COPY_LOCATION to{};
  to.pResource = r.vehicle_previews;
  to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  to.SubresourceIndex = 0;
  D3D12_TEXTURE_COPY_LOCATION from{};
  from.pResource = r.vehicle_preview_upload;
  from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
  from.PlacedFootprint = r.vehicle_preview_footprint;
  r.list->CopyTextureRegion(&to, static_cast<UINT>(x), static_cast<UINT>(y), 0, &from, nullptr);
  Transition(r.list, r.vehicle_previews, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
  return true;
}

bool Down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

double Seconds() {
  LARGE_INTEGER now{};
  LARGE_INTEGER frequency{};
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&frequency);
  return static_cast<double>(now.QuadPart) / static_cast<double>(frequency.QuadPart);
}

// The character a key gives with the modifiers held now, in the keyboard layout of the
// game's window.
void TypeKey(const Renderer& r, ImGuiIO& io, int vk) {
  BYTE state[256] = {};
  for (const int modifier : {VK_SHIFT, VK_LSHIFT, VK_RSHIFT, VK_CONTROL, VK_LCONTROL, VK_RCONTROL, VK_MENU, VK_LMENU, VK_RMENU}) {
    if (Down(modifier)) state[modifier] = 0x80;
  }
  if (GetKeyState(VK_CAPITAL) & 1) state[VK_CAPITAL] = 0x01;
  state[vk] = 0x80;
  const HKL layout = GetKeyboardLayout(GetWindowThreadProcessId(r.window, nullptr));
  wchar_t text[8] = {};
  // 4: leave the keyboard's state (dead keys) as it is.
  const int count = ToUnicodeEx(static_cast<UINT>(vk), MapVirtualKeyExW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC, layout), state,
                                text, 8, 4, layout);
  for (int i = 0; i < count; ++i) {
    if (text[i] >= 0x20 && text[i] != 0x7F) io.AddInputCharacterUTF16(text[i]);
  }
}

// True for a key that types a character: Space, letters, digits, the number pad, punctuation.
bool Types(int vk) {
  return vk == VK_SPACE || (vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z') || (vk >= VK_NUMPAD0 && vk <= VK_DIVIDE) ||
         (vk >= 0xBA && vk <= 0xC0) || (vk >= 0xDB && vk <= 0xDF) || vk == 0xE2;
}

// The keys read for the editor: every key Dear ImGui has a name for (ui/key_codes.h), the
// modifiers by side, and every key that types.
struct ReadKeys {
  bool read[256] = {};
  ReadKeys() {
    for (int vk = 1; vk < 256; ++vk) read[vk] = Types(vk) || ui::ImGuiKeyOfVk(vk) != ImGuiKey_None;
    read[VK_SHIFT] = false;
    read[VK_CONTROL] = false;
    read[VK_MENU] = false;
  }
};

bool Watched(int vk) {
  static const ReadKeys keys;
  return vk > 0 && vk < 256 && keys.read[vk];
}

// Whether a press is kept from the editor. A press the watcher of the director's keys acts on
// (plugin/keys.h: N, the F keys, or whatever the person chose) is, or one press would do two
// things; its character still types. In a text field the keys it reads are its own. Tab goes
// to a text field only: anywhere else Dear ImGui would move the keyboard into one, and Tab does
// nothing in the editor.
bool KeptFromEditor(int vk, bool ctrl, bool shift, bool alt, bool text_field) {
  if (vk == VK_TAB) return !text_field;
  if (vk >= VK_LSHIFT && vk <= VK_RMENU) return false;
  if (text_field && TextFieldKey(vk)) return false;
  Chord chord;
  chord.key = vk;
  chord.ctrl = ctrl;
  chord.shift = shift;
  chord.alt = alt;
  return keys::WatcherTakes(chord);
}

// One of the game's windows is in front.
bool GameInFront() {
  const HWND front = GetForegroundWindow();
  DWORD pid = 0;
  if (front) GetWindowThreadProcessId(front, &pid);
  return front && pid == GetCurrentProcessId();
}

// The window under the cursor is the game's own: nothing covers it there. WindowFromPoint sends
// nothing to a window of another thread (it hit-tests those by their rectangles), so the
// presenting thread never waits on the game's window thread here.
bool OverGameWindow(HWND game, POINT screen) {
  const HWND under = WindowFromPoint(screen);
  return game && under && GetAncestor(under, GA_ROOT) == game;
}

// Where the editor's pointer is this frame, in pixels of the picture. It is the system
// cursor: while the free camera is on, the game's hold on the cursor is let go of
// (plugin/game_input.h), so it moves as on the desktop and can leave the window. The game hides
// it over its window; plugin/native_cursor.h shows it again in the editor's shapes, and where
// that is not seen to work the pointer is drawn into the frame instead. While the right mouse
// button flies the camera the cursor is held where it is and hidden; it is there again, in the
// same place, when the button comes up. Behind another window the editor still hears the pointer
// over the game's window (core/screen_pointer.h PointerGate): its title bar and sides take the
// first click, as any window's do. Every frame drawn comes here, a take's too, and the gate hears it
// in one call (PointerGate::Hear): what is held through a take or a flight, or while the editor was
// hidden, is not the editor's after.
PointerMode PointerAt(Renderer& r, bool taking, const fly::State& flight, uint32_t buttons, ImVec2* at,
                      PointerGate::Heard* heard) {
  PointerGate::Moment now;
  now.showing = g_showings.load(std::memory_order_acquire);
  now.taking = taking;
  now.steering = !taking && flight.flying && fly::Steering();
  POINT screen{};
  now.cursor = !taking && !now.steering && r.window && GetCursorPos(&screen);
  now.in_front = now.cursor && GameInFront();
  now.over_host = now.cursor && !now.in_front && OverGameWindow(r.window, screen);
  now.down = buttons;
  *heard = r.gate.Hear(now);
  if (now.steering) return PointerMode::Flying;
  if (!heard->pointer) return PointerMode::Away;
  POINT point = screen;
  RECT client{};
  PicturePoint picture;
  if (!ScreenToClient(r.window, &point) || !GetClientRect(r.window, &client) ||
      !ClientToPicture(point.x, point.y, client.right, client.bottom, r.width, r.height, &picture)) {
    return PointerMode::Away;
  }
  *at = ImVec2(picture.x, picture.y);
  return PointerMode::Cursor;
}

// A mouse button (0 left, 1 right, 2 middle). While the flight holds the raw input it is read
// from there; the system's key state may not see buttons the game's window gets no messages
// for. With legacy messages on (fly::Legacy) it sees them all, and a button counts as down only
// while it agrees: a release that went past the flight's raw input then lets go all the same.
bool ButtonDown(bool raw, int button) {
  static constexpr int kButtonKeys[3] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON};
  if (!raw) return Down(kButtonKeys[button]);
  return fly::ButtonDown(button) && (!fly::Legacy() || Down(kButtonKeys[button]));
}

// The key that ends a take, for the recording timer: Record's first key, or the free camera's
// when Record has none (either ends it). On the presenting thread only; read again only when
// the settings change.
const std::string& StopKey() {
  static uint64_t revision = 0;
  static std::string text;
  const uint64_t now = keys::Revision();
  if (now != revision || text.empty()) {
    revision = now;
    const Settings settings = keys::Get();
    Chord chord = settings.keys.Get("record");
    if (chord.key == 0) chord = settings.keys.Get("free-camera");
    text = chord.key != 0 ? ChordText(chord) : std::string();
  }
  return text;
}

// The keys all let go of, for the editor: another window has the keyboard, or nobody is heard.
void LetGoOfKeys(Renderer& r, ImGuiIO& io) {
  for (int vk = 1; vk < 256; ++vk) {
    const ImGuiKey key = ui::ImGuiKeyOfVk(vk);
    if (r.down[vk] && key != ImGuiKey_None) io.AddKeyEvent(key, false);
  }
  io.AddKeyEvent(ImGuiKey_ModCtrl, false);
  io.AddKeyEvent(ImGuiKey_ModShift, false);
  io.AddKeyEvent(ImGuiKey_ModAlt, false);
  std::fill(std::begin(r.down), std::end(r.down), false);
}

// The mouse, the buttons and the keys all let go of, for the editor: the pointer is away.
void LetGo(Renderer& r, ImGuiIO& io) {
  io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
  for (int b = 0; b < 5; ++b) io.AddMouseButtonEvent(b, false);
  LetGoOfKeys(r, io);
  fly::TakeWheel();
}

// The buttons as the system has them, a bit each: left, right, middle, then the side buttons, which
// are for the editor's actions a person gave them in Settings > Keys.
uint32_t ButtonsDown(const fly::State& flight) {
  const bool raw = flight.flying && flight.input;
  uint32_t buttons = 0;
  for (int b = 0; b < 3; ++b) buttons |= ButtonDown(raw, b) ? 1u << b : 0u;
  buttons |= Down(VK_XBUTTON1) ? 1u << 3 : 0u;
  buttons |= Down(VK_XBUTTON2) ? 1u << 4 : 0u;
  return buttons;
}

// The mouse and the keyboard, read where the frame is drawn: no window procedure of the
// host is touched, and Dear ImGui hears about them on the one thread it lives on. Every frame,
// a take's included: the pointer gate is told what is held in each (PointerAt).
void ReadInput(Renderer& r, ImGuiIO& io, bool taking) {
  const fly::State flight = fly::Get();
  ImVec2 at;
  PointerGate::Heard heard;
  const PointerMode mode = PointerAt(r, taking, flight, ButtonsDown(flight), &at, &heard);
  if (taking) {
    // Only the take's timer is drawn. A button held meanwhile (firing in first person) is not the
    // editor's when the take ends, until it is let go.
    LetGo(r, io);
    return;
  }
  g_pointer_mode.store(static_cast<int>(mode));
  if (mode == PointerMode::Cursor) {
    g_pointer_x.store(at.x);
    g_pointer_y.store(at.y);
  }
  if (mode == PointerMode::Away || mode == PointerMode::Flying) {
    // Away from the game, or flying the camera: everything is let go of.
    LetGo(r, io);
    return;
  }
  io.AddMousePosEvent(at.x, at.y);
  for (int b = 0; b < 5; ++b) io.AddMouseButtonEvent(b, (heard.buttons & (1u << b)) != 0);
  const float wheel = fly::TakeWheel();
  if (wheel != 0) io.AddMouseWheelEvent(0, wheel);
  if (!heard.keys) {
    // Behind another window: the pointer is the editor's, the keyboard that window's.
    LetGoOfKeys(r, io);
    return;
  }

  // One reading of the keyboard, so every key's edge is seen against the same moment.
  bool now[256] = {};
  for (int vk = 0; vk < 256; ++vk) {
    if (Watched(vk)) now[vk] = Down(vk);
  }
  const bool ctrl = now[VK_LCONTROL] || now[VK_RCONTROL];
  const bool shift = now[VK_LSHIFT] || now[VK_RSHIFT];
  const bool alt = now[VK_LMENU] || now[VK_RMENU];
  io.AddKeyEvent(ImGuiKey_ModCtrl, ctrl);
  io.AddKeyEvent(ImGuiKey_ModShift, shift);
  io.AddKeyEvent(ImGuiKey_ModAlt, alt);
  // Every key the editor has a name for, a press kept from it aside. A release always goes:
  // Dear ImGui passes over the release of a key it never saw go down.
  const bool text_field = io.WantTextInput;
  for (int vk = 1; vk < 256; ++vk) {
    if (now[vk] == r.down[vk]) continue;
    const ImGuiKey key = ui::ImGuiKeyOfVk(vk);
    if (key == ImGuiKey_None) continue;
    if (now[vk] && KeptFromEditor(vk, ctrl, shift, alt, text_field)) continue;
    io.AddKeyEvent(key, now[vk]);
  }
  // Characters, with a repeat of their own for a key held down. None while Ctrl is held
  // without Alt: those are shortcuts.
  const double seconds = Seconds();
  const bool typing = !ctrl || alt;
  for (int vk = 0; vk < 256; ++vk) {
    if (!now[vk] || !Types(vk)) continue;
    if (!r.down[vk]) {
      if (typing) TypeKey(r, io, vk);
      r.repeat_at[vk] = seconds + 0.45;
    } else if (seconds >= r.repeat_at[vk]) {
      if (typing) TypeKey(r, io, vk);
      r.repeat_at[vk] = seconds + 0.035;
    }
  }
  std::copy(std::begin(now), std::end(now), std::begin(r.down));
}

// One pixel of a copy of the frame as red, green and blue, 0 to 1. False for a format that
// is not read.
bool Pixel(const uint8_t* row, UINT x, DXGI_FORMAT format, double c[3]) {
  switch (format) {
    case DXGI_FORMAT_R10G10B10A2_UNORM: {
      uint32_t v = 0;
      std::memcpy(&v, row + static_cast<size_t>(x) * 4, 4);
      c[0] = (v & 1023) / 1023.0;
      c[1] = ((v >> 10) & 1023) / 1023.0;
      c[2] = ((v >> 20) & 1023) / 1023.0;
      return true;
    }
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
      for (int i = 0; i < 3; ++i) c[i] = row[static_cast<size_t>(x) * 4 + i] / 255.0;
      return true;
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
      for (int i = 0; i < 3; ++i) c[i] = row[static_cast<size_t>(x) * 4 + 2 - i] / 255.0;
      return true;
    default:
      return false;
  }
}

// One pixel as 16 bits a channel, from the picture's own values: nothing rounded away.
void Pixel16(const uint8_t* row, UINT x, DXGI_FORMAT format, uint16_t c[3]) {
  switch (format) {
    case DXGI_FORMAT_R10G10B10A2_UNORM: {
      uint32_t v = 0;
      std::memcpy(&v, row + static_cast<size_t>(x) * 4, 4);
      c[0] = Widen10(v & 1023);
      c[1] = Widen10((v >> 10) & 1023);
      c[2] = Widen10((v >> 20) & 1023);
      return;
    }
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
      for (int i = 0; i < 3; ++i) c[i] = Widen8(row[static_cast<size_t>(x) * 4 + 2 - i]);
      return;
    default:   // R8G8B8A8, the only other read (Pixel answered for the format before)
      for (int i = 0; i < 3; ++i) c[i] = Widen8(row[static_cast<size_t>(x) * 4 + i]);
      return;
  }
}

double Luma(const double c[3]) { return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]; }

// Reads a copy of the frame: its mean colour, its detail, and how it changed since the last
// one measured.
bool Average(const uint8_t* data, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& footprint, DXGI_FORMAT format, Stats* out,
             std::vector<uint8_t>* pixels, std::vector<uint16_t>* deep, std::string* error) {
  const UINT width = footprint.Footprint.Width;
  const UINT height = footprint.Footprint.Height;
  double probe[3] = {};
  if (!Pixel(data, 0, format, probe)) {
    *error = "the picture's format " + std::to_string(static_cast<int>(format)) + " is not read";
    return false;
  }
  double sum[3] = {};
  double detail = 0;
  uint64_t count = 0;
  for (UINT y = 0; y < height; y += 2) {
    const uint8_t* row = data + static_cast<size_t>(y) * footprint.Footprint.RowPitch;
    for (UINT x = 0; x + 1 < width; x += 2) {
      double c[3] = {};
      double next[3] = {};
      Pixel(row, x, format, c);
      Pixel(row, x + 1, format, next);
      for (int i = 0; i < 3; ++i) sum[i] += c[i];
      detail += std::fabs(Luma(c) - Luma(next));
      ++count;
    }
  }
  if (!count) {
    *error = "the picture is empty";
    return false;
  }
  const uint32_t grid_width = width / 4;
  const uint32_t grid_height = height / 4;
  std::vector<float> grid(static_cast<size_t>(grid_width) * grid_height);
  for (uint32_t gy = 0; gy < grid_height; ++gy) {
    const uint8_t* row = data + static_cast<size_t>(gy) * 4 * footprint.Footprint.RowPitch;
    for (uint32_t gx = 0; gx < grid_width; ++gx) {
      double c[3] = {};
      Pixel(row, gx * 4, format, c);
      grid[static_cast<size_t>(gy) * grid_width + gx] = static_cast<float>(Luma(c));
    }
  }
  out->change = -1;
  if (!grid.empty() && g_last_width == width && g_last_height == height && g_last_grid.size() == grid.size()) {
    double change = 0;
    for (size_t i = 0; i < grid.size(); ++i) change += std::fabs(grid[i] - g_last_grid[i]);
    out->change = static_cast<float>(change / static_cast<double>(grid.size()));
  }
  g_last_grid = std::move(grid);
  g_last_width = width;
  g_last_height = height;
  out->width = width;
  out->height = height;
  out->format = static_cast<uint32_t>(format);
  for (int i = 0; i < 3; ++i) out->mean[i] = static_cast<float>(sum[i] / static_cast<double>(count));
  out->detail = static_cast<float>(detail / static_cast<double>(count));
  out->samples = count;
  if (pixels) {
    // Every pixel, as the picture's own values: no colour space is converted.
    pixels->resize(static_cast<size_t>(width) * height * 3);
    for (UINT y = 0; y < height; ++y) {
      const uint8_t* row = data + static_cast<size_t>(y) * footprint.Footprint.RowPitch;
      uint8_t* to = pixels->data() + static_cast<size_t>(y) * width * 3;
      for (UINT x = 0; x < width; ++x) {
        double c[3] = {};
        Pixel(row, x, format, c);
        for (int i = 0; i < 3; ++i) {
          const double v = c[i] < 0 ? 0 : (c[i] > 1 ? 1 : c[i]);
          to[static_cast<size_t>(x) * 3 + i] = static_cast<uint8_t>(v * 255.0 + 0.5);
        }
      }
    }
  }
  if (deep) {
    deep->resize(static_cast<size_t>(width) * height * 3);
    for (UINT y = 0; y < height; ++y) {
      const uint8_t* row = data + static_cast<size_t>(y) * footprint.Footprint.RowPitch;
      uint16_t* to = deep->data() + static_cast<size_t>(y) * width * 3;
      for (UINT x = 0; x < width; ++x) Pixel16(row, x, format, to + static_cast<size_t>(x) * 3);
    }
  }
  return true;
}

// Copies the buffer (in COPY_SOURCE) to memory the processor can read, waits for it, and
// measures it. Runs on the presenting thread, once for each measurement asked for.
bool MeasureBuffer(Renderer& r, ID3D12Resource* buffer, FrameSlot& slot, Stats* out, std::vector<uint8_t>* pixels,
                   std::vector<uint16_t>* deep, std::string* error) {
  const D3D12_RESOURCE_DESC desc = buffer->GetDesc();
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
  UINT64 total = 0;
  r.device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &total);
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_READBACK;
  D3D12_RESOURCE_DESC bytes{};
  bytes.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  bytes.Width = total;
  bytes.Height = 1;
  bytes.DepthOrArraySize = 1;
  bytes.MipLevels = 1;
  bytes.SampleDesc.Count = 1;
  bytes.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  ID3D12Resource* readback = nullptr;
  if (FAILED(r.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bytes, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                               IID_PPV_ARGS(&readback)))) {
    *error = "Direct3D 12 gives no memory to read the picture back into";
    return false;
  }
  bool ok = false;
  if (SUCCEEDED(slot.allocator->Reset()) && SUCCEEDED(r.list->Reset(slot.allocator, nullptr))) {
    Transition(r.list, buffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = readback;
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint = footprint;
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = buffer;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    from.SubresourceIndex = 0;
    r.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    Transition(r.list, buffer, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    if (SUCCEEDED(r.list->Close())) {
      ID3D12CommandList* lists[] = {r.list};
      r.queue->ExecuteCommandLists(1, lists);
      ok = Drain(r);
      slot.fence_value = r.fence_value;
    }
  }
  if (!ok) {
    *error = "the picture could not be copied";
  } else {
    void* mapped = nullptr;
    const D3D12_RANGE range{0, static_cast<SIZE_T>(total)};
    if (FAILED(readback->Map(0, &range, &mapped))) {
      *error = "the copy of the picture cannot be read";
      ok = false;
    } else {
      ok = Average(static_cast<const uint8_t*>(mapped), footprint, desc.Format, out, pixels, deep, error);
      const D3D12_RANGE none{0, 0};
      readback->Unmap(0, &none);
    }
  }
  readback->Release();
  return ok;
}

void FinishMeasure(bool ok, const Stats& stats, std::vector<uint8_t> pixels, const std::string& error,
                   std::vector<uint16_t> deep = {}) {
  std::lock_guard<std::mutex> lock(g_measure_mutex);
  if (g_measure_phase != 1) return;
  g_measure = stats;
  g_measure_pixels = std::move(pixels);
  g_measure_deep_pixels = std::move(deep);
  g_measure_error = error;
  g_measure_phase = ok ? 2 : 3;
  g_measure_wanted.store(false);
  g_measure_done.notify_all();
}

// --- the frame's depth ----------------------------------------------------------------------

// The distance along the view of a depth value, by the camera's projection (row vectors, as
// Direct3D and Streamline write it; or its transpose). -1 when the projection is not one.
float Metres(const sl_tap::Camera& camera, float d) {
  if (!camera.valid) return -1;
  const float* m = camera.view_to_clip;
  const auto one = [](float v) { return std::fabs(std::fabs(v) - 1.0f) < 1e-3f; };
  float zc = 0, zw = 0, wz = 0, ww = 0;   // clip z = z*zc + wz ... in the right order
  if (std::fabs(m[3]) < 1e-6f && std::fabs(m[7]) < 1e-6f && one(m[11])) {
    zc = m[10]; wz = m[14]; zw = m[11]; ww = m[15];       // clip = view * M
  } else if (std::fabs(m[12]) < 1e-6f && std::fabs(m[13]) < 1e-6f && one(m[14])) {
    zc = m[10]; wz = m[11]; zw = m[14]; ww = m[15];       // clip = M * view
  } else {
    return -1;
  }
  // d = (z*zc + wz) / (z*zw + ww), so z = (wz - d*ww) / (d*zw - zc).
  const float below = d * zw - zc;
  if (std::fabs(below) < 1e-12f) return FLT_MAX;
  return std::fabs((wz - d * ww) / below);
}

// One texel of the depth's first plane, as a value 0 to 1. False for a format not read.
bool DepthTexel(const uint8_t* row, UINT x, DXGI_FORMAT format, float* out) {
  switch (format) {
    case DXGI_FORMAT_R32_TYPELESS:
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_D32_FLOAT:
      std::memcpy(out, row + static_cast<size_t>(x) * 4, 4);
      return true;
    case DXGI_FORMAT_R24G8_TYPELESS:
    case DXGI_FORMAT_R24_UNORM_X8_TYPELESS:
    case DXGI_FORMAT_D24_UNORM_S8_UINT: {
      uint32_t v = 0;
      std::memcpy(&v, row + static_cast<size_t>(x) * 4, 4);
      *out = static_cast<float>(v & 0xFFFFFF) / 16777215.0f;
      return true;
    }
    case DXGI_FORMAT_R16_TYPELESS:
    case DXGI_FORMAT_R16_UNORM:
    case DXGI_FORMAT_D16_UNORM: {
      uint16_t v = 0;
      std::memcpy(&v, row + static_cast<size_t>(x) * 2, 2);
      *out = static_cast<float>(v) / 65535.0f;
      return true;
    }
    default:
      return false;
  }
}

// Copies the tagged depth's first plane to memory the processor can read, in the state the
// game tagged it in and back, on the queue the frame is presented with, before it is
// presented: while the game says the depth holds. Then measures it.
bool CopyDepth(Renderer& r, ID3D12Resource* depth, const sl_tap::Tag& tag, const sl_tap::Camera& camera, FrameSlot& slot,
               DepthStats* out, std::vector<uint8_t>* pixels, std::string* error) {
  const D3D12_RESOURCE_DESC desc = depth->GetDesc();
  if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.SampleDesc.Count != 1) {
    *error = "the tagged depth is not a plain 2D texture";
    return false;
  }
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
  UINT64 total = 0;
  r.device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &total);
  float probe = 0;
  const uint8_t zero[4] = {};
  if (!total || !DepthTexel(zero, 0, footprint.Footprint.Format, &probe)) {
    *error = "the depth's format " + std::to_string(static_cast<int>(desc.Format)) + " is not read";
    return false;
  }
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_READBACK;
  D3D12_RESOURCE_DESC bytes{};
  bytes.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  bytes.Width = total;
  bytes.Height = 1;
  bytes.DepthOrArraySize = 1;
  bytes.MipLevels = 1;
  bytes.SampleDesc.Count = 1;
  bytes.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  ID3D12Resource* readback = nullptr;
  if (FAILED(r.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bytes, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                               IID_PPV_ARGS(&readback)))) {
    *error = "Direct3D 12 gives no memory to read the depth back into";
    return false;
  }
  const auto tagged = static_cast<D3D12_RESOURCE_STATES>(tag.state);
  bool ok = false;
  if (SUCCEEDED(slot.allocator->Reset()) && SUCCEEDED(r.list->Reset(slot.allocator, nullptr))) {
    if (tagged != D3D12_RESOURCE_STATE_COPY_SOURCE) Transition(r.list, depth, tagged, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = readback;
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint = footprint;
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = depth;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    from.SubresourceIndex = 0;
    r.list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    if (tagged != D3D12_RESOURCE_STATE_COPY_SOURCE) Transition(r.list, depth, D3D12_RESOURCE_STATE_COPY_SOURCE, tagged);
    if (SUCCEEDED(r.list->Close())) {
      ID3D12CommandList* lists[] = {r.list};
      r.queue->ExecuteCommandLists(1, lists);
      ok = Drain(r);
      slot.fence_value = r.fence_value;
    }
  }
  void* mapped = nullptr;
  const D3D12_RANGE range{0, static_cast<SIZE_T>(total)};
  if (!ok) {
    *error = "the depth could not be copied";
  } else if (FAILED(readback->Map(0, &range, &mapped))) {
    *error = "the copy of the depth cannot be read";
    ok = false;
  }
  if (ok) {
    const uint8_t* data = static_cast<const uint8_t*>(mapped);
    const DXGI_FORMAT format = footprint.Footprint.Format;
    const UINT full_w = footprint.Footprint.Width;
    const UINT full_h = footprint.Footprint.Height;
    UINT x0 = std::min<UINT>(tag.extent[1], full_w - 1);
    UINT y0 = std::min<UINT>(tag.extent[0], full_h - 1);
    UINT w = tag.extent[2] ? std::min<UINT>(tag.extent[2], full_w - x0) : full_w - x0;
    UINT h = tag.extent[3] ? std::min<UINT>(tag.extent[3], full_h - y0) : full_h - y0;
    const auto at = [&](UINT x, UINT y) {
      float v = 0;
      DepthTexel(data + static_cast<size_t>(y0 + y) * footprint.Footprint.RowPitch, x0 + x, format, &v);
      return v;
    };
    float low = FLT_MAX, high = -FLT_MAX;
    uint64_t zeros = 0, ones = 0;
    for (UINT y = 0; y < h; ++y) {
      for (UINT x = 0; x < w; ++x) {
        const float v = at(x, y);
        low = std::min(low, v);
        high = std::max(high, v);
        if (v == 0.0f) ++zeros;
        if (v == 1.0f) ++ones;
      }
    }
    const double count = static_cast<double>(w) * h;
    out->width = w;
    out->height = h;
    out->resource_width = desc.Width;
    out->resource_height = desc.Height;
    out->format = static_cast<uint32_t>(desc.Format);
    out->state = tag.state;
    out->lifecycle = tag.lifecycle;
    out->frame = tag.frame;
    out->min = low;
    out->max = high;
    out->centre = at(w / 2, h / 2);
    out->zero_share = static_cast<float>(zeros / count);
    out->one_share = static_cast<float>(ones / count);
    out->near_plane = camera.near_plane;
    out->far_plane = camera.far_plane;
    out->inverted = camera.depth_inverted;
    out->centre_metres = Metres(camera, out->centre);
    if (pixels) {
      // Near is light and far dark, on a scale of the log of the distance from 0.3 m to 2 km;
      // without a camera, the raw values from the lowest to the highest.
      pixels->resize(static_cast<size_t>(w) * h * 3);
      const bool metres = out->centre_metres >= 0;
      const double span = std::log(2000.0 / 0.3);
      for (UINT y = 0; y < h; ++y) {
        for (UINT x = 0; x < w; ++x) {
          const float v = at(x, y);
          double level = 0;
          if (metres) {
            const float z = Metres(camera, v);
            level = z >= FLT_MAX || z <= 0 ? 0.0 : 1.0 - std::log(std::max(0.3, static_cast<double>(z)) / 0.3) / span;
          } else if (high > low) {
            level = (v - low) / (high - low);
          }
          const uint8_t grey = static_cast<uint8_t>(std::max(0.0, std::min(1.0, level)) * 255.0 + 0.5);
          uint8_t* to = pixels->data() + (static_cast<size_t>(y) * w + x) * 3;
          to[0] = to[1] = to[2] = grey;
        }
      }
    }
    const D3D12_RANGE none{0, 0};
    readback->Unmap(0, &none);
  }
  readback->Release();
  return ok;
}

void TakeDepthMeasure(Renderer& r, FrameSlot& slot) {
  sl_tap::Tag tag;
  sl_tap::Camera camera;
  std::vector<uint8_t> pixels;
  std::string error;
  DepthStats stats;
  bool ok = false;
  if (!sl_tap::TakeDepth(&tag, &camera, 250)) {
    error = "no depth was tagged in the last 250 ms (is the tap on, with DLSS or DLAA chosen in the game?)";
  } else {
    ok = CopyDepth(r, static_cast<ID3D12Resource*>(tag.resource), tag, camera, slot, &stats,
                   g_measure_keep.load(std::memory_order_acquire) ? &pixels : nullptr, &error);
    static_cast<ID3D12Resource*>(tag.resource)->Release();
  }
  g_depth_stats = stats;
  Stats size;
  size.width = stats.width;
  size.height = stats.height;
  FinishMeasure(ok, size, std::move(pixels), error);
}

// Measures the buffer as it is now and hands the result to the command waiting for it.
void TakeMeasure(Renderer& r, ID3D12Resource* buffer, FrameSlot& slot) {
  Stats stats;
  std::string error;
  std::vector<uint8_t> pixels;
  std::vector<uint16_t> deep;
  const bool keep = g_measure_keep.load(std::memory_order_acquire);
  const bool want_deep = g_measure_deep.load(std::memory_order_acquire);
  const bool ok = MeasureBuffer(r, buffer, slot, &stats, keep ? &pixels : nullptr, want_deep ? &deep : nullptr, &error);
  FinishMeasure(ok, stats, std::move(pixels), error, std::move(deep));
}

// The editor faulted inside the Dear ImGui frame (director::Frame) and left windows, colours and
// fonts pushed. They are closed and the frame is ended without being drawn, so the next frame
// begins clean. Past kEditorFaultsAllowed something is wrong beyond the editor: the drawing is
// switched off (OnFrame's rule for a fault).
void EditorFaulted(uint32_t fault) {
  ImGui::ErrorCheckEndFrameRecover(nullptr);
  GImGui->FontStack.resize(0);   // not among what the recovery pops; NewFrame sets the font again
  ImGui::EndFrame();
  g_editor_fault.store(fault);
  const uint32_t count = g_editor_faults.fetch_add(1) + 1;
  if (count < kEditorFaultsAllowed) return;
  g_broken.store(true, std::memory_order_release);
  char text[112];
  sprintf_s(text, "the editor faulted %u times (last 0x%08X) and has been switched off", count, fault);
  SetProblem(text);
}

bool DrawFrame(IDXGISwapChain* swap) {
  // Pair the view with this back buffer before fence waits, readback and editor work.
  director::FrameArgs args;
  bool retain_picture = false;
  director::ScrubCaptureRequest scrub_req;
  args.retain_picture = &retain_picture;
  args.scrub_capture = &scrub_req;
  sl_tap::DrawnCamera(&args.drawn, 250);
  Renderer& r = g_renderer;
  IDXGISwapChain3* swap3 = nullptr;
  if (FAILED(swap->QueryInterface(IID_PPV_ARGS(&swap3)))) return false;
  const UINT index = swap3->GetCurrentBackBufferIndex();
  swap3->Release();
  if (index >= r.buffers) return false;
  FrameSlot& slot = r.slots[index];
  if (!WaitForFence(r, slot.fence_value, 500)) return false;
  HarvestScrubCapture(r, slot);
  ID3D12Resource* buffer = nullptr;
  if (FAILED(swap->GetBuffer(index, IID_PPV_ARGS(&buffer)))) return false;

  // A measurement goes first: it reads the game's frame alone. One asked for with the editor
  // in it waits until the editor has been drawn (when the editor is up at all).
  bool measure = g_measure_wanted.load(std::memory_order_acquire);
  if (measure && g_measure_depth.load(std::memory_order_acquire)) {
    TakeDepthMeasure(r, slot);
    measure = false;
  }
  const bool after_editor =
      measure && g_measure_editor.load(std::memory_order_acquire) && g_visible.load(std::memory_order_acquire);
  if (measure && !after_editor) TakeMeasure(r, buffer, slot);
  if (!g_visible.load(std::memory_order_acquire)) {
    buffer->Release();
    return true;
  }

  LARGE_INTEGER now{};
  LARGE_INTEGER frequency{};
  QueryPerformanceCounter(&now);
  QueryPerformanceFrequency(&frequency);
  const float dt = static_cast<float>(now.QuadPart - r.last_time.QuadPart) / static_cast<float>(frequency.QuadPart);
  r.last_time = now;
  const int64_t scaling = Now();
  if (FollowScale(r)) Took(Cost::Scale, scaling);
  // Record mode: the frame's view is the take's, and only the timer is drawn over it.
  const bool taking = g_recording.load(std::memory_order_acquire);
  if (taking) record::Frame();
  const bool picture = !taking && EnsurePicture(r, buffer);
  ImGuiIO& io = ImGui::GetIO();
  io.DisplaySize = ImVec2(static_cast<float>(r.width), static_cast<float>(r.height));
  io.DeltaTime = dt > 0.0001f ? (dt < 1.0f ? dt : 1.0f) : 0.0001f;
  // The system's own cursor shows the editor's shapes over the picture (plugin/native_cursor.h).
  // Whenever it is not seen to, the editor draws its pointer into the frame instead, at the
  // system cursor's size (1.5 was found too big, 2026-12-06).
  io.MouseDrawCursor = !taking && !native_cursor::Showing();
  ImGui::GetStyle().MouseCursorScale = 1.0f;
  ReadInput(r, io, taking);
  ImGui_ImplDX12_NewFrame();
  ImGui::NewFrame();
  args.width = static_cast<float>(r.width);
  args.height = static_cast<float>(r.height);
  args.scale = r.scale;
  args.dt = io.DeltaTime;
  args.picture = picture ? PictureId(r) : nullptr;
  r.path_frames.pending = -1;
  if (picture) {
    args.path_sheet = PathSheet(r);
    if (args.path_sheet) args.path_frames = &r.path_frames;
  }
  args.picture_aspect = r.height ? static_cast<float>(r.width) / static_cast<float>(r.height) : 16.0f / 9.0f;
  args.portraits = r.portraits ? PortraitsId(r) : nullptr;
  args.vehicle_previews = r.vehicle_previews ? VehiclePreviewsId(r) : nullptr;
  args.ram_preview = r.texture_heap ? RamPreviewId(r) : nullptr;
  if (taking) {
    ui::DrawRecordBadge(r.fonts, args.width, args.height, r.scale, record::Get().elapsed, StopKey());
  } else if (const uint32_t fault = director::Frame(r.fonts, args)) {
    // Nothing of this frame is drawn; the game's frame goes out as it is, and is let go.
    EditorFaulted(fault);
    if (after_editor) FinishMeasure(false, Stats{}, {}, "the editor faulted in that frame");
    buffer->Release();
    return false;
  }
  // The shape for the system's cursor: none while the right button flies the camera, an arrow
  // while the pointer is away from the picture, otherwise the one the editor wants. Posted to
  // the window's thread only when it changes; nothing here waits.
  const PointerMode pointer = static_cast<PointerMode>(g_pointer_mode.load());
  if (!taking) native_cursor::Want(pointer == PointerMode::Flying ? ImGuiMouseCursor_None
                      : pointer == PointerMode::Away ? ImGuiMouseCursor_Arrow
                                                     : ImGui::GetMouseCursor());
  if (r.path_frames.pending >= 0 && args.picture && args.path_sheet) {
    auto* list = ImGui::GetForegroundDrawList();
    list->AddCallback(BeginTile, &r);
    list->PushClipRect(ImVec2(0,0), ImVec2(PathPreview::width * PathPreview::columns,
                                           PathPreview::height * PathPreview::rows), false);
    list->AddImage(args.picture, ImVec2(0,0), ImVec2(args.width, args.height));
    list->PopClipRect();
    list->AddCallback(EndTile, &r);
    list->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
  }
  bool capture_armed = false;
  ScrubCaptureMeta capture_meta{};
  r.scrub_active_slot = nullptr;
  if (!taking && scrub_req.want && picture && !retain_picture && args.picture &&
      EnsureScrubCapture(r, scrub_req.width, scrub_req.height, r.picture_format)) {
    r.scrub_active_slot = &slot;
    capture_armed = true;
    capture_meta.doc_serial = scrub_req.doc_serial;
    capture_meta.doc_revision = scrub_req.doc_revision;
    capture_meta.camera_id = scrub_req.camera_id;
    capture_meta.frame = scrub_req.frame;
    capture_meta.width = r.scrub_w;
    capture_meta.height = r.scrub_h;
    capture_meta.dxgi_format = static_cast<uint32_t>(r.scrub_format);
    capture_meta.pass_id = scrub_req.pass_id;
    capture_meta.sweep_from = scrub_req.sweep_from;
    auto* fg = ImGui::GetForegroundDrawList();
    fg->AddCallback(BeginScrubRt, &r);
    fg->PushClipRect(ImVec2(0, 0), ImVec2(static_cast<float>(r.scrub_w), static_cast<float>(r.scrub_h)), false);
    fg->AddImage(args.picture, ImVec2(0, 0), ImVec2(args.width, args.height));
    fg->PopClipRect();
    fg->AddCallback(EndScrubRt, &r);
    fg->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
  }
  const int64_t rendering = Now();
  ImGui::Render();
  double render_ms = Milliseconds(rendering, Now());

  bool drawn = false;
  bool portrait = false;
  bool vehicle_preview = false;
  if (SUCCEEDED(slot.allocator->Reset()) && SUCCEEDED(r.list->Reset(slot.allocator, nullptr))) {
    D3D12_CPU_DESCRIPTOR_HANDLE target = r.target_heap->GetCPUDescriptorHandleForHeapStart();
    target.ptr += static_cast<SIZE_T>(index) * r.target_size;
    r.back_target = target;
    r.device->CreateRenderTargetView(buffer, nullptr, target);
    // A soldier's portrait or vehicle preview new to its sheet goes in first, one each per frame.
    portrait = UploadPortrait(r);
    vehicle_preview = UploadVehiclePreview(r);
    UploadRamPreview(r, slot);
    // A frame that is being presented is in the PRESENT state, and has to be again after.
    // The game's picture is copied out first, for the editor's monitor.
    if (picture && (!retain_picture || !r.picture_ready)) {
      Transition(r.list, buffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
      r.list->CopyResource(r.picture, buffer);
      r.picture_ready = true;
      Transition(r.list, r.picture, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      Transition(r.list, buffer, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    } else {
      if (picture) Transition(r.list, r.picture, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      Transition(r.list, buffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    r.list->OMSetRenderTargets(1, &target, FALSE, nullptr);
    r.list->SetDescriptorHeaps(1, &r.texture_heap);
    const int64_t recording = Now();
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), r.list);
    r.scrub_active_slot = nullptr;
    render_ms += Milliseconds(recording, Now());
    Transition(r.list, buffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    if (picture) Transition(r.list, r.picture, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    if (SUCCEEDED(r.list->Close())) {
      ID3D12CommandList* lists[] = {r.list};
      r.queue->ExecuteCommandLists(1, lists);
      ++r.fence_value;
      r.queue->Signal(r.fence, r.fence_value);
      slot.fence_value = r.fence_value;
      drawn = true;
      if (capture_armed) {
        slot.scrub_meta = capture_meta;
        slot.scrub_pending = true;
      }
    }
  }
  if (portrait || vehicle_preview) {
    // The upload buffer is reused for the next cell: the copy has to finish first.
    if (!drawn || !WaitForFence(r, r.fence_value, 2000)) {
      if (portrait) ForgetPortraitUploads();
      if (vehicle_preview) ForgetVehiclePreviewUploads();
    }
  }
  AddTime(Cost::Render, render_ms);
  if (after_editor) {
    // The editor's drawing has to be done before its frame is copied out.
    if (drawn && Drain(r)) {
      TakeMeasure(r, buffer, slot);
    } else {
      FinishMeasure(false, Stats{}, {}, "the editor was not drawn into that frame");
    }
  }
  buffer->Release();
  return drawn;
}

void FrameBody(IDXGISwapChain* swap) {
  DXGI_SWAP_CHAIN_DESC desc{};
  if (FAILED(swap->GetDesc(&desc))) return;
  Renderer& r = g_renderer;
  const uintptr_t id = reinterpret_cast<uintptr_t>(swap);
  const ULONGLONG now = GetTickCount64();
  if (r.swap_chain && r.swap_chain != id) {
    // A second swap chain of the host's. It becomes the one drawn on only when the first
    // has stopped presenting (the host made its picture anew).
    if (now - r.last_present < 2000) return;
    ReleaseRenderer();
  }
  if (r.swap_chain && (r.format != desc.BufferDesc.Format || r.buffers != desc.BufferCount)) ReleaseRenderer();
  if (!r.swap_chain) {
    if (now < g_retry_at) return;
    std::string problem;
    if (!Bind(swap, desc, &problem)) {
      ReleaseRenderer();
      g_retry_at = now + 2000;
      SetProblem(problem);
      g_skipped.fetch_add(1);
      return;
    }
    SetProblem("");
  }
  r.last_present = now;
  r.width = desc.BufferDesc.Width;
  r.height = desc.BufferDesc.Height;
  g_width.store(r.width);
  g_height.store(r.height);
  const bool visible = g_visible.load(std::memory_order_acquire);
  if (DrawFrame(swap)) {
    if (visible) g_frames.fetch_add(1);
  } else {
    g_skipped.fetch_add(1);
  }
}

// On its own, so the structured exception handling has no C++ objects to unwind around it.
bool GuardedFrame(IDXGISwapChain* swap, DWORD* fault) {
  __try {
    FrameBody(swap);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    *fault = GetExceptionCode();
    return false;
  }
}

void OnFrame(IDXGISwapChain* swap) {
  g_presents.fetch_add(1, std::memory_order_relaxed);
  g_thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
  // Hidden, a frame costs the two lines above, unless the picture is to be measured.
  if ((!g_visible.load(std::memory_order_acquire) && !g_measure_wanted.load(std::memory_order_acquire)) ||
      g_closing.load(std::memory_order_acquire) || g_broken.load(std::memory_order_acquire)) {
    return;
  }
  std::lock_guard<std::mutex> lock(g_draw);
  if (g_closing.load(std::memory_order_acquire) || g_broken.load(std::memory_order_acquire)) return;
  DWORD fault = 0;
  if (!GuardedFrame(swap, &fault)) {
    // Whatever state that left behind is not touched again: no more frames, and nothing of
    // it is taken apart on the way out.
    g_broken.store(true, std::memory_order_release);
    char text[96];
    sprintf_s(text, "drawing faulted (0x%08lX) and has been switched off", fault);
    SetProblem(text);
  }
}

// --- the detours ----------------------------------------------------------------------------

struct Inside {
  Inside() { g_inside.fetch_add(1, std::memory_order_acq_rel); }
  ~Inside() { g_inside.fetch_sub(1, std::memory_order_acq_rel); }
};

// True for the outermost present call on this thread: one present call may be made of
// another, and a frame is drawn on once.
bool EnterThread() {
  if (g_tls == TLS_OUT_OF_INDEXES || TlsGetValue(g_tls)) return false;
  TlsSetValue(g_tls, reinterpret_cast<LPVOID>(1));
  return true;
}

void LeaveThread() { TlsSetValue(g_tls, nullptr); }

// A call that arrives while the detour is being taken out: the call's own first bytes are
// back in a moment, and it goes in through them.
void WaitForOwnBytes() {
  for (int i = 0; i < 2000 && !g_gone.load(std::memory_order_acquire); ++i) Sleep(1);
}

HRESULT STDMETHODCALLTYPE OnPresent(IDXGISwapChain* swap, UINT sync, UINT flags) {
  Inside inside;
  const auto admitted = g_present_hook.Rundown().TryEnter();
  if (!admitted) {
    WaitForOwnBytes();
    return reinterpret_cast<PresentFn>(g_present_target)(swap, sync, flags);
  }
  const bool outer = EnterThread();
  if (outer && !(flags & DXGI_PRESENT_TEST)) OnFrame(swap);
  const HRESULT result = g_present_hook.Original<PresentFn>()(swap, sync, flags);
  if (outer) LeaveThread();
  return result;
}

HRESULT STDMETHODCALLTYPE OnPresent1(IDXGISwapChain1* swap, UINT sync, UINT flags,
                                     const DXGI_PRESENT_PARAMETERS* parameters) {
  Inside inside;
  const auto admitted = g_present1_hook.Rundown().TryEnter();
  if (!admitted) {
    WaitForOwnBytes();
    return reinterpret_cast<Present1Fn>(g_present1_target)(swap, sync, flags, parameters);
  }
  const bool outer = EnterThread();
  if (outer && !(flags & DXGI_PRESENT_TEST)) OnFrame(swap);
  const HRESULT result = g_present1_hook.Original<Present1Fn>()(swap, sync, flags, parameters);
  if (outer) LeaveThread();
  return result;
}

bool InstallOne(kinhook::hooks::InlineHook* hook, const char* name, uintptr_t target, void* detour, std::string* error) {
  kinhook::hooks::InlineHookConfig config;
  config.name = name;
  config.target = target;
  config.detour = reinterpret_cast<uintptr_t>(detour);
  // Recorders and overlays patch this call too. Ours goes in front of theirs and calls on.
  config.foreign_policy = kinhook::ForeignHookPolicy::ChainOver;
  const kinhook::Status status = hook->Install(config);
  if (!status) {
    *error = std::string("cannot route ") + name + " through the plugin: " + StatusText(status);
    return false;
  }
  log::Line("interface: %s at 0x%llX goes through the plugin", name, static_cast<unsigned long long>(target));
  return true;
}

// True when the hook is out and the call starts with its own bytes again.
bool RemoveOne(kinhook::hooks::InlineHook* hook, const char* name) {
  if (!hook->installed()) return true;
  // Someone who patched the call after us calls on into our detour. Taking ours out would
  // take theirs out with it, so it stays, and with it the plugin.
  const kinhook::Status intact = hook->VerifyIntegrity();
  if (!intact) {
    log::Line("interface: %s was patched again by someone else (%s): leaving the detour in", name,
              StatusText(intact).c_str());
    return false;
  }
  const kinhook::Status status = hook->Remove(kDrainMs);
  if (status) return true;
  log::Line("interface: %s could not be given back cleanly: %s", name, StatusText(status).c_str());
  if (hook->installed()) hook->Rundown().Reset();   // still in: calls go through it as before
  return false;
}

bool InstallHooks(std::string* error) {
  PresentCalls calls;
  if (!FindPresentCalls(&calls, error)) return false;
  if (g_tls == TLS_OUT_OF_INDEXES) g_tls = TlsAlloc();
  if (g_tls == TLS_OUT_OF_INDEXES) {
    *error = "Windows gives no thread-local slot";
    return false;
  }
  g_present_target = calls.present;
  g_present1_target = calls.present1;
  g_queue_table = calls.queue_table;
  if (calls.wrapped) log::Line("interface: the host presents through Streamline; drawing on the real swap chain behind it");
  g_gone.store(false);
  if (!InstallOne(&g_present_hook, "IDXGISwapChain::Present", calls.present, &OnPresent, error)) return false;
  if (calls.present1 != calls.present &&
      !InstallOne(&g_present1_hook, "IDXGISwapChain1::Present1", calls.present1, &OnPresent1, error)) {
    RemoveOne(&g_present_hook, "IDXGISwapChain::Present");
    g_gone.store(true);
    return false;
  }
  g_hooked.store(true);
  return true;
}

}  // namespace

bool Show(bool visible, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (visible && !g_hooked.load()) {
    if (g_closing.load()) {
      *error = "the interface is being taken out";
      return false;
    }
    if (!InstallHooks(error)) return false;
  }
  if (visible != g_visible.load()) log::Line(visible ? "interface: shown" : "interface: hidden");
  if (visible && !g_visible.load()) g_showings.fetch_add(1, std::memory_order_acq_rel);
  if (!visible) g_pointer_mode.store(static_cast<int>(PointerMode::Away));
  g_visible.store(visible, std::memory_order_release);
  // While the editor is up the game's window has no frame of its own: the top bar stands in
  // for its caption (plugin/game_window.h). A request only; nothing here waits on the window.
  game_window::Want(visible);
  return true;
}

void SetRecording(bool on) {
  if (on != g_recording.exchange(on)) log::Line(on ? "interface: recording a take" : "interface: the take is over");
  if (on) g_pointer_mode.store(static_cast<int>(PointerMode::Away));
  // The game's own cursor while the person plays; the editor's again after.
  game_window::LendCursor(on);
}

namespace {

bool MeasureNext(Stats* out, std::string* error, std::vector<uint8_t>* pixels, bool with_editor, bool depth,
                 std::vector<uint16_t>* deep = nullptr) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_hooked.load()) {
      std::string install_error;
      if (g_closing.load() || !InstallHooks(&install_error)) {
        *error = install_error.empty() ? "the interface is being taken out" : install_error;
        return false;
      }
    }
  }
  std::unique_lock<std::mutex> lock(g_measure_mutex);
  if (g_measure_phase == 1) {
    *error = "a measurement is under way";
    return false;
  }
  g_measure_phase = 1;
  g_measure_pixels.clear();
  g_measure_deep_pixels.clear();
  g_measure_keep.store(pixels != nullptr, std::memory_order_release);
  g_measure_deep.store(deep != nullptr, std::memory_order_release);
  g_measure_editor.store(with_editor, std::memory_order_release);
  g_measure_depth.store(depth, std::memory_order_release);
  g_measure_wanted.store(true, std::memory_order_release);
  const bool answered = g_measure_done.wait_for(lock, std::chrono::milliseconds(3000), [] { return g_measure_phase != 1; });
  const int phase = g_measure_phase;
  g_measure_phase = 0;
  g_measure_wanted.store(false);
  if (!answered) {
    *error = "no frame was presented within 3 s";
    return false;
  }
  if (phase != 2) {
    *error = g_measure_error;
    return false;
  }
  *out = g_measure;
  if (pixels) *pixels = std::move(g_measure_pixels);
  if (deep) *deep = std::move(g_measure_deep_pixels);
  g_measure_pixels.clear();
  g_measure_deep_pixels.clear();
  return true;
}

}  // namespace

bool Measure(Stats* out, std::string* error, std::vector<uint8_t>* pixels, bool with_editor) {
  return MeasureNext(out, error, pixels, with_editor, false);
}

bool MeasureDeep(Stats* out, std::string* error, std::vector<uint16_t>* rgb16) {
  return MeasureNext(out, error, nullptr, false, false, rgb16);
}

bool MeasureDepth(DepthStats* out, std::string* error, std::vector<uint8_t>* pixels) {
  Stats size;
  if (!MeasureNext(&size, error, pixels, false, true)) return false;
  // Written on the presenting thread before the measurement was handed over.
  std::lock_guard<std::mutex> lock(g_measure_mutex);
  *out = g_depth_stats;
  return true;
}

int64_t Now() {
  LARGE_INTEGER now{};
  QueryPerformanceCounter(&now);
  return now.QuadPart;
}

void Took(Cost cost, int64_t since) { AddTime(cost, Milliseconds(since, Now())); }

void TickSkipped() { g_ticks_skipped.fetch_add(1, std::memory_order_relaxed); }

bool SetPortrait(int cell, const std::vector<uint8_t>& rgba) {
  if (cell < 0 || cell >= kPortraitCells || rgba.size() != static_cast<size_t>(kPortraitWidth) * kPortraitHeight * 4) {
    return false;
  }
  std::lock_guard<std::mutex> lock(g_portrait_mutex);
  g_portrait_pixels[cell] = rgba;
  if (!g_portrait_waiting[cell]) {
    g_portrait_waiting[cell] = true;
    g_portraits_waiting.fetch_add(1);
  }
  return true;
}

bool PortraitReady(int cell) {
  if (cell < 0 || cell >= kPortraitCells) return false;
  std::lock_guard<std::mutex> lock(g_portrait_mutex);
  return !g_portrait_pixels[cell].empty() && !g_portrait_waiting[cell];
}

bool PackedPortraits(const uint8_t** data, size_t* size) {
  HMODULE own = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&PackedPortraits), &own)) {
    return false;
  }
  const HRSRC found = FindResourceW(own, kPortraitPackResource, MAKEINTRESOURCEW(10));   // RT_RCDATA
  const HGLOBAL loaded = found ? LoadResource(own, found) : nullptr;
  const void* bytes = loaded ? LockResource(loaded) : nullptr;
  if (!bytes) return false;
  *data = static_cast<const uint8_t*>(bytes);
  *size = SizeofResource(own, found);
  return true;
}

bool SetVehiclePreview(int cell, const std::vector<uint8_t>& rgba) {
  if (cell < 0 || cell >= kVehiclePreviewCells ||
      rgba.size() != static_cast<size_t>(kVehiclePreviewWidth) * kVehiclePreviewHeight * 4) {
    return false;
  }
  std::lock_guard<std::mutex> lock(g_vehicle_preview_mutex);
  g_vehicle_preview_pixels[cell] = rgba;
  if (!g_vehicle_preview_waiting[cell]) {
    g_vehicle_preview_waiting[cell] = true;
    g_vehicle_previews_waiting.fetch_add(1);
  }
  return true;
}

bool VehiclePreviewReady(int cell) {
  if (cell < 0 || cell >= kVehiclePreviewCells) return false;
  std::lock_guard<std::mutex> lock(g_vehicle_preview_mutex);
  return !g_vehicle_preview_pixels[cell].empty() && !g_vehicle_preview_waiting[cell];
}

bool PackedVehiclePreviews(const uint8_t** data, size_t* size) {
  HMODULE own = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&PackedVehiclePreviews), &own)) {
    return false;
  }
  const HRSRC found = FindResourceW(own, kVehiclePreviewPackResource, MAKEINTRESOURCEW(10));   // RT_RCDATA
  const HGLOBAL loaded = found ? LoadResource(own, found) : nullptr;
  const void* bytes = loaded ? LockResource(loaded) : nullptr;
  if (!bytes) return false;
  *data = static_cast<const uint8_t*>(bytes);
  *size = SizeofResource(own, found);
  return true;
}

void SetScrubCaptureCallback(ScrubCaptureCallback cb) {
  g_scrub_capture_cb.store(cb, std::memory_order_release);
}

void SetRamPreviewFrame(std::shared_ptr<const std::vector<uint8_t>> bc1, uint32_t width, uint32_t height,
                        uint64_t tag) {
  std::lock_guard<std::mutex> lock(g_ram_preview_mutex);
  g_ram_preview_pending = PendingRamPreview{std::move(bc1), width, height, tag};
}

void ClearRamPreviewFrame() {
  std::lock_guard<std::mutex> lock(g_ram_preview_mutex);
  g_ram_preview_pending = PendingRamPreview{};
}

void Portraits(size_t* kept, size_t* uploaded) {
  std::lock_guard<std::mutex> lock(g_portrait_mutex);
  *kept = 0;
  *uploaded = 0;
  for (int i = 0; i < kPortraitCells; ++i) {
    if (g_portrait_pixels[i].empty()) continue;
    ++*kept;
    if (!g_portrait_waiting[i]) ++*uploaded;
  }
}

uint64_t PresentCount() { return g_presents.load(std::memory_order_relaxed); }

State Get() {
  State state;
  state.hooked = g_hooked.load();
  state.swap_chain = g_bound.load();
  state.bound = state.swap_chain != 0;
  state.queue = g_queue.load();
  state.visible = g_visible.load();
  state.recording = g_recording.load();
  state.presents = PresentCount();
  state.frames = g_frames.load();
  state.skipped = g_skipped.load();
  state.editor_faults = g_editor_faults.load();
  state.editor_fault = g_editor_fault.load();
  state.width = g_width.load();
  state.height = g_height.load();
  state.buffers = g_buffers.load();
  state.format = g_format.load();
  state.thread = g_thread.load();
  state.dpi = g_dpi.load();
  state.ui_scale = g_ui_scale.load();
  {
    // Not held while the director's lock is taken below: the director notes its times under it.
    std::lock_guard<std::mutex> lock(g_cost_mutex);
    const int64_t now = Now();
    state.frame = TimingOf(g_costs[static_cast<size_t>(Cost::Frame)], now);
    state.reads = TimingOf(g_costs[static_cast<size_t>(Cost::Reads)], now);
    state.render = TimingOf(g_costs[static_cast<size_t>(Cost::Render)], now);
    state.tick_wait = TimingOf(g_costs[static_cast<size_t>(Cost::TickWait)], now);
    state.scale = TimingOf(g_costs[static_cast<size_t>(Cost::Scale)], now);
  }
  state.ticks_skipped = g_ticks_skipped.load();
  director::Monitor(&state.monitor[0], &state.monitor[1], &state.monitor[2], &state.monitor[3]);
  const int mode = g_pointer_mode.load();
  state.pointer = mode >= 0 && mode < static_cast<int>(std::size(kPointerNames)) ? kPointerNames[mode] : "away";
  state.pointer_at[0] = g_pointer_x.load();
  state.pointer_at[1] = g_pointer_y.load();
  std::lock_guard<std::mutex> lock(g_text);
  state.problem = g_problem;
  return state;
}

bool Shutdown() {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_visible.store(false, std::memory_order_release);
  g_closing.store(true, std::memory_order_release);
  bool clean = true;
  if (g_hooked.load()) {
    const bool first = RemoveOne(&g_present_hook, "IDXGISwapChain::Present");
    const bool second = RemoveOne(&g_present1_hook, "IDXGISwapChain1::Present1");
    clean = first && second;
    g_gone.store(true, std::memory_order_release);
    if (clean) g_hooked.store(false);
  }
  if (clean) {
    // A call that was already inside a detour finishes its frame and leaves.
    const ULONGLONG deadline = GetTickCount64() + kDrainMs;
    while (g_inside.load(std::memory_order_acquire) != 0 && GetTickCount64() < deadline) Sleep(5);
    clean = g_inside.load(std::memory_order_acquire) == 0;
    if (clean) Sleep(kGraceMs);
    else log::Line("interface: a present call is still inside the plugin");
  }
  {
    std::lock_guard<std::mutex> draw(g_draw);
    if (!g_broken.load()) ReleaseRenderer();
  }
  if (clean && g_tls != TLS_OUT_OF_INDEXES) {
    TlsFree(g_tls);
    g_tls = TLS_OUT_OF_INDEXES;
  }
  if (clean) log::Line("interface: out, the host presents as before");
  return clean;
}

}  // namespace bf6d::overlay
