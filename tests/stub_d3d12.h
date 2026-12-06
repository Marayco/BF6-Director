#pragma once

// The stand-in's picture: a Direct3D 12 swap chain on its window, cleared to one flat colour
// and presented every tick, the way a game presents its frames.
//
// It also looks at what it presented. The swap chain keeps the frame before the current one
// in its buffer (FLIP_SEQUENTIAL), so every few frames the stand-in copies that buffer back
// and counts the pixels that are not the flat colour. Whatever was drawn into the frame on
// its way out, such as the plugin's editor, shows in that count.
//
// The debug layer is switched on where Windows has it, and every error it reports is
// counted: a plugin that leaves a buffer in the wrong state is caught here, not in the game.
//
// Like the game, it presents 1280x720 frames whatever the size of its window, and it leaves
// the alpha of its picture at 0: what a plugin shows of the picture must not depend on it.
// A test can name a rectangle of the frame (`rect`), and the stand-in counts how much of it
// is its flat colour: where the editor shows the game's picture, that is all of it.

#include <windows.h>

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_4.h>

#include <cstring>
#include <vector>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dxguid.lib")

namespace stub_gpu {

inline constexpr UINT kBuffers = 2;
inline constexpr UINT kWidth = 1280;
inline constexpr UINT kHeight = 720;
inline constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
// 51, 102, 153 as bytes; alpha 0.
inline constexpr float kClear[4] = {0.2f, 0.4f, 0.6f, 0.0f};

// What the stand-in publishes about its frames. The fields are written by Frame().
struct Counters {
  volatile unsigned long long* frames;        // frames presented
  volatile unsigned long long* looked;        // frames copied back and counted
  volatile unsigned long long* drawn_pixels;  // pixels of the last such frame that were not the flat colour
  volatile unsigned long long* errors;        // errors the debug layer has reported
  char* error_text;                           // the first of them
  size_t error_text_size;
  volatile float* rect;                       // x, y, width, height in the frame's pixels; 0 wide: none
  volatile unsigned long long* rect_flat;     // pixels of it that were the flat colour
  volatile unsigned long long* rect_total;    // pixels of it
};

struct Gpu {
  ID3D12Device* device = nullptr;
  ID3D12CommandQueue* queue = nullptr;
  IDXGISwapChain3* swap = nullptr;
  ID3D12DescriptorHeap* rtv_heap = nullptr;
  UINT rtv_size = 0;
  ID3D12Resource* buffers[kBuffers] = {};
  ID3D12CommandAllocator* allocator = nullptr;
  ID3D12GraphicsCommandList* list = nullptr;
  ID3D12Fence* fence = nullptr;
  HANDLE event = nullptr;
  UINT64 fence_value = 0;
  ID3D12Resource* readback = nullptr;
  D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
  UINT64 readback_size = 0;
  ID3D12InfoQueue* info = nullptr;
  bool debug_layer = false;
  bool software = false;
};

inline void Transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource, D3D12_RESOURCE_STATES before,
                       D3D12_RESOURCE_STATES after) {
  D3D12_RESOURCE_BARRIER barrier{};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition.pResource = resource;
  barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  barrier.Transition.StateBefore = before;
  barrier.Transition.StateAfter = after;
  list->ResourceBarrier(1, &barrier);
}

