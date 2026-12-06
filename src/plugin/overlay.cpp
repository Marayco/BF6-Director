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
#include "core/ui_layout.h"
#include "imgui.h"
#include "plugin/commands.h"
#include "plugin/director.h"
#include "plugin/fly.h"
#include "plugin/log.h"
#include "ui/ui_style.h"
#include "xhook/core/memory.hpp"
#include "xhook/core/target.hpp"
#include "xhook/core/types.hpp"
#include "xhook/hooks/hook_engine.hpp"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dxguid.lib")

namespace bf6d::overlay {
namespace {

constexpr size_t kPresentSlot = 8;     // IDXGISwapChain::Present
constexpr size_t kPresent1Slot = 22;   // IDXGISwapChain1::Present1
constexpr UINT kMaxBuffers = 8;
constexpr UINT kTextures = 8;          // room in the texture heap; the font takes the first
constexpr UINT kPictureSlot = 1;       // the copy of the game's frame
constexpr size_t kQueueSearchWords = 0x100;   // how far into a swap chain its queue is looked for
constexpr DWORD kDrainMs = 3000;
constexpr DWORD kGraceMs = 50;

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);

template <typename T>
void Release(T*& pointer) {
  if (pointer) pointer->Release();
  pointer = nullptr;
}

// What a frame is drawn with for one of the swap chain's buffers. Its commands may still be
// running on the graphics card when the buffer comes round again, hence the fence value.
struct FrameSlot {
  ID3D12CommandAllocator* allocator = nullptr;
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
  ID3D12Resource* picture = nullptr;
  UINT picture_width = 0;
  UINT picture_height = 0;
  DXGI_FORMAT picture_format = DXGI_FORMAT_UNKNOWN;
  ui::Fonts fonts;
  float scale = 0;
  // The keyboard, as last read: for edges, and to repeat a held key's character.
  bool down[256] = {};
  double repeat_at[256] = {};
};

// A measurement of the game's frame, asked for by a command and taken on the presenting
// thread. 0 nothing asked, 1 asked, 2 done, 3 failed.
std::mutex g_measure_mutex;
std::condition_variable g_measure_done;
int g_measure_phase = 0;
Stats g_measure;
std::string g_measure_error;
std::atomic<bool> g_measure_wanted{false};
// The brightness of the picture measured last, every fourth pixel of every fourth row, for
// the next measurement's `change`. Touched on the presenting thread only.
std::vector<float> g_last_grid;
uint32_t g_last_width = 0;
uint32_t g_last_height = 0;

std::mutex g_mutex;   // Show and Shutdown
std::mutex g_draw;    // the renderer, while a frame is drawn or it is taken apart
std::mutex g_text;    // g_problem
std::string g_problem;
Renderer g_renderer;
ULONGLONG g_retry_at = 0;

xhook::hooks::InlineHook g_present_hook;
xhook::hooks::InlineHook g_present1_hook;
uintptr_t g_present_target = 0;
uintptr_t g_present1_target = 0;
uintptr_t g_queue_table = 0;          // the function table every Direct3D 12 command queue carries
DWORD g_tls = TLS_OUT_OF_INDEXES;
std::atomic<bool> g_hooked{false};
std::atomic<bool> g_gone{false};      // the detours are out: both calls start with their own bytes
std::atomic<int> g_inside{0};

std::atomic<bool> g_visible{false};
std::atomic<bool> g_closing{false};
std::atomic<bool> g_broken{false};    // drawing faulted once: it is never tried again
std::atomic<uint64_t> g_presents{0};
std::atomic<uint64_t> g_frames{0};
std::atomic<uint64_t> g_skipped{0};
std::atomic<uint32_t> g_thread{0};
std::atomic<uintptr_t> g_bound{0};
std::atomic<uintptr_t> g_queue{0};
std::atomic<uint32_t> g_width{0};
std::atomic<uint32_t> g_height{0};
std::atomic<uint32_t> g_buffers{0};
std::atomic<uint32_t> g_format{0};

void SetProblem(const std::string& text) {
  std::lock_guard<std::mutex> lock(g_text);
  if (text == g_problem) return;
  g_problem = text;
  if (!text.empty()) log::Line("interface: %s", text.c_str());
}

std::string StatusText(const xhook::Status& status) {
  return std::string(xhook::StatusCodeName(status.code)) + (status.detail.empty() ? "" : " (" + status.detail + ")");
}

// --- finding the present call ---------------------------------------------------------------

struct PresentCalls {
  uintptr_t present = 0;
  uintptr_t present1 = 0;
  uintptr_t queue_table = 0;
  bool wrapped = false;   // found behind Streamline's wrappers
};

bool InDxgi(uintptr_t address, std::string* owner) {
  xhook::target::ModuleInfo module;
  if (!xhook::target::QueryModuleByAddress(address, &module)) {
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
  for (FrameSlot& slot : r.slots) Release(slot.allocator);
  Release(r.picture);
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
    if (!xhook::memory::ReadValue(base + i * sizeof(uintptr_t), &value)) break;
    if (value < 0x10000 || value > 0x7FFFFFFFFFFFull || (value & 7) != 0) continue;
    uintptr_t table = 0;
    if (!xhook::memory::ReadValue(value, &table) || table != g_queue_table) continue;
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
  targets.NumDescriptors = kMaxBuffers;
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
  io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
  io.BackendPlatformName = "bf6director";
  r.texture_size = r.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  r.scale = AutoScale(static_cast<float>(desc.BufferDesc.Height));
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

// The interface's scale follows the picture's height; the fonts are made again for a new one.
void FollowScale(Renderer& r) {
  const float wanted = AutoScale(static_cast<float>(r.height));
  if (wanted == r.scale) return;
  Drain(r);
  ImGui_ImplDX12_InvalidateDeviceObjects();   // the font texture; made again by the next frame
  ImGuiIO& io = ImGui::GetIO();
  io.Fonts->Clear();
  r.scale = wanted;
  r.fonts = ui::LoadFonts(io, r.scale);
  ui::ApplyStyle(r.scale);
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

ImTextureID PictureId(const Renderer& r) {
  D3D12_GPU_DESCRIPTOR_HANDLE handle = r.texture_heap->GetGPUDescriptorHandleForHeapStart();
  handle.ptr += static_cast<UINT64>(kPictureSlot) * r.texture_size;
  return reinterpret_cast<ImTextureID>(handle.ptr);
}

// Keys that are the free camera's watcher's while the editor is up (Tab, N, the F keys):
// they are never given to the editor, or one press would do two things. Their characters
// still type.
struct KeyMap {
  int vk;
  ImGuiKey key;
};
const KeyMap kKeyMap[] = {
    {VK_SPACE, ImGuiKey_Space},       {VK_LEFT, ImGuiKey_LeftArrow},    {VK_RIGHT, ImGuiKey_RightArrow},
    {VK_UP, ImGuiKey_UpArrow},        {VK_DOWN, ImGuiKey_DownArrow},    {VK_HOME, ImGuiKey_Home},
    {VK_END, ImGuiKey_End},           {VK_PRIOR, ImGuiKey_PageUp},      {VK_NEXT, ImGuiKey_PageDown},
    {VK_DELETE, ImGuiKey_Delete},     {VK_BACK, ImGuiKey_Backspace},    {VK_RETURN, ImGuiKey_Enter},
    {VK_ESCAPE, ImGuiKey_Escape},     {VK_F1, ImGuiKey_F1},             {VK_OEM_4, ImGuiKey_LeftBracket},
    {VK_OEM_6, ImGuiKey_RightBracket}, {VK_LCONTROL, ImGuiKey_LeftCtrl}, {VK_RCONTROL, ImGuiKey_RightCtrl},
    {VK_LSHIFT, ImGuiKey_LeftShift},  {VK_RSHIFT, ImGuiKey_RightShift}, {VK_LMENU, ImGuiKey_LeftAlt},
    {VK_RMENU, ImGuiKey_RightAlt},
};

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

// The keys read for the editor: the ones that type, and the ones given to it as keys.
bool Watched(int vk) {
  if (Types(vk)) return true;
  for (const KeyMap& map : kKeyMap) {
    if (map.vk == vk) return true;
  }
  return false;
}

// The mouse and the keyboard, read where the frame is drawn: no window procedure of the
// host is touched, and Dear ImGui hears about them on the one thread it lives on. The
// pointer is drawn into the frame, because the host hides the system's.
void ReadInput(Renderer& r, ImGuiIO& io) {
  POINT point{};
  RECT client{};
  const bool front = r.window && GetForegroundWindow() == r.window;
  if (!front || !GetCursorPos(&point) || !ScreenToClient(r.window, &point) || !GetClientRect(r.window, &client) ||
      client.right <= 0 || client.bottom <= 0) {
    // Away from the game: everything is let go of.
    io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    for (int b = 0; b < 3; ++b) io.AddMouseButtonEvent(b, false);
    for (const KeyMap& map : kKeyMap) {
      if (r.down[map.vk]) io.AddKeyEvent(map.key, false);
    }
    for (int vk = 'A'; vk <= 'Z'; ++vk) {
      if (r.down[vk]) io.AddKeyEvent(static_cast<ImGuiKey>(ImGuiKey_A + (vk - 'A')), false);
    }
    for (int vk = '0'; vk <= '9'; ++vk) {
      if (r.down[vk]) io.AddKeyEvent(static_cast<ImGuiKey>(ImGuiKey_0 + (vk - '0')), false);
    }
    io.AddKeyEvent(ImGuiKey_ModCtrl, false);
    io.AddKeyEvent(ImGuiKey_ModShift, false);
    io.AddKeyEvent(ImGuiKey_ModAlt, false);
    std::fill(std::begin(r.down), std::end(r.down), false);
    fly::TakeWheel();
    return;
  }
  // The picture can be a different size from the window it is shown in.
  io.AddMousePosEvent(static_cast<float>(point.x) * static_cast<float>(r.width) / static_cast<float>(client.right),
                      static_cast<float>(point.y) * static_cast<float>(r.height) / static_cast<float>(client.bottom));
  io.AddMouseButtonEvent(0, Down(VK_LBUTTON));
  io.AddMouseButtonEvent(1, Down(VK_RBUTTON));
  io.AddMouseButtonEvent(2, Down(VK_MBUTTON));
  const float wheel = fly::TakeWheel();
  if (wheel != 0) io.AddMouseWheelEvent(0, wheel);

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
  for (const KeyMap& map : kKeyMap) {
    if (now[map.vk] != r.down[map.vk]) io.AddKeyEvent(map.key, now[map.vk]);
  }
  // Letters and digits are shortcuts too, N aside (see above).
  for (int vk = 'A'; vk <= 'Z'; ++vk) {
    if (vk != 'N' && now[vk] != r.down[vk]) io.AddKeyEvent(static_cast<ImGuiKey>(ImGuiKey_A + (vk - 'A')), now[vk]);
  }
  for (int vk = '0'; vk <= '9'; ++vk) {
    if (now[vk] != r.down[vk]) io.AddKeyEvent(static_cast<ImGuiKey>(ImGuiKey_0 + (vk - '0')), now[vk]);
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

double Luma(const double c[3]) { return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]; }

// Reads a copy of the frame: its mean colour, its detail, and how it changed since the last
// one measured.
bool Average(const uint8_t* data, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& footprint, DXGI_FORMAT format, Stats* out,
             std::string* error) {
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
  return true;
}

// Copies the buffer (in COPY_SOURCE) to memory the processor can read, waits for it, and
// measures it. Runs on the presenting thread, once for each measurement asked for.
bool MeasureBuffer(Renderer& r, ID3D12Resource* buffer, FrameSlot& slot, Stats* out, std::string* error) {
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
      ok = Average(static_cast<const uint8_t*>(mapped), footprint, desc.Format, out, error);
      const D3D12_RANGE none{0, 0};
      readback->Unmap(0, &none);
    }
  }
  readback->Release();
  return ok;
}

void FinishMeasure(bool ok, const Stats& stats, const std::string& error) {
  std::lock_guard<std::mutex> lock(g_measure_mutex);
  if (g_measure_phase != 1) return;
  g_measure = stats;
  g_measure_error = error;
  g_measure_phase = ok ? 2 : 3;
  g_measure_wanted.store(false);
  g_measure_done.notify_all();
}

bool DrawFrame(IDXGISwapChain* swap) {
  Renderer& r = g_renderer;
  IDXGISwapChain3* swap3 = nullptr;
  if (FAILED(swap->QueryInterface(IID_PPV_ARGS(&swap3)))) return false;
  const UINT index = swap3->GetCurrentBackBufferIndex();
  swap3->Release();
  if (index >= r.buffers) return false;
  FrameSlot& slot = r.slots[index];
  if (!WaitForFence(r, slot.fence_value, 500)) return false;
  ID3D12Resource* buffer = nullptr;
  if (FAILED(swap->GetBuffer(index, IID_PPV_ARGS(&buffer)))) return false;

  // A measurement goes first: it reads the game's frame alone.
  if (g_measure_wanted.load(std::memory_order_acquire)) {
    Stats stats;
    std::string error;
    const bool ok = MeasureBuffer(r, buffer, slot, &stats, &error);
    FinishMeasure(ok, stats, error);
  }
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
  FollowScale(r);
  const bool picture = EnsurePicture(r, buffer);
  ImGuiIO& io = ImGui::GetIO();
  io.DisplaySize = ImVec2(static_cast<float>(r.width), static_cast<float>(r.height));
  io.DeltaTime = dt > 0.0001f ? (dt < 1.0f ? dt : 1.0f) : 0.0001f;
  io.MouseDrawCursor = true;
  ReadInput(r, io);
  ImGui_ImplDX12_NewFrame();
  ImGui::NewFrame();
  director::FrameArgs args;
  args.width = static_cast<float>(r.width);
  args.height = static_cast<float>(r.height);
  args.scale = r.scale;
  args.dt = io.DeltaTime;
  args.picture = picture ? PictureId(r) : nullptr;
  args.picture_aspect = r.height ? static_cast<float>(r.width) / static_cast<float>(r.height) : 16.0f / 9.0f;
  director::Frame(r.fonts, args);
  ImGui::Render();

  bool drawn = false;
  if (SUCCEEDED(slot.allocator->Reset()) && SUCCEEDED(r.list->Reset(slot.allocator, nullptr))) {
    D3D12_CPU_DESCRIPTOR_HANDLE target = r.target_heap->GetCPUDescriptorHandleForHeapStart();
    target.ptr += static_cast<SIZE_T>(index) * r.target_size;
    r.device->CreateRenderTargetView(buffer, nullptr, target);
    // A frame that is being presented is in the PRESENT state, and has to be again after.
    // The game's picture is copied out first, for the editor's monitor.
    if (picture) {
      Transition(r.list, buffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
      r.list->CopyResource(r.picture, buffer);
      Transition(r.list, r.picture, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
      Transition(r.list, buffer, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    } else {
      Transition(r.list, buffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    r.list->OMSetRenderTargets(1, &target, FALSE, nullptr);
    r.list->SetDescriptorHeaps(1, &r.texture_heap);
    ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), r.list);
    Transition(r.list, buffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    if (picture) Transition(r.list, r.picture, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    if (SUCCEEDED(r.list->Close())) {
      ID3D12CommandList* lists[] = {r.list};
      r.queue->ExecuteCommandLists(1, lists);
      ++r.fence_value;
      r.queue->Signal(r.fence, r.fence_value);
      slot.fence_value = r.fence_value;
      drawn = true;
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

bool InstallOne(xhook::hooks::InlineHook* hook, const char* name, uintptr_t target, void* detour, std::string* error) {
  xhook::hooks::InlineHookConfig config;
  config.name = name;
  config.target = target;
  config.detour = reinterpret_cast<uintptr_t>(detour);
  // Recorders and overlays patch this call too. Ours goes in front of theirs and calls on.
  config.foreign_policy = xhook::ForeignHookPolicy::ChainOver;
  const xhook::Status status = hook->Install(config);
  if (!status) {
    *error = std::string("cannot route ") + name + " through the plugin: " + StatusText(status);
    return false;
  }
  log::Line("interface: %s at 0x%llX goes through the plugin", name, static_cast<unsigned long long>(target));
  return true;
}

// True when the hook is out and the call starts with its own bytes again.
bool RemoveOne(xhook::hooks::InlineHook* hook, const char* name) {
  if (!hook->installed()) return true;
  // Someone who patched the call after us calls on into our detour. Taking ours out would
  // take theirs out with it, so it stays, and with it the plugin.
  const xhook::Status intact = hook->VerifyIntegrity();
  if (!intact) {
    log::Line("interface: %s was patched again by someone else (%s): leaving the detour in", name,
              StatusText(intact).c_str());
    return false;
  }
  const xhook::Status status = hook->Remove(kDrainMs);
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
  g_visible.store(visible, std::memory_order_release);
  return true;
}

bool Measure(Stats* out, std::string* error) {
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
  return true;
}

State Get() {
  State state;
  state.hooked = g_hooked.load();
  state.swap_chain = g_bound.load();
  state.bound = state.swap_chain != 0;
  state.queue = g_queue.load();
  state.visible = g_visible.load();
  state.presents = g_presents.load();
  state.frames = g_frames.load();
  state.skipped = g_skipped.load();
  state.width = g_width.load();
  state.height = g_height.load();
  state.buffers = g_buffers.load();
  state.format = g_format.load();
  state.thread = g_thread.load();
  director::Monitor(&state.monitor[0], &state.monitor[1], &state.monitor[2], &state.monitor[3]);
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
