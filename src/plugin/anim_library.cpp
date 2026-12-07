#include "plugin/anim_library.h"

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <set>
#include <thread>

#include "core/anim_names.h"
#include "xhook/core/memory.hpp"

namespace bf6d::anim_library {
namespace {

// The supported build (no ASLR: static addresses are run-time ones).
constexpr uint64_t kClipTables[3] = {0x14854C688, 0x14854C670, 0x14854C650};   // at +0x00, +0x20, +0x28
constexpr uintptr_t kEmptyName = 0x149840FA4;   // the name of a clip with none
constexpr uint64_t kDctTable = 0x14854EBE0;      // DCT-compressed animation data
constexpr uintptr_t kName = 0x18;
constexpr uintptr_t kData = 0x40;
constexpr uintptr_t kRate = 0x54;
constexpr uintptr_t kDctFrames = 0x34;

constexpr size_t kPage = 4096;
constexpr size_t kBatchPages = 256;   // pages asked about at once: 1 MB
constexpr size_t kLongestName = 256;
constexpr uint64_t kRestEvery = 64ull << 20;   // after this much read, the thread gives way a moment

struct Region {
  uintptr_t base;
  size_t size;
};

std::mutex g_mutex;   // everything below but the thread's own locals
bool g_supported = false;
std::thread g_thread;
std::atomic<bool> g_running{false};
std::atomic<bool> g_stop{false};
std::atomic<uint64_t> g_planned{0};
std::atomic<uint64_t> g_walked{0};
Status g_status;
std::vector<Clip> g_clips;   // in name order

bool Wanted(const MEMORY_BASIC_INFORMATION& mbi) {
  if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE) return false;
  if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
  return (mbi.Protect & 0xFF) == PAGE_READWRITE;
}

std::vector<Region> Regions(uintptr_t skip_begin, uintptr_t skip_end) {
  std::vector<Region> out;
  SYSTEM_INFO si{};
  GetSystemInfo(&si);
  uintptr_t cursor = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
  const uintptr_t limit = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
  while (cursor < limit) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<const void*>(cursor), &mbi, sizeof(mbi)) != sizeof(mbi)) break;
    const uintptr_t base = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    const uintptr_t end = base + mbi.RegionSize;
    const bool own = base < skip_end && end > skip_begin;
    if (!own && Wanted(mbi)) out.push_back({base, mbi.RegionSize});
    if (end <= cursor) break;
    cursor = end;
  }
  return out;
}

// One clip read from the asset at `asset`, or false when it is not a named clip.
bool ReadClip(uintptr_t asset, Clip* clip) {
  uint64_t tables[2] = {};
  if (!xhook::memory::ReadValue(asset + 0x20, &tables[0]) || !xhook::memory::ReadValue(asset + 0x28, &tables[1])) return false;
  if (tables[0] != kClipTables[1] || tables[1] != kClipTables[2]) return false;
  uintptr_t name = 0;
  if (!xhook::memory::ReadValue(asset + kName, &name) || name == kEmptyName || name < 0x10000) return false;
  char text[kLongestName] = {};
  size_t got = sizeof(text);
  // A name near the end of its page may not have 256 readable bytes after it.
  while (got >= 16 && !xhook::memory::ReadSafe(name, text, got)) got /= 2;
  if (got < 16) return false;
  const void* nul = std::memchr(text, 0, got);
  if (!nul) return false;
  const size_t length = static_cast<size_t>(static_cast<const char*>(nul) - text);
  if (!PlausibleClipName(text, length)) return false;
  clip->asset = asset;
  clip->name.assign(text, length);
  float rate = 0;
  if (xhook::memory::ReadValue(asset + kRate, &rate) && std::isfinite(rate) && rate >= 1.0f && rate <= 240.0f) clip->fps = rate;
  uintptr_t data = 0;
  uint64_t table = 0;
  float frames = 0;
  if (xhook::memory::ReadValue(asset + kData, &data) && data >= 0x10000 && xhook::memory::ReadValue(data, &table) &&
      table == kDctTable && xhook::memory::ReadValue(data + kDctFrames, &frames) && std::isfinite(frames) && frames > 0 &&
      frames < 1.0e6f) {
    clip->frames = frames;
  }
  return true;
}

