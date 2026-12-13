#include "core/machine_params.h"

#include <cstring>

namespace bf6d {

namespace {

template <typename T>
bool ReadValue(MachineRead read, uintptr_t address, T* out) {
  return address >= 0x10000 && read(address, out, sizeof(T));
}

bool KindOfTable(uint64_t table, MachineParamKind* kind) {
  switch (table) {
    case kMachineBoolTable: *kind = MachineParamKind::Bool; return true;
    case kMachineIntTable: *kind = MachineParamKind::Int; return true;
    case kMachineFloatTable: *kind = MachineParamKind::Float; return true;
    case kMachineVectorTable: *kind = MachineParamKind::Vector; return true;
    case kMachineTransformTable: *kind = MachineParamKind::Transform; return true;
    default: return false;
  }
}

// Whether the text at `address` is `name`, read a byte at a time (the text may end near the end of what
// reads).
bool NameIs(MachineRead read, uintptr_t address, const char* name) {
  const size_t length = std::strlen(name);
  for (size_t i = 0; i <= length; ++i) {
    char c = 0;
    if (!ReadValue(read, address + i, &c)) return false;
    if (c != name[i]) return false;
  }
  return true;
}

constexpr uintptr_t kStoreLists[3] = {0x3C8, 0x5D8, 0x1B8};   // store 0, 1, 2
constexpr int kListsAStore = 10;
constexpr int kMostInAList = 512;

}  // namespace

int MachineFrameContexts(uintptr_t body, MachineRead read, uintptr_t out[4], bool include_history) {
  uint64_t root = 0;
  uint8_t fixed = 0;
  if (!ReadValue(read, body + kMachineRoot, &root) || root < 0x10000 || !ReadValue(read, body + kMachineFixedFlag, &fixed)) {
    return 0;
  }
  if (fixed && !include_history) {
    out[0] = root + kMachineFrames + kMachineFixedFrame;
    return 1;
  }
  for (int f = 0; f < 4; ++f) out[f] = root + kMachineFrames + kMachineFrameSize * static_cast<uintptr_t>(f);
  return 4;
}

uintptr_t MachineFrameNow(uintptr_t body, MachineRead read) {
  uintptr_t all[4];
  const int count = MachineFrameContexts(body, read, all);
  if (count == 1) return all[0];
  if (count != 4) return 0;
  uint64_t root = 0;
  int32_t frame = -1;
  if (!ReadValue(read, body + kMachineRoot, &root) || !ReadValue(read, root + kMachineFrameIndex, &frame)) return 0;
  if (frame < 0 || frame > 3) return 0;
  return all[frame];
}

bool FindMachineParam(uintptr_t body, const char* name, MachineRead read, MachineParam* out) {
  *out = MachineParam{};
  uintptr_t frames[4];
  if (!name || !*name || MachineFrameContexts(body, read, frames) == 0) return false;
  uint64_t layout = 0;
  if (!ReadValue(read, frames[0], &layout) || layout < 0x10000) return false;
  for (uintptr_t lists : kStoreLists) {
    for (int t = 0; t < kListsAStore; ++t) {
      uint64_t list = 0;
      if (!ReadValue(read, layout + lists + 8 * static_cast<uintptr_t>(t), &list) || list < 0x10000) continue;
      for (int i = 0; i < kMostInAList; ++i) {
        uint64_t object = 0, table = 0, text = 0;
        MachineParamKind kind;
        if (!ReadValue(read, list + 8 * static_cast<uintptr_t>(i), &object) || object < 0x10000) break;
        if (!ReadValue(read, object, &table) || !KindOfTable(table, &kind)) break;
        if (!ReadValue(read, object + 0x18, &text) || !NameIs(read, text, name)) continue;
        int32_t store = -1;
        uint32_t slot = 0;
        if (!ReadValue(read, object + 0x20, &store) || !ReadValue(read, object + 0x28, &slot)) return false;
        if (store < 0 || store > 2 || slot >= 0x10000) return false;
        out->store = store;
        out->kind = kind;
        out->slot = slot;
        return true;
      }
    }
  }
  return false;
}

bool MachineParamPlaceIn(uintptr_t context, const MachineParam& param, MachineRead read, MachineParamPlace* out) {
  *out = MachineParamPlace{};
  if (!param.found()) return false;
  uint64_t store = 0, values = 0, bits = 0;
  const uintptr_t kind = static_cast<uintptr_t>(param.kind);
  if (!ReadValue(read, context + 0x10 + 8 * static_cast<uintptr_t>(param.store), &store) || store < 0x10000) return false;
  if (!ReadValue(read, store + 0x10 + 0x10 * kind, &values) || values < 0x10000) return false;
  if (!ReadValue(read, store + 0x60 + 0x10 * kind, &bits) || bits < 0x10000) return false;
  static constexpr uintptr_t kSize[5] = {0, 4, 4, 16, 32};
  out->value = param.kind == MachineParamKind::Bool ? values + (param.slot >> 3) : values + kSize[kind] * param.slot;
  out->bits = bits + (param.slot >> 3);
  out->bit = static_cast<int>(param.slot & 7);
  return true;
}

}  // namespace bf6d
