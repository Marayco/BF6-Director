#include "core/handler_gate.h"

#include <cstring>

namespace bf6d {
namespace {

// The gate, 53 bytes of code:
//    0  48 83 EC 28                   sub rsp, 0x28                  16-byte aligned at the call, home space
//    4  49 BA <words>                 mov r10, words
//   14  F0 49 FF 42 08                lock inc qword [r10 + 8]       in_flight: counted in (a full barrier)
//   19  49 8B 02                      mov rax, [r10]                 the handler, read after the count
//   22  48 85 C0                      test rax, rax
//   25  74 04                         jz closed
//   27  FF D0                         call rax                       rcx: the EXCEPTION_POINTERS as they came
//   29  EB 02                         jmp done
//   31  31 C0                 closed: xor eax, eax                   EXCEPTION_CONTINUE_SEARCH
//   33  49 BA <words>         done:   mov r10, words
//   43  F0 49 FF 4A 08                lock dec qword [r10 + 8]       counted out, after the handler returned
//   48  48 83 C4 28                   add rsp, 0x28
//   52  C3                            ret                            eax: the answer
// It changes only rax, rcx (by the call), r10 and the flags, and what the handler may change.
//
// Then, at 56, its unwind data (UNWIND_INFO, version 1): a prolog of 4 bytes with one code, at 4
// UWOP_ALLOC_SMALL of (4 + 1) * 8 = 0x28, and a slot of padding to an even count. At 64 its function
// entry (RUNTIME_FUNCTION): begin 0, end 53, unwind data 56, relative to the gate's start. The epilog
// (add rsp, then ret) is the form the unwinder knows without being told.
constexpr uint8_t kCode[] = {
    0x48, 0x83, 0xEC, 0x28,                                     // sub rsp, 0x28
    0x49, 0xBA, 0, 0, 0, 0, 0, 0, 0, 0,                         // mov r10, words
    0xF0, 0x49, 0xFF, 0x42, 0x08,                               // lock inc qword [r10 + 8]
    0x49, 0x8B, 0x02,                                           // mov rax, [r10]
    0x48, 0x85, 0xC0,                                           // test rax, rax
    0x74, 0x04,                                                 // jz closed
    0xFF, 0xD0,                                                 // call rax
    0xEB, 0x02,                                                 // jmp done
    0x31, 0xC0,                                                 // closed: xor eax, eax
    0x49, 0xBA, 0, 0, 0, 0, 0, 0, 0, 0,                         // done: mov r10, words
    0xF0, 0x49, 0xFF, 0x4A, 0x08,                               // lock dec qword [r10 + 8]
    0x48, 0x83, 0xC4, 0x28,                                     // add rsp, 0x28
    0xC3,                                                       // ret
};
constexpr size_t kCodeLength = sizeof(kCode);
constexpr size_t kWordsAt[] = {6, 35};

constexpr size_t kUnwindAt = 56;
constexpr uint8_t kUnwind[] = {
    0x01,        // version 1, no flags
    0x04,        // prolog of 4 bytes
    0x01,        // one unwind code
    0x00,        // no frame register
    0x04, 0x42,  // at 4: UWOP_ALLOC_SMALL (2), op info 4: 0x28 bytes
    0x00, 0x00,  // padding to an even count of codes
};

constexpr size_t kLength = kHandlerGateFunctionAt + 3 * sizeof(uint32_t);

void Put32(uint8_t* at, uint32_t value) { std::memcpy(at, &value, sizeof(value)); }
void Put64(uint8_t* at, uint64_t value) { std::memcpy(at, &value, sizeof(value)); }

}  // namespace

size_t WriteHandlerGate(uint8_t* out, HandlerGateWords* words) {
  static_assert(kCodeLength == 53, "the gate's code is as laid out above");
  static_assert(kCodeLength <= kUnwindAt && kUnwindAt % 4 == 0, "the unwind data follows the code, 4-byte aligned");
  static_assert(kUnwindAt + sizeof(kUnwind) <= kHandlerGateFunctionAt && kHandlerGateFunctionAt % 4 == 0,
                "the function entry follows the unwind data, 4-byte aligned");
  static_assert(kLength <= kHandlerGateSize, "the gate fits the room kept for it");
  std::memset(out, 0xCC, kLength);
  std::memcpy(out, kCode, kCodeLength);
  for (size_t at : kWordsAt) Put64(out + at, reinterpret_cast<uint64_t>(words));
  std::memcpy(out + kUnwindAt, kUnwind, sizeof(kUnwind));
  Put32(out + kHandlerGateFunctionAt, 0);
  Put32(out + kHandlerGateFunctionAt + 4, static_cast<uint32_t>(kCodeLength));
  Put32(out + kHandlerGateFunctionAt + 8, static_cast<uint32_t>(kUnwindAt));
  return kLength;
}

// One page of code and one of words, both kept for good. The gate's unwind data is registered for
// good too, so a stack walk through it (a fault in the handler, a crash dump) finds its caller.
bool VectoredGate::Make() {
  if (code_) return true;
  auto* block = static_cast<uint8_t*>(VirtualAlloc(nullptr, 2 * 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!block) return false;
  std::memset(block, 0xCC, 4096);
  auto* words = reinterpret_cast<HandlerGateWords*>(block + 4096);
  WriteHandlerGate(block, words);
  DWORD old = 0;
  if (!VirtualProtect(block, 4096, PAGE_EXECUTE_READ, &old)) {
    VirtualFree(block, 0, MEM_RELEASE);   // never called: nothing can be in it
    return false;
  }
  FlushInstructionCache(GetCurrentProcess(), block, 4096);
  RtlAddFunctionTable(reinterpret_cast<PRUNTIME_FUNCTION>(block + kHandlerGateFunctionAt), 1,
                      reinterpret_cast<DWORD64>(block));
  code_ = block;
  words_ = words;
  return true;
}

bool VectoredGate::Install(PVECTORED_EXCEPTION_HANDLER handler, bool first) {
  Uninstall();
  if (!handler || !Make()) return false;
  InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&words_->handler),
                        static_cast<LONG64>(reinterpret_cast<uintptr_t>(handler)));
  registration_ = AddVectoredExceptionHandler(first ? 1 : 0, reinterpret_cast<PVECTORED_EXCEPTION_HANDLER>(code_));
  if (!registration_) {
    Uninstall();
    return false;
  }
  return true;
}

void VectoredGate::Uninstall() {
  if (!words_) return;
  // Closed (a full barrier): a call that comes into the gate from now on reads it closed and leaves
  // without reaching the handler.
  InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&words_->handler), 0);
  if (registration_) {
    RemoveVectoredExceptionHandler(registration_);
    registration_ = nullptr;
  }
  // A call counted in before the close may still be in the handler: wait for it, however long it
  // takes. Once the count reads 0 no thread is in the handler by this way, and one still on its way
  // into the gate finds it closed.
  while (words_->in_flight != 0) Sleep(1);
}

}  // namespace bf6d
