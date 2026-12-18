#include "plugin/seek.h"

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

#include "core/protocol.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::seek {
namespace {

constexpr size_t kPage = 4096;
constexpr size_t kBatchPages = 256;              // pages asked about and read at once: 1 MB
constexpr uint64_t kRestEvery = 64ull << 20;     // after this much read, the thread gives way a moment

struct Region {
  uintptr_t base;
  size_t size;
};

// What one scan works on: one allocation holding the values in its first page and the read
// buffer after it. The scan skips that allocation and the stacks of the thread that started it
// and of its own thread, the only other places a value passes through.
struct Job {
  uint8_t* memory = nullptr;
  size_t size = 0;
  size_t count = 0;
  uintptr_t skip[3][2] = {};
};

std::mutex g_mutex;   // everything below but the atomics
std::thread g_thread;
std::atomic<bool> g_running{false};
std::atomic<bool> g_stop{false};
std::atomic<uint64_t> g_planned{0};
std::atomic<uint64_t> g_walked{0};
Status g_status;
std::vector<std::vector<uintptr_t>> g_hits;   // for each value of g_status.values, in order

bool Wanted(const MEMORY_BASIC_INFORMATION& mbi) {
  if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE) return false;
  if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
  return (mbi.Protect & 0xFF) == PAGE_READWRITE;
}

bool Skipped(uintptr_t base, uintptr_t end, const Job& job) {
  for (const auto& range : job.skip) {
    if (range[1] > range[0] && base < range[1] && end > range[0]) return true;
  }
  return false;
}

std::vector<Region> Regions(const Job& job) {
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
    if (!Skipped(base, end, job) && Wanted(mbi)) out.push_back({base, mbi.RegionSize});
    if (end <= cursor) break;
    cursor = end;
  }
  return out;
}

void Run(Job job) {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  ULONG_PTR stack_begin = 0;
  ULONG_PTR stack_end = 0;
  GetCurrentThreadStackLimits(&stack_begin, &stack_end);
  job.skip[2][0] = stack_begin;
  job.skip[2][1] = stack_end;
  const auto started = std::chrono::steady_clock::now();

  const auto* values = reinterpret_cast<const uint64_t*>(job.memory);
  uint64_t low = values[0];
  uint64_t high = values[0];
  for (size_t k = 1; k < job.count; ++k) {
    low = std::min(low, values[k]);
    high = std::max(high, values[k]);
  }
  uint8_t* buffer = job.memory + kPage;
  const size_t buffer_size = kBatchPages * kPage;

  const std::vector<Region> regions = Regions(job);
  uint64_t planned = 0;
  for (const Region& region : regions) planned += region.size;
  g_planned.store(planned);
  g_walked.store(0);

  std::vector<std::vector<uintptr_t>> hits(job.count);
  uint64_t read = 0;
  uint64_t since_rest = 0;
  PSAPI_WORKING_SET_EX_INFORMATION pages[kBatchPages];
  for (const Region& region : regions) {
    for (uintptr_t at = region.base; at < region.base + region.size && !g_stop.load(); at += buffer_size) {
      const size_t count = static_cast<size_t>(std::min<uintptr_t>(kBatchPages, (region.base + region.size - at) / kPage));
      if (count == 0) break;
      g_walked.fetch_add(count * kPage);
      for (size_t i = 0; i < count; ++i) {
        pages[i] = {};
        pages[i].VirtualAddress = reinterpret_cast<void*>(at + i * kPage);
      }
      if (!QueryWorkingSetEx(GetCurrentProcess(), pages, static_cast<DWORD>(count * sizeof(pages[0])))) continue;
      // Runs of pages in memory now: only those are read.
      for (size_t first = 0; first < count;) {
        if (!pages[first].VirtualAttributes.Valid) {
          ++first;
          continue;
        }
        size_t last = first;
        while (last < count && pages[last].VirtualAttributes.Valid) ++last;
        const uintptr_t run = at + first * kPage;
        const size_t length = (last - first) * kPage;
        if (kinhook::memory::ReadSafe(run, buffer, length)) {
          read += length;
          since_rest += length;
          const auto* words = reinterpret_cast<const uint64_t*>(buffer);
          const size_t n = length / sizeof(uint64_t);
          for (size_t w = 0; w < n; ++w) {
            const uint64_t word = words[w];
            if (word - low > high - low) continue;   // most words: one compare
            for (size_t k = 0; k < job.count; ++k) {
              if (word == values[k] && hits[k].size() < kMaxHits) hits[k].push_back(run + w * sizeof(uint64_t));
            }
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
  low = high = 0;
  SecureZeroMemory(job.memory, job.size);
  VirtualFree(job.memory, 0, MEM_RELEASE);

  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_hits = std::move(hits);
    g_status.counts.clear();
    for (const auto& list : g_hits) g_status.counts.push_back(list.size());
    g_status.read_bytes = read;
    g_status.seconds = seconds;
    g_status.done = !g_stop.load();
  }
  g_running.store(false);
}

}  // namespace

bool Start(const std::vector<std::string>& values, std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_running.load()) {
    if (error) *error = "a scan is running: seek state, or seek stop";
    return false;
  }
  if (values.empty() || values.size() > kMaxValues) {
    if (error) *error = "seek 1 to 16 values at once";
    return false;
  }
  if (g_thread.joinable()) g_thread.join();

  Job job;
  job.size = kPage + kBatchPages * kPage;
  job.memory = static_cast<uint8_t*>(VirtualAlloc(nullptr, job.size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!job.memory) {
    if (error) *error = "out of memory";
    return false;
  }
  // Parsed straight into the skipped page: no binary copy of a value is left anywhere else.
  auto* parsed = reinterpret_cast<uint64_t*>(job.memory);
  for (size_t k = 0; k < values.size(); ++k) {
    if (!protocol::ParseU64(values[k], &parsed[k]) || parsed[k] == 0) {
      SecureZeroMemory(job.memory, kPage);
      VirtualFree(job.memory, 0, MEM_RELEASE);
      if (error) *error = "values are nonzero numbers (hex with 0x, or decimal)";
      return false;
    }
  }
  job.count = values.size();
  const uintptr_t memory = reinterpret_cast<uintptr_t>(job.memory);
  job.skip[0][0] = memory;
  job.skip[0][1] = memory + job.size;
  ULONG_PTR stack_begin = 0;
  ULONG_PTR stack_end = 0;
  GetCurrentThreadStackLimits(&stack_begin, &stack_end);
  job.skip[1][0] = stack_begin;
  job.skip[1][1] = stack_end;

  g_status = Status{};
  g_status.values = values;
  g_hits.clear();
  g_stop.store(false);
  g_planned.store(0);
  g_walked.store(0);
  g_running.store(true);
  g_thread = std::thread(Run, job);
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
  } else if (status.done) {
    status.progress = 1.0f;
  }
  return status;
}

bool Hits(const std::string& value, size_t most, std::vector<uintptr_t>* hits, size_t* total) {
  uint64_t wanted = 0;
  if (!protocol::ParseU64(value, &wanted) || wanted == 0) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_running.load()) return false;
  for (size_t k = 0; k < g_status.values.size() && k < g_hits.size(); ++k) {
    uint64_t asked = 0;
    if (!protocol::ParseU64(g_status.values[k], &asked) || asked != wanted) continue;
    const std::vector<uintptr_t>& list = g_hits[k];
    if (total) *total = list.size();
    if (hits) hits->assign(list.begin(), list.begin() + static_cast<ptrdiff_t>(std::min(most, list.size())));
    return true;
  }
  return false;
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

}  // namespace bf6d::seek
