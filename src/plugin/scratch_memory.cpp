#include "plugin/scratch_memory.h"

#include <windows.h>

#include <algorithm>
#include <mutex>

#include "plugin/log.h"

namespace bf6d::scratch_memory {
namespace {

std::mutex g_lock;
std::vector<Block> g_blocks;

}  // namespace

uintptr_t Alloc(size_t size, size_t* granted) {
  if (size == 0 || size > kMaxBlock) return 0;
  void* memory = VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  if (!memory) return 0;
  MEMORY_BASIC_INFORMATION info{};
  const size_t whole = VirtualQuery(memory, &info, sizeof(info)) ? info.RegionSize : size;
  const auto address = reinterpret_cast<uintptr_t>(memory);
  std::lock_guard<std::mutex> hold(g_lock);
  g_blocks.push_back({address, whole});
  if (granted) *granted = whole;
  return address;
}

bool Free(uintptr_t address) {
  std::lock_guard<std::mutex> hold(g_lock);
  const auto it = std::find_if(g_blocks.begin(), g_blocks.end(),
                               [address](const Block& b) { return b.address == address; });
  if (it == g_blocks.end()) return false;
  if (!VirtualFree(reinterpret_cast<void*>(address), 0, MEM_RELEASE)) return false;
  g_blocks.erase(it);
  return true;
}

std::vector<Block> List() {
  std::lock_guard<std::mutex> hold(g_lock);
  return g_blocks;
}

void Shutdown() {
  std::lock_guard<std::mutex> hold(g_lock);
  for (const Block& b : g_blocks) {
    log::Line("scratch block left in place: 0x%llX, %llu bytes",
              static_cast<unsigned long long>(b.address), static_cast<unsigned long long>(b.size));
  }
  g_blocks.clear();
}

}  // namespace bf6d::scratch_memory