inline bool Start(HWND hwnd, Gpu* gpu) {
  ID3D12Debug* debug = nullptr;
  if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
    debug->EnableDebugLayer();
    debug->Release();
    gpu->debug_layer = true;
  }
  IDXGIFactory4* factory = nullptr;
  if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
  if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&gpu->device)))) {
    IDXGIAdapter* warp = nullptr;
    if (FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)))) return false;
    const HRESULT hr = D3D12CreateDevice(warp, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&gpu->device));
    warp->Release();
    if (FAILED(hr)) return false;
    gpu->software = true;
  }
  if (SUCCEEDED(gpu->device->QueryInterface(IID_PPV_ARGS(&gpu->info)))) {
    // Keep errors only, so the number of stored messages is the number of errors.
    D3D12_MESSAGE_SEVERITY severities[] = {D3D12_MESSAGE_SEVERITY_CORRUPTION, D3D12_MESSAGE_SEVERITY_ERROR};
    D3D12_INFO_QUEUE_FILTER filter{};
    filter.AllowList.NumSeverities = 2;
    filter.AllowList.pSeverityList = severities;
    gpu->info->PushStorageFilter(&filter);
  }

  D3D12_COMMAND_QUEUE_DESC queue_desc{};
  queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  if (FAILED(gpu->device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&gpu->queue)))) return false;

  DXGI_SWAP_CHAIN_DESC1 desc{};
  desc.Width = kWidth;
  desc.Height = kHeight;
  desc.Scaling = DXGI_SCALING_STRETCH;   // into the window, whatever its size
  desc.Format = kFormat;
  desc.SampleDesc.Count = 1;
  desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  desc.BufferCount = kBuffers;
  desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
  IDXGISwapChain1* swap = nullptr;
  HRESULT hr = factory->CreateSwapChainForHwnd(gpu->queue, hwnd, &desc, nullptr, nullptr, &swap);
  factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
  factory->Release();
  if (FAILED(hr)) return false;
  hr = swap->QueryInterface(IID_PPV_ARGS(&gpu->swap));
  swap->Release();
  if (FAILED(hr)) return false;

  D3D12_DESCRIPTOR_HEAP_DESC heap{};
  heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
  heap.NumDescriptors = kBuffers;
  if (FAILED(gpu->device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&gpu->rtv_heap)))) return false;
  gpu->rtv_size = gpu->device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
  D3D12_CPU_DESCRIPTOR_HANDLE rtv = gpu->rtv_heap->GetCPUDescriptorHandleForHeapStart();
  for (UINT i = 0; i < kBuffers; ++i) {
    if (FAILED(gpu->swap->GetBuffer(i, IID_PPV_ARGS(&gpu->buffers[i])))) return false;
    gpu->device->CreateRenderTargetView(gpu->buffers[i], nullptr, rtv);
    rtv.ptr += gpu->rtv_size;
  }

  if (FAILED(gpu->device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&gpu->allocator)))) return false;
  if (FAILED(gpu->device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, gpu->allocator, nullptr,
                                            IID_PPV_ARGS(&gpu->list)))) {
    return false;
  }
  gpu->list->Close();
  if (FAILED(gpu->device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gpu->fence)))) return false;
  gpu->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (!gpu->event) return false;

  const D3D12_RESOURCE_DESC picture = gpu->buffers[0]->GetDesc();
  gpu->device->GetCopyableFootprints(&picture, 0, 1, 0, &gpu->footprint, nullptr, nullptr, &gpu->readback_size);
  D3D12_HEAP_PROPERTIES heap_properties{};
  heap_properties.Type = D3D12_HEAP_TYPE_READBACK;
  D3D12_RESOURCE_DESC buffer{};
  buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  buffer.Width = gpu->readback_size;
  buffer.Height = 1;
  buffer.DepthOrArraySize = 1;
  buffer.MipLevels = 1;
  buffer.SampleDesc.Count = 1;
  buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  return SUCCEEDED(gpu->device->CreateCommittedResource(&heap_properties, D3D12_HEAP_FLAG_NONE, &buffer,
                                                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                        IID_PPV_ARGS(&gpu->readback)));
}

inline bool Near(unsigned char value, int expected) { return value + 1 >= expected && value <= expected + 1; }