void Run() {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  const auto started = std::chrono::steady_clock::now();
  const size_t buffer_size = kBatchPages * kPage;
  auto* buffer = static_cast<uint8_t*>(VirtualAlloc(nullptr, buffer_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  std::vector<Region> regions;
  if (buffer) {
    const uintptr_t own = reinterpret_cast<uintptr_t>(buffer);
    regions = Regions(own, own + buffer_size);
  }
  uint64_t planned = 0;
  for (const Region& region : regions) planned += region.size;
  g_planned.store(planned);
  g_walked.store(0);

  std::vector<uintptr_t> found;
  uint64_t read = 0;
  uint64_t since_rest = 0;
  PSAPI_WORKING_SET_EX_INFORMATION pages[kBatchPages];
  for (const Region& region : regions) {
    for (uintptr_t at = region.base; at < region.base + region.size && !g_stop.load(); at += buffer_size) {
      const size_t count = static_cast<size_t>(std::min<uintptr_t>(kBatchPages, (region.base + region.size - at) / kPage));
      g_walked.fetch_add(count * kPage);
      if (count == 0) break;
      for (size_t i = 0; i < count; ++i) {
        pages[i] = {};
        pages[i].VirtualAddress = reinterpret_cast<void*>(at + i * kPage);
      }
      if (!QueryWorkingSetEx(GetCurrentProcess(), pages, static_cast<DWORD>(count * sizeof(pages[0])))) continue;
      // Runs of pages that are in memory now: only those are read.
      for (size_t first = 0; first < count;) {
        if (!pages[first].VirtualAttributes.Valid) {
          ++first;
          continue;
        }
        size_t last = first;
        while (last < count && pages[last].VirtualAttributes.Valid) ++last;
        const uintptr_t run = at + first * kPage;
        const size_t length = (last - first) * kPage;
        if (xhook::memory::ReadSafe(run, buffer, length)) {
          read += length;
          since_rest += length;
          const auto* words = reinterpret_cast<const uint64_t*>(buffer);
          const size_t n = length / sizeof(uint64_t);
          for (size_t w = 0; w < n; ++w) {
            if (words[w] == kClipTables[0]) found.push_back(run + w * sizeof(uint64_t));
          }
        }
        first = last;
      }
      if (since_rest >= kRestEvery) {
        since_rest = 0;
        Sleep(1);
      }
    }
    if (g_stop.load()) break;
  }
  if (buffer) VirtualFree(buffer, 0, MEM_RELEASE);

  std::vector<Clip> clips;
  std::set<std::string> names;
  for (const uintptr_t asset : found) {
    if (g_stop.load()) break;
    Clip clip;
    if (!ReadClip(asset, &clip) || !names.insert(clip.name).second) continue;
    clips.push_back(std::move(clip));
  }
  std::sort(clips.begin(), clips.end(), [](const Clip& a, const Clip& b) { return a.name < b.name; });

  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_stop.load()) {
    g_clips = std::move(clips);
    g_status.done = true;
    g_status.clips = g_clips.size();
    g_status.read_bytes = read;
    g_status.seconds = seconds;
    ++g_status.generation;
  }
  g_running.store(false);
}

void JoinFinished() {
  if (g_thread.joinable() && !g_running.load()) g_thread.join();
}

}  // namespace

void Init(bool supported_build) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_supported = supported_build;
  g_status.supported = supported_build;
}

bool Scan(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_supported) {
    if (error) *error = "not the supported build of the game: its clips cannot be read";
    return false;
  }
  if (g_running.load()) return true;
  JoinFinished();
  g_stop.store(false);
  g_planned.store(0);
  g_walked.store(0);
  g_running.store(true);
  g_thread = std::thread(Run);
  return true;
}

Status Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  Status status = g_status;
  status.scanning = g_running.load();
  if (status.scanning) {
    const uint64_t planned = g_planned.load();
    status.progress = planned ? static_cast<float>(static_cast<double>(g_walked.load()) / static_cast<double>(planned)) : 0.0f;
    status.progress = std::min(1.0f, std::max(0.0f, status.progress));
  }
  return status;
}

std::vector<Clip> Find(const std::string& filter, size_t most, size_t* matching) {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::vector<Clip> out;
  size_t count = 0;
  for (const Clip& clip : g_clips) {
    if (!ClipMatches(clip.name, filter)) continue;
    ++count;
    if (out.size() < most) out.push_back(clip);
  }
  if (matching) *matching = count;
  return out;
}

void Shutdown() {
  g_stop.store(true);
  std::thread thread;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    thread = std::move(g_thread);
  }
  // Not under the lock: the scan takes it once at its end.
  if (thread.joinable()) thread.join();
  g_running.store(false);
}

}  // namespace bf6d::anim_library
