#include "core/pass_thunk.h"

#include <cstring>
#include <initializer_list>

namespace bf6d {
namespace {

class Writer {
 public:
  explicit Writer(uint8_t* out) : out_(out) {}

  void Bytes(std::initializer_list<uint8_t> bytes) {
    for (const uint8_t b : bytes) out_[size_++] = b;
  }
  void U64(uint64_t value) {
    std::memcpy(out_ + size_, &value, sizeof(value));
    size_ += sizeof(value);
  }
  size_t size() const { return size_; }

 private:
  uint8_t* out_;
  size_t size_ = 0;
};

// movdqu between xmm0..3 and [rsp + 0x20 + 16 * n]. `load` picks the direction.
void Xmm(Writer* w, bool load) {
  for (uint8_t n = 0; n < 4; ++n) {
    w->Bytes({0xF3, 0x0F, static_cast<uint8_t>(load ? 0x6F : 0x7F), static_cast<uint8_t>(0x44 | (n << 3)), 0x24,
              static_cast<uint8_t>(0x20 + 0x10 * n)});
  }
}

}  // namespace

size_t WritePassThunk(uint8_t* out, PassCallback callback, void* context, uint64_t original) {
  Writer w(out);
  // Entered like the function it stands for: the return address is on the stack, so the
  // stack is 8 off a 16-byte boundary. Four pushes keep that; the 0x68 below restores the
  // boundary and holds the callee's 0x20 of home space and the four xmm registers.
  w.Bytes({0x51});                    // push rcx
  w.Bytes({0x52});                    // push rdx
  w.Bytes({0x41, 0x50});              // push r8
  w.Bytes({0x41, 0x51});              // push r9
  w.Bytes({0x48, 0x83, 0xEC, 0x68});  // sub rsp, 0x68
  Xmm(&w, false);                     // movdqu [rsp+0x20+16n], xmm0..3
  w.Bytes({0x48, 0x89, 0xCA});        // mov rdx, rcx        the first argument of the call
  w.Bytes({0x48, 0xB9});              // mov rcx, context
  w.U64(reinterpret_cast<uint64_t>(context));
  w.Bytes({0x48, 0xB8});              // mov rax, callback
  w.U64(reinterpret_cast<uint64_t>(callback));
  w.Bytes({0xFF, 0xD0});              // call rax
  Xmm(&w, true);                      // movdqu xmm0..3, [rsp+0x20+16n]
  w.Bytes({0x48, 0x83, 0xC4, 0x68});  // add rsp, 0x68
  w.Bytes({0x41, 0x59});              // pop r9
  w.Bytes({0x41, 0x58});              // pop r8
  w.Bytes({0x5A});                    // pop rdx
  w.Bytes({0x59});                    // pop rcx
  // rax carries no argument, so it is free to hold the way on.
  w.Bytes({0x48, 0xB8});              // mov rax, original
  w.U64(original);
  w.Bytes({0xFF, 0xE0});              // jmp rax
  return w.size();
}

}  // namespace bf6d