// One frame: clear, present, and every fourth frame count what the frame before held.
inline void Frame(Gpu* gpu, const Counters& counters) {
  const unsigned long long frame = *counters.frames;
  gpu->allocator->Reset();
  gpu->list->Reset(gpu->allocator, nullptr);
  const UINT index = gpu->swap->GetCurrentBackBufferIndex();
  const bool look = frame > 0 && frame % 4 == 0;
  if (look) {
    ID3D12Resource* shown = gpu->buffers[(index + kBuffers - 1) % kBuffers];
    Transition(gpu->list, shown, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = gpu->readback;
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint = gpu->footprint;
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = shown;
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    gpu->list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
    Transition(gpu->list, shown, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
  }
  D3D12_CPU_DESCRIPTOR_HANDLE rtv = gpu->rtv_heap->GetCPUDescriptorHandleForHeapStart();
  rtv.ptr += static_cast<SIZE_T>(index) * gpu->rtv_size;
  Transition(gpu->list, gpu->buffers[index], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
  gpu->list->ClearRenderTargetView(rtv, kClear, 0, nullptr);
  Transition(gpu->list, gpu->buffers[index], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
  gpu->list->Close();
  ID3D12CommandList* lists[] = {gpu->list};
  gpu->queue->ExecuteCommandLists(1, lists);
  gpu->swap->Present(0, 0);

  // Wait for everything given to the queue, including what was added on the way out.
  ++gpu->fence_value;
  gpu->queue->Signal(gpu->fence, gpu->fence_value);
  if (gpu->fence->GetCompletedValue() < gpu->fence_value) {
    gpu->fence->SetEventOnCompletion(gpu->fence_value, gpu->event);
    WaitForSingleObject(gpu->event, 5000);
  }

  if (look) {
    D3D12_RANGE range{0, static_cast<SIZE_T>(gpu->readback_size)};
    void* data = nullptr;
    if (SUCCEEDED(gpu->readback->Map(0, &range, &data))) {
      unsigned long long drawn = 0;
      unsigned long long rect_flat = 0;
      unsigned long long rect_total = 0;
      const float rx = counters.rect[0];
      const float ry = counters.rect[1];
      const float rw = counters.rect[2];
      const float rh = counters.rect[3];
      const auto* base = static_cast<const unsigned char*>(data) + gpu->footprint.Offset;
      for (UINT y = 0; y < gpu->footprint.Footprint.Height; ++y) {
        const unsigned char* row = base + static_cast<size_t>(y) * gpu->footprint.Footprint.RowPitch;
        const bool rect_row = rw > 0 && static_cast<float>(y) >= ry && static_cast<float>(y) < ry + rh;
        for (UINT x = 0; x < gpu->footprint.Footprint.Width; ++x) {
          const unsigned char* p = row + static_cast<size_t>(x) * 4;
          const bool flat = Near(p[0], 51) && Near(p[1], 102) && Near(p[2], 153);
          if (!flat) ++drawn;
          if (rect_row && static_cast<float>(x) >= rx && static_cast<float>(x) < rx + rw) {
            ++rect_total;
            if (flat) ++rect_flat;
          }
        }
      }
      D3D12_RANGE none{0, 0};
      gpu->readback->Unmap(0, &none);
      *counters.drawn_pixels = drawn;
      *counters.rect_flat = rect_flat;
      *counters.rect_total = rect_total;
      *counters.looked = *counters.looked + 1;
    }
  }
  *counters.frames = frame + 1;

  if (gpu->info) {
    const UINT64 stored = gpu->info->GetNumStoredMessages();
    if (stored > 0 && counters.error_text[0] == 0) {
      SIZE_T length = 0;
      gpu->info->GetMessage(0, nullptr, &length);
      std::vector<unsigned char> storage(length);
      auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
      if (length > 0 && SUCCEEDED(gpu->info->GetMessage(0, message, &length)) && message->pDescription) {
        strncpy_s(counters.error_text, counters.error_text_size, message->pDescription, _TRUNCATE);
      }
    }
    *counters.errors = stored;
  }
}

}  // namespace stub_gpu
