#include "core/update_gate.h"

#include <cstring>

namespace bf6d {
namespace {

// The gate (version 2), 91 bytes:
//    0  48 8B 81 <part_at>            mov rax, [rcx + part_at]       the part
//    7  48 85 C0                      test rax, rax
//   10  74 15                         jz skip
//   12  83 B8 <index_at> FF           cmp dword [rax + index_at], -1  out of its world
//   19  74 0C                         je skip
//   21  48 B8 <original>              mov rax, original
//   31  FF E0                         jmp rax                        the stack and all but rax and the flags as they came
//   33  0F 31                  skip:  rdtsc
//   35  48 C1 E2 20                   shl rdx, 32
//   39  48 09 C2                      or rdx, rax
//   42  49 89 D0                      mov r8, rdx                    when
//   45  48 B8 <counters>              mov rax, counters
//   55  F0 48 FF 00                   lock inc qword [rax]           skipped
//   59  48 89 48 08                   mov [rax + 8], rcx             last
//   63  48 8B 14 24                   mov rdx, [rsp]
//   67  48 89 50 10                   mov [rax + 16], rdx            caller: the return address
//   71  65 48 8B 14 25 48 00 00 00    mov rdx, gs:[0x48]
//   80  48 89 50 18                   mov [rax + 24], rdx            thread: the TEB's thread id
//   84  4C 89 40 20                   mov [rax + 32], r8             tsc
//   88  31 C0                         xor eax, eax
//   90  C3                            ret
// On the way to the update only rax and the flags change, both free for a callee to change. The skip
// returns in the update's place, so it may also change rdx and r8 (volatile in the x64 convention; the
// game reaches the update only through pointers, so its callers assume nothing more).
//
// Version 1 (54 bytes) was the same up to `skip:`, which then held only the counters' address, the
// increment and the last component (counters at 35).
struct Fixed {
  size_t at;
  uint8_t bytes[40];
  size_t count;
};

struct Layout {
  int version;
  size_t length;
  size_t counters_at;
  const Fixed* fixed;
  size_t fixed_count;
};

constexpr size_t kPartAtOffset = 3, kIndexAtOffset = 14, kOriginalOffset = 23;

constexpr Fixed kFixed2[] = {
    {0, {0x48, 0x8B, 0x81}, 3},
    {7, {0x48, 0x85, 0xC0, 0x74, 0x15, 0x83, 0xB8}, 7},
    {18, {0xFF, 0x74, 0x0C, 0x48, 0xB8}, 5},
    {31, {0xFF, 0xE0, 0x0F, 0x31, 0x48, 0xC1, 0xE2, 0x20, 0x48, 0x09, 0xC2, 0x49, 0x89, 0xD0, 0x48, 0xB8}, 16},
    {55, {0xF0, 0x48, 0xFF, 0x00, 0x48, 0x89, 0x48, 0x08, 0x48, 0x8B, 0x14, 0x24, 0x48, 0x89, 0x50, 0x10, 0x65, 0x48,
          0x8B, 0x14, 0x25, 0x48, 0x00, 0x00, 0x00, 0x48, 0x89, 0x50, 0x18, 0x4C, 0x89, 0x40, 0x20, 0x31, 0xC0, 0xC3},
     36},
};

constexpr Fixed kFixed1[] = {
    {0, {0x48, 0x8B, 0x81}, 3},
    {7, {0x48, 0x85, 0xC0, 0x74, 0x15, 0x83, 0xB8}, 7},
    {18, {0xFF, 0x74, 0x0C, 0x48, 0xB8}, 5},
    {31, {0xFF, 0xE0, 0x48, 0xB8}, 4},
    {43, {0xF0, 0x48, 0xFF, 0x00, 0x48, 0x89, 0x48, 0x08, 0x31, 0xC0, 0xC3}, 11},
};

constexpr Layout kLayouts[] = {
    {2, 91, 47, kFixed2, sizeof(kFixed2) / sizeof(kFixed2[0])},
    {1, 54, 35, kFixed1, sizeof(kFixed1) / sizeof(kFixed1[0])},
};
constexpr const Layout& kNewest = kLayouts[0];

void Put32(uint8_t* at, uint32_t value) { std::memcpy(at, &value, sizeof(value)); }
void Put64(uint8_t* at, uint64_t value) { std::memcpy(at, &value, sizeof(value)); }

bool Matches(const uint8_t* code, size_t size, const Layout& layout) {
  if (size < layout.length) return false;
  for (size_t i = 0; i < layout.fixed_count; ++i) {
    const Fixed& fixed = layout.fixed[i];
    if (std::memcmp(code + fixed.at, fixed.bytes, fixed.count) != 0) return false;
  }
  return true;
}

}  // namespace

size_t WriteUpdateGate(uint8_t* out, uint64_t original, uint32_t part_at, uint32_t index_at,
                       UpdateGateCounters* counters) {
  static_assert(91 <= kUpdateGateSize, "the gate fits the room kept for it");
  static_assert(kUpdateGateVersion == 2, "WriteUpdateGate writes the newest layout");
  for (size_t i = 0; i < kNewest.fixed_count; ++i) {
    const Fixed& fixed = kNewest.fixed[i];
    std::memcpy(out + fixed.at, fixed.bytes, fixed.count);
  }
  Put32(out + kPartAtOffset, part_at);
  Put32(out + kIndexAtOffset, index_at);
  Put64(out + kOriginalOffset, original);
  Put64(out + kNewest.counters_at, reinterpret_cast<uint64_t>(counters));
  return kNewest.length;
}

bool ReadUpdateGate(const uint8_t* code, size_t size, uint64_t* original, UpdateGateCounters** counters,
                    uint32_t* part_at, uint32_t* index_at, int* version) {
  if (!code) return false;
  for (const Layout& layout : kLayouts) {
    if (!Matches(code, size, layout)) continue;
    uint64_t counters_address = 0;
    if (original) std::memcpy(original, code + kOriginalOffset, sizeof(*original));
    std::memcpy(&counters_address, code + layout.counters_at, sizeof(counters_address));
    if (counters) *counters = reinterpret_cast<UpdateGateCounters*>(counters_address);
    if (part_at) std::memcpy(part_at, code + kPartAtOffset, sizeof(*part_at));
    if (index_at) std::memcpy(index_at, code + kIndexAtOffset, sizeof(*index_at));
    if (version) *version = layout.version;
    return true;
  }
  return false;
}

namespace {

// MotionMachineBody::slot14 (IsActive, 0x143C2CC50) gate, 153 bytes:
//    0  48 85 C9                         test rcx, rcx
//    3  74 5A                            jz skip (95)
//    5  83 B9 68 1E 00 00 00             cmp dword [rcx + 0x1E68], 0
//   12  7C 16                            jl fallback (36)
//   14  48 83 B9 B0 17 00 00 00          cmp qword [rcx + 0x17B0], 0
//   22  74 47                            jz skip (95)
//   24  48 83 B9 58 1E 00 00 00          cmp qword [rcx + 0x1E58], 0
//   32  74 3D                            jz skip (95)
//   34  EB 2F                            jmp pass (83)
//   36  48 8B 91 C0 12 00 00  fallback:  mov rdx, [rcx + 0x12C0]
//   43  48 85 D2                         test rdx, rdx
//   46  74 2F                            jz skip (95)
//   48  48 8B 42 30                      mov rax, [rdx + 0x30]
//   52  48 85 C0                         test rax, rax
//   55  74 26                            jz skip (95)
//   57  48 8B 40 28                      mov rax, [rax + 0x28]
//   61  48 85 C0                         test rax, rax
//   64  74 1D                            jz skip (95)
//   66  48 83 B8 68 0C 00 00 00          cmp qword [rax + 0x0C68], 0
//   74  74 13                            jz skip (95)
//   76  48 83 7A 38 00                   cmp qword ptr [rdx + 0x38], 0
//   81  74 0C                            jz skip (95)
//   83  48 B8 <original>          pass:  mov rax, original
//   93  FF E0                            jmp rax
//   95  0F 31                     skip:  rdtsc
//   97  48 C1 E2 20                      shl rdx, 32
//  101  48 09 C2                         or rdx, rax
//  104  49 89 D0                         mov r8, rdx
//  107  48 B8 <counters>                 mov rax, counters
//  117  F0 48 FF 00                      lock inc qword [rax]
//  121  48 89 48 08                      mov [rax + 8], rcx
//  125  48 8B 14 24                      mov rdx, [rsp]
//  129  48 89 50 10                      mov [rax + 16], rdx
//  133  65 48 8B 14 25 48 00 00 00       mov rdx, gs:[0x48]
//  142  48 89 50 18                      mov [rax + 24], rdx
//  146  4C 89 40 20                      mov [rax + 32], r8
//  150  31 C0                            xor eax, eax
//  152  C3                               ret
constexpr size_t kBodyGateLength = 153;
constexpr size_t kBodyOriginalOffset = 85;
constexpr size_t kBodyCountersOffset = 109;

constexpr uint8_t kBodyHead[85] = {
    0x48, 0x85, 0xC9,                                      // test rcx, rcx
    0x74, 0x5A,                                            // jz skip
    0x83, 0xB9, 0x68, 0x1E, 0x00, 0x00, 0x00,              // cmp dword [rcx+0x1E68], 0
    0x7C, 0x16,                                            // jl fallback
    0x48, 0x83, 0xB9, 0xB0, 0x17, 0x00, 0x00, 0x00,        // cmp qword [rcx+0x17B0], 0
    0x74, 0x47,                                            // jz skip
    0x48, 0x83, 0xB9, 0x58, 0x1E, 0x00, 0x00, 0x00,        // cmp qword [rcx+0x1E58], 0
    0x74, 0x3D,                                            // jz skip
    0xEB, 0x2F,                                            // jmp pass
    0x48, 0x8B, 0x91, 0xC0, 0x12, 0x00, 0x00,              // fallback: mov rdx, [rcx+0x12C0]
    0x48, 0x85, 0xD2,                                      // test rdx, rdx
    0x74, 0x2F,                                            // jz skip
    0x48, 0x8B, 0x42, 0x30,                                // mov rax, [rdx+0x30]
    0x48, 0x85, 0xC0,                                      // test rax, rax
    0x74, 0x26,                                            // jz skip
    0x48, 0x8B, 0x40, 0x28,                                // mov rax, [rax+0x28]
    0x48, 0x85, 0xC0,                                      // test rax, rax
    0x74, 0x1D,                                            // jz skip
    0x48, 0x83, 0xB8, 0x68, 0x0C, 0x00, 0x00, 0x00,        // cmp qword [rax+0x0C68], 0
    0x74, 0x13,                                            // jz skip
    0x48, 0x83, 0x7A, 0x38, 0x00,                          // cmp qword [rdx+0x38], 0
    0x74, 0x0C,                                            // jz skip
    0x48, 0xB8,                                            // pass: mov rax, <original>
};

constexpr uint8_t kBodyMiddle[16] = {
    0xFF, 0xE0,                                            // jmp rax
    0x0F, 0x31,                                            // skip: rdtsc
    0x48, 0xC1, 0xE2, 0x20,                                // shl rdx, 32
    0x48, 0x09, 0xC2,                                      // or rdx, rax
    0x49, 0x89, 0xD0,                                      // mov r8, rdx
    0x48, 0xB8,                                            // mov rax, <counters>
};

constexpr uint8_t kBodyTail[36] = {
    0xF0, 0x48, 0xFF, 0x00,                                // lock inc qword [rax]
    0x48, 0x89, 0x48, 0x08,                                // mov [rax+8], rcx
    0x48, 0x8B, 0x14, 0x24,                                // mov rdx, [rsp]
    0x48, 0x89, 0x50, 0x10,                                // mov [rax+16], rdx
    0x65, 0x48, 0x8B, 0x14, 0x25, 0x48, 0x00, 0x00, 0x00,  // mov rdx, gs:[0x48]
    0x48, 0x89, 0x50, 0x18,                                // mov [rax+24], rdx
    0x4C, 0x89, 0x40, 0x20,                                // mov [rax+32], r8
    0x31, 0xC0,                                            // xor eax, eax
    0xC3,                                                  // ret
};

}  // namespace

size_t WriteBodyActiveGate(uint8_t* out, uint64_t original, UpdateGateCounters* counters) {
  static_assert(kBodyGateLength <= kBodyGateSize, "body active gate fits the room kept for it");
  std::memcpy(out, kBodyHead, sizeof(kBodyHead));
  Put64(out + kBodyOriginalOffset, original);
  std::memcpy(out + 93, kBodyMiddle, sizeof(kBodyMiddle));
  Put64(out + kBodyCountersOffset, reinterpret_cast<uint64_t>(counters));
  std::memcpy(out + 117, kBodyTail, sizeof(kBodyTail));
  return kBodyGateLength;
}

bool ReadBodyActiveGate(const uint8_t* code, size_t size, uint64_t* original, UpdateGateCounters** counters) {
  if (!code || size < kBodyGateLength) return false;
  if (std::memcmp(code, kBodyHead, sizeof(kBodyHead)) != 0) return false;
  if (std::memcmp(code + 93, kBodyMiddle, sizeof(kBodyMiddle)) != 0) return false;
  if (std::memcmp(code + 117, kBodyTail, sizeof(kBodyTail)) != 0) return false;
  if (original) std::memcpy(original, code + kBodyOriginalOffset, sizeof(*original));
  uint64_t counters_address = 0;
  std::memcpy(&counters_address, code + kBodyCountersOffset, sizeof(counters_address));
  if (counters) *counters = reinterpret_cast<UpdateGateCounters*>(counters_address);
  return true;
}

}  // namespace bf6d
