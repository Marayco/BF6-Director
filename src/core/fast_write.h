#pragma once

// Fast safe writes for hot plugin loops (camera matrix, vehicle motion machine
// parameters, animation clocks, world time). Uses K32QueryWorkingSetEx to
// verify resident writable pages without triggering VirtualQuery's full region
// walks across Frostbite's multi-gigabyte heaps, with VirtualQuery + SEH
// fallback for non-resident pages or large spans.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <limits>

namespace bf6d {
namespace fast_write_detail {

inline bool IsWritableProtect(DWORD protect) noexcept {
  if (protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
  switch (protect & 0xFFu) {
    case PAGE_READWRITE:
    case PAGE_WRITECOPY:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY:
      return true;
    default:
      return false;
  }
}

inline bool CheckRegionWritable(uintptr_t address, size_t size) noexcept {
  if (!address || !size || size - 1 > (std::numeric_limits<uintptr_t>::max)() - address) {
    return false;
  }
  const uintptr_t last = address + size - 1;
  for (uintptr_t cursor = address;;) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<const void*>(cursor), &mbi, sizeof(mbi)) != sizeof(mbi) ||
        mbi.State != MEM_COMMIT || !IsWritableProtect(mbi.Protect)) {
      return false;
    }
    const auto begin = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    if (cursor < begin || cursor - begin >= mbi.RegionSize) return false;
    const size_t remaining = mbi.RegionSize - (cursor - begin);
    if (remaining > last - cursor) return true;
    cursor += remaining;
  }
}

inline bool WritableSpanFast(uintptr_t address, size_t size) noexcept {
  if (!address || !size || size - 1 > (std::numeric_limits<uintptr_t>::max)() - address) {
    return false;
  }
  constexpr uintptr_t kPageSize = 4096;
  constexpr size_t kFastPageLimit = 16;
  const uintptr_t first = address & ~(kPageSize - 1);
  const uintptr_t last = (address + size - 1) & ~(kPageSize - 1);
  const size_t count = static_cast<size_t>((last - first) / kPageSize + 1);
  if (count > kFastPageLimit) {
    return CheckRegionWritable(address, size);
  }
  std::array<PSAPI_WORKING_SET_EX_INFORMATION, kFastPageLimit> pages{};
  for (size_t i = 0; i < count; ++i) {
    pages[i].VirtualAddress = reinterpret_cast<void*>(first + i * kPageSize);
  }
  if (!K32QueryWorkingSetEx(GetCurrentProcess(), pages.data(),
                            static_cast<DWORD>(count * sizeof(pages[0])))) {
    return CheckRegionWritable(address, size);
  }
  for (size_t i = 0; i < count; ++i) {
    const auto& attr = pages[i].VirtualAttributes;
    if (!attr.Valid) return CheckRegionWritable(address, size);
    if (attr.Bad || !IsWritableProtect(static_cast<DWORD>(attr.Win32Protection))) {
      return false;
    }
  }
  return true;
}

inline int FaultFilter(DWORD code) noexcept {
  return (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR)
             ? EXCEPTION_EXECUTE_HANDLER
             : EXCEPTION_CONTINUE_SEARCH;
}

// Keep SEH inside a no-RAII leaf function so /EHsc callers retain normal locks.
inline __declspec(noinline) bool GuardedCopy(void* dst, const void* src, size_t size) noexcept {
  __try {
    std::memcpy(dst, src, size);
    return true;
  } __except (FaultFilter(GetExceptionCode())) {
    return false;
  }
}

}  // namespace fast_write_detail

inline bool WriteFast(uintptr_t address, const void* in, size_t size) noexcept {
  const auto src = reinterpret_cast<uintptr_t>(in);
  if (!src || !size || size - 1 > (std::numeric_limits<uintptr_t>::max)() - src) {
    return false;
  }
  if (!fast_write_detail::WritableSpanFast(address, size)) return false;
  return fast_write_detail::GuardedCopy(reinterpret_cast<void*>(address), in, size);
}

}  // namespace bf6d
