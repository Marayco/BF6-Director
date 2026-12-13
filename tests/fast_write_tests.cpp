#include "core/fast_write.h"

#include <cstdio>
#include <cstdint>

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const char* what) {
  ++g_checks;
  if (ok) return;
  ++g_failures;
  std::fprintf(stderr, "FAIL: %s\n", what);
}

}  // namespace

int main() {
  // 1. Resident read/write memory succeeds.
  float target = 1.0f;
  const float want = 42.5f;
  Check(bf6d::WriteFast(reinterpret_cast<uintptr_t>(&target), &want, sizeof(want)),
        "writes resident stack float");
  Check(target == 42.5f, "stack float updated");

  // 2. Invalid addresses and null buffers are rejected cleanly.
  Check(!bf6d::WriteFast(0, &want, sizeof(want)), "rejects null address");
  Check(!bf6d::WriteFast(0x10, &want, sizeof(want)), "rejects unmapped low address");
  Check(!bf6d::WriteFast(reinterpret_cast<uintptr_t>(&target), nullptr, sizeof(want)),
        "rejects null source");
  Check(!bf6d::WriteFast(reinterpret_cast<uintptr_t>(&target), &want, 0),
        "rejects zero size");

  // 3. Two-page allocation: test RW, RO rejection, cross-page boundary, and untouched page fallback.
  constexpr size_t kPage = 4096;
  auto* mem = static_cast<uint8_t*>(VirtualAlloc(nullptr, kPage * 3, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  Check(mem != nullptr, "VirtualAlloc succeeded");
  if (mem) {
    // Untouched freshly committed page (not yet in working set -> falls back to VirtualQuery).
    const uint32_t fresh = 0x12345678u;
    Check(bf6d::WriteFast(reinterpret_cast<uintptr_t>(mem + kPage * 2 + 16), &fresh, sizeof(fresh)),
          "writes non-resident committed page via fallback");
    uint32_t read_fresh = 0;
    std::memcpy(&read_fresh, mem + kPage * 2 + 16, sizeof(read_fresh));
    Check(read_fresh == fresh, "non-resident page holds written value");

    // Touch page 0 and page 1 so both are resident, then test cross-page RW write.
    mem[kPage - 2] = 0;
    mem[kPage] = 0;
    const uint32_t across = 0xAABBCCDDu;
    Check(bf6d::WriteFast(reinterpret_cast<uintptr_t>(mem + kPage - 2), &across, sizeof(across)),
          "writes across two resident RW pages");
    uint32_t read_across = 0;
    std::memcpy(&read_across, mem + kPage - 2, sizeof(read_across));
    Check(read_across == across, "cross-page RW value matches");

    // Flip page 1 to PAGE_READONLY: both direct write and cross-page RW->RO write must fail.
    DWORD old_protect = 0;
    Check(VirtualProtect(mem + kPage, kPage, PAGE_READONLY, &old_protect) != 0, "VirtualProtect RO");
    const uint32_t blocked = 0xDEADBEEFu;
    Check(!bf6d::WriteFast(reinterpret_cast<uintptr_t>(mem + kPage + 8), &blocked, sizeof(blocked)),
          "rejects PAGE_READONLY page");
    Check(!bf6d::WriteFast(reinterpret_cast<uintptr_t>(mem + kPage - 2), &blocked, sizeof(blocked)),
          "rejects RW-to-RO cross-page write");
    std::memcpy(&read_across, mem + kPage - 2, sizeof(read_across));
    Check(read_across == across, "RW page untouched after rejected cross-page write");

    // Flip page 1 to PAGE_NOACCESS: rejected cleanly.
    Check(VirtualProtect(mem + kPage, kPage, PAGE_NOACCESS, &old_protect) != 0, "VirtualProtect NOACCESS");
    Check(!bf6d::WriteFast(reinterpret_cast<uintptr_t>(mem + kPage + 8), &blocked, sizeof(blocked)),
          "rejects PAGE_NOACCESS page");

    VirtualFree(mem, 0, MEM_RELEASE);
  }

  if (g_failures > 0) {
    std::fprintf(stderr, "FAIL fast_write_tests (%d of %d checks failed)\n", g_failures, g_checks);
    return 1;
  }
  std::printf("PASS fast_write_tests (%d checks)\n", g_checks);
  return 0;
}
