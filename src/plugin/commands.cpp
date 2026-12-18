#include "plugin/commands.h"

#include <tlhelp32.h>

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "core/anim_names.h"
#include "core/clip_fit.h"
#include "core/export_settings.h"
#include "core/still_settings.h"
#include "core/performance.h"
#include "core/png_writer.h"
#include "core/pose_shelf.h"
#include "core/pointer_census.h"
#include "core/portrait.h"
#include "core/ram_preview.h"
#include "core/video_writer.h"
#include "core/weapon_names.h"
#include "core/protocol.h"
#include "plugin/actors.h"
#include "plugin/anim_library.h"
#include "plugin/data_watch.h"
#include "plugin/physics_guard.h"
#include "plugin/seek.h"
#include "core/cast.h"
#include "plugin/ground.h"
#include "plugin/stage.h"
#include "plugin/director.h"
#include "plugin/drive_commands.h"
#include "plugin/log.h"
#include "plugin/mission_area.h"
#include "plugin/mission_flow.h"
#include "plugin/sandbox.h"
#include "plugin/current_map.h"
#include "core/map_load.h"
#include "plugin/fly.h"
#include "plugin/game_input.h"
#include "plugin/world_time.h"
#include "plugin/free_camera.h"
#include "plugin/game_window.h"
#include "plugin/keys.h"
#include "plugin/last_words.h"
#include "plugin/native_cursor.h"
#include "plugin/overlay.h"
#include "plugin/record.h"
#include "plugin/safe_point.h"
#include "plugin/scratch_memory.h"
#include "plugin/replay_census.h"
#include "plugin/replay_player.h"
#include "plugin/replay_tap.h"
#include "plugin/scene_take.h"
#include "plugin/sl_tap.h"
#include "plugin/tweaks.h"
#include "plugin/vtable_probe.h"
#include "plugin/light_commands.h"
#include "plugin/vehicle_commands.h"
#include "plugin/walk_commands.h"
#include "plugin/weapon_commands.h"
#include "plugin/weapons.h"
#include "kinhook/core/memory.hpp"

namespace bf6d {
namespace {

using protocol::Reply;
using Tokens = std::vector<std::string>;

constexpr size_t kMaxRead = 1u << 20;
constexpr size_t kMaxString = 4096;
constexpr size_t kPage = 4096;

std::string Narrow(const std::wstring& wide) {
  if (wide.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                    nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<size_t>(n > 0 ? n : 0), '\0');
  if (n > 0) {
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n,
                        nullptr, nullptr);
  }
  return out;
}

std::wstring Widen(const std::string& text) {
  if (text.empty()) return {};
  const int n =
      MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(n > 0 ? n : 0), L'\0');
  if (n > 0) {
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
  }
  return out;
}

bool ResolveAddress(const Context& context, const std::string& text, uintptr_t* out,
                    std::string* error) {
  protocol::AddressExpr expr;
  if (!protocol::ParseAddress(text, &expr)) {
    *error = "bad address: " + text;
    return false;
  }
  uintptr_t base = 0;
  if (!expr.module.empty()) {
    if (expr.module == "exe") {
      base = context.exe.base;
    } else {
      base = reinterpret_cast<uintptr_t>(GetModuleHandleW(Widen(expr.module).c_str()));
    }
    if (!base) {
      *error = "module not loaded: " + expr.module;
      return false;
    }
  }
  *out = base + static_cast<uintptr_t>(expr.offset);
  return true;
}

bool ParseCount(const Tokens& t, size_t index, uint64_t fallback, uint64_t* out) {
  if (index >= t.size()) {
    *out = fallback;
    return true;
  }
  return protocol::ParseU64(t[index], out);
}

std::string Ping(const Context& context) {
  return Reply()
      .Bool("ok", true)
      .U64("pid", context.pid)
      .Str("plugin", kPluginVersion)
      .U64("protocol", protocol::kProtocolVersion)
      .Done();
}

std::string Info(const Context& context) {
  std::string sections = "[";
  for (const auto& s : context.exe.sections) {
    if (sections.size() > 1) sections.push_back(',');
    sections += Reply().Str("name", s.name).Addr("rva", s.rva_start).Addr("size", s.rva_size).Done();
  }
  sections.push_back(']');
  return Reply()
      .Bool("ok", true)
      .U64("pid", context.pid)
      .Str("exe", context.exe.name)
      .Str("path", Narrow(context.exe.full_path))
      .Addr("base", context.exe.base)
      .Addr("size_of_image", context.exe.size_of_image)
      .U64("timestamp", context.exe.timestamp)
      .Bool("supported", context.build != nullptr)
      .Str("build", context.build ? context.build->version : "unknown")
      .Str("plugin", kPluginVersion)
      .U64("protocol", protocol::kProtocolVersion)
      .Raw("sections", sections)
      .Done();
}

std::string Modules() {
  HANDLE snap = INVALID_HANDLE_VALUE;
  for (int attempt = 0; attempt < 8 && snap == INVALID_HANDLE_VALUE; ++attempt) {
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
    if (snap == INVALID_HANDLE_VALUE && GetLastError() != ERROR_BAD_LENGTH) break;
  }
  if (snap == INVALID_HANDLE_VALUE) return protocol::Error("module snapshot failed");
  std::string list = "[";
  MODULEENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL more = Module32FirstW(snap, &entry); more; more = Module32NextW(snap, &entry)) {
    if (list.size() > 1) list.push_back(',');
    list += Reply()
                .Str("name", Narrow(entry.szModule))
                .Addr("base", reinterpret_cast<uintptr_t>(entry.modBaseAddr))
                .Addr("size", entry.modBaseSize)
                .Done();
  }
  CloseHandle(snap);
  list.push_back(']');
  return Reply().Bool("ok", true).Raw("modules", list).Done();
}

std::string Read(const Context& context, const Tokens& t) {
  if (t.size() != 3) return protocol::Error("usage: r <address> <length>");
  uintptr_t address = 0;
  uint64_t length = 0;
  std::string error;
  if (!ResolveAddress(context, t[1], &address, &error)) return protocol::Error(error);
  if (!protocol::ParseU64(t[2], &length) || length == 0 || length > kMaxRead) {
    return protocol::Error("length must be 1..1048576");
  }
  std::vector<uint8_t> buffer(static_cast<size_t>(length));
  if (!kinhook::memory::ReadSafe(address, buffer.data(), buffer.size())) {
    return protocol::Error("memory not readable");
  }
  std::string hex = protocol::ToHex(buffer.data(), buffer.size());
  // Wipe the raw copy before the buffer is freed, so a later `find` for the same bytes does
  // not report this leftover as if it were game memory.
  SecureZeroMemory(buffer.data(), buffer.size());
  return Reply().Bool("ok", true).Addr("addr", address).Str("hex", hex).Done();
}

std::string Write(const Context& context, const Tokens& t) {
  if (t.size() != 3) return protocol::Error("usage: w <address> <hex bytes>");
  uintptr_t address = 0;
  std::string error;
  std::vector<uint8_t> bytes;
  if (!ResolveAddress(context, t[1], &address, &error)) return protocol::Error(error);
  if (!protocol::ParseHexBytes(t[2], &bytes)) return protocol::Error("bad hex bytes");
  if (!kinhook::memory::WriteSafe(address, bytes.data(), bytes.size())) {
    return protocol::Error("memory not writable");
  }
  return Reply().Bool("ok", true).Addr("addr", address).U64("written", bytes.size()).Done();
}

std::string ReadString(const Context& context, const Tokens& t) {
  if (t.size() < 2 || t.size() > 3) return protocol::Error("usage: str <address> [max]");
  uintptr_t address = 0;
  uint64_t limit = 0;
  std::string error;
  if (!ResolveAddress(context, t[1], &address, &error)) return protocol::Error(error);
  if (!ParseCount(t, 2, 256, &limit) || limit == 0 || limit > kMaxString) {
    return protocol::Error("max must be 1..4096");
  }
  std::string text;
  bool terminated = false;
  uintptr_t cursor = address;
  while (text.size() < limit && !terminated) {
    // Read up to the end of the current page so a string ending near an unmapped page works.
    size_t chunk = kPage - (cursor & (kPage - 1));
    if (chunk > limit - text.size()) chunk = static_cast<size_t>(limit - text.size());
    char buffer[kPage];
    if (!kinhook::memory::ReadSafe(cursor, buffer, chunk)) {
      if (text.empty()) return protocol::Error("memory not readable");
      break;
    }
    const void* nul = std::memchr(buffer, 0, chunk);
    const size_t take = nul ? static_cast<size_t>(static_cast<const char*>(nul) - buffer) : chunk;
    text.append(buffer, take);
    terminated = nul != nullptr;
    cursor += chunk;
    SecureZeroMemory(buffer, chunk);
  }
  std::string reply = Reply()
                          .Bool("ok", true)
                          .Addr("addr", address)
                          .Str("text", text)
                          .Bool("terminated", terminated)
                          .Done();
  SecureZeroMemory(text.data(), text.size());
  return reply;
}

const char* StateName(DWORD state) {
  switch (state) {
    case MEM_COMMIT: return "commit";
    case MEM_RESERVE: return "reserve";
    case MEM_FREE: return "free";
  }
  return "unknown";
}

const char* TypeName(DWORD type) {
  switch (type) {
    case MEM_IMAGE: return "image";
    case MEM_MAPPED: return "mapped";
    case MEM_PRIVATE: return "private";
  }
  return "none";
}

std::string Query(const Context& context, const Tokens& t) {
  if (t.size() != 2) return protocol::Error("usage: q <address>");
  uintptr_t address = 0;
  std::string error;
  if (!ResolveAddress(context, t[1], &address, &error)) return protocol::Error(error);
  MEMORY_BASIC_INFORMATION mbi{};
  if (VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof(mbi)) != sizeof(mbi)) {
    return protocol::Error("address cannot be queried");
  }
  Reply reply;
  reply.Bool("ok", true)
      .Addr("addr", address)
      .Addr("base", reinterpret_cast<uintptr_t>(mbi.BaseAddress))
      .Addr("alloc_base", reinterpret_cast<uintptr_t>(mbi.AllocationBase))
      .Addr("size", mbi.RegionSize)
      .Str("state", StateName(mbi.State))
      .Str("type", TypeName(mbi.Type))
      .Addr("protect", mbi.Protect);
  kinhook::target::ModuleInfo owner;
  if (mbi.Type == MEM_IMAGE && kinhook::target::QueryModuleByAddress(address, &owner)) {
    reply.Str("module", owner.name).Addr("rva", address - owner.base);
  }
  return reply.Done();
}

std::string Scan(const Context& context, const Tokens& t) {
  if (t.size() < 2 || t.size() > 4) {
    return protocol::Error("usage: scan <pattern> [section] [max]");
  }
  uint64_t max_hits = 0;
  if (!ParseCount(t, 3, 16, &max_hits) || max_hits == 0 || max_hits > 4096) {
    return protocol::Error("max must be 1..4096");
  }
  std::vector<kinhook::target::PatternByte> parsed;
  if (!kinhook::target::ParsePattern(t[1], &parsed) || parsed.empty()) {
    return protocol::Error("bad pattern");
  }
  const char* section = t.size() > 2 && t[2] != "*" ? t[2].c_str() : nullptr;
  const auto hits = kinhook::target::ScanModuleSection(context.exe, t[1], section,
                                                     static_cast<size_t>(max_hits));
  std::string list = "[";
  for (const uintptr_t hit : hits) {
    if (list.size() > 1) list.push_back(',');
    list += "\"" + kinhook::HexAddress(hit) + "\"";
  }
  list.push_back(']');
  return Reply().Bool("ok", true).U64("count", hits.size()).Raw("hits", list).Done();
}

enum class RegionKind { ReadWrite, Private, Image, Any };

bool RegionWanted(const MEMORY_BASIC_INFORMATION& mbi, RegionKind kind) {
  if (mbi.State != MEM_COMMIT) return false;
  if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
  const DWORD protect = mbi.Protect & 0xFF;
  const bool writable = protect == PAGE_READWRITE || protect == PAGE_WRITECOPY ||
                        protect == PAGE_EXECUTE_READWRITE || protect == PAGE_EXECUTE_WRITECOPY;
  const bool readable = writable || protect == PAGE_READONLY || protect == PAGE_EXECUTE_READ;
  switch (kind) {
    case RegionKind::ReadWrite: return writable;
    case RegionKind::Private: return writable && mbi.Type == MEM_PRIVATE;
    case RegionKind::Image: return readable && mbi.Type == MEM_IMAGE;
    case RegionKind::Any: return readable;
  }
  return false;
}

// find <hex> [max] [align] [kind]: searches committed memory for a byte sequence, for
// example an object's vtable pointer. The needle and the read buffer live in one private
// allocation that the walk skips, and so is this thread's stack, so the search never reports
// its own copies. Text replies are the one exception: a `str` reply holds the text it read,
// so a search for that same text can also find the plugin's recent reply strings.
std::string Find(const Tokens& t) {
  if (t.size() < 2 || t.size() > 5) {
    return protocol::Error("usage: find <hex bytes> [max] [align] [rw|private|image|any]");
  }
  uint64_t max_hits = 0;
  uint64_t align = 0;
  if (!ParseCount(t, 2, 64, &max_hits) || max_hits == 0 || max_hits > 65536) {
    return protocol::Error("max must be 1..65536");
  }
  if (!ParseCount(t, 3, 1, &align) || align == 0 || align > kPage) {
    return protocol::Error("align must be 1..4096");
  }
  RegionKind kind = RegionKind::ReadWrite;
  if (t.size() > 4) {
    if (t[4] == "rw") kind = RegionKind::ReadWrite;
    else if (t[4] == "private") kind = RegionKind::Private;
    else if (t[4] == "image") kind = RegionKind::Image;
    else if (t[4] == "any") kind = RegionKind::Any;
    else return protocol::Error("kind must be rw, private, image or any");
  }

  constexpr size_t kChunk = 1u << 20;
  constexpr size_t kNeedleMax = 256;
  constexpr ULONGLONG kBudgetMs = 20000;
  const size_t scratch_size = kPage + kChunk + kNeedleMax;
  auto* scratch = static_cast<uint8_t*>(
      VirtualAlloc(nullptr, scratch_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!scratch) return protocol::Error("out of memory");
  const uintptr_t scratch_begin = reinterpret_cast<uintptr_t>(scratch);
  const uintptr_t scratch_end = scratch_begin + scratch_size;
  ULONG_PTR stack_begin = 0;
  ULONG_PTR stack_end = 0;
  GetCurrentThreadStackLimits(&stack_begin, &stack_end);

  size_t needle_size = 0;
  {
    std::vector<uint8_t> parsed;
    if (!protocol::ParseHexBytes(t[1], &parsed) || parsed.size() > kNeedleMax) {
      VirtualFree(scratch, 0, MEM_RELEASE);
      return protocol::Error("needle must be 1..256 hex bytes");
    }
    needle_size = parsed.size();
    std::memcpy(scratch, parsed.data(), needle_size);
    SecureZeroMemory(parsed.data(), parsed.size());  // no second copy left on the heap
  }
  const uint8_t* needle = scratch;
  uint8_t* buffer = scratch + kPage;

  SYSTEM_INFO si{};
  GetSystemInfo(&si);
  uintptr_t cursor = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
  const uintptr_t limit = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
  const ULONGLONG deadline = GetTickCount64() + kBudgetMs;

  std::string list = "[";
  uint64_t count = 0;
  uint64_t scanned = 0;
  bool complete = true;

  while (cursor < limit) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<const void*>(cursor), &mbi, sizeof(mbi)) != sizeof(mbi)) break;
    const uintptr_t region = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    const uintptr_t region_end = region + mbi.RegionSize;
    const bool is_own = (region < scratch_end && region_end > scratch_begin) ||
                        (region < stack_end && region_end > stack_begin);
    if (!is_own && RegionWanted(mbi, kind)) {
      for (uintptr_t at = region; at < region_end; at += kChunk) {
        if (count >= max_hits || GetTickCount64() > deadline) {
          complete = false;
          break;
        }
        // Read a chunk plus enough extra bytes to catch a match that straddles two chunks.
        size_t want = region_end - at;
        if (want > kChunk + needle_size - 1) want = kChunk + needle_size - 1;
        if (want < needle_size) break;
        if (!kinhook::memory::ReadSafe(at, buffer, want)) continue;  // changed under us
        scanned += want < kChunk ? want : kChunk;
        const uint8_t* p = buffer;
        const uint8_t* end = buffer + want - needle_size + 1;
        while (p < end && count < max_hits) {
          p = static_cast<const uint8_t*>(std::memchr(p, needle[0], static_cast<size_t>(end - p)));
          if (!p) break;
          const uintptr_t hit = at + static_cast<uintptr_t>(p - buffer);
          if (hit % align == 0 && std::memcmp(p, needle, needle_size) == 0) {
            if (list.size() > 1) list.push_back(',');
            list += "\"" + kinhook::HexAddress(hit) + "\"";
            ++count;
          }
          ++p;
        }
      }
      if (!complete) break;
    }
    if (region_end <= cursor) break;
    cursor = region_end;
  }
  VirtualFree(scratch, 0, MEM_RELEASE);
  list.push_back(']');
  return Reply()
      .Bool("ok", true)
      .U64("count", count)
      .Raw("hits", list)
      .U64("scanned", scanned)
      .Bool("complete", complete)
      .Done();
}

// census <low> <high> <code_low> <code_high> [max] [samples] [rw|private|any]: counts, over
// the process's memory, the 8-byte aligned pointers into [low, high) whose target itself
// starts with a pointer into [code_low, code_high). Given the read-only data and the code of
// the executable those are vtables, and each count is the number of objects of one class
// that are alive right now. Entries are [address, count, [where a few were found]].
//
// The walk runs on the plugin's own thread at lowered priority; the game keeps running.
std::string Census(const Context& context, const Tokens& t) {
  if (t.size() < 5 || t.size() > 8) {
    return protocol::Error("usage: census <low> <high> <code_low> <code_high> [max] [samples] [rw|private|any]");
  }
  uintptr_t low = 0;
  uintptr_t high = 0;
  uintptr_t code_low = 0;
  uintptr_t code_high = 0;
  std::string error;
  if (!ResolveAddress(context, t[1], &low, &error) || !ResolveAddress(context, t[2], &high, &error) ||
      !ResolveAddress(context, t[3], &code_low, &error) || !ResolveAddress(context, t[4], &code_high, &error)) {
    return protocol::Error(error);
  }
  constexpr uintptr_t kMaxRange = 1u << 30;
  if (high <= low || high - low > kMaxRange || high - low < 8) return protocol::Error("range must be 8 bytes to 1 GiB");
  if (code_high <= code_low) return protocol::Error("code range is empty");
  uint64_t max_entries = 0;
  uint64_t samples = 0;
  if (!ParseCount(t, 5, 4096, &max_entries) || max_entries == 0 || max_entries > 400000) {
    return protocol::Error("max must be 1..400000");
  }
  if (!ParseCount(t, 6, 4, &samples) || samples > PointerCensus::kSampleLimit) {
    return protocol::Error("samples must be 0..8");
  }
  RegionKind kind = RegionKind::ReadWrite;
  if (t.size() > 7) {
    if (t[7] == "rw") kind = RegionKind::ReadWrite;
    else if (t[7] == "private") kind = RegionKind::Private;
    else if (t[7] == "any") kind = RegionKind::Any;
    else return protocol::Error("kind must be rw, private or any");
  }

  // One private allocation: a copy of [low, high), so that asking "what does this address
  // start with" can never fault, followed by the read buffer. The walk skips it.
  constexpr size_t kChunk = 1u << 20;
  constexpr ULONGLONG kBudgetMs = 120000;
  const size_t range = static_cast<size_t>(high - low);
  const size_t shadow_size = (range + kPage - 1) & ~(kPage - 1);
  const size_t scratch_size = shadow_size + kChunk;
  auto* scratch = static_cast<uint8_t*>(VirtualAlloc(nullptr, scratch_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  if (!scratch) return protocol::Error("out of memory");
  const uintptr_t scratch_begin = reinterpret_cast<uintptr_t>(scratch);
  const uintptr_t scratch_end = scratch_begin + scratch_size;
  ULONG_PTR stack_begin = 0;
  ULONG_PTR stack_end = 0;
  GetCurrentThreadStackLimits(&stack_begin, &stack_end);
  const uint8_t* shadow = scratch;
  uint8_t* buffer = scratch + shadow_size;
  for (size_t offset = 0; offset < range; offset += kChunk) {
    const size_t want = range - offset < kChunk ? range - offset : kChunk;
    // A part that cannot be read stays zero, which no code address is.
    kinhook::memory::ReadSafe(low + offset, scratch + offset, want);
  }

  const uint64_t code_span = code_high - code_low;
  PointerCensus census(
      low, high,
      [shadow, low, range, code_low, code_span](uint64_t value) {
        const uint64_t offset = value - low;
        if (offset + 8 > range) return false;
        uint64_t first;
        std::memcpy(&first, shadow + offset, 8);
        return first - code_low < code_span;
      },
      static_cast<size_t>(samples));

  const int old_priority = GetThreadPriority(GetCurrentThread());
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  SYSTEM_INFO si{};
  GetSystemInfo(&si);
  uintptr_t cursor = reinterpret_cast<uintptr_t>(si.lpMinimumApplicationAddress);
  const uintptr_t limit = reinterpret_cast<uintptr_t>(si.lpMaximumApplicationAddress);
  const ULONGLONG started = GetTickCount64();
  const ULONGLONG deadline = started + kBudgetMs;
  uint64_t scanned = 0;
  uint64_t regions = 0;
  bool complete = true;
  while (cursor < limit && complete) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<const void*>(cursor), &mbi, sizeof(mbi)) != sizeof(mbi)) break;
    const uintptr_t region = reinterpret_cast<uintptr_t>(mbi.BaseAddress);
    const uintptr_t region_end = region + mbi.RegionSize;
    const bool is_own = (region < scratch_end && region_end > scratch_begin) ||
                        (region < stack_end && region_end > stack_begin);
    if (!is_own && RegionWanted(mbi, kind)) {
      ++regions;
      for (uintptr_t at = region; at < region_end; at += kChunk) {
        if (GetTickCount64() > deadline) {
          complete = false;
          break;
        }
        const size_t want = region_end - at < kChunk ? static_cast<size_t>(region_end - at) : kChunk;
        if (!kinhook::memory::ReadSafe(at, buffer, want)) continue;  // changed under us
        census.Feed(at, buffer, want);
        scanned += want;
      }
    }
    if (region_end <= cursor) break;
    cursor = region_end;
  }
  SetThreadPriority(GetCurrentThread(), old_priority == THREAD_PRIORITY_ERROR_RETURN ? THREAD_PRIORITY_NORMAL : old_priority);
  const ULONGLONG elapsed = GetTickCount64() - started;
  SecureZeroMemory(buffer, kChunk);
  VirtualFree(scratch, 0, MEM_RELEASE);

  std::string list = "[";
  for (const PointerCensus::Entry& entry : census.Entries(static_cast<size_t>(max_entries))) {
    if (list.size() > 1) list.push_back(',');
    list += "[\"" + kinhook::HexAddress(static_cast<uintptr_t>(entry.value)) + "\"," + std::to_string(entry.count) + ",[";
    for (size_t i = 0; i < entry.samples.size(); ++i) {
      if (i) list.push_back(',');
      list += "\"" + kinhook::HexAddress(static_cast<uintptr_t>(entry.samples[i])) + "\"";
    }
    list += "]]";
  }
  list.push_back(']');
  return Reply()
      .Bool("ok", true)
      .U64("distinct", census.distinct())
      .U64("scanned", scanned)
      .U64("regions", regions)
      .U64("ms", elapsed)
      .Bool("complete", complete)
      .Raw("entries", list)
      .Done();
}

// probe add <address> | probe remove <address> | probe list
std::string Probe(const Context& context, const Tokens& t) {
  const std::string usage = "usage: probe add <address> | probe remove <address> | probe list";
  if (t.size() == 2 && t[1] == "list") {
    std::string list = "[";
    for (const auto& probe : safe_point::List()) {
      if (list.size() > 1) list.push_back(',');
      list += Reply()
                  .Addr("address", probe.address)
                  .U64("hits", probe.hits)
                  .U64("thread", probe.thread)
                  .Addr("rcx", probe.rcx)
                  .Addr("rdx", probe.rdx)
                  .Done();
    }
    list.push_back(']');
    return Reply().Bool("ok", true).Raw("probes", list).Done();
  }
  if (t.size() != 3 || (t[1] != "add" && t[1] != "remove")) return protocol::Error(usage);
  uintptr_t address = 0;
  std::string error;
  if (!ResolveAddress(context, t[2], &address, &error)) return protocol::Error(error);
  const bool done = t[1] == "add" ? safe_point::Add(address, &error) : safe_point::Remove(address, &error);
  if (!done) return protocol::Error(error);
  return Reply().Bool("ok", true).Addr("address", address).Done();
}

// call <probe address> <function> [a] [b] [c] [d]: runs function(a, b, c, d) at the probe, on
// the host thread that passes it. Arguments are integers or addresses; missing ones are 0.
std::string Call(const Context& context, const Tokens& t) {
  constexpr uint32_t kTimeoutMs = 3000;
  if (t.size() < 3 || t.size() > 7) {
    return protocol::Error("usage: call <probe address> <function> [a] [b] [c] [d]");
  }
  uintptr_t probe = 0;
  uintptr_t function = 0;
  std::string error;
  if (!ResolveAddress(context, t[1], &probe, &error)) return protocol::Error(error);
  if (!ResolveAddress(context, t[2], &function, &error)) return protocol::Error(error);
  uint64_t args[4] = {};
  for (size_t i = 3; i < t.size(); ++i) {
    uintptr_t value = 0;
    if (!ResolveAddress(context, t[i], &value, &error)) return protocol::Error(error);
    args[i - 3] = value;
  }
  uint64_t value = 0;
  uint32_t fault = 0;
  uint32_t thread = 0;
  log::Line("call %s(%s, %s, %s, %s) at probe %s", kinhook::HexAddress(function).c_str(),
            kinhook::HexAddress(static_cast<uintptr_t>(args[0])).c_str(),
            kinhook::HexAddress(static_cast<uintptr_t>(args[1])).c_str(),
            kinhook::HexAddress(static_cast<uintptr_t>(args[2])).c_str(),
            kinhook::HexAddress(static_cast<uintptr_t>(args[3])).c_str(), kinhook::HexAddress(probe).c_str());
  switch (safe_point::Call(probe, function, args, kTimeoutMs, &value, &fault, &thread)) {
    case safe_point::CallStatus::Done:
      return Reply().Bool("ok", true).Addr("value", value).U64("thread", thread).Done();
    case safe_point::CallStatus::NoProbe:
      return protocol::Error("no probe at " + kinhook::HexAddress(probe) + ": add one first");
    case safe_point::CallStatus::TimedOut:
      return protocol::Error("the probe was not passed within 3000 ms; the call was withdrawn and did not run");
    case safe_point::CallStatus::Faulted:
      log::Line("call faulted with exception %s", kinhook::HexAddress(fault).c_str());
      return protocol::Error("the call faulted with exception " + kinhook::HexAddress(fault));
  }
  return protocol::Error("call failed");
}

// vprobe add <object> [slots] | vprobe remove <object> | vprobe list |
// vprobe redirect <object> <slot> <function> | vprobe restore <object> <slot>
std::string TableProbe(const Context& context, const Tokens& t) {
  const std::string usage = "usage: vprobe add <object> [slots] | vprobe remove <object> | vprobe list | "
                            "vprobe redirect <object> <slot> <function> | vprobe restore <object> <slot>";
  if ((t.size() == 5 && t[1] == "redirect") || (t.size() == 4 && t[1] == "restore")) {
    uintptr_t object = 0;
    uintptr_t slot = 0;
    uintptr_t function = 0;
    std::string error;
    if (!ResolveAddress(context, t[2], &object, &error)) return protocol::Error(error);
    if (!ResolveAddress(context, t[3], &slot, &error)) return protocol::Error(error);
    if (slot > 0xFFFF) return protocol::Error("no such slot");
    if (t[1] == "redirect") {
      if (!ResolveAddress(context, t[4], &function, &error)) return protocol::Error(error);
      if (!vtable_probe::Redirect(object, static_cast<uint32_t>(slot), function, &error)) return protocol::Error(error);
    } else if (!vtable_probe::Restore(object, static_cast<uint32_t>(slot), &error)) {
      return protocol::Error(error);
    }
    return Reply().Bool("ok", true).Addr("object", object).U64("slot", slot).Addr("function", function).Done();
  }
  if (t.size() == 2 && t[1] == "list") {
    std::string list = "[";
    for (const auto& probe : vtable_probe::List()) {
      std::string passed = "[";
      for (const auto& slot : probe.passed) {
        if (passed.size() > 1) passed.push_back(',');
        passed += Reply()
                      .U64("slot", slot.slot)
                      .Addr("function", slot.function)
                      .U64("hits", slot.hits)
                      .U64("thread", slot.thread)
                      .Addr("redirect", slot.redirect)
                      .Done();
      }
      passed.push_back(']');
      if (list.size() > 1) list.push_back(',');
      list += Reply()
                  .Addr("object", probe.object)
                  .Addr("table", probe.table)
                  .U64("slots", probe.slots)
                  .Raw("passed", passed)
                  .Done();
    }
    list.push_back(']');
    return Reply().Bool("ok", true).Raw("probes", list).Done();
  }
  if (t.size() < 3 || t.size() > 4 || (t[1] != "add" && t[1] != "remove") || (t[1] == "remove" && t.size() != 3)) {
    return protocol::Error(usage);
  }
  uintptr_t object = 0;
  std::string error;
  if (!ResolveAddress(context, t[2], &object, &error)) return protocol::Error(error);
  if (t[1] == "remove") {
    if (!vtable_probe::Remove(object, &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Addr("object", object).Done();
  }
  uintptr_t slots = 0;
  if (t.size() == 4 && !ResolveAddress(context, t[3], &slots, &error)) return protocol::Error(error);
  uint32_t watched = 0;
  if (!vtable_probe::Add(object, static_cast<uint32_t>(slots > 0xFFFF ? 0xFFFF : slots), &error, &watched)) {
    return protocol::Error(error);
  }
  return Reply().Bool("ok", true).Addr("object", object).U64("slots", watched).Done();
}

// vcall <object> <slot> <function> [a] [b] [c] [d]: runs function(a, b, c, d) the next time
// the host calls that slot of the object's function table, on the thread that calls it.
std::string TableCall(const Context& context, const Tokens& t) {
  constexpr uint32_t kTimeoutMs = 3000;
  if (t.size() < 4 || t.size() > 8) {
    return protocol::Error("usage: vcall <object> <slot> <function> [a] [b] [c] [d]");
  }
  uintptr_t object = 0;
  uintptr_t slot = 0;
  uintptr_t function = 0;
  std::string error;
  if (!ResolveAddress(context, t[1], &object, &error)) return protocol::Error(error);
  if (!ResolveAddress(context, t[2], &slot, &error)) return protocol::Error(error);
  if (!ResolveAddress(context, t[3], &function, &error)) return protocol::Error(error);
  uint64_t args[4] = {};
  for (size_t i = 4; i < t.size(); ++i) {
    uintptr_t value = 0;
    if (!ResolveAddress(context, t[i], &value, &error)) return protocol::Error(error);
    args[i - 4] = value;
  }
  uint64_t value = 0;
  uint32_t fault = 0;
  uint32_t thread = 0;
  log::Line("call %s(%s, %s, %s, %s) at slot %u of %s", kinhook::HexAddress(function).c_str(),
            kinhook::HexAddress(static_cast<uintptr_t>(args[0])).c_str(),
            kinhook::HexAddress(static_cast<uintptr_t>(args[1])).c_str(),
            kinhook::HexAddress(static_cast<uintptr_t>(args[2])).c_str(),
            kinhook::HexAddress(static_cast<uintptr_t>(args[3])).c_str(), static_cast<unsigned>(slot),
            kinhook::HexAddress(object).c_str());
  switch (vtable_probe::Call(object, static_cast<uint32_t>(slot > 0xFFFF ? 0xFFFF : slot), function, args, kTimeoutMs,
                             &value, &fault, &thread)) {
    case safe_point::CallStatus::Done:
      return Reply().Bool("ok", true).Addr("value", value).U64("thread", thread).Done();
    case safe_point::CallStatus::NoProbe:
      return protocol::Error("no table probe on " + kinhook::HexAddress(object) + " with that slot: add one first");
    case safe_point::CallStatus::TimedOut:
      return protocol::Error("the slot was not called within 3000 ms; the call was withdrawn and did not run");
    case safe_point::CallStatus::Faulted:
      log::Line("call faulted with exception %s", kinhook::HexAddress(fault).c_str());
      return protocol::Error("the call faulted with exception " + kinhook::HexAddress(fault));
  }
  return protocol::Error("call failed");
}

// A number as JSON.
std::string Number(double value) {
  char text[48];
  std::snprintf(text, sizeof(text), "%.4f", value);
  return text;
}

// A finite number, the whole of the text.
bool ParseNumber(const std::string& text, float* out) {
  char* end = nullptr;
  const double value = std::strtod(text.c_str(), &end);
  if (end == text.c_str() || *end != 0 || !std::isfinite(value)) return false;
  *out = static_cast<float>(value);
  return true;
}

// True when `value` is null, or points at committed memory that can be read now. Guard pages
// count as unreadable: touching one would take the guard off a thread's stack.
bool PointsAtReadable(uint64_t value) {
  if (value == 0) return true;
  MEMORY_BASIC_INFORMATION info{};
  if (!VirtualQuery(reinterpret_cast<const void*>(static_cast<uintptr_t>(value)), &info, sizeof(info))) {
    return false;
  }
  if (info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
  constexpr DWORD kReadable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                              PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
  return (info.Protect & kReadable) != 0;
}

enum class WriteKind { kQword, kDword, kByte, kFloat, kPointer };

std::string FloatText(const uint8_t* bytes) {
  float value = 0;
  std::memcpy(&value, bytes, sizeof(value));
  char text[32];
  std::snprintf(text, sizeof(text), "%.9g", static_cast<double>(value));
  return text;
}

// wq, wd, wb, wf, wptr: one value, typed, so no pointer or float is ever encoded by hand. The
// reply says what was there before (to put it back) and what is there now (read back).
std::string WriteTyped(const Context& context, const Tokens& t, WriteKind kind) {
  static const char* const kNames[] = {"wq", "wd", "wb", "wf", "wptr"};
  const std::string name = kNames[static_cast<int>(kind)];
  if (t.size() != 3) return protocol::Error("usage: " + name + " <address> <value>");
  uintptr_t address = 0;
  std::string error;
  if (!ResolveAddress(context, t[1], &address, &error)) return protocol::Error(error);

  size_t width = 8;
  uint64_t value = 0;
  if (kind == WriteKind::kFloat) {
    float number = 0;
    if (!ParseNumber(t[2], &number)) return protocol::Error("value must be a finite number");
    width = sizeof(number);
    std::memcpy(&value, &number, sizeof(number));
  } else {
    if (!protocol::ParseU64(t[2], &value)) return protocol::Error("value must be a whole number");
    if (kind == WriteKind::kDword) width = 4;
    if (kind == WriteKind::kByte) width = 1;
    if (width < 8 && value >> (width * 8) != 0) {
      return protocol::Error("value does not fit in " + std::to_string(width) + (width == 1 ? " byte" : " bytes"));
    }
    if (kind == WriteKind::kPointer && !PointsAtReadable(value)) {
      char text[96];
      std::snprintf(text, sizeof(text), "0x%llX does not point at readable memory: nothing written",
                    static_cast<unsigned long long>(value));
      return protocol::Error(text);
    }
  }

  uint8_t before[8]{};
  uint8_t after[8]{};
  if (!kinhook::memory::ReadSafe(address, before, width)) return protocol::Error("memory not readable");
  if (!kinhook::memory::WriteSafe(address, &value, width)) return protocol::Error("memory not writable");
  if (!kinhook::memory::ReadSafe(address, after, width)) return protocol::Error("memory not readable after the write");

  Reply reply;
  reply.Bool("ok", true).Addr("addr", address);
  if (kind == WriteKind::kFloat) {
    reply.Str("before", FloatText(before)).Str("after", FloatText(after));
  } else {
    uint64_t was = 0;
    uint64_t now = 0;
    std::memcpy(&was, before, width);
    std::memcpy(&now, after, width);
    reply.Addr("before", was).Addr("after", now);
  }
  return reply.Done();
}

// mem alloc <size> | mem free <address> | mem list: memory of the plugin's own, for structs
// passed into the game.
std::string Mem(const Context& context, const Tokens& t) {
  const char* usage = "usage: mem alloc <size> | mem free <address> | mem list";
  if (t.size() < 2) return protocol::Error(usage);
  if (t[1] == "alloc" && t.size() == 3) {
    uint64_t size = 0;
    if (!protocol::ParseU64(t[2], &size) || size == 0 || size > scratch_memory::kMaxBlock) {
      return protocol::Error("size must be 1..1048576");
    }
    size_t granted = 0;
    const uintptr_t address = scratch_memory::Alloc(static_cast<size_t>(size), &granted);
    if (!address) return protocol::Error("no memory");
    return Reply().Bool("ok", true).Addr("addr", address).U64("size", granted).Done();
  }
  if (t[1] == "free" && t.size() == 3) {
    uintptr_t address = 0;
    std::string error;
    if (!ResolveAddress(context, t[2], &address, &error)) return protocol::Error(error);
    if (!scratch_memory::Free(address)) return protocol::Error("not a block the plugin gave out");
    return Reply().Bool("ok", true).Addr("addr", address).Done();
  }
  if (t[1] == "list" && t.size() == 2) {
    std::string list = "[";
    uint64_t total = 0;
    for (const auto& b : scratch_memory::List()) {
      if (list.size() > 1) list.push_back(',');
      list += Reply().Addr("addr", b.address).U64("size", b.size).Done();
      total += b.size;
    }
    list.push_back(']');
    return Reply().Bool("ok", true).Raw("blocks", list).U64("total", total).Done();
  }
  return protocol::Error(usage);
}

// The process's raw mouse registration as it is now: its flags and the window it points at.
bool MouseRegistration(DWORD* flags, uintptr_t* window) {
  UINT count = 0;
  GetRegisteredRawInputDevices(nullptr, &count, sizeof(RAWINPUTDEVICE));
  std::vector<RAWINPUTDEVICE> all(count);
  if (count && GetRegisteredRawInputDevices(all.data(), &count, sizeof(RAWINPUTDEVICE)) == static_cast<UINT>(-1)) {
    return false;
  }
  for (const RAWINPUTDEVICE& device : all) {
    if (device.usUsagePage == 1 && device.usUsage == 2) {
      *flags = device.dwFlags;
      *window = reinterpret_cast<uintptr_t>(device.hwndTarget);
      return true;
    }
  }
  return false;
}

// fly legacy on|off|state: whether the game's windows get legacy mouse messages while the
// camera is flown.
std::string FlyLegacy(const Tokens& t) {
  bool applied = false;
  if (t[2] != "state") applied = fly::SetLegacy(t[2] == "on");
  const fly::State state = fly::Get();
  DWORD flags = 0;
  uintptr_t window = 0;
  Reply reply;
  reply.Bool("ok", true).Bool("legacy", fly::Legacy()).Bool("flying", state.flying).Bool("input", state.input);
  if (t[2] != "state") reply.Bool("applied", applied);
  if (MouseRegistration(&flags, &window)) {
    reply.Bool("mouse_registered", true)
        .Addr("mouse_flags", flags)
        .Bool("mouse_no_legacy", (flags & RIDEV_NOLEGACY) != 0)
        .Addr("mouse_window", window);
  } else {
    reply.Bool("mouse_registered", false);
  }
  return reply.Done();
}

// fly on <transform address> [field of view address] | fly off | fly state |
// fly speed <metres a second> | fly fov <degrees> | fly hold on|off | fly legacy on|off|state |
// fly to <x> <y> <z> [<yaw> <pitch> <roll>]
std::string Fly(const Context& context, const Tokens& t) {
  const std::string usage = "usage: fly on <transform address> [field of view address] | fly off | fly state | "
                            "fly speed <metres a second> | fly fov <degrees> | fly hold on|off | "
                            "fly legacy on|off|state | fly to <x> <y> <z> [<yaw> <pitch> <roll>, in radians]";
  if (t.size() == 3 && t[1] == "legacy" && (t[2] == "on" || t[2] == "off" || t[2] == "state")) return FlyLegacy(t);
  if ((t.size() == 5 || t.size() == 8) && t[1] == "to") {
    float numbers[6] = {};
    for (size_t i = 2; i < t.size(); ++i) {
      if (!ParseNumber(t[i], &numbers[i - 2])) return protocol::Error("not a number: " + t[i]);
    }
    std::string error;
    if (!fly::MoveTo(numbers, t.size() == 8 ? numbers + 3 : nullptr, &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  if (t.size() == 3 && t[1] == "hold" && (t[2] == "on" || t[2] == "off")) {
    if (!fly::Get().flying) return protocol::Error("nothing is being flown");
    fly::Hold(t[2] == "on");
    return Reply().Bool("ok", true).Bool("held", fly::Get().held).Done();
  }
  if (t.size() == 2 && t[1] == "state") {
    const fly::State state = fly::Get();
    return Reply()
        .Bool("ok", true)
        .Bool("flying", state.flying)
        .Bool("input", state.input)
        .Bool("held", state.held)
        .Bool("steering", state.steering)
        .Addr("transform", state.matrix)
        .Raw("x", Number(state.position[0]))
        .Raw("y", Number(state.position[1]))
        .Raw("z", Number(state.position[2]))
        .Raw("yaw", Number(state.yaw))
        .Raw("pitch", Number(state.pitch))
        .Raw("roll", Number(state.roll))
        .Raw("fov", Number(state.fov))
        .Raw("speed", Number(state.speed))
        .U64("mouse_events", state.mouse_events)
        .U64("key_events", state.key_events)
        .U64("host_registrations", state.restored)
        .U64("buttons", state.buttons)
        .U64("async_buttons", fly::AsyncButtons())
        .U64("retakes", state.retakes)
        .Done();
  }
  if (t.size() == 2 && t[1] == "off") {
    fly::Stop();
    return Reply().Bool("ok", true).Done();
  }
  if (t.size() == 3 && t[1] == "speed") {
    char* end = nullptr;
    const double speed = std::strtod(t[2].c_str(), &end);
    if (end == t[2].c_str() || *end != 0 || !(speed > 0)) return protocol::Error("the speed is a number above 0");
    fly::SetSpeed(static_cast<float>(speed));
    return Reply().Bool("ok", true).Raw("speed", Number(fly::Get().speed)).Done();
  }
  if (t.size() == 3 && t[1] == "fov") {
    char* end = nullptr;
    const double degrees = std::strtod(t[2].c_str(), &end);
    if (end == t[2].c_str() || *end != 0 || !(degrees > 0)) return protocol::Error("the field of view is a number of degrees");
    if (!fly::SetFov(static_cast<float>(degrees))) {
      return protocol::Error("not flying a view with a field of view: start with fly on <transform> <field of view>");
    }
    return Reply().Bool("ok", true).Done();
  }
  if ((t.size() == 3 || t.size() == 4) && t[1] == "on") {
    uintptr_t address = 0;
    uintptr_t fov = 0;
    std::string error;
    if (!ResolveAddress(context, t[2], &address, &error)) return protocol::Error(error);
    if (t.size() == 4 && !ResolveAddress(context, t[3], &fov, &error)) return protocol::Error(error);
    if (!fly::Start(address, fov, &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Addr("transform", address).Addr("fov", fov).Done();
  }
  return protocol::Error(usage);
}

std::string PathReply() {
  const fly::PathState state = fly::GetPath();
  return Reply()
      .Bool("ok", true)
      .U64("keys", state.keys)
      .Raw("seconds", Number(state.seconds))
      .Raw("duration", Number(state.duration))
      .Bool("playing", state.playing)
      .Bool("paused", state.paused)
      .Raw("time", Number(state.time))
      .Done();
}

// path add | remove | clear | seconds <n> | play | stop | pause | resume | state: the camera
// path of the view being flown.
std::string Path(const Tokens& t) {
  const std::string usage = "usage: path add | path remove | path clear | path seconds <from key to key> | "
                            "path play | path stop | path pause | path resume | path state";
  std::string error;
  if (t.size() == 3 && t[1] == "seconds") {
    float seconds = 0;
    if (!ParseNumber(t[2], &seconds) || !(seconds > 0)) return protocol::Error("the time from key to key is a number of seconds");
    fly::PathSetSeconds(seconds);
    return PathReply();
  }
  if (t.size() != 2) return protocol::Error(usage);
  if (t[1] == "add") {
    if (!fly::PathAdd(&error)) return protocol::Error(error);
  } else if (t[1] == "remove") {
    if (!fly::PathRemoveLast()) return protocol::Error("the path has no keys");
  } else if (t[1] == "clear") {
    fly::PathClear();
  } else if (t[1] == "play") {
    if (!fly::PathPlay(&error)) return protocol::Error(error);
  } else if (t[1] == "stop") {
    fly::PathStop();
  } else if (t[1] == "pause" || t[1] == "resume") {
    fly::PathPause(t[1] == "pause");
  } else if (t[1] != "state") {
    return protocol::Error(usage);
  }
  return PathReply();
}

// time state | freeze | resume | toggle | scale <x> | faster | slower | restore | use <address>:
// the speed of the host's world.
std::string Time(const Context& context, const Tokens& t) {
  const std::string usage = "usage: time state | time freeze | time resume | time toggle | time scale <x> | "
                            "time faster | time slower | time restore | time use <address of the time scale>";
  std::string error;
  bool done = true;
  if (t.size() == 3 && t[1] == "scale") {
    float scale = 0;
    if (!ParseNumber(t[2], &scale)) return protocol::Error("the scale is a number: 1 is normal, 0 freezes");
    done = world_time::SetScale(scale, &error);
  } else if (t.size() == 3 && t[1] == "use") {
    uintptr_t address = 0;
    if (!ResolveAddress(context, t[2], &address, &error)) return protocol::Error(error);
    done = world_time::Use(address, &error);
  } else if (t.size() != 2) {
    return protocol::Error(usage);
  } else if (t[1] == "freeze") {
    done = world_time::Freeze(&error);
  } else if (t[1] == "resume") {
    done = world_time::Resume(&error);
  } else if (t[1] == "toggle") {
    done = world_time::Toggle(&error);
  } else if (t[1] == "faster" || t[1] == "slower") {
    done = world_time::Step(t[1] == "faster" ? 1 : -1, &error);
  } else if (t[1] == "restore") {
    done = world_time::Restore(&error);
  } else if (t[1] != "state") {
    return protocol::Error(usage);
  }
  if (!done) return protocol::Error(error);
  const world_time::State state = world_time::Get();
  return Reply()
      .Bool("ok", true)
      .Bool("found", state.found)
      .Addr("address", state.address)
      .Bool("held", state.held)
      .Bool("frozen", state.frozen)
      .Raw("scale", Number(state.scale))
      .Raw("resume", Number(state.resume))
      .Raw("game", Number(state.game))
      .Raw("value", Number(state.value))
      .Raw("timescale", Number(state.timescale))
      .Raw("emitter_factor", Number(state.emitter_factor))
      .Done();
}

// window state | window borderless on | window borderless off: the game's window, which has
// no frame of its own while the editor is up (plugin/game_window.h). "borderless off" keeps
// the game's frame on, whatever the editor does, until "borderless on".
// window size <width> <height>: gives the game's picture that size, around its middle.
// window full: the picture fills its screen up to the taskbar, or goes back from that (as F11
// in the editor).
std::string WindowCommand(const Tokens& t) {
  const bool state_only = t.size() == 2 && t[1] == "state";
  const bool switch_frame = t.size() == 3 && t[1] == "borderless" && (t[2] == "on" || t[2] == "off");
  const bool resize = t.size() == 4 && t[1] == "size";
  const bool full = t.size() == 2 && t[1] == "full";
  if (!state_only && !switch_frame && !resize && !full) {
    return protocol::Error(
        "usage: window state | window borderless on | window borderless off | window size <width> <height> | window full");
  }
  if (switch_frame) game_window::Allow(t[2] == "on");
  if (full) game_window::ToggleFullScreen();
  if (resize) {
    uint64_t width = 0;
    uint64_t height = 0;
    if (!protocol::ParseU64(t[2], &width) || !protocol::ParseU64(t[3], &height) || width < 640 || width > 7680 || height < 360 ||
        height > 4320) {
      return protocol::Error("window size: a width of 640 to 7680 and a height of 360 to 4320 pixels");
    }
    // The window's own thread does it, a moment later: `window state` and `ui state` tell.
    game_window::Resize(static_cast<int>(width), static_cast<int>(height));
  }
  const game_window::State s = game_window::Get();
  // x, y, width, height: the same order as `ui state`'s monitor.
  const auto rect = [](const PixelRect& r) {
    return "[" + std::to_string(r.left) + "," + std::to_string(r.top) + "," + std::to_string(r.width()) + "," +
           std::to_string(r.height()) + "]";
  };
  const std::string insets = "[" + std::to_string(s.insets.left) + "," + std::to_string(s.insets.top) + "," +
                             std::to_string(s.insets.right) + "," + std::to_string(s.insets.bottom) + "]";
  std::string sizes = "[";
  for (const PixelSize& size : PictureSizes(s.monitor)) {
    if (sizes.size() > 1) sizes += ",";
    sizes += "[" + std::to_string(size.width) + "," + std::to_string(size.height) + "]";
  }
  sizes += "]";
  return Reply()
      .Bool("ok", true)
      .Bool("running", s.running)
      .Bool("found", s.found)
      .Addr("window", s.window)
      .U64("window_thread", s.window_thread)
      .Bool("wanted", s.wanted)
      .Bool("drawn", s.drawn)
      .Bool("allowed", s.allowed)
      .Bool("borderless", s.borderless)
      .Bool("taken", s.taken)
      .Bool("minimised", s.minimised)
      .Bool("maximised", s.maximised)
      .Bool("dragging", s.dragging)
      .Raw("press", "[" + std::to_string(s.press.x) + "," + std::to_string(s.press.y) + "]")
      .U64("drags", s.drags)
      .U64("drags_refused", s.drags_refused)
      .U64("drags_let_go", s.drags_let_go)
      .U64("drags_quiet", s.drags_quiet)
      .U64("drags_cut", s.drags_cut)
      .Str("drag_end", s.drag_end)
      .Addr("style", s.style)
      .Addr("ex", s.ex)
      .Addr("game_style", s.game_style)
      .Addr("game_ex", s.game_ex)
      .Raw("window_rect", rect(s.window_rect))
      .Raw("client", rect(s.client))
      .Raw("client_at_take", rect(s.client_at_take))
      .Raw("insets", insets)
      .Raw("monitor", rect(s.monitor))
      .Raw("work", rect(s.work))
      .Raw("sizes", sizes)
      .Raw("asked", "[" + std::to_string(s.asked.width) + "," + std::to_string(s.asked.height) + "]")
      .U64("resizes", s.resizes)
      .Bool("full_screen", s.full_screen)
      .Bool("resizing", s.resizing)
      .Raw("resize_to", "[" + std::to_string(s.resize_to.width) + "," + std::to_string(s.resize_to.height) + "]")
      .U64("takes", s.takes)
      .U64("retakes", s.retakes)
      .U64("gives", s.gives)
      .U64("moves", s.moves)
      .U64("corrections", s.corrections)
      .U64("age_ms", s.age_ms)
      .Str("problem", s.problem)
      .Done();
}

// ui on | ui off | ui state: the editor's interface, drawn into the frames the host presents.
// ui page <camera|look|world|actor>: the page its Properties panel shows.
// ui run <action>: one of the editor's actions, by the id its palette knows it by, in its next
// frame ("animations" opens and closes the animation browser).
std::string Ui(const Tokens& t) {
  if (t.size() == 3 && t[1] == "page") {
    std::string error;
    if (!director::ShowPage(t[2], &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Str("page", t[2]).Done();
  }
  if (t.size() == 3 && t[1] == "run") {
    std::string error;
    if (!director::RunAction(t[2], &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Str("action", t[2]).Done();
  }
  if (t.size() == 2 && t[1] == "fault") {
    // For the loop test: the editor's next frame faults as a bug of its own would (director.h).
    director::FaultNextFrame();
    return Reply().Bool("ok", true).Done();
  }
  if (t.size() != 2 || (t[1] != "on" && t[1] != "off" && t[1] != "state")) {
    return protocol::Error("usage: ui on | ui off | ui state | ui page <camera|look|world|actor|light|vehicle> | ui run <action> | ui fault");
  }
  if (t[1] != "state") {
    std::string error;
    if (!overlay::Show(t[1] == "on", &error)) return protocol::Error(error);
  }
  const overlay::State state = overlay::Get();
  Reply reply;
  reply.Bool("ok", true)
      .Bool("hooked", state.hooked)
      .Bool("bound", state.bound)
      .Bool("visible", state.visible)
      .Bool("recording", state.recording)
      .U64("presents", state.presents)
      .U64("frames", state.frames)
      .U64("skipped", state.skipped)
      .U64("editor_faults", state.editor_faults)
      .Str("editor_fault", [&] {
        char code[16];
        std::snprintf(code, sizeof(code), "0x%08X", state.editor_fault);
        return std::string(code);
      }())
      .Addr("swap_chain", state.swap_chain)
      .Addr("queue", state.queue)
      .U64("width", state.width)
      .U64("height", state.height)
      .U64("buffers", state.buffers)
      .U64("format", state.format)
      .U64("thread", state.thread)
      // The game's window's DPI and the editor's scale it gives (overlay::WantedScale).
      .U64("dpi", state.dpi)
      .Raw("ui_scale", Number(state.ui_scale))
      .Raw("monitor", "[" + Number(state.monitor[0]) + "," + Number(state.monitor[1]) + "," + Number(state.monitor[2]) +
                          "," + Number(state.monitor[3]) + "]")
      .Str("pointer", state.pointer)
      .Raw("pointer_at", "[" + Number(state.pointer_at[0]) + "," + Number(state.pointer_at[1]) + "]")
      .Str("page", director::PageName())
      // The editor's drive tool: the vehicle it draws a drive for (0: off), and the drive picked (-1: none).
      .U64("drive_tool", static_cast<uint64_t>(director::DriveToolItem()))
      .Raw("drive_picked", [] {
        int item = 0, index = -1;
        if (!director::PickedDrive(&item, &index)) {
          item = 0;
          index = -1;
        }
        return Reply().Raw("item", std::to_string(item)).Raw("index", std::to_string(index)).Done();
      }())
      .Bool("browser", director::BrowserOpen())
      .Raw("popouts", [] {
        std::string json = "[";
        for (const std::string& name : director::PopOuts()) {
          if (json.size() > 1) json += ",";
          json += "\"" + protocol::Escape(name) + "\"";
        }
        return json + "]";
      }())
      .Raw("popout_spill", [] {
        std::string json = "{";
        for (const auto& [name, spill] : director::PopOutSpills()) {
          if (json.size() > 1) json += ",";
          json += "\"" + protocol::Escape(name) + "\":{\"left\":" + Number(spill.left) + ",\"right\":" + Number(spill.right) +
                  ",\"bottom\":" + Number(spill.bottom) + "}";
        }
        return json + "}";
      }())
      .Raw("views", [] {
        const director::ViewsUsed used = director::TakeViewsUsed();
        return "{\"drawn\":" + std::to_string(used.drawn) + ",\"flight\":" + std::to_string(used.flight) +
               ",\"apart_m\":" + Number(used.apart_m) + ",\"apart_deg\":" + Number(used.apart_deg) + "}";
      }())
      // What the editor's work costs, in milliseconds: the average and the longest over about
      // the last second (overlay::Timing). A new scale is rare, so its last time is kept too.
      .Raw("frame_avg_ms", Number(state.frame.average_ms))
      .Raw("frame_worst_ms", Number(state.frame.worst_ms))
      .Raw("reads_avg_ms", Number(state.reads.average_ms))
      .Raw("reads_worst_ms", Number(state.reads.worst_ms))
      .Raw("render_avg_ms", Number(state.render.average_ms))
      .Raw("render_worst_ms", Number(state.render.worst_ms))
      .Raw("tick_wait_avg_ms", Number(state.tick_wait.average_ms))
      .Raw("tick_wait_worst_ms", Number(state.tick_wait.worst_ms))
      .U64("ticks_skipped", state.ticks_skipped)
      .Raw("scale_avg_ms", Number(state.scale.average_ms))
      .Raw("scale_worst_ms", Number(state.scale.worst_ms))
      .Raw("scale_last_ms", Number(state.scale.last_ms))
      .U64("scale_changes", state.scale.runs)
      .Str("problem", state.problem);
  return reply.Done();
}

// A frame number, the whole of the text.
bool ParseFrame(const std::string& text, int* out) {
  char* end = nullptr;
  const long value = std::strtol(text.c_str(), &end, 10);
  if (end == text.c_str() || *end != 0 || value < 0 || value > 10000000) return false;
  *out = static_cast<int>(value);
  return true;
}

std::string FilmReply() {
  const director::State state = director::Get();
  std::string keys = "[";
  for (const int key : state.keys) {
    if (keys.size() > 1) keys.push_back(',');
    keys += std::to_string(key);
  }
  keys.push_back(']');
  std::string eases = "[";
  for (const KeyEase ease : state.eases) {
    if (eases.size() > 1) eases.push_back(',');
    eases += std::string("\"") + KeyEaseName(ease) + "\"";
  }
  eases.push_back(']');
  return Reply()
      .Bool("ok", true)
      .U64("fps", static_cast<uint64_t>(state.fps))
      .U64("length", static_cast<uint64_t>(state.length))
      .U64("playhead", static_cast<uint64_t>(state.playhead))
      .Raw("time", Number(state.time))
      .Bool("playing", state.playing)
      .Bool("paused", state.paused)
      .Bool("cinematic", state.cinematic)
      .Raw("speed", Number(state.speed))
      .Str("view", state.looking_through ? "camera" : "free")
      .U64("camera", static_cast<uint64_t>(state.camera))
      .Str("camera_name", state.camera_name)
      .U64("cameras", static_cast<uint64_t>(state.cameras))
      .Raw("keys", keys)
      .Raw("eases", eases)
      .Done();
}

// film state | key | unkey [frame] | playhead <frame> | play [cinematic] | stop | clear |
// length <frames> | move <from> <to>: the film the editor shows, for the camera in use.
// `play cinematic` (or `play start`, its older name) is F3's: a camera's path once.
// film clip list | film clip add <actor item> <start frame> <frames, 0 for the cue's own length> <cue> |
// film clip remove <actor item> <index> | film clip set <actor item> <index> [speed <x>] [reverse on|off]
// [in <60ths>] [hold on|off]: the actors' performances on the timeline (core/performance.h), as the +
// beside a cue and Delete make and remove them, and the Actor page's Timing times them.
// film clip copy <actor item> <first> [last] | film clip paste <actor item> [frame]: a run of his
// performances copied and put on an actor from a frame (the playhead), as Ctrl+C and Ctrl+V do.
std::string FilmClips(const Tokens& t) {
  const std::string usage =
      "usage: film clip list | film clip add <actor item> <start frame> <frames, 0: the cue's own> <cue> | "
      "film clip remove <actor item> <index> | "
      "film clip set <actor item> <index> [speed <0.1 to 4>] [reverse on|off] [in <60ths>] [hold on|off] | "
      "film clip copy <actor item> <first index> [last index] | film clip paste <actor item> [frame, else the playhead]";
  std::string error;
  uint64_t item = 0;
  int a = 0;
  int b = 0;
  int copied = -1, pasted = -1;
  if ((t.size() == 5 || t.size() == 6) && t[2] == "copy") {
    // As Ctrl+C on a run of his performances: the commands' own copy, for film clip paste.
    if (!protocol::ParseU64(t[3], &item) || !ParseFrame(t[4], &a) || (t.size() == 6 && !ParseFrame(t[5], &b))) {
      return protocol::Error(usage);
    }
    copied = director::CopyActorClips(static_cast<int>(item), a, t.size() == 6 ? b : a, &error);
    if (copied < 0) return protocol::Error(error);
  } else if ((t.size() == 4 || t.size() == 5) && t[2] == "paste") {
    if (!protocol::ParseU64(t[3], &item) || (t.size() == 5 && !ParseFrame(t[4], &a))) return protocol::Error(usage);
    pasted = director::PasteActorClips(static_cast<int>(item), t.size() == 5 ? a : -1, &error);
    if (pasted < 0) return protocol::Error(error);
  } else if (t.size() >= 7 && t.size() % 2 == 1 && t[2] == "set") {
    if (!protocol::ParseU64(t[3], &item) || !ParseFrame(t[4], &a)) return protocol::Error(usage);
    const auto change = [&t, &usage](Clip* clip, std::string* why) {
      for (size_t i = 5; i + 1 < t.size(); i += 2) {
        const std::string& key = t[i];
        const std::string& value = t[i + 1];
        if (key == "speed") {
          float speed = 0;
          if (!ParseNumber(value, &speed) || !(speed > 0)) {
            *why = "speed: a number from 0.1 to 4";
            return false;
          }
          clip->speed = ClipSpeed(speed);
        } else if ((key == "reverse" || key == "hold") && (value == "on" || value == "off")) {
          (key == "reverse" ? clip->reverse : clip->hold) = value == "on";
        } else if (key == "in") {
          int in = 0;
          if (!ParseFrame(value, &in)) {
            *why = "in: 60ths of the cue, 0 or more";
            return false;
          }
          clip->in = in;
        } else {
          *why = usage;
          return false;
        }
      }
      return true;
    };
    if (!director::EditClip(static_cast<int>(item), a, change, &error)) return protocol::Error(error);
  } else if (t.size() == 7 && t[2] == "add") {
    if (!protocol::ParseU64(t[3], &item) || !ParseFrame(t[4], &a) || !ParseFrame(t[5], &b)) return protocol::Error(usage);
    if (director::AddClip(static_cast<int>(item), t[6], a, b, &error) < 0) return protocol::Error(error);
  } else if (t.size() == 5 && t[2] == "remove") {
    if (!protocol::ParseU64(t[3], &item) || !ParseFrame(t[4], &a)) return protocol::Error(usage);
    if (!director::RemoveClip(static_cast<int>(item), a, &error)) return protocol::Error(error);
  } else if (t.size() != 3 || t[2] != "list") {
    return protocol::Error(usage);
  }
  std::string list = "[";
  for (const director::ClipState& clip : director::Clips()) {
    if (list.size() > 1) list.push_back(',');
    list += Reply()
                .U64("item", static_cast<uint64_t>(clip.item))
                .U64("index", static_cast<uint64_t>(clip.index))
                .U64("start", static_cast<uint64_t>(clip.start))
                .U64("length", static_cast<uint64_t>(clip.length))
                .Str("cue", clip.cue)
                .Raw("speed", Number(clip.speed))
                .Bool("reverse", clip.reverse)
                .U64("in", static_cast<uint64_t>(std::max(0, clip.in)))
                .Bool("hold", clip.hold)
                .Done();
  }
  list.push_back(']');
  Reply reply;
  reply.Bool("ok", true);
  if (copied >= 0) reply.U64("copied", static_cast<uint64_t>(copied));
  if (pasted >= 0) reply.U64("pasted", static_cast<uint64_t>(pasted));
  return reply.Raw("clips", list).Done();
}

bool WritePng(const std::wstring& path, uint32_t width, uint32_t height, const std::vector<uint8_t>& pixels,
              std::string* error);
std::string Floats(const float* values, size_t count);

// The rest of a command's words as one text: a path may have spaces in it.
std::string Rest(const Tokens& t, size_t from) {
  std::string out;
  for (size_t i = from; i < t.size(); ++i) out += (i > from ? " " : "") + t[i];
  return out;
}

// video export [key=value ...] [path] | video state | video cancel | video info <path> | video frame <n> <path> |
// video diff <a> <b> <path>: a video of the camera's path (director.h ExportVideo), and a look
// into a video file: its size, rate and frames counted by decoding them; one of its frames as a
// PNG beside it; how much two of its frames differ (the mean over every pixel and channel, 0 to 1).
std::string VideoCommand(const Tokens& t) {
  const std::string usage = "usage: video export [preset|range|in|out|fps|height|format|quality|interface|settle|supersample|depth|matte=<value> ...] [path] | video state | video cancel | video info <path> | "
                            "video frame <n> <path> | video diff <a> <b> <path>";
  if (t.size() < 2) return protocol::Error(usage);
  std::string error;
  if (t[1] == "export") {
    // Options first (core/export_settings.h ApplyExportOption: key=value), then the path, if any.
    ExportSettings settings;
    size_t at = 2;
    for (; at < t.size(); ++at) {
      const size_t equals = t[at].find('=');
      if (equals == std::string::npos) break;
      if (!ApplyExportOption(std::string_view(t[at]).substr(0, equals), std::string_view(t[at]).substr(equals + 1), &settings,
                             &error)) {
        return protocol::Error(error);
      }
    }
    if (!director::ExportVideo(Rest(t, at), settings, &error)) return protocol::Error(error);
  } else if (t[1] == "cancel" && t.size() == 2) {
    director::CancelVideo();
  } else if (t[1] == "info" && t.size() >= 3) {
    VideoInfo info;
    if (!ReadVideoInfo(Widen(Rest(t, 2)), &info, &error)) return protocol::Error(error);
    return Reply()
        .Bool("ok", true)
        .U64("width", info.width)
        .U64("height", info.height)
        .Raw("fps", Number(static_cast<float>(info.fps)))
        .Raw("seconds", Number(static_cast<float>(info.seconds)))
        .U64("frames", info.frames)
        .Done();
  } else if (t[1] == "frame" && t.size() >= 4) {
    uint64_t index = 0;
    if (!protocol::ParseU64(t[2], &index)) return protocol::Error(usage);
    const std::wstring video = Widen(Rest(t, 3));
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgb;
    if (!ReadVideoFrame(video, index, &width, &height, &rgb, &error)) return protocol::Error(error);
    const std::wstring png = video + L".frame" + std::to_wstring(index) + L".png";
    if (!WritePng(png, width, height, rgb, &error)) return protocol::Error(error);
    double sum[3] = {};
    for (size_t i = 0; i + 2 < rgb.size(); i += 3) {
      for (int c = 0; c < 3; ++c) sum[c] += rgb[i + static_cast<size_t>(c)];
    }
    const double pixels = std::max<double>(1.0, static_cast<double>(rgb.size() / 3)) * 255.0;
    return Reply()
        .Bool("ok", true)
        .Str("path", Narrow(png))
        .U64("width", width)
        .U64("height", height)
        .Raw("r", Number(static_cast<float>(sum[0] / pixels)))
        .Raw("g", Number(static_cast<float>(sum[1] / pixels)))
        .Raw("b", Number(static_cast<float>(sum[2] / pixels)))
        .Done();
  } else if (t[1] == "diff" && t.size() >= 5) {
    uint64_t a = 0, b = 0;
    if (!protocol::ParseU64(t[2], &a) || !protocol::ParseU64(t[3], &b)) return protocol::Error(usage);
    const std::wstring video = Widen(Rest(t, 4));
    uint32_t width = 0, height = 0, width_b = 0, height_b = 0;
    std::vector<uint8_t> first, second;
    if (!ReadVideoFrame(video, a, &width, &height, &first, &error) ||
        !ReadVideoFrame(video, b, &width_b, &height_b, &second, &error)) {
      return protocol::Error(error);
    }
    if (first.size() != second.size() || first.empty()) return protocol::Error("the two frames are not of one size");
    double sum = 0;
    for (size_t i = 0; i < first.size(); ++i) sum += std::abs(static_cast<int>(first[i]) - static_cast<int>(second[i]));
    return Reply()
        .Bool("ok", true)
        .U64("width", width)
        .U64("height", height)
        .Raw("difference", Number(static_cast<float>(sum / (static_cast<double>(first.size()) * 255.0))))
        .Done();
  } else if (t[1] != "state" || t.size() != 2) {
    return protocol::Error(usage);
  }
  const ui::VideoNow video = director::VideoState();
  return Reply()
      .Bool("ok", true)
      .Bool("busy", video.busy)
      .U64("frame", static_cast<uint64_t>(video.frame))
      .U64("frames", static_cast<uint64_t>(video.frames))
      .U64("serial", video.serial)
      .Bool("failed", video.failed)
      .Str("note", video.note)
      .U64("fps", static_cast<uint64_t>(video.fps))
      .Bool("png", video.png)
      .Bool("hardware", video.hardware)
      .Raw("seconds_left", Number(static_cast<float>(video.seconds_left)))
      .Raw("ms_wait", Number(static_cast<float>(video.ms_wait)))
      .Raw("ms_read", Number(static_cast<float>(video.ms_read)))
      .Raw("ms_resize", Number(static_cast<float>(video.ms_resize)))
      .Raw("ms_write", Number(static_cast<float>(video.ms_write)))
      // Frames taken before every vehicle on a drive or actor was in its place.
      .U64("vehicle_lag", director::VideoVehicleLag())
      .U64("vehicle_frames", director::VideoVehicleFrames())
      .U64("actor_lag", director::VideoActorLag())
      .U64("actor_frames", director::VideoActorFrames())
      .Bool("level_blasted", video.level_blasted)
      .U64("blast_count", video.blast_count)
      .Done();
}

// still export [key=value ...] [path] | still state: a still of the game's picture (director.h
// ExportStill; core/still_settings.h ApplyStillOption), and how the last one went.
std::string StillCommand(const Tokens& t) {
  const std::string usage = "usage: still export [preset|format|supersample|height|interface=<value> ...] [path] | still state";
  if (t.size() < 2) return protocol::Error(usage);
  std::string error;
  if (t[1] == "export") {
    StillSettings settings;
    size_t at = 2;
    for (; at < t.size(); ++at) {
      const size_t equals = t[at].find('=');
      if (equals == std::string::npos) break;
      if (!ApplyStillOption(std::string_view(t[at]).substr(0, equals), std::string_view(t[at]).substr(equals + 1), &settings,
                            &error)) {
        return protocol::Error(error);
      }
    }
    if (!director::ExportStill(Rest(t, at), settings, &error)) return protocol::Error(error);
  } else if (t[1] != "state" || t.size() != 2) {
    return protocol::Error(usage);
  }
  const ui::StillNow still = director::StillState();
  return Reply()
      .Bool("ok", true)
      .Bool("busy", still.busy)
      .Bool("supersample", still.supersample)
      .U64("serial", still.serial)
      .Bool("failed", still.failed)
      .Str("note", still.note)
      .Str("path", still.path)
      .Done();
}

// booth state: the catalog's booth (director.h), as the editor's "Select your actor" has it.
// booth sheet <cell>: for tests, the middle of the next frame goes into the portraits' sheet as
// that cell, the way a soldier's portrait does.
std::string BoothCommand(const Tokens& t) {
  if (t.size() == 3 && t[1] == "sheet") {
    uint64_t cell = 0;
    if (!protocol::ParseU64(t[2], &cell) || cell >= static_cast<uint64_t>(kPortraitCells)) {
      return protocol::Error("no such cell of the sheet");
    }
    overlay::Stats stats;
    std::string error;
    std::vector<uint8_t> pixels, portrait;
    if (!overlay::Measure(&stats, &error, &pixels, false)) return protocol::Error(error);
    if (!MakePortrait(pixels.data(), stats.width, stats.height, 0.4f, 0.2f, 0.6f, 0.8f, &portrait) ||
        !overlay::SetPortrait(static_cast<int>(cell), portrait)) {
      return protocol::Error("no portrait could be made of the frame");
    }
  } else if (t.size() != 2 || t[1] != "state") {
    return protocol::Error("usage: booth state | booth sheet <cell>");
  }
  const ui::BoothNow now = director::BoothState();
  const director::BoothInfo info = director::Booth();
  size_t kept = 0, uploaded = 0;
  overlay::Portraits(&kept, &uploaded);
  return Reply()
      .Bool("ok", true)
      .Bool("open", now.open)
      .Bool("busy", now.busy)
      .Addr("kind", static_cast<uintptr_t>(now.kind))
      .Bool("standing", now.standing)
      .Addr("soldier", static_cast<uintptr_t>(info.soldier))
      .Raw("spot", Floats(info.spot, 3))
      .Raw("camera", Floats(info.camera, 3))
      .Raw("feet", Floats(now.feet, 3))
      .Bool("failed", now.failed)
      .Str("note", now.note)
      .U64("portraits", info.portraits)
      .U64("portraits_kept", kept)
      .U64("portraits_drawn", uploaded)
      .Done();
}

// cast state | cast on | cast off: the keeping of the film's cast (director.h CastKeeping). Off, a
// soldier made by command stays though no actor has him.
std::string CastCommand(const Tokens& t) {
  if (t.size() != 2 || (t[1] != "state" && t[1] != "on" && t[1] != "off")) {
    return protocol::Error("usage: cast state | cast on | cast off");
  }
  if (t[1] != "state") director::KeepCast(t[1] == "on");
  const director::CastKept kept = director::CastKeeping();
  return Reply()
      .Bool("ok", true)
      .Bool("on", kept.on)
      .Bool("stands", kept.stands)
      .Bool("asked", kept.asked)
      .U64("item", static_cast<uint64_t>(kept.item))
      .U64("wanting", kept.wanting)
      .U64("spare", kept.spare)
      .U64("fresh", kept.fresh)
      .U64("given", kept.given)
      .U64("asked_for", kept.asked_for)
      .U64("taken", kept.taken)
      .U64("failed", kept.failed)
      .Str("note", kept.note)
      .Done();
}

// [x, y, z] as JSON.
std::string Numbers3(const float* xyz) {
  return "[" + Number(xyz[0]) + "," + Number(xyz[1]) + "," + Number(xyz[2]) + "]";
}

// film rig [state] | film rig at <frame> [video] | film rig own|watch|follow|eyes [<actor item>]: the
// camera in use watching, riding with or seeing through the eyes of an actor (core/camera_rig.h), as
// the Camera page's Actor section sets it, and what it sees at the playhead or a frame: as the
// editor's view has it, or as a video would (`video`: the film's plan alone).
std::string FilmRig(const Tokens& t) {
  const std::string usage =
      "usage: film rig [state] | film rig at <frame> [video] | film rig own|watch|follow|eyes [<actor item>]";
  std::string error;
  double frame = -1;
  bool video = false;
  if (t.size() == 2 || (t.size() == 3 && t[2] == "state")) {
  } else if ((t.size() == 4 || t.size() == 5) && t[2] == "at") {
    float at = 0;
    if (!ParseNumber(t[3], &at) || at < 0) return protocol::Error("not a frame: " + t[3]);
    frame = at;
    if (t.size() == 5) {
      if (t[4] != "video") return protocol::Error(usage);
      video = true;
    }
  } else {
    CameraRig rig = CameraRig::Own;
    if (t.size() < 3 || t.size() > 4 || !CameraRigFromName(t[2], &rig)) return protocol::Error(usage);
    uint64_t subject = 0;
    if (t.size() == 4 && (!protocol::ParseU64(t[3], &subject) || subject == 0 || subject > 0x7FFFFFFF)) {
      return protocol::Error("not an actor item: " + t[3]);
    }
    if (!director::SetRig(rig, static_cast<int>(subject), &error)) return protocol::Error(error);
  }
  director::RigState state;
  if (!director::Rig(frame, video, &state, &error)) return protocol::Error(error);
  Reply reply;
  reply.Bool("ok", true)
      .U64("camera", static_cast<uint64_t>(state.camera))
      .Str("camera_name", state.camera_name)
      .Str("rig", CameraRigName(state.rig))
      .U64("subject", static_cast<uint64_t>(state.subject))
      .Str("subject_name", state.subject_name)
      .U64("anchored", state.anchored)
      .Raw("frame", Number(state.frame))
      .Str("plan", video ? "video" : "editor")
      .Bool("known", state.known)
      .Bool("planned", state.planned);
  if (state.known) reply.Raw("at", Numbers3(state.at.position)).Raw("heading", Number(state.at.heading));
  reply.Bool("seen", state.seen);
  if (state.seen) {
    reply.Raw("position", Numbers3(state.view.position))
        .Raw("yaw", Number(state.view.yaw))
        .Raw("pitch", Number(state.view.pitch))
        .Raw("roll", Number(state.view.roll))
        .Raw("fov", Number(state.view.fov));
  }
  return reply.Done();
}

// film actor <x> <y> <z> [degrees]: an actor with a mark and no soldier (the game never makes one for
// it), for a test of the cameras that work with actors where there are no soldiers (the stand-in).
std::string FilmActor(const Tokens& t) {
  const std::string usage = "usage: film actor <x> <y> <z> [degrees]";
  if (t.size() != 5 && t.size() != 6) return protocol::Error(usage);
  float position[3] = {0, 0, 0};
  float degrees = 0;
  for (int i = 0; i < 3; ++i) {
    if (!ParseNumber(t[2 + static_cast<size_t>(i)], &position[i])) return protocol::Error("not a place: " + t[2 + static_cast<size_t>(i)]);
  }
  if (t.size() == 6 && !ParseNumber(t[5], &degrees)) return protocol::Error("not a facing: " + t[5]);
  std::string error;
  const int id = director::AddMarkedActor(position, degrees, &error);
  if (id == 0) return protocol::Error(error);
  return Reply().Bool("ok", true).U64("item", static_cast<uint64_t>(id)).Done();
}

// film look list | key <channel> <frame> <value> [ease] | unkey <channel> <frame> | clear [channel] | autofocus <actor|off>
std::string FilmLook(const Tokens& t) {
  const std::string usage = "usage: film look list | film look key <dof-focus|dof-blur|exposure|fade> <frame> <value> [ease] | "
                            "film look unkey <channel> <frame> | film look clear [channel] | film look autofocus <actor|off>";
  if (t.size() < 3) return protocol::Error(usage);
  std::string error;
  const std::string& sub = t[2];
  if (sub == "key" && (t.size() == 6 || t.size() == 7)) {
    LookChannel ch = LookChannel::DofFocus;
    int frame = 0;
    float value = 0;
    KeyEase ease = KeyEase::Smooth;
    if (!LookChannelFromName(t[3], &ch)) return protocol::Error("unknown look channel: " + t[3]);
    if (!ParseFrame(t[4], &frame)) return protocol::Error("not a frame: " + t[4]);
    if (!ParseNumber(t[5], &value)) return protocol::Error("not a number: " + t[5]);
    if (t.size() == 7 && !KeyEaseFromName(t[6], &ease)) return protocol::Error("not an ease: " + t[6]);
    if (!director::SetLookCurveKey(ch, frame, value, ease, &error)) return protocol::Error(error);
  } else if (sub == "unkey" && t.size() == 5) {
    LookChannel ch = LookChannel::DofFocus;
    int frame = 0;
    if (!LookChannelFromName(t[3], &ch)) return protocol::Error("unknown look channel: " + t[3]);
    if (!ParseFrame(t[4], &frame)) return protocol::Error("not a frame: " + t[4]);
    if (!director::RemoveLookCurveKey(ch, frame, &error)) return protocol::Error(error);
  } else if (sub == "clear" && (t.size() == 3 || t.size() == 4)) {
    LookChannel ch = LookChannel::DofFocus;
    if (t.size() == 4 && !LookChannelFromName(t[3], &ch)) return protocol::Error("unknown look channel: " + t[3]);
    if (!director::ClearLookCurve(t.size() == 3, ch, &error)) return protocol::Error(error);
  } else if (sub == "autofocus" && t.size() == 4) {
    int actor = 0;
    if (t[3] != "off" && t[3] != "0") {
      if (!ParseFrame(t[3], &actor) || actor <= 0) return protocol::Error("not an actor id or off: " + t[3]);
    }
    if (!director::SetLookAutoFocus(actor, &error)) return protocol::Error(error);
  } else if (sub != "list" || t.size() != 3) {
    return protocol::Error(usage);
  }
  const director::LookCurvesState state = director::LookCurves();
  auto keys_json = [](const std::vector<LookKey>& keys) {
    std::string out = "[";
    for (size_t i = 0; i < keys.size(); ++i) {
      if (i) out.push_back(',');
      out += Reply()
                 .U64("frame", static_cast<uint64_t>(keys[i].frame))
                 .Raw("value", Number(keys[i].value))
                 .Str("ease", KeyEaseName(keys[i].ease))
                 .Done();
    }
    out.push_back(']');
    return out;
  };
  return Reply()
      .Bool("ok", true)
      .U64("autofocus", static_cast<uint64_t>(std::max(0, state.dof_focus_actor)))
      .Raw("dof_focus", keys_json(state.dof_focus))
      .Raw("dof_blur", keys_json(state.dof_blur))
      .Raw("exposure", keys_json(state.exposure))
      .Raw("fade", keys_json(state.fade))
      .Done();
}

// film ramp list | key <frame> <speed> [ease] | unkey <frame> | clear
std::string FilmRamp(const Tokens& t) {
  const std::string usage = "usage: film ramp list | film ramp key <frame> <0.05 to 4> [ease] | "
                            "film ramp unkey <frame> | film ramp clear";
  if (t.size() < 3) return protocol::Error(usage);
  std::string error;
  const std::string& sub = t[2];
  if (sub == "key" && (t.size() == 5 || t.size() == 6)) {
    int frame = 0;
    float speed = 1.0f;
    KeyEase ease = KeyEase::Smooth;
    if (!ParseFrame(t[3], &frame)) return protocol::Error("not a frame: " + t[3]);
    if (!ParseNumber(t[4], &speed)) return protocol::Error("not a speed: " + t[4]);
    if (t.size() == 6 && !KeyEaseFromName(t[5], &ease)) return protocol::Error("not an ease: " + t[5]);
    if (!director::SetSpeedRampKey(frame, speed, ease, &error)) return protocol::Error(error);
  } else if (sub == "unkey" && t.size() == 4) {
    int frame = 0;
    if (!ParseFrame(t[3], &frame)) return protocol::Error("not a frame: " + t[3]);
    if (!director::RemoveSpeedRampKey(frame, &error)) return protocol::Error(error);
  } else if (sub == "clear" && t.size() == 3) {
    if (!director::ClearSpeedRamp(&error)) return protocol::Error(error);
  } else if (sub != "list" || t.size() != 3) {
    return protocol::Error(usage);
  }
  const director::LookCurvesState state = director::LookCurves();
  std::string list = "[";
  for (size_t i = 0; i < state.speed.size(); ++i) {
    if (i) list.push_back(',');
    list += Reply()
                .U64("frame", static_cast<uint64_t>(state.speed[i].frame))
                .Raw("speed", Number(state.speed[i].speed))
                .Str("ease", KeyEaseName(state.speed[i].ease))
                .Done();
  }
  list.push_back(']');
  return Reply().Bool("ok", true).Raw("active", Number(state.active_ramp)).Raw("keys", list).Done();
}

std::string FilmCommand(const Tokens& t) {
  const std::string usage = "usage: film state | film key | film unkey [frame] | film playhead <frame> | "
                            "film play [cinematic] | film stop | film pause | film clear | film length <frames> | "
                            "film move <from> <to> | film ease <frame> <smooth|ease|ease-in|ease-out|linear|hold> | "
                            "film speed <0.05 to 4> | film view camera|free | film reset-stage | film clip list|add|remove | "
                            "film look list|key|unkey|clear|autofocus | film ramp list|key|unkey|clear | "
                            "film walk ... | film light list|add|key|use|remove | "
                            "film vehicle list|add|move|turn|version|show|remove | "
                            "film drive list|add|points|speed|seconds|start|curve|rolling|lift|remove|at|clashes|take ... | "
                            "film rig [state|at <frame> [video]|own|watch|follow|eyes [<actor item>]] | "
                            "film actor <x> <y> <z> [degrees]";
  if (t.size() < 2) return protocol::Error(usage);
  if (t[1] == "clip") return FilmClips(t);
  if (t[1] == "look") return FilmLook(t);
  if (t[1] == "ramp") return FilmRamp(t);
  if (t[1] == "rig") return FilmRig(t);
  if (t[1] == "actor") return FilmActor(t);
  if (t[1] == "walk") return walk_commands::Film(t);
  if (t[1] == "light") return light_commands::Film(t);
  if (t[1] == "vehicle") return vehicle_commands::Film(t);
  if (t[1] == "drive") return drive_commands::Film(t);
  if (t[1] == "workspace") {
    const std::string ws_usage = "usage: film workspace [state | <in> <out> | clear]";
    Settings cur = keys::Get();
    std::string err;
    if (t.size() == 3 && t[2] == "clear") {
      cur.video.range = ExportRange::CameraKeys;
      if (!keys::Set(cur, &err)) return protocol::Error(err);
    } else if (t.size() == 4) {
      int in_f = 0, out_f = 0;
      if (!ParseFrame(t[2], &in_f) || !ParseFrame(t[3], &out_f) || out_f <= in_f) {
        return protocol::Error("workspace requires <in> <out> with out > in");
      }
      cur.video.range = ExportRange::Custom;
      cur.video.in = in_f;
      cur.video.out = out_f;
      if (!keys::Set(cur, &err)) return protocol::Error(err);
    } else if (!(t.size() == 2 || (t.size() == 3 && t[2] == "state"))) {
      return protocol::Error(ws_usage);
    }
    const ExportSettings& v = keys::Get().video;
    return Reply()
        .Bool("ok", true)
        .Bool("custom", v.range == ExportRange::Custom)
        .Str("range", ExportRangeName(v.range))
        .Raw("in", std::to_string(v.in))
        .Raw("out", std::to_string(v.out))
        .Done();
  }
  std::string error;
  bool done = true;
  int a = 0;
  int b = 0;
  const std::string& verb = t[1];
  if (verb == "state" && t.size() == 2) {
  } else if (verb == "key" && t.size() == 2) {
    done = director::KeyHere(&error);
  } else if (verb == "unkey" && t.size() == 2) {
    done = director::UnkeyLast(&error);
  } else if (verb == "unkey" && t.size() == 3) {
    if (!ParseFrame(t[2], &a)) return protocol::Error("not a frame: " + t[2]);
    done = director::Unkey(a, &error);
  } else if (verb == "playhead" && (t.size() == 3 || (t.size() == 4 && t[3] == "drag"))) {
    if (!ParseFrame(t[2], &a)) return protocol::Error("not a frame: " + t[2]);
    done = director::SetPlayhead(a, &error, t.size() == 4);
  } else if (verb == "play" && t.size() == 2) {
    done = director::Play(&error);
  } else if (verb == "play" && t.size() == 3 && (t[2] == "cinematic" || t[2] == "start")) {
    done = director::PlayCinematic(&error);
  } else if (verb == "stop" && t.size() == 2) {
    director::Stop();
  } else if (verb == "speed" && t.size() == 3) {
    float speed = 0;
    if (!ParseNumber(t[2], &speed)) return protocol::Error("not a speed: " + t[2]);
    done = director::SetSpeed(speed, &error);
  } else if (verb == "view" && t.size() == 3 && (t[2] == "camera" || t[2] == "free")) {
    director::SetLookingThrough(t[2] == "camera");
  } else if (verb == "pause" && t.size() == 2) {
    // What N does: the film plays and pauses; the world is left as it is.
    director::TogglePlay();
  } else if (verb == "clear" && t.size() == 2) {
    director::Clear();
  } else if (verb == "reset-stage" && t.size() == 2) {
    const std::string note = director::ResetStage();
    const ui::VideoNow v = director::VideoState();
    return Reply()
        .Bool("ok", true)
        .Bool("level_blasted", v.level_blasted)
        .U64("blast_count", v.blast_count)
        .Str("note", note)
        .Done();
  } else if (verb == "length" && t.size() == 3) {
    if (!ParseFrame(t[2], &a)) return protocol::Error("not a number of frames: " + t[2]);
    done = director::SetLength(a, &error);
  } else if (verb == "move" && t.size() == 4) {
    if (!ParseFrame(t[2], &a) || !ParseFrame(t[3], &b)) return protocol::Error("not frames: " + t[2] + " " + t[3]);
    done = director::MoveKey(a, b, &error);
  } else if (verb == "ease" && t.size() == 4) {
    KeyEase ease = KeyEase::Smooth;
    if (!ParseFrame(t[2], &a)) return protocol::Error("not a frame: " + t[2]);
    if (!KeyEaseFromName(t[3], &ease)) return protocol::Error("not an ease: " + t[3]);
    done = director::EaseKey(a, ease, &error);
  } else {
    return protocol::Error(usage);
  }
  if (!done) return protocol::Error(error);
  return FilmReply();
}

// look state | look set <name> <value> | look reset <name>: the values the editor's Camera,
// Look and World pages change, by name.
std::string Look(const Tokens& t) {
  const std::string usage = "usage: look state | look set <name> <value> | look reset <name>";
  std::string error;
  if (t.size() == 4 && t[1] == "set") {
    float value = 0;
    if (!ParseNumber(t[3], &value)) return protocol::Error("not a number: " + t[3]);
    if (!director::SetKnob(t[2], value, &error)) return protocol::Error(error);
  } else if (t.size() == 3 && t[1] == "reset") {
    if (!director::ResetKnob(t[2], &error)) return protocol::Error(error);
  } else if (t.size() != 2 || t[1] != "state") {
    return protocol::Error(usage);
  }
  std::string list = "[";
  for (const director::KnobState& knob : director::Knobs()) {
    if (list.size() > 1) list.push_back(',');
    Reply item;
    item.Str("name", knob.name).Bool("reached", knob.reached);
    if (knob.reached) item.Raw("value", Number(knob.value));
    item.Bool("changed", knob.changed);
    list += item.Done();
  }
  list.push_back(']');
  return Reply().Bool("ok", true).Raw("knobs", list).Done();
}

// keys state | keys set <id> <1|2> <key|none> | keys reset <id|all> | keys size <share> |
// keys label <on|off> | keys animations <on|off> | keys accent <colour>: the person's keys and
// the editor's settings (plugin/keys.h), as Settings shows and changes them. A change is written
// to the settings file, as one made in Settings is. The accent is six hex digits, with or
// without # (PowerShell reads a # as a comment), or a choice's name (core/accent.h).
std::string KeysCommand(const Tokens& t) {
  const std::string usage =
      "usage: keys state | keys set <id> <1|2> <key, e.g. Ctrl+Shift+S, or none> | keys reset <id|all> | "
      "keys size <0.5 to 1.5> | keys label <on|off> | keys animations <on|off> | "
      "keys accent <RRGGBB, or amber, lime, cyan, blue, violet, pink> | keys turn <mouse|drag>";
  Settings settings = keys::Get();
  bool change = true;
  if (t.size() == 5 && t[1] == "set" && (t[3] == "1" || t[3] == "2")) {
    const int slot = t[3] == "1" ? 0 : 1;
    const KeyBinding* binding = settings.keys.Find(t[2]);
    if (!binding) return protocol::Error("no binding " + t[2]);
    if (t[4] == "none") {
      settings.keys.Clear(t[2], slot);
    } else {
      Chord chord;
      if (!ParseChord(t[4], &chord)) return protocol::Error("not a key: " + t[4]);
      if (!CanBind(*binding, chord)) return protocol::Error(t[4] + " cannot be given to " + t[2]);
      settings.keys.Set(t[2], slot, chord);
    }
  } else if (t.size() == 3 && t[1] == "reset") {
    if (t[2] == "all") {
      settings.keys.ResetAll();
    } else {
      if (!settings.keys.Find(t[2])) return protocol::Error("no binding " + t[2]);
      settings.keys.Reset(t[2]);
    }
  } else if (t.size() == 3 && t[1] == "size") {
    float share = 0;
    if (!ParseNumber(t[2], &share) || share < kInterfaceSizeLeast || share > kInterfaceSizeMost) return protocol::Error(usage);
    settings.interface_size = share;
  } else if (t.size() == 3 && (t[1] == "label" || t[1] == "animations") && (t[2] == "on" || t[2] == "off")) {
    (t[1] == "label" ? settings.camera_label : settings.motion) = t[2] == "on";
  } else if (t.size() == 3 && t[1] == "accent") {
    if (!ParseAccent(t[2], &settings.accent)) return protocol::Error("not a colour: " + t[2] + "; " + usage);
  } else if (t.size() == 3 && t[1] == "turn" && (t[2] == "mouse" || t[2] == "drag")) {
    settings.turn_follows_mouse = t[2] == "mouse";
  } else if (t.size() == 2 && t[1] == "state") {
    change = false;
  } else {
    return protocol::Error(usage);
  }
  std::string written_error;
  const bool written = !change || keys::Set(settings, &written_error);
  std::string list = "[";
  for (const KeyBinding& binding : settings.keys.bindings()) {
    if (list.size() > 1) list.push_back(',');
    std::string chords = "[";
    for (const Chord& chord : binding.chords) {
      if (chords.size() > 1) chords.push_back(',');
      chords += "\"" + protocol::Escape(chord.key != 0 ? ChordText(chord) : std::string()) + "\"";
    }
    chords.push_back(']');
    const char* scope = binding.scope == KeyScope::Director ? "anywhere" : binding.scope == KeyScope::Flight ? "flying" : "editor";
    list += Reply()
                .Str("id", binding.id)
                .Str("scope", scope)
                .Bool("held", binding.held)
                .Raw("keys", chords)
                .Bool("default", settings.keys.IsDefault(binding.id))
                .Done();
  }
  list.push_back(']');
  Reply reply;
  reply.Bool("ok", true)
      .Str("file", keys::Path())
      .Str("load_problem", keys::LoadProblem())
      .U64("revision", keys::Revision())
      .Bool("capturing", keys::Capturing())
      .Raw("interface_size", Number(settings.interface_size))
      .Bool("camera_label", settings.camera_label)
      .Bool("animations", settings.motion)
      .Str("accent", AccentText(settings.accent))
      .Str("turn", settings.turn_follows_mouse ? "mouse" : "drag");
  if (const char* name = AccentName(settings.accent)) reply.Str("accent_name", name);
  if (!written) reply.Str("not_written", written_error);
  return reply.Raw("bindings", list).Done();
}

// shelf list | shelf keep <actor> <performance index> [name] | shelf put <actor> <pose name> |
// shelf remove <pose name> | shelf star <clip path>: the person's shelf (core/pose_shelf.h), kept with
// the settings, as the animation browser shows it at the top of its folders: poses (a clip and a moment
// of it, put on any actor held), starred clips and the ones used last. keep takes the moment at the
// playhead, as Keep a pose does; star stars a clip or takes its star away.
std::string ShelfCommand(const Tokens& t) {
  const std::string usage =
      "usage: shelf list | shelf keep <actor> <performance index> [name] | shelf put <actor> <pose name> | "
      "shelf remove <pose name> | shelf star <clip path>";
  std::string error;
  std::string kept;
  int starred = -1;
  if (t.size() >= 4 && t[1] == "keep") {
    uint64_t item = 0;
    int index = 0;
    if (!protocol::ParseU64(t[2], &item) || item > 0x7FFFFFFF || !ParseFrame(t[3], &index)) return protocol::Error(usage);
    if (!director::KeepActorPose(static_cast<int>(item), index, Rest(t, 4), &kept, &error)) return protocol::Error(error);
  } else if (t.size() >= 4 && t[1] == "put") {
    uint64_t item = 0;
    if (!protocol::ParseU64(t[2], &item) || item > 0x7FFFFFFF) return protocol::Error(usage);
    if (!director::PutActorPose(static_cast<int>(item), Rest(t, 3), &error)) return protocol::Error(error);
  } else if (t.size() >= 3 && t[1] == "remove") {
    Settings settings = keys::Get();
    if (!RemovePose(&settings.shelf, Rest(t, 2))) return protocol::Error("no pose " + Rest(t, 2) + " on the shelf");
    if (!keys::Set(settings, &error)) return protocol::Error(error);
  } else if (t.size() == 3 && t[1] == "star") {
    if (!IsClipPath(t[2])) return protocol::Error("a clip is starred by its path (anim list)");
    Settings settings = keys::Get();
    starred = ToggleFavourite(&settings.shelf, t[2]) ? 1 : 0;
    if (!keys::Set(settings, &error)) return protocol::Error(error);
  } else if (t.size() != 2 || t[1] != "list") {
    return protocol::Error(usage);
  }
  const Settings settings = keys::Get();
  std::string poses = "[";
  for (const Pose& pose : settings.shelf.poses) {
    if (poses.size() > 1) poses.push_back(',');
    poses += Reply().Str("name", pose.name).Str("clip", pose.clip).U64("moment", static_cast<uint64_t>(pose.moment)).Done();
  }
  poses.push_back(']');
  const auto strings = [](const std::vector<std::string>& list) {
    std::string out = "[";
    for (const std::string& one : list) out += (out.size() > 1 ? ",\"" : "\"") + protocol::Escape(one) + "\"";
    return out + "]";
  };
  Reply reply;
  reply.Bool("ok", true);
  if (!kept.empty()) reply.Str("kept", kept);
  if (starred >= 0) reply.Bool("starred", starred == 1);
  return reply.Raw("poses", poses).Raw("favourites", strings(settings.shelf.favourites)).Raw("recent", strings(settings.shelf.recent)).Done();
}

// actor list: the film's actors whose soldiers are in the level, as the editor's outliner shows
// them. actor soldiers: every soldier of the level and what the director makes of it. actor
// frame <soldier id>: the camera brought to it (as a double click on the actor's row does).
// actor show|hide <actor item>: as the Visible switch on the actor's page. Actors are added
// with `ui run add-actor`.
// stage refresh | stage state | stage cues [words...] | stage mark <soldier> <x> <y> <z> [heading] |
// stage parts <soldier> |
// stage play <soldier> <cue> | stage stop <soldier> | stage hold <soldier> on|off. A soldier is a
// client soldier's id, as `actor soldiers` gives it. stage kinds: the kinds of soldier the game has
// loaded; stage spawn takes one by its place in that list. stage spawners: the level's spawners and
// what each is known to give; stage unspawn <spawner>: it takes all its soldiers away; stage clear:
// every spawner does (stage cleared: how that went); stage calm on|off|state: the World page's Calm stage.
// The clips of the browser's played through cues of the level's (stage.h ClipSwaps), for stage state.
std::string SwapList() {
  std::string list = "[";
  for (const stage::ClipSwap& swap : stage::ClipSwaps()) {
    std::string soldiers = "[";
    for (const uintptr_t soldier : swap.soldiers) {
      char text[24];
      std::snprintf(text, sizeof(text), "\"0x%llX\"", static_cast<unsigned long long>(soldier));
      if (soldiers.size() > 1) soldiers.push_back(',');
      soldiers += text;
    }
    soldiers.push_back(']');
    if (list.size() > 1) list.push_back(',');
    list += Reply()
                .Addr("part", swap.part)
                .Str("host", swap.host)
                .Addr("own_clip", swap.own_clip)
                .Addr("clip", swap.clip)
                .Str("clip_name", swap.clip_name)
                .Addr("key", static_cast<uintptr_t>(swap.key))
                .U64("own_length", static_cast<uint64_t>(std::max(0, swap.own_clock.length)))
                .U64("own_offset", static_cast<uint64_t>(std::max(0, swap.own_clock.offset)))
                .Bool("own_loops", swap.own_clock.loops)
                .U64("length", static_cast<uint64_t>(std::max(0, swap.clock.length)))
                .U64("offset", static_cast<uint64_t>(std::max(0, swap.clock.offset)))
                .Bool("loops", swap.clock.loops)
                .Raw("soldiers", soldiers)
                .Done();
  }
  list.push_back(']');
  return list;
}

std::string StageCommand(const Tokens& t) {
  const std::string usage =
      "usage: stage refresh | stage state | stage cues [words...] | stage mark <soldier> <x> <y> <z> [heading] | "
      "stage own <soldier> <x> <y> <z> [heading] | stage travel <cue> [seconds] | "
      "stage parts <soldier> | stage play <soldier> <cue> | stage stop <soldier> | stage hold <soldier> on|off | "
      "stage pose <soldier> <cue> <sixtieths> [parts to a 60th] | stage from <soldier> <cue> <sixtieths> | stage end <soldier> | "
      "stage kinds | stage spawn <x> <y> <z> [heading [kind]] | stage made | stage spawners | "
      "stage unspawn <spawner> | stage clear | stage cleared | stage calm on|off|state | stage clip <soldier> <clip path> <sixtieths> [run] | "
      "stage unclip <soldier> | stage walk|walking|halt <soldier> ...";
  if (t.size() >= 2 && walk_commands::IsStageWalk(t[1])) return walk_commands::Stage(t);
  std::string error;
  if (t.size() == 2 && t[1] == "refresh") {
    if (!stage::Refresh(&error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Bool("started", true).Done();
  }
  if (t.size() == 2 && t[1] == "state") {
    const stage::Status s = stage::Get();
    const stage::Kept k = stage::KeptState();
    const stage::FilmHold film = stage::FilmHolds();
    return Reply()
        .Bool("ok", true)
        .U64("posed", film.posed)
        .U64("playing", film.playing)
        .U64("clocks", film.clocks)
        .U64("kept", k.marks)
        .U64("moves", k.moves)
        .U64("glides", k.glides)
        .U64("turns", k.turns)
        .U64("releases", k.releases)
        .U64("quieted", k.quieted)
        .U64("paths", k.paths)
        .U64("pinned", k.pinned)
        .U64("failures", k.failures)
        .Str("keep_error", k.error)
        .Bool("scanning", s.scanning)
        .Bool("ready", s.ready)
        .U64("soldiers", s.soldiers)
        .U64("spawners", s.spawners)
        .U64("cues", s.cues)
        .U64("warping", s.warping)
        .U64("host_pool", s.host_pool)
        .Raw("seconds", Number(static_cast<float>(s.seconds)))
        .Str("error", s.error)
        .Raw("swaps", SwapList())
        .Done();
  }
  if (t.size() >= 2 && t[1] == "cues") {
    std::string list = "[";
    const std::vector<stage::Cue> cues = stage::Cues();
    for (size_t i = 0; i < cues.size(); ++i) {
      bool match = true;
      for (size_t w = 2; w < t.size(); ++w) {
        std::string name = cues[i].name, word = t[w];
        for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (char& c : word) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (name.find(word) == std::string::npos) match = false;
      }
      if (!match) continue;
      if (list.size() > 1) list.push_back(',');
      list += Reply()
                  .U64("cue", i)
                  .Str("name", cues[i].name)
                  .Addr("state", cues[i].state)
                  .Raw("seconds", Number(cues[i].seconds))
                  .Bool("loops", cues[i].loops)
                  .Done();
    }
    list.push_back(']');
    return Reply().Bool("ok", true).Raw("cues", list).Done();
  }
  // Where a cue takes a soldier (stage.h TravelOf), by its number in `stage cues` or a clip's path
  // (`anim list`): at its end, and at `seconds` into it when given. A cycle's ahead / (length / 60)
  // is the speed its feet keep to (the crouched walk's, walk_plan.cpp MeasuredGaits).
  if ((t.size() == 3 || t.size() == 4) && t[1] == "travel") {
    uint64_t cue = 0;
    float seconds = -1;
    if (t.size() == 4 && !ParseNumber(t[3], &seconds)) return protocol::Error(usage);
    std::string name;
    if (protocol::ParseU64(t[2], &cue)) {
      const std::vector<stage::Cue> cues = stage::Cues();
      if (cue >= cues.size()) return protocol::Error("no such cue");
      name = cues[static_cast<size_t>(cue)].name;
    } else {
      name = t[2];
    }
    CueTravel travel;
    if (!stage::TravelOf(name, &travel, &error)) return protocol::Error(error);
    const Travel end = TravelInto(travel, travel.length / 60.0);
    Reply reply;
    reply.Bool("ok", true)
        .Str("cue", name)
        .U64("keys", travel.trajectory.keys.size())
        .Raw("rate", Number(travel.trajectory.rate))
        .U64("length", static_cast<uint64_t>(std::max(0, travel.length)))
        .Bool("loops", travel.loops)
        .Bool("moves", Moves(travel))
        .Raw("ahead", Number(end.ahead))
        .Raw("side", Number(end.side))
        .Raw("turn", Number(end.turn * 57.29578f));
    if (seconds >= 0) {
      const Travel at = TravelInto(travel, seconds);
      reply.Raw("at_ahead", Number(at.ahead)).Raw("at_side", Number(at.side)).Raw("at_turn", Number(at.turn * 57.29578f));
    }
    return reply.Done();
  }
  // A soldier of the director's own (stage.h Spawn): the request, and what each one made was read as.
  if (t.size() == 2 && t[1] == "kinds") {
    std::string list = "[";
    size_t index = 0;
    for (const stage::Kind& kind : stage::Kinds()) {
      if (list.size() > 1) list.push_back(',');
      list += Reply()
                  .U64("kind", index++)
                  .Str("name", kind.name)
                  .Str("kit", kind.kit)
                  .Addr("id", static_cast<uintptr_t>(kind.id))
                  .U64("spawners", kind.spawners)
                  .U64("ready", kind.ready)
                  .U64("made", kind.made)
                  .Done();
    }
    list.push_back(']');
    return Reply().Bool("ok", true).Bool("read", stage::Get().ready).Raw("kinds", list).Done();
  }
  if (t.size() >= 5 && t.size() <= 7 && t[1] == "spawn") {
    float position[3];
    for (int i = 0; i < 3; ++i) {
      if (!ParseNumber(t[2 + i], &position[i])) return protocol::Error(usage);
    }
    float heading = 0;
    if (t.size() >= 6 && !ParseNumber(t[5], &heading)) return protocol::Error(usage);
    uint64_t kind = 0;
    if (t.size() == 7) {
      uint64_t index = 0;
      const std::vector<stage::Kind> kinds = stage::Kinds();
      if (!protocol::ParseU64(t[6], &index) || index >= kinds.size()) return protocol::Error("no such kind (stage kinds)");
      kind = kinds[static_cast<size_t>(index)].id;
    }
    // Never an actor's own soldier (2026-12-08: one was given away, and his keeper took him back).
    std::vector<uintptr_t> taken;
    for (const director::Soldier& soldier : director::Soldiers()) {
      if (soldier.actor != 0) taken.push_back(static_cast<uintptr_t>(soldier.id));
    }
    if (!stage::SpawnLater(position, heading, taken, kind)) return protocol::Error("the stage is at work: try again in a moment");
    return Reply().Bool("ok", true).Bool("started", true).Done();
  }
  if (t.size() == 2 && t[1] == "spawners") {
    const auto arms = [](Arms a) { return a == Arms::Armed ? "armed" : a == Arms::Unarmed ? "unarmed" : "unknown"; };
    const auto kits = [](Kits k) { return k == Kits::Given ? "given" : k == Kits::Ignored ? "ignored" : "unknown"; };
    std::string list = "[";
    for (const SpawnerSlot& slot : stage::Spawners()) {
      if (list.size() > 1) list.push_back(',');
      list += Reply()
                  .Addr("spawner", static_cast<uintptr_t>(slot.id))
                  .Str("kit", KitLabel(slot.kit))
                  .U64("alive", static_cast<uint64_t>(slot.alive))
                  .U64("ours", static_cast<uint64_t>(slot.ours))
                  .Bool("ready", slot.ready)
                  .Str("arms", arms(slot.arms))
                  .Str("kits", kits(slot.kits))
                  .Bool("walks", slot.walks)
                  .Done();
    }
    list.push_back(']');
    return Reply().Bool("ok", true).Raw("spawners", list).Done();
  }
  if (t.size() == 3 && t[1] == "unspawn") {
    uint64_t spawner = 0;
    if (!protocol::ParseU64(t[2], &spawner)) return protocol::Error(usage);
    bool known = false;
    for (const SpawnerSlot& slot : stage::Spawners()) known = known || slot.id == spawner;
    if (!known) return protocol::Error("not a spawner of this level (stage spawners)");
    if (!stage::UnspawnLater({spawner})) return protocol::Error("the stage is at work: try again in a moment");
    return Reply().Bool("ok", true).Bool("started", true).Done();
  }
  if (t.size() == 2 && t[1] == "clear") {
    if (!stage::ClearLevelLater()) return protocol::Error("the stage is at work: try again in a moment");
    return Reply().Bool("ok", true).Bool("started", true).Done();
  }
  // stage calm on|off|state: the World page's Calm stage (director.h CalmState).
  if (t.size() == 3 && t[1] == "calm") {
    if (t[2] == "on" || t[2] == "off") {
      if (!director::SetCalm(t[2] == "on", &error)) return protocol::Error(error);
    } else if (t[2] != "state") {
      return protocol::Error("usage: stage calm on|off|state");
    }
    const director::CalmState calm = director::CalmNow();
    return Reply()
        .Bool("ok", true)
        .Bool("on", calm.on)
        .Bool("known", calm.known)
        .U64("left", calm.left)
        .Bool("waiting", calm.waiting)
        .U64("clears", calm.clears)
        .Done();
  }
  if (t.size() == 2 && t[1] == "cleared") {
    const stage::Cleared last = stage::LastClear();
    return Reply()
        .Bool("ok", true)
        .Bool("busy", last.busy)
        .U64("serial", last.serial)
        .Bool("failed", last.failed)
        .Str("note", last.note)
        .U64("spawners", last.spawners)
        .U64("soldiers", last.soldiers)
        .U64("left", last.left)
        .Done();
  }
  if (t.size() == 2 && t[1] == "made") {
    const stage::Spawned last = stage::LastSpawn();
    std::string list = "[";
    for (const stage::Made& made : stage::MadeSoldiers()) {
      if (list.size() > 1) list.push_back(',');
      list += Reply()
                  .Addr("client", made.client_soldier)
                  .Addr("server", made.server_soldier)
                  .Addr("spawner", made.spawner)
                  .Addr("kind", static_cast<uintptr_t>(made.kind))
                  .Str("kit", KitLabel(made.kit))
                  .Bool("right", made.right)
                  .Bool("armed", made.armed)
                  .U64("spawner_before", made.spawner_before)
                  .U64("spawner_after", made.spawner_after)
                  .U64("ai_players_before", made.players_before)
                  .U64("ai_players_after", made.players_after)
                  .U64("client_soldiers_before", made.clients_before)
                  .U64("client_soldiers_after", made.clients_after)
                  .Raw("seconds", Number(static_cast<float>(made.seconds)))
                  .Done();
    }
    list.push_back(']');
    return Reply()
        .Bool("ok", true)
        .Bool("busy", last.busy)
        .U64("serial", last.serial)
        .Bool("failed", last.failed)
        .Str("note", last.note)
        .Addr("last", last.client_soldier)
        .Bool("last_made", last.made)
        .Raw("made", list)
        .Done();
  }
  uint64_t soldier = 0;
  if (t.size() < 3 || !protocol::ParseU64(t[2], &soldier)) return protocol::Error(usage);
  // The person's own soldier, moved on the update of `soldier`'s brain, as an actor's take moves
  // him: the way to stand him outside the mission's fence by command (`area`).
  if ((t.size() == 6 || t.size() == 7) && t[1] == "own") {
    float position[3];
    for (int i = 0; i < 3; ++i) {
      if (!ParseNumber(t[3 + i], &position[i])) return protocol::Error(usage);
    }
    float heading = 0;
    if (t.size() == 7 && !ParseNumber(t[6], &heading)) return protocol::Error(usage);
    if (!stage::MoveOwn(static_cast<uintptr_t>(soldier), position, heading, &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  if ((t.size() == 6 || t.size() == 7) && t[1] == "mark") {
    float position[3];
    for (int i = 0; i < 3; ++i) {
      if (!ParseNumber(t[3 + i], &position[i])) return protocol::Error(usage);
    }
    float heading = 0;
    if (t.size() == 7 && !ParseNumber(t[6], &heading)) return protocol::Error(usage);
    const bool ok = t.size() == 7 ? stage::MarkFacing(static_cast<uintptr_t>(soldier), position, heading, &error)
                                  : stage::Mark(static_cast<uintptr_t>(soldier), position, &error);
    if (!ok) return protocol::Error(error);
    return Reply().Bool("ok", true).Addr("server", stage::ServerOf(static_cast<uintptr_t>(soldier))).Done();
  }
  if (t.size() == 4 && t[1] == "face") {
    float heading = 0;
    if (!ParseNumber(t[3], &heading)) return protocol::Error(usage);
    if (!stage::Face(static_cast<uintptr_t>(soldier), heading, &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  if ((t.size() == 3 || t.size() == 6) && t[1] == "slot") {
    float write[3];
    for (size_t i = 0; i + 3 < t.size(); ++i) {
      if (!ParseNumber(t[3 + i], &write[i])) return protocol::Error(usage);
    }
    float v[8];
    uintptr_t where = 0;
    if (!stage::MachinePlace(static_cast<uintptr_t>(soldier), v, &where, t.size() == 6 ? write : nullptr, &error)) {
      return protocol::Error(error);
    }
    return Reply()
        .Bool("ok", true)
        .Addr("at", where)
        .Raw("x", Number(v[0]))
        .Raw("y", Number(v[1]))
        .Raw("z", Number(v[2]))
        .Raw("w", Number(v[3]))
        .Raw("qy", Number(v[5]))
        .Raw("qw", Number(v[7]))
        .Done();
  }
  if (t.size() == 3 && t[1] == "parts") {
    const stage::Parts parts = stage::PartsOf(static_cast<uintptr_t>(soldier));
    return Reply().Bool("ok", true).Addr("server", parts.soldier).Addr("brain", parts.brain).Addr("player", parts.player).Done();
  }
  if (t.size() == 4 && t[1] == "play") {
    uint64_t cue = 0;
    if (!protocol::ParseU64(t[3], &cue)) return protocol::Error(usage);
    if (!stage::Play(static_cast<uintptr_t>(soldier), static_cast<size_t>(cue), &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  if (t.size() == 3 && t[1] == "stop") {
    if (!stage::Stop(static_cast<uintptr_t>(soldier), &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  if (t.size() == 3 && t[1] == "performing") {
    return Reply()
        .Bool("ok", true)
        .Bool("performing", stage::Performing(static_cast<uintptr_t>(soldier)))
        .Bool("held_by_film", stage::HeldByTheFilm(static_cast<uintptr_t>(soldier)))
        .Done();
  }
  // As the film's clips ask (stage.h Pose, Perform, EndPerformance): only a request, carried out
  // on the stage's own thread. The cue by its number in `stage cues`.
  // A pose may be given in parts of a 60th: `stage pose <soldier> <cue> <parts> <parts to a 60th>`.
  if ((t.size() == 5 || (t.size() == 6 && t[1] == "pose")) && (t[1] == "pose" || t[1] == "from")) {
    uint64_t cue = 0, sixtieths = 0, substeps = 1;
    if (!protocol::ParseU64(t[3], &cue) || !protocol::ParseU64(t[4], &sixtieths) || sixtieths > 60 * 600 * kMostPoseSubsteps) {
      return protocol::Error(usage);
    }
    if (t.size() == 6 && (!protocol::ParseU64(t[5], &substeps) || substeps < 1 || substeps > kMostPoseSubsteps)) {
      return protocol::Error(usage);
    }
    const std::vector<stage::Cue> cues = stage::Cues();
    if (cue >= cues.size()) return protocol::Error("no such cue");
    const std::string name = cues[static_cast<size_t>(cue)].name;
    if (t[1] == "pose") {
      stage::Pose(static_cast<uintptr_t>(soldier), name, static_cast<int>(sixtieths), static_cast<int>(substeps));
    } else {
      stage::Perform(static_cast<uintptr_t>(soldier), name, static_cast<int>(sixtieths));
    }
    return Reply().Bool("ok", true).Str("cue", name).Done();
  }
  if (t.size() == 3 && t[1] == "end") {
    stage::EndPerformance(static_cast<uintptr_t>(soldier));
    return Reply().Bool("ok", true).Done();
  }
  // Any clip of the browser's (anim list), by its path, as the film asks for it: held at `sixtieths`
  // into it, or played on from there with `run`. Only a request: how it went shows in stage state
  // (swaps) and in `note`, what the film last could not have of him.
  if ((t.size() == 5 || (t.size() == 6 && t[5] == "run")) && t[1] == "clip") {
    uint64_t sixtieths = 0;
    if (!IsClipPath(t[3]) || !protocol::ParseU64(t[4], &sixtieths) || sixtieths > 60 * 600) return protocol::Error(usage);
    anim_library::Clip clip;
    if (!anim_library::Lookup(t[3], &clip)) return protocol::Error("no clip of that name is loaded (anim scan, then anim list)");
    if (t.size() == 6) {
      stage::Perform(static_cast<uintptr_t>(soldier), t[3], static_cast<int>(sixtieths));
    } else {
      stage::Pose(static_cast<uintptr_t>(soldier), t[3], static_cast<int>(sixtieths));
    }
    return Reply()
        .Bool("ok", true)
        .Addr("clip", clip.asset)
        .U64("length", static_cast<uint64_t>(std::max(0, clip.sixtieths)))
        .Str("note", stage::FilmNote(static_cast<uintptr_t>(soldier)))
        .Done();
  }
  if (t.size() == 3 && t[1] == "unclip") {
    stage::EndPerformance(static_cast<uintptr_t>(soldier));
    return Reply().Bool("ok", true).Str("note", stage::FilmNote(static_cast<uintptr_t>(soldier))).Done();
  }
  if (t.size() == 3 && t[1] == "note") {
    return Reply().Bool("ok", true).Str("note", stage::FilmNote(static_cast<uintptr_t>(soldier))).Done();
  }
  if (t.size() == 4 && t[1] == "hold" && (t[3] == "on" || t[3] == "off")) {
    if (!stage::Hold(static_cast<uintptr_t>(soldier), t[3] == "on", &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Bool("held", t[3] == "on").Done();
  }
  return protocol::Error(usage);
}

// ground state | ground cast <x> <y> <z> <x> <y> <z> | ground below <x> <y> <z>: the level's
// static world and terrain, asked of the game's own ray cast (plugin/ground.h). A cast is made in
// the editor's next frame, so the editor must be drawn. below: the floor under a point, the first
// thing met going down from core/cast kFloorReach over it.
std::string GroundCommand(const Tokens& t) {
  const std::string usage = "usage: ground state | ground cast <x> <y> <z> <x> <y> <z> | ground below <x> <y> <z>";
  if (t.size() == 2 && t[1] == "state") {
    const ground::State s = ground::Get();
    return Reply()
        .Bool("ok", true)
        .Bool("supported", s.supported)
        .Bool("usable", s.usable)
        .Addr("preset", s.preset)
        .U64("casts", s.casts)
        .U64("hits", s.hits)
        .U64("faults", s.faults)
        .Str("error", s.error)
        .Done();
  }
  const bool below = t.size() == 5 && t[1] == "below";
  if (!below && !(t.size() == 8 && t[1] == "cast")) return protocol::Error(usage);
  float from[3], to[3];
  for (int i = 0; i < 3; ++i) {
    if (!ParseNumber(t[2 + i], &from[i])) return protocol::Error(usage);
    if (!below && !ParseNumber(t[5 + i], &to[i])) return protocol::Error(usage);
  }
  if (below) {
    for (int i = 0; i < 3; ++i) to[i] = from[i];
    from[1] += kFloorReach;
    to[1] -= kFloorDepth;
  }
  float hit[3] = {0, 0, 0};
  std::string error;
  if (!ground::CastNextFrame(from, to, hit, 2000, &error)) return protocol::Error(error);
  return Reply().Bool("ok", true).Raw("x", Number(hit[0])).Raw("y", Number(hit[1])).Raw("z", Number(hit[2])).Done();
}

std::string Actor(const Tokens& t) {
  const std::string usage =
      "usage: actor list | actor soldiers | actor frame <soldier id> | actor show <actor> | actor hide <actor> | "
      "actor mark <actor> <x> <y> <z> | actor face <actor> <degrees> | actor aim <actor> <target|off|x y z> | actor free <actor> | "
      "actor perform <actor> <cue number | clip path> | actor where <actor> | actor duplicate <actor> | "
      "actor shift <actor> <frames, below 0 for earlier> | actor recast <actor> <kind number, stage kinds> | "
      "actor weapon <actor> [<weapon's name or path, weapon list> | none | kit]";
  std::string error;
  // His weapon (core/film.h Item::weapon), as the Actor page's Weapon picks it: the words name one of
  // the weapons the game has loaded (weapon list), `none` leaves his hands empty, `kit` gives him his
  // kit's own again; alone it says what the film gives him and what his soldier holds now.
  if (t.size() >= 3 && t[1] == "weapon") {
    uint64_t item = 0;
    if (!protocol::ParseU64(t[2], &item) || item > 0x7FFFFFFF) return protocol::Error(usage);
    if (t.size() > 3) {
      std::string path;
      if (t.size() == 4 && t[3] == kUnarmed) {
        path = kUnarmed;
      } else if (!(t.size() == 4 && t[3] == "kit")) {
        std::string words;
        for (size_t i = 3; i < t.size(); ++i) words += (i > 3 ? " " : "") + t[i];
        const std::vector<std::string> paths = weapons::Paths();
        const int found = FindWeapon(paths, words);
        if (found < 0) return protocol::Error("no weapon the game has loaded is named so (weapon list)");
        path = paths[static_cast<size_t>(found)];
      }
      if (!director::ArmActor(static_cast<int>(item), path, &error)) return protocol::Error(error);
    }
    std::string carried;
    std::string weapon;
    if (!director::ActorWeapon(static_cast<int>(item), &weapon, &carried)) {
      return protocol::Error("no actor " + std::to_string(item) + " in the film");
    }
    return Reply()
        .Bool("ok", true)
        .Str("weapon", weapon)
        .Str("label", WeaponChoiceLabel(weapon))
        .Str("carries", carried)
        .Str("carries_label", carried.empty() ? "" : WeaponLabel(carried))
        .Done();
  }
  // His menu's Duplicate, Move in time and Recast as (core/actor_copy.h).
  if (t.size() == 3 && t[1] == "duplicate") {
    uint64_t item = 0;
    if (!protocol::ParseU64(t[2], &item) || item > 0x7FFFFFFF) return protocol::Error(usage);
    const int copy = director::DuplicateActor(static_cast<int>(item), &error);
    if (copy == 0) return protocol::Error(error);
    return Reply().Bool("ok", true).U64("item", static_cast<uint64_t>(copy)).Done();
  }
  if (t.size() == 4 && t[1] == "shift") {
    uint64_t item = 0;
    float frames = 0;
    if (!protocol::ParseU64(t[2], &item) || item > 0x7FFFFFFF || !ParseNumber(t[3], &frames) ||
        std::fabs(frames) > 1e6f || frames != std::floor(frames)) {
      return protocol::Error(usage);
    }
    int moved = 0;
    if (!director::ShiftActor(static_cast<int>(item), static_cast<int>(frames), &moved, &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Raw("moved", std::to_string(moved)).Done();
  }
  if (t.size() == 4 && t[1] == "recast") {
    uint64_t item = 0, kind = 0;
    if (!protocol::ParseU64(t[2], &item) || item > 0x7FFFFFFF || !protocol::ParseU64(t[3], &kind)) return protocol::Error(usage);
    if (!director::RecastActor(static_cast<int>(item), static_cast<size_t>(kind), &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  if (t.size() == 3 && t[1] == "frame") {
    uint64_t id = 0;
    if (!protocol::ParseU64(t[2], &id)) return protocol::Error(usage);
    if (!director::FrameActor(id, &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  if (t.size() == 3 && (t[1] == "show" || t[1] == "hide")) {
    uint64_t item = 0;
    if (!protocol::ParseU64(t[2], &item) || item > 0x7FFFFFFF) return protocol::Error(usage);
    if (!director::ShowActor(static_cast<int>(item), t[1] == "show", &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  // The actor's mark (core/film.h Item::marked), as Place and a drag in the picture set it: the stage
  // keeps its soldier there while the free camera is on.
  if (t.size() == 6 && t[1] == "mark") {
    uint64_t item = 0;
    float position[3];
    if (!protocol::ParseU64(t[2], &item) || item > 0x7FFFFFFF) return protocol::Error(usage);
    for (int i = 0; i < 3; ++i) {
      if (!ParseNumber(t[3 + i], &position[i])) return protocol::Error(usage);
    }
    if (!director::MarkActor(static_cast<int>(item), position, &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  // The actor's facing (Item::heading, degrees as the Actor page shows it), kept as the mark is.
  if (t.size() == 4 && t[1] == "face") {
    uint64_t item = 0;
    float degrees = 0;
    if (!protocol::ParseU64(t[2], &item) || item > 0x7FFFFFFF || !ParseNumber(t[3], &degrees)) {
      return protocol::Error(usage);
    }
    if (!director::FaceActor(static_cast<int>(item), degrees, &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  if ((t.size() == 4 || t.size() == 6) && t[1] == "aim") {
    uint64_t item = 0;
    if (!protocol::ParseU64(t[2], &item) || item > 0x7FFFFFFF) return protocol::Error(usage);
    if (t.size() == 4) {
      int target = 0;
      if (t[3] != "off" && t[3] != "0") {
        uint64_t tid = 0;
        if (!protocol::ParseU64(t[3], &tid) || tid == 0 || tid > 0x7FFFFFFF) return protocol::Error(usage);
        target = static_cast<int>(tid);
      }
      if (!director::AimActor(static_cast<int>(item), target, nullptr, &error)) return protocol::Error(error);
    } else {
      float pt[3] = {};
      for (int i = 0; i < 3; ++i) {
        if (!ParseNumber(t[3 + static_cast<size_t>(i)], &pt[i])) return protocol::Error(usage);
      }
      if (!director::AimActor(static_cast<int>(item), 0, pt, &error)) return protocol::Error(error);
    }
    return Reply().Bool("ok", true).Done();
  }
  if (t.size() == 3 && t[1] == "free") {
    uint64_t item = 0;
    if (!protocol::ParseU64(t[2], &item) || item > 0x7FFFFFFF) return protocol::Error(usage);
    if (!director::MarkActor(static_cast<int>(item), nullptr, &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  // As the Actor page's Perform: the cue by its number in `stage cues`; one that goes somewhere
  // takes the actor along (core/root_motion.h).
  if (t.size() == 4 && t[1] == "perform") {
    uint64_t item = 0, cue = 0;
    if (!protocol::ParseU64(t[2], &item) || item > 0x7FFFFFFF) return protocol::Error(usage);
    // A clip of the animation browser by its path, as its Play does.
    if (!protocol::ParseU64(t[3], &cue)) {
      if (!director::PerformActorClip(static_cast<int>(item), t[3], &error)) return protocol::Error(error);
      return Reply().Bool("ok", true).Done();
    }
    if (!director::PerformActor(static_cast<int>(item), static_cast<size_t>(cue), &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  // Where the film and his cues have him now.
  if (t.size() == 3 && t[1] == "where") {
    uint64_t item = 0;
    if (!protocol::ParseU64(t[2], &item) || item > 0x7FFFFFFF) return protocol::Error(usage);
    director::Whereabouts where;
    if (!director::ActorWhereabouts(static_cast<int>(item), &where)) {
      return Reply().Bool("ok", true).Bool("travel", false).Done();
    }
    return Reply()
        .Bool("ok", true)
        .Bool("travel", true)
        .Bool("travels", where.travels)
        .Raw("x", Number(where.position[0]))
        .Raw("z", Number(where.position[2]))
        .Raw("heading", Number(where.heading))
        .Done();
  }
  if (t.size() == 2 && t[1] == "soldiers") {
    std::string list = "[";
    for (const director::Soldier& soldier : director::Soldiers()) {
      if (list.size() > 1) list.push_back(',');
      list += Reply()
                  .Addr("id", static_cast<uintptr_t>(soldier.id))
                  .U64("number", static_cast<uint64_t>(soldier.number))
                  .Bool("player", soldier.player)
                  .Bool("visible", soldier.visible)
                  .Bool("hid", soldier.hid)
                  .U64("actor", static_cast<uint64_t>(soldier.actor))
                  .Bool("made", stage::IsMade(static_cast<uintptr_t>(soldier.id)))
                  .Raw("x", Number(soldier.position[0]))
                  .Raw("y", Number(soldier.position[1]))
                  .Raw("z", Number(soldier.position[2]))
                  .Done();
    }
    list.push_back(']');
    return Reply().Bool("ok", true).U64("hidden", actors::HiddenCount()).Raw("soldiers", list).Done();
  }
  if (t.size() != 2 || t[1] != "list") return protocol::Error(usage);
  std::string list = "[";
  for (const ui::ActorInfo& actor : director::Actors()) {
    if (list.size() > 1) list.push_back(',');
    list += Reply()
                .U64("item", static_cast<uint64_t>(actor.item))
                .Addr("id", static_cast<uintptr_t>(actor.id))
                .Str("name", actor.name)
                .Bool("made", stage::IsMade(static_cast<uintptr_t>(actor.id)))
                .Bool("visible", actor.visible)
                .Raw("x", Number(actor.position[0]))
                .Raw("y", Number(actor.position[1]))
                .Raw("z", Number(actor.position[2]))
                .Raw("heading", Number(actor.heading))
                .Raw("distance", Number(actor.distance))
                .Done();
  }
  list.push_back(']');
  return Reply().Bool("ok", true).U64("hidden", actors::HiddenCount()).Raw("actors", list).Done();
}

// One clip as `anim info` and `anim list` give it.
Reply ClipReply(const anim_library::Clip& clip) {
  Reply reply;
  reply.Addr("id", clip.asset)
      .Str("name", clip.name)
      .Raw("frames", Number(clip.frames))
      .Raw("fps", Number(clip.fps))
      .U64("length", static_cast<uint64_t>(std::max(0, clip.sixtieths)))
      .Str("codec", CodecName(clip.codec))
      .Bool("loaded", clip.loaded)
      .Bool("loops", ClipLoops(clip.name))
      .Str("section", SectionLabel(SectionOf(clip.name)));
  return reply;
}

// anim scan | anim state | anim table | anim info <clip> [soldier] | anim list [filter words...] :
// the level's animation clips (plugin/anim_library.h).
std::string Anim(const Tokens& t) {
  const std::string usage =
      "usage: anim scan | anim state | anim table | anim info <clip path or id> [soldier] | anim list [max] [words to find...]";
  std::string error;
  if (t.size() == 2 && t[1] == "scan") {
    if (!anim_library::Scan(&error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  if (t.size() == 2 && t[1] == "state") {
    const anim_library::Status status = anim_library::Get();
    return Reply()
        .Bool("ok", true)
        .Bool("supported", status.supported)
        .Bool("scanning", status.scanning)
        .Bool("done", status.done)
        .Raw("progress", Number(status.progress))
        .U64("clips", status.clips)
        .U64("read_bytes", status.read_bytes)
        .Raw("seconds", Number(static_cast<float>(status.seconds)))
        .Bool("from_table", status.from_table)
        .U64("table_entries", status.table_entries)
        .Str("error", status.error)
        .Done();
  }
  // What the last reading found in the engine's table of assets, clip by clip and by codec.
  if (t.size() == 2 && t[1] == "table") {
    const anim_library::Status status = anim_library::Get();
    const anim_library::Census census = anim_library::TableCensus();
    Reply codecs;
    for (int codec = 0; codec < 8; ++codec) codecs.U64(CodecName(static_cast<ClipCodec>(codec)), census.by_codec[codec]);
    return Reply()
        .Bool("ok", true)
        .Bool("done", status.done)
        .Bool("from_table", status.from_table)
        .Str("error", status.error)
        .U64("entries", census.entries)
        .U64("first_class", census.first_class)
        .U64("last_class", census.last_class)
        .U64("clips", census.clips)
        .U64("named", census.named)
        .U64("loaded", census.loaded)
        .U64("partitions", census.partitions)
        .Raw("codecs", codecs.Done())
        .Done();
  }
  // One clip, read where it stands now, by its path or its address; with a soldier, whether it fits
  // him (core/clip_fit.h, from the clips his own cues play).
  if ((t.size() == 3 || t.size() == 4) && t[1] == "info") {
    anim_library::Clip clip;
    uint64_t id = 0;
    const bool found = protocol::ParseU64(t[2], &id) ? anim_library::LookupAsset(static_cast<uintptr_t>(id), &clip)
                                                     : anim_library::Lookup(t[2], &clip);
    if (!found) return protocol::Error("no clip of that name is loaded (anim scan, then anim list)");
    Reply reply = ClipReply(clip);
    reply.Bool("ok", true)
        .Addr("key", static_cast<uintptr_t>(clip.key))
        .U64("partition", AssetPartition(clip.key))
        .Addr("rig", clip.rig)
        .Addr("animation", clip.animation)
        .Addr("dofs", clip.dofs)
        .Raw("scale", Number(clip.scale));
    if (t.size() == 4) {
      uint64_t soldier = 0;
      if (!protocol::ParseU64(t[3], &soldier)) return protocol::Error(usage);
      const ActorRig rig = stage::RigOf(static_cast<uintptr_t>(soldier));
      const ClipFit fit = FitOf(ClipBody{clip.rig, clip.dofs, clip.loaded, clip.name}, rig);
      reply.Str("fit", FitLabel(fit)).U64("his_rigs", rig.rigs.size()).U64("his_dofs", rig.dofs.size());
    }
    return reply.Done();
  }
  if (t.size() < 2 || t[1] != "list") return protocol::Error(usage);
  uint64_t most = 20;
  size_t first_word = 2;
  if (t.size() > 2 && protocol::ParseU64(t[2], &most)) first_word = 3;
  if (most == 0 || most > 5000) return protocol::Error("max must be 1..5000");
  std::string filter;
  for (size_t i = first_word; i < t.size(); ++i) filter += (filter.empty() ? "" : " ") + t[i];
  size_t matching = 0;
  std::string list = "[";
  for (const anim_library::Clip& clip : anim_library::Find(filter, static_cast<size_t>(most), &matching)) {
    if (list.size() > 1) list.push_back(',');
    list += ClipReply(clip).Done();
  }
  list.push_back(']');
  return Reply().Bool("ok", true).U64("matching", matching).Raw("clips", list).Done();
}

// guard state: the physics guard's fault skips and update gate (plugin/physics_guard.h).
std::string Guard(const Tokens& t) {
  if (t.size() != 2 || t[1] != "state") return protocol::Error("usage: guard state");
  const physics_guard::State s = physics_guard::Get();
  std::string saved = "[";
  for (size_t i = 0; i < s.saved.size(); ++i) {
    const physics_guard::Saved& one = s.saved[i];
    if (i) saved.push_back(',');
    saved += Reply()
                 .Addr("component", one.component)
                 .Addr("owner", one.owner)
                 .Addr("owner_table", one.owner_table)
                 .U64("item", static_cast<uint64_t>(one.item))
                 .Addr("resumed_at", one.resumed_at)
                 .U64("count", one.count)
                 .Done();
  }
  saved.push_back(']');
  return Reply()
      .Bool("ok", true)
      .Bool("on", s.on)
      .U64("stepped", s.stepped)
      .U64("refused", s.refused)
      .Raw("saved", saved)
      .Addr("handler_gate", s.handler_gate)
      .Bool("handler_gate_open", s.handler_gate_open)
      .U64("handler_reached", s.handler_reached)
      .Bool("gated", s.gated)
      .Bool("gate_adopted", s.adopted)
      .Addr("gate", s.gate)
      .U64("gate_skipped", s.gate_skipped)
      .Addr("gate_last", s.gate_last)
      .Addr("gate_caller", s.gate_caller)
      .U64("gate_thread", s.gate_thread)
      .U64("gate_tsc", s.gate_tsc)
      .U64("gate_version", static_cast<uint64_t>(s.gate_version))
      .Addr("gate_replaced", s.gate_replaced)
      .Str("gate_note", s.gate_note)
      .Bool("body_gated", s.body_gated)
      .Bool("body_gate_adopted", s.body_adopted)
      .Addr("body_gate", s.body_gate)
      .U64("body_gate_skipped", s.body_gate_skipped)
      .Addr("body_gate_last", s.body_gate_last)
      .Addr("body_gate_caller", s.body_gate_caller)
      .U64("body_gate_thread", s.body_gate_thread)
      .U64("body_gate_tsc", s.body_gate_tsc)
      .Str("body_gate_note", s.body_gate_note)
      .Done();
}

// seek <value>... | seek state | seek hits <value> [max] | seek stop : where 8-byte values sit
// in the game's memory (plugin/seek.h). Given a class's function table, its live objects.
// watch <address>... [size <1|2|4|8>] | watch state | watch stop: which code writes an address
// (plugin/data_watch.h). Each hit is the instruction after the write, with the registers then.
std::string Watch(const Tokens& t) {
  const std::string usage = "usage: watch <address>... [size <1|2|4|8>] | watch state | watch stop";
  if (t.size() == 2 && t[1] == "stop") {
    data_watch::Stop();
    return Reply().Bool("ok", true).Done();
  }
  if (t.size() == 2 && t[1] == "state") {
    const data_watch::State s = data_watch::Get();
    std::string hits = "[";
    for (size_t i = 0; i < s.hits.size(); ++i) {
      const data_watch::Hit& h = s.hits[i];
      if (i) hits.push_back(',');
      std::string regs = "[";
      for (int r = 0; r < 8; ++r) {
        if (r) regs.push_back(',');
        regs += "\"" + kinhook::HexAddress(static_cast<uintptr_t>(h.regs[r])) + "\"";
      }
      regs += "]";
      std::string stack = "[";
      for (int r = 0; r < 48; ++r) {
        if (r) stack.push_back(',');
        stack += "\"" + kinhook::HexAddress(static_cast<uintptr_t>(h.stack[r])) + "\"";
      }
      stack += "]";
      hits += Reply()
                  .Addr("rip", h.rip)
                  .U64("count", h.count)
                  .U64("thread", h.thread)
                  .U64("slot", h.slot)
                  .Raw("regs", regs)
                  .Raw("stack", stack)
                  .Done();
    }
    hits.push_back(']');
    // The handler's gate (core/handler_gate): after `watch stop`, closed and out of the chain.
    return Reply()
        .Bool("ok", true)
        .Bool("on", s.on)
        .U64("threads", s.threads)
        .U64("total", s.total)
        .Raw("hits", hits)
        .Addr("gate", s.gate)
        .Bool("gate_open", s.gate_open)
        .Bool("gate_in_chain", s.gate_in_chain)
        .U64("reached", s.reached)
        .Done();
  }
  std::vector<uintptr_t> addresses;
  uint64_t size = 4;
  for (size_t i = 1; i < t.size(); ++i) {
    if (t[i] == "size" && i + 1 < t.size()) {
      if (!protocol::ParseU64(t[++i], &size)) return protocol::Error(usage);
      continue;
    }
    uint64_t address = 0;
    if (!protocol::ParseU64(t[i], &address)) return protocol::Error(usage);
    addresses.push_back(static_cast<uintptr_t>(address));
  }
  std::string error;
  if (!data_watch::Start(addresses, static_cast<uint32_t>(size), &error)) return protocol::Error(error);
  return Reply().Bool("ok", true).U64("threads", data_watch::Get().threads).Done();
}

std::string Seek(const Tokens& t) {  const std::string usage = "usage: seek <value>... | seek state | seek hits <value> [max] | seek stop";
  if (t.size() < 2) return protocol::Error(usage);
  if (t.size() == 2 && t[1] == "state") {
    const seek::Status status = seek::Get();
    std::string values = "[";
    for (size_t i = 0; i < status.values.size(); ++i) {
      if (i) values.push_back(',');
      values += Reply().Str("value", status.values[i]).U64("count", i < status.counts.size() ? status.counts[i] : 0).Done();
    }
    values.push_back(']');
    return Reply()
        .Bool("ok", true)
        .Bool("scanning", status.scanning)
        .Bool("done", status.done)
        .Raw("progress", Number(status.progress))
        .U64("read_bytes", status.read_bytes)
        .Raw("seconds", Number(static_cast<float>(status.seconds)))
        .Raw("values", values)
        .Done();
  }
  if (t.size() == 2 && t[1] == "stop") {
    seek::Shutdown();
    return Reply().Bool("ok", true).Done();
  }
  if (t[1] == "hits") {
    if (t.size() < 3 || t.size() > 4) return protocol::Error(usage);
    uint64_t most = 64;
    if (t.size() == 4 && (!protocol::ParseU64(t[3], &most) || most == 0 || most > seek::kMaxHits)) {
      return protocol::Error("max must be 1..4096");
    }
    std::vector<uintptr_t> hits;
    size_t total = 0;
    if (!seek::Hits(t[2], static_cast<size_t>(most), &hits, &total)) {
      return protocol::Error("no finished scan sought that value: seek <value>, then seek state");
    }
    std::string list = "[";
    for (size_t i = 0; i < hits.size(); ++i) {
      if (i) list.push_back(',');
      list += "\"" + kinhook::HexAddress(hits[i]) + "\"";
    }
    list.push_back(']');
    return Reply().Bool("ok", true).U64("total", total).Raw("hits", list).Done();
  }
  const std::vector<std::string> values(t.begin() + 1, t.end());
  std::string error;
  if (!seek::Start(values, &error)) return protocol::Error(error);
  return Reply().Bool("ok", true).Bool("started", true).Done();
}

// The folder this copy of the plugin was loaded from, with a trailing backslash.
std::wstring PluginFolder(const Context& context) {
  wchar_t self[MAX_PATH * 2]{};
  const DWORD length = GetModuleFileNameW(context.self, self, static_cast<DWORD>(std::size(self)));
  if (!length || length >= std::size(self)) return {};
  std::wstring path(self, length);
  const size_t slash = path.find_last_of(L"\\/");
  return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1);
}

// A name for a file the plugin writes: letters, digits, '-' and '_' only, so it cannot leave
// the folder it is written to.
bool SafeName(const std::string& name) {
  if (name.empty() || name.size() > 64) return false;
  for (const char c : name) {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_') return false;
  }
  return true;
}

bool WritePng(const std::wstring& path, uint32_t width, uint32_t height, const std::vector<uint8_t>& pixels,
              std::string* error) {
  const std::vector<uint8_t> png = EncodePng(width, height, pixels);
  if (png.empty()) {
    *error = "the frame came back without its pixels";
    return false;
  }
  const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    *error = "cannot write " + Narrow(path);
    return false;
  }
  DWORD written = 0;
  const BOOL ok = WriteFile(file, png.data(), static_cast<DWORD>(png.size()), &written, nullptr);
  CloseHandle(file);
  if (!ok || written != png.size()) {
    *error = "cannot write " + Narrow(path);
    return false;
  }
  return true;
}

// frame save <name> depth: the depth of the next frame, as the game tagged it for DLSS, as a
// grey picture (near light, far dark, nothing drawn black). Needs `sltap on`.
std::string FrameSaveDepth(const std::wstring& path) {
  overlay::DepthStats stats;
  std::string error;
  std::vector<uint8_t> pixels;
  if (!overlay::MeasureDepth(&stats, &error, &pixels)) return protocol::Error(error);
  if (!WritePng(path, stats.width, stats.height, pixels, &error)) return protocol::Error(error);
  return Reply()
      .Bool("ok", true)
      .Str("path", Narrow(path))
      .U64("width", stats.width)
      .U64("height", stats.height)
      .U64("resource_width", stats.resource_width)
      .U64("resource_height", stats.resource_height)
      .U64("format", stats.format)
      .Addr("state", stats.state)
      .U64("lifecycle", stats.lifecycle)
      .U64("frame", stats.frame)
      .Raw("min", Number(stats.min))
      .Raw("max", Number(stats.max))
      .Raw("centre", Number(stats.centre))
      .Raw("zero_share", Number(stats.zero_share))
      .Raw("one_share", Number(stats.one_share))
      .Raw("near", Number(stats.near_plane))
      .Raw("far", Number(stats.far_plane))
      .Raw("inverted", std::to_string(stats.inverted))
      .Raw("centre_metres", Number(stats.centre_metres))
      .Done();
}

// frame save <name> [editor|depth]: the next frame the host presents, as a PNG in the "shots"
// folder next to the plugin: the game's own picture, with "editor" the picture with the
// editor drawn over it, with "depth" its depth. Only the game's frame is read: never the screen.
std::string FrameSave(const Context& context, const Tokens& t) {
  if ((t.size() != 3 && t.size() != 4) || (t.size() == 4 && t[3] != "editor" && t[3] != "depth") || !SafeName(t[2])) {
    return protocol::Error("usage: frame save <name: letters, digits, - and _> [editor|depth]");
  }
  const std::wstring folder = PluginFolder(context);
  if (folder.empty()) return protocol::Error("the plugin's folder is not known");
  const std::wstring shots = folder + L"shots";
  CreateDirectoryW(shots.c_str(), nullptr);
  const std::wstring path = shots + L"\\" + Widen(t[2]) + L".png";
  if (t.size() == 4 && t[3] == "depth") return FrameSaveDepth(path);
  overlay::Stats stats;
  std::string error;
  std::vector<uint8_t> pixels;
  if (!overlay::Measure(&stats, &error, &pixels, t.size() == 4)) return protocol::Error(error);
  if (!WritePng(path, stats.width, stats.height, pixels, &error)) return protocol::Error(error);
  return Reply()
      .Bool("ok", true)
      .Str("path", Narrow(path))
      .U64("width", stats.width)
      .U64("height", stats.height)
      .Raw("r", Number(stats.mean[0]))
      .Raw("g", Number(stats.mean[1]))
      .Raw("b", Number(stats.mean[2]))
      .Raw("detail", Number(stats.detail))
      .Raw("change", Number(stats.change))
      .Done();
}

// frame stats: the mean colour of the next frame the host presents, before the editor is
// drawn over it. frame save: see FrameSave.
std::string Frame(const Context& context, const Tokens& t) {
  if (t.size() >= 2 && t[1] == "save") return FrameSave(context, t);
  if (t.size() != 2 || t[1] != "stats") return protocol::Error("usage: frame stats | frame save <name> [editor|depth]");
  overlay::Stats stats;
  std::string error;
  if (!overlay::Measure(&stats, &error)) return protocol::Error(error);
  return Reply()
      .Bool("ok", true)
      .U64("width", stats.width)
      .U64("height", stats.height)
      .U64("format", stats.format)
      .Raw("r", Number(stats.mean[0]))
      .Raw("g", Number(stats.mean[1]))
      .Raw("b", Number(stats.mean[2]))
      .Raw("detail", Number(stats.detail))
      .Raw("change", Number(stats.change))
      .U64("samples", stats.samples)
      .Done();
}

std::string Floats(const float* values, size_t count) {
  std::string json = "[";
  for (size_t i = 0; i < count; ++i) json += (i ? "," : "") + Number(values[i]);
  return json + "]";
}

// sltap on | off | state: the game's calls into Streamline (DLSS) pass through the plugin on
// their way, which notes the depth and the camera the game hands over (plugin/sl_tap.h).
std::string SlTap(const Tokens& t) {
  if (t.size() != 2 || (t[1] != "on" && t[1] != "off" && t[1] != "state")) {
    return protocol::Error("usage: sltap on | sltap off | sltap state");
  }
  std::string error;
  if (t[1] == "on" && !sl_tap::Start(&error)) return protocol::Error(error);
  if (t[1] == "off" && !sl_tap::Stop()) return protocol::Error("a call may still lead into the plugin, so it stays mapped");
  const sl_tap::State s = sl_tap::Get();
  std::string types = "{";
  for (size_t i = 0; i < std::size(s.by_type); ++i) {
    if (!s.by_type[i]) continue;
    if (types.size() > 1) types += ",";
    types += "\"" + std::to_string(i) + "\":" + std::to_string(s.by_type[i]);
  }
  types += "}";
  std::string features = "{";
  for (size_t i = 0; i < std::size(s.evaluated); ++i) {
    if (!s.evaluated[i]) continue;
    if (features.size() > 1) features += ",";
    features += "\"" + std::to_string(i) + "\":" + std::to_string(s.evaluated[i]);
  }
  features += "}";
  const sl_tap::Tag& d = s.depth;
  const std::string depth =
      d.tagged_at == 0
          ? std::string("null")
          : Reply()
                .U64("frame", d.frame)
                .Addr("state", d.state)
                .U64("lifecycle", d.lifecycle)
                .Raw("extent", "[" + std::to_string(d.extent[0]) + "," + std::to_string(d.extent[1]) + "," +
                                   std::to_string(d.extent[2]) + "," + std::to_string(d.extent[3]) + "]")
                .Bool("with_list", d.with_list)
                .U64("width", d.width)
                .U64("height", d.height)
                .U64("format", d.format)
                .U64("age_ms", GetTickCount64() - d.tagged_at)
                .Done();
  const sl_tap::Camera& c = s.camera;
  const std::string camera = !c.valid ? std::string("null")
                                      : Reply()
                                            .U64("frame", c.frame)
                                            .Raw("near", Number(c.near_plane))
                                            .Raw("far", Number(c.far_plane))
                                            .Raw("fov", Number(c.fov))
                                            .Raw("aspect", Number(c.aspect))
                                            .Raw("inverted", std::to_string(c.depth_inverted))
                                            .Raw("position", Floats(c.position, 3))
                                            .Raw("forward", Floats(c.forward, 3))
                                            .Raw("up", Floats(c.up, 3))
                                            .Raw("right", Floats(c.right, 3))
                                            .Raw("view_to_clip", Floats(c.view_to_clip, 16))
                                            .Done();
  return Reply()
      .Bool("ok", true)
      .Bool("supported", s.supported)
      .Bool("on", s.on)
      .Raw("seconds", Number(s.seconds))
      .U64("tag_calls", s.tag_calls)
      .U64("tags", s.tags)
      .Raw("types", types)
      .U64("constants", s.constants)
      .U64("evaluations", s.evaluations)
      .Raw("features", features)
      .Raw("depth", depth)
      .Raw("camera", camera)
      .Str("problem", s.problem)
      .Done();
}

// replay load [all] | play [rate] | pause | seek <tick> | dry | inplace | reader | stop | unload | player: a
// take of the tap's, put back onto the running world (plugin/replay_player.h). `play` shows the
// take from its playhead on (a rate below 0 runs backwards), `pause` holds the moment, `seek`
// shows a tick, `stop` gives every object its own transform back. `dry on`: the player looks and
// counts and writes nothing. `swap off`: the game's own writes of a shown object keep the game's
// transform (the player then sets it again at the end of each tick): for measuring.
// `load all` keeps the objects that never change too.
// `player` (and every other word) answers with the player's state.
std::string ReplayPlayer(const Tokens& t) {
  static const char kUsage[] =
      "usage: replay load [all] | play [rate] | pause | seek <tick> | dry on|off | swap on|off | stop | unload | player  (or: replay tap ..., replay census ...)";
  const std::string& verb = t[1];
  std::string error;
  if (verb == "load" && (t.size() == 2 || (t.size() == 3 && t[2] == "all"))) {
    if (!replay_player::Load(t.size() == 3, &error)) return protocol::Error(error);
  } else if (verb == "play" && (t.size() == 2 || t.size() == 3)) {
    float rate = 1;
    if (t.size() == 3 && (!ParseNumber(t[2], &rate) || rate < -16 || rate > 16 || rate == 0)) {
      return protocol::Error("the rate is takes a second: -16 to 16, not 0 (1 as recorded, below 0 backwards)");
    }
    if (!replay_player::Play(rate, &error)) return protocol::Error(error);
  } else if (verb == "pause" && t.size() == 2) {
    if (!replay_player::Pause(&error)) return protocol::Error(error);
  } else if (verb == "seek" && t.size() == 3) {
    float tick = 0;
    if (!ParseNumber(t[2], &tick) || tick < 0) return protocol::Error("the tick to show: 0 is the take's first");
    if (!replay_player::Seek(tick, &error)) return protocol::Error(error);
  } else if (verb == "dry" && t.size() == 3 && (t[2] == "on" || t[2] == "off")) {
    replay_player::SetDry(t[2] == "on");
  } else if (verb == "swap" && t.size() == 3 && (t[2] == "on" || t[2] == "off")) {
    replay_player::SetSwap(t[2] == "on");
  } else if (verb == "stop" && t.size() == 2) {
    if (!replay_player::Stop(&error)) return protocol::Error(error);
  } else if (verb == "unload" && t.size() == 2) {
    if (!replay_player::Unload(&error)) return protocol::Error(error);
  } else if (verb != "player" || t.size() != 2) {
    return protocol::Error(kUsage);
  }
  const replay_player::State s = replay_player::Get();
  return Reply()
      .Bool("ok", true)
      .Bool("supported", s.supported)
      .Bool("loaded", s.loaded)
      .Bool("installed", s.installed)
      .Bool("playing", s.playing)
      .Bool("dry", s.dry)
      .Bool("swap", s.swap)
      .Bool("at_end", s.at_end)
      .Bool("failed", s.failed)
      .Str("failure", s.failure)
      .Bool("restored", s.restored)
      .U64("objects", s.objects)
      .U64("states", s.states)
      .U64("ticks", s.ticks)
      .U64("bytes", s.bytes)
      .Raw("tick_seconds", Number(s.tick_seconds))
      .Raw("load_ms", Number(s.load_ms))
      .Raw("playhead", Number(s.playhead))
      .Raw("rate", Number(s.rate))
      .U64("game_ticks", s.game_ticks)
      .U64("no_frame", s.no_frame)
      .U64("busy", s.busy)
      .U64("set", s.set)
      .U64("swapped", s.swapped)
      .U64("touched", s.touched)
      .U64("wanted", s.wanted)
      .U64("not_there", s.not_there)
      .U64("other", s.other)
      .U64("gone", s.gone)
      .U64("game_wrote", s.game_wrote)
      .U64("differ", s.differ)
      .U64("last_set", s.last_set)
      .U64("waiting", s.waiting)
      .U64("frame_version", s.frame_version)
      .Raw("ms_last", Number(s.ms_last))
      .Raw("ms_worst", Number(s.ms_worst))
      .Done();
}

// scene record [seconds [MB]] | end | play [rate] | pause | seek <tick> | stop | drop | state: a take of
// the scene (plugin/scene_take.h). `record` keeps what the game sets of every soldier and vehicle,
// tick by tick, until `end`, the seconds given, or its budget of memory (512 MB unless given). `play`
// gives the take back to the game's own calls from the playhead on (a rate from -16 to 16, not 0;
// below 0 backwards), `pause` holds the moment, `seek` shows a tick. `stop`: the game's writes are
// its own again. `drop` lets the take go.
std::string SceneTake(const Tokens& t) {
  static const char kUsage[] =
      "usage: scene record [seconds [MB]] | end | play [rate] | pause | seek <tick> | at <seconds> | rest | view own|take | "
      "film [on|off] | stop | drop | state";
  if (t.size() < 2) return protocol::Error(kUsage);
  const std::string& verb = t[1];
  std::string error;
  if (verb == "record" && t.size() <= 4) {
    float seconds = 0, megabytes = 512;
    if ((t.size() > 2 && (!ParseNumber(t[2], &seconds) || seconds < 0 || seconds > 3600)) ||
        (t.size() > 3 && (!ParseNumber(t[3], &megabytes) || megabytes < 1 || megabytes > 8192))) {
      return protocol::Error("seconds to record (0: until scene end, to 3600), then megabytes of memory at most (1 to 8192)");
    }
    if (!scene_take::Record(static_cast<size_t>(megabytes) << 20, seconds, &error)) return protocol::Error(error);
  } else if (verb == "end" && t.size() == 2) {
    if (!scene_take::End(&error)) return protocol::Error(error);
  } else if (verb == "play" && (t.size() == 2 || t.size() == 3)) {
    float rate = 1;
    if (t.size() == 3 && (!ParseNumber(t[2], &rate) || rate < -16 || rate > 16 || rate == 0)) {
      return protocol::Error("the rate is takes a second: -16 to 16, not 0 (1 as recorded, below 0 backwards)");
    }
    if (!scene_take::Play(rate, &error)) return protocol::Error(error);
  } else if (verb == "pause" && t.size() == 2) {
    if (!scene_take::Pause(&error)) return protocol::Error(error);
  } else if (verb == "seek" && t.size() == 3) {
    float tick = 0;
    if (!ParseNumber(t[2], &tick) || tick < 0) return protocol::Error("the tick to show: 0 is the take's first");
    if (!scene_take::Seek(tick, &error)) return protocol::Error(error);
  } else if (verb == "at" && t.size() == 3) {
    float seconds = 0;
    if (!ParseNumber(t[2], &seconds) || seconds < 0) return protocol::Error("seconds into the recording: 0 is its start");
    if (!scene_take::ShowAt(seconds, &error)) return protocol::Error(error);
  } else if (verb == "rest" && t.size() == 2) {
    scene_take::Rest();
  } else if (verb == "view" && t.size() == 3 && (t[2] == "own" || t[2] == "take")) {
    scene_take::ViewToo(t[2] == "take");
  } else if (verb == "film" && (t.size() == 2 || (t.size() == 3 && (t[2] == "on" || t[2] == "off")))) {
    if (t.size() == 3) director::ShowScene(t[2] == "on");
    const director::SceneOnFilm scene = director::Scene();
    return Reply()
        .Bool("ok", true)
        .Raw("item", std::to_string(scene.item))
        .Raw("start", std::to_string(scene.start))
        .Raw("end", Number(scene.end))
        .Raw("seconds", Number(scene.seconds))
        .Raw("lead", Number(scene.lead))
        .Bool("on", scene.on)
        .Bool("shown", scene.shown)
        .Raw("at", Number(scene.at))
        .Done();
  } else if (verb == "stop" && t.size() == 2) {
    if (!scene_take::Stop(&error)) return protocol::Error(error);
  } else if (verb == "drop" && t.size() == 2) {
    if (!scene_take::Drop(&error)) return protocol::Error(error);
  } else if (verb != "state" || t.size() != 2) {
    return protocol::Error(kUsage);
  }
  const scene_take::State s = scene_take::Get();
  return Reply()
      .Bool("ok", true)
      .Bool("supported", s.supported)
      .Bool("recording", s.recording)
      .Bool("showing", s.showing)
      .Bool("playing", s.playing)
      .Bool("have", s.have)
      .Bool("at_end", s.at_end)
      .Bool("full", s.counts.full)
      .Str("ended_by", s.ended_by)
      .U64("ticks", s.counts.ticks)
      .Raw("seconds", Number(s.seconds))
      .Raw("tick_seconds", Number(s.tick_seconds))
      .U64("objects", s.counts.objects)
      .U64("bytes", s.counts.bytes)
      .U64("sets", s.counts.sets)
      .U64("parts", s.counts.parts)
      .U64("kept", s.counts.kept)
      .U64("repeats", s.counts.repeats)
      .U64("refused", s.counts.refused)
      .U64("odd", s.counts.odd)
      .Raw("playhead", Number(s.playhead))
      .Raw("rate", Number(s.rate))
      .U64("game_ticks", s.game_ticks)
      .U64("given_sets", s.given_sets)
      .U64("given_parts", s.given_parts)
      .U64("other_parts", s.other_parts)
      .U64("unreadable", s.unreadable)
      .Bool("resting", s.resting)
      .Raw("shown_seconds", Number(s.shown_seconds))
      .Str("view", s.view_take ? "take" : "own")
      .U64("view_left", s.view_left)
      .Done();
}

// area [state] | hold | release: the mission's fence (plugin/mission_area.h). The director makes the
// fence the person stands in wide by itself while it flies; `hold` does it now, `release` puts every
// fence back as the level made it (the director makes it wide again at its next reading).
// map: which of the campaign's maps the game is in, and the map the film in hand belongs to
// (-1: none, or not told yet). Another map is loaded by the tool, not from here: `bf6d map <mission>`.
std::string Map(const Tokens& t) {
  if (t.size() != 1) return protocol::Error("usage: map (another map: bf6d map <mission>)");
  const int mission = current_map::Mission();
  const std::string title = mission >= 0 ? Missions()[static_cast<size_t>(mission)].title : "";
  return Reply()
      .Bool("ok", true)
      .Raw("mission", std::to_string(mission))
      .Str("title", title)
      .Str("path", current_map::Path())
      .Raw("film", std::to_string(director::FilmsMap()))
      .Done();
}

std::string Area(const Tokens& t) {
  if (t.size() > 2) return protocol::Error("usage: area [state] | hold | release");
  const std::string verb = t.size() == 2 ? t[1] : "state";
  if (verb == "hold") {
    mission_area::Hold();
  } else if (verb == "release") {
    mission_area::Release();
  } else if (verb != "state") {
    return protocol::Error("usage: area [state] | hold | release");
  }
  const mission_area::State s = mission_area::Get();
  return Reply()
      .Bool("ok", true)
      .Bool("supported", s.supported)
      .U64("areas", s.areas)
      .U64("wide", s.wide)
      .U64("found", s.found)
      .U64("put_back", s.put_back)
      .U64("left", s.left)
      .U64("kept", s.kept)
      .Raw("reach", Number(s.reach))
      .Str("note", s.note)
      .Done();
}

// sandbox [state] | tick | health on|off: what keeps the mission from interrupting the director
// (plugin/sandbox.h): the level read for its fences until one is known, and the person's soldier kept
// from dying. `tick` looks once now, as the director does a few times a second while it flies.
// flow [state] | hold | release: the mission's script (plugin/mission_flow.h). `hold` and `release`
// say what the person wants for this run of the plugin, as the World page's button does (which also
// keeps it in the settings); the script is held only once the level stands and loads nothing.
std::string Flow(const Tokens& t) {
  const char* usage = "usage: flow [state] | hold | release";
  if (t.size() > 2) return protocol::Error(usage);
  const std::string verb = t.size() == 2 ? t[1] : "state";
  if (verb == "hold" || verb == "release") {
    mission_flow::SetWish(verb == "hold");
  } else if (verb != "state") {
    return protocol::Error(usage);
  }
  const mission_flow::State s = mission_flow::Get();
  return Reply()
      .Bool("ok", true)
      .Bool("supported", s.supported)
      .Bool("wish", s.wish)
      .Addr("director", s.director)
      .Bool("started", s.started)
      .Bool("held", s.held)
      .U64("loading", s.loading)
      .Bool("leaving", s.leaving)
      .U64("beats", s.beats)
      .U64("holds", s.holds)
      .U64("lets", s.lets)
      .U64("looks", s.looks)
      .Str("note", s.note)
      .Done();
}

std::string Sandbox(const Tokens& t) {  const char* usage = "usage: sandbox [state] | tick | health on|off";
  if (t.size() > 3) return protocol::Error(usage);
  const std::string verb = t.size() >= 2 ? t[1] : "state";
  if (verb == "health" && t.size() == 3 && (t[2] == "on" || t[2] == "off")) {
    sandbox::SetHealthNet(t[2] == "on");
  } else if (verb == "tick" && t.size() == 2) {
    sandbox::Tick();
  } else if (verb != "state" || t.size() > 2) {
    return protocol::Error(usage);
  }
  const sandbox::State s = sandbox::Get();
  return Reply()
      .Bool("ok", true)
      .Bool("supported", s.supported)
      .Bool("health_net", s.health_net)
      .U64("scans", s.scans)
      .U64("areas", s.areas)
      .Addr("soldier", s.soldier)
      .Raw("health", Number(s.health))
      .Raw("whole", Number(s.whole))
      .U64("given", s.given)
      .U64("hits", s.hits)
      .Raw("taken", Number(s.taken))
      .Str("note", s.note)
      .Done();
}

// replay census on | off | state | near <x> <y> <z> [radius [n]] | top <call> [n] | who <call> [n] |
// of <handle>: the game's own writes to its transform stream, counted as they pass
// (plugin/replay_census.h). `near`: the objects last set or answered near a point of the world,
// nearest first. `top`: the objects with the most calls of a kind (set, parts, parent, value,
// world). `who`: the places in the game's code that make them. Nothing of the game is written, but
// by `shift`: the game's own transforms of one object go on with their place moved, until `shift
// off` (to see whether the picture follows what passes through the call).
std::string CensusRow(const write_census::Row& row, bool with_distance) {
  using write_census::Call;
  Reply reply;
  reply.U64("handle", row.handle)
      .U64("set", row.calls[static_cast<size_t>(Call::Set)])
      .U64("parts", row.calls[static_cast<size_t>(Call::Parts)])
      .U64("parent", row.calls[static_cast<size_t>(Call::Parent)])
      .U64("value", row.calls[static_cast<size_t>(Call::Value)])
      .U64("world", row.calls[static_cast<size_t>(Call::World)])
      .Raw("set_at", row.has_set ? Numbers3(row.set) : std::string("null"))
      .Raw("world_at", row.has_world ? Numbers3(row.world) : std::string("null"))
      .U64("parts_given", row.parts)
      .U64("parent_given", row.parent)
      .Addr("set_by", static_cast<uintptr_t>(row.caller[static_cast<size_t>(Call::Set)]))
      .Addr("parts_by", static_cast<uintptr_t>(row.caller[static_cast<size_t>(Call::Parts)]))
      .Addr("world_by", static_cast<uintptr_t>(row.caller[static_cast<size_t>(Call::World)]));
  if (with_distance) reply.Raw("distance", Number(row.distance));
  return reply.Done();
}

std::string ReplayCensus(const Tokens& t) {
  using write_census::Call;
  static const char kUsage[] =
      "usage: replay census on | off | state | near <x> <y> <z> [radius [n]] | top <call> [n] | who <call> [n] | of <handle>"
      " | shift <handle> <x> <y> <z> | shift off"
      "  (call: set, parts, parent, value, world)";
  if (t.size() < 3) return protocol::Error(kUsage);
  const std::string& verb = t[2];
  std::string error;
  if (verb == "on" && t.size() == 3) {
    if (!replay_census::Start(&error)) return protocol::Error(error);
  } else if (verb == "off" && t.size() == 3) {
    if (!replay_census::Stop(&error)) return protocol::Error(error);
  } else if (verb == "shift" && t.size() == 4 && t[3] == "off") {
    replay_census::ShiftOff();
  } else if (verb == "shift" && t.size() == 7) {
    uint64_t handle = 0;
    float by[3] = {};
    if (!protocol::ParseU64(t[3], &handle) || handle > 0xFFFFFFFFull || !ParseNumber(t[4], &by[0]) ||
        !ParseNumber(t[5], &by[1]) || !ParseNumber(t[6], &by[2])) {
      return protocol::Error("a handle and how far to move its place: x y z in metres");
    }
    if (!replay_census::Shift(static_cast<uint32_t>(handle), by, &error)) return protocol::Error(error);
  } else if (verb == "near" || verb == "top" || verb == "who" || verb == "of") {
    const write_census::Census* census = replay_census::Counted();
    if (!census) return protocol::Error("nothing was counted yet: replay census on");
    std::string list = "[";
    if (verb == "near" && t.size() >= 6 && t.size() <= 8) {
      float point[3] = {}, radius = 5;
      uint64_t most = 40;
      if (!ParseNumber(t[3], &point[0]) || !ParseNumber(t[4], &point[1]) || !ParseNumber(t[5], &point[2]) ||
          (t.size() > 6 && (!ParseNumber(t[6], &radius) || radius <= 0)) || !ParseCount(t, 7, 40, &most) || most < 1 ||
          most > 400) {
        return protocol::Error("a point of the world, then metres around it (5) and how many at most (40, to 400)");
      }
      const std::vector<write_census::Row> rows = census->Near(point, radius, static_cast<size_t>(most));
      for (size_t i = 0; i < rows.size(); ++i) list += (i ? "," : "") + CensusRow(rows[i], true);
      return Reply().Bool("ok", true).U64("found", rows.size()).Raw("objects", list + "]").Done();
    }
    Call call = Call::Set;
    uint64_t most = 20;
    if ((verb == "top" || verb == "who") && (t.size() == 4 || t.size() == 5) && CallNamed(t[3], &call) &&
        ParseCount(t, 4, 20, &most) && most >= 1 && most <= 400) {
      if (verb == "top") {
        const std::vector<write_census::Row> rows = census->Top(call, static_cast<size_t>(most));
        for (size_t i = 0; i < rows.size(); ++i) list += (i ? "," : "") + CensusRow(rows[i], false);
        return Reply().Bool("ok", true).U64("found", rows.size()).Raw("objects", list + "]").Done();
      }
      const std::vector<write_census::Caller> callers = census->Callers(call, static_cast<size_t>(most));
      for (size_t i = 0; i < callers.size(); ++i) {
        list += (i ? "," : "") + Reply()
                                     .Addr("caller", static_cast<uintptr_t>(callers[i].caller))
                                     .U64("objects", callers[i].handles)
                                     .U64("calls", callers[i].calls)
                                     .Done();
      }
      return Reply().Bool("ok", true).U64("found", callers.size()).Raw("callers", list + "]").Done();
    }
    uint64_t handle = 0;
    if (verb == "of" && t.size() == 4 && protocol::ParseU64(t[3], &handle) && handle <= 0xFFFFFFFFull) {
      write_census::Row row;
      if (!census->Of(static_cast<uint32_t>(handle), &row)) return protocol::Error("nothing was said about that handle");
      return Reply().Bool("ok", true).Raw("object", CensusRow(row, false)).Done();
    }
    return protocol::Error(kUsage);
  } else if (verb != "state" || t.size() != 3) {
    return protocol::Error(kUsage);
  }
  const replay_census::State s = replay_census::Get();
  const auto each = [](const uint64_t* values) {
    std::string object = "{";
    for (size_t i = 0; i < write_census::kCalls; ++i) {
      object += std::string(i ? "," : "") + "\"" + write_census::Name(static_cast<Call>(i)) + "\":" + std::to_string(values[i]);
    }
    return object + "}";
  };
  uint64_t handles[write_census::kCalls];
  for (size_t i = 0; i < write_census::kCalls; ++i) handles[i] = s.totals.handles[i];
  return Reply()
      .Bool("ok", true)
      .Bool("supported", s.supported)
      .Bool("on", s.on)
      .Bool("counted", s.counted)
      .Raw("seconds", Number(s.seconds))
      .Raw("calls", each(s.totals.calls))
      .Raw("objects", each(handles))
      .U64("outside", s.totals.outside)
      .U64("unreadable", s.unreadable)
      .Raw("shift", std::to_string(s.shift_handle))
      .U64("shifted", s.shifted)
      .Done();
}

// replay tap on | off | state | clear | repeat | ids [n] | budget <MB> | save <name>: the game's
// replay recorder, listened to (plugin/replay_tap.h). Every tick it records is copied into a
// take of the director's own, within a budget of memory. `repeat`: how much of the newest tick
// says again what the one before said. `ids`: what each replay id takes of the newest tick.
// `save` (tap off): the take as "replays\<name>.bf6take" next to the plugin.
std::string ReplayTap(const Context& context, const Tokens& t) {
  static const char kUsage[] =
      "usage: replay tap on | off | state | clear | repeat | ids [n] | budget <MB> | save <name: letters, digits, - and _>";
  if (t.size() < 3 || t[1] != "tap") return protocol::Error(kUsage);
  const std::string& verb = t[2];
  std::string error;
  if (verb == "on" && t.size() == 3) {
    if (!replay_tap::Start(&error)) return protocol::Error(error);
  } else if (verb == "off" && t.size() == 3) {
    if (!replay_tap::Stop()) return protocol::Error("a job may still lead into the plugin, so it stays mapped");
  } else if (verb == "clear" && t.size() == 3) {
    replay_tap::Clear();
  } else if (verb == "budget" && t.size() == 4) {
    float megabytes = 0;
    if (!ParseNumber(t[3], &megabytes) || megabytes < 1 || megabytes > 8192) {
      return protocol::Error("the budget is megabytes of memory, 1 to 8192");
    }
    replay_tap::SetBudget(static_cast<size_t>(megabytes) << 20);
  } else if (verb == "repeat" && t.size() == 3) {
    replay_take::Repeat r;
    if (!replay_tap::Repeats(&r)) return protocol::Error("the take holds fewer than two ticks");
    return Reply()
        .Bool("ok", true)
        .U64("records", r.records)
        .U64("made", r.made)
        .U64("matched", r.matched)
        .U64("identical", r.identical)
        .U64("payload_bytes", r.payload_bytes)
        .U64("blob_bytes", r.blob_bytes)
        .U64("matched_bytes", r.matched_bytes)
        .U64("same_bytes", r.same_bytes)
        .Done();
  } else if (verb == "ids" && (t.size() == 3 || t.size() == 4)) {
    float most = 20;
    if (t.size() == 4 && (!ParseNumber(t[3], &most) || most < 1 || most > 1000)) {
      return protocol::Error("how many ids: 1 to 1000");
    }
    const std::vector<replay_take::Share> shares = replay_tap::Shares();
    std::string list = "[";
    for (size_t i = 0; i < shares.size() && i < static_cast<size_t>(most); ++i) {
      if (i) list += ",";
      list += Reply()
                  .Addr("id", shares[i].id)
                  .U64("records", shares[i].records)
                  .U64("made", shares[i].made)
                  .U64("payload_bytes", shares[i].payload_bytes)
                  .U64("blob_bytes", shares[i].blob_bytes)
                  .Done();
    }
    return Reply().Bool("ok", true).U64("ids", shares.size()).Raw("largest", list + "]").Done();
  } else if (verb == "save" && t.size() == 4 && SafeName(t[3])) {
    const std::wstring folder = PluginFolder(context);
    if (folder.empty()) return protocol::Error("the plugin's folder is not known");
    const std::wstring replays = folder + L"replays";
    CreateDirectoryW(replays.c_str(), nullptr);
    const std::wstring path = replays + L"\\" + Widen(t[3]) + L".bf6take";
    uint64_t bytes = 0;
    if (!replay_tap::Save(path, &bytes, &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Str("path", Narrow(path)).U64("bytes", bytes).Done();
  } else if (verb != "state" || t.size() != 3) {
    return protocol::Error(kUsage);
  }
  const replay_tap::State s = replay_tap::Get();
  std::string refused = "{";
  for (size_t i = 1; i < std::size(s.refused); ++i) {
    if (!s.refused[i]) continue;
    if (refused.size() > 1) refused += ",";
    refused += "\"" + std::string(replay_take::Name(static_cast<replay_take::Copy>(i))) + "\":" + std::to_string(s.refused[i]);
  }
  refused += "}";
  std::string base_refused = "{";
  for (size_t i = 1; i < std::size(s.base_refused); ++i) {
    if (!s.base_refused[i]) continue;
    if (base_refused.size() > 1) base_refused += ",";
    base_refused +=
        "\"" + std::string(replay_take::Name(static_cast<replay_take::Copy>(i))) + "\":" + std::to_string(s.base_refused[i]);
  }
  base_refused += "}";
  return Reply()
      .Bool("ok", true)
      .Bool("supported", s.supported)
      .Bool("on", s.on)
      .Bool("recorder", s.recorder)
      .Raw("seconds", Number(s.seconds))
      .U64("seen", s.seen)
      .U64("kept", s.kept)
      .Raw("refused", refused)
      .U64("no_memory", s.no_memory)
      .U64("ticks", s.ticks)
      .U64("bytes", s.bytes)
      .U64("budget", s.budget)
      .U64("dropped", s.dropped)
      .Bool("base", s.base)
      .U64("base_objects", s.base_objects)
      .U64("base_bytes", s.base_bytes)
      .Raw("base_ms", Number(s.base_ms))
      .Raw("base_refused", base_refused)
      .U64("now_objects", s.now_objects)
      .U64("now_bytes", s.now_bytes)
      .U64("orphans", s.orphans)
      .U64("blobless", s.blobless)
      .U64("made", s.made)
      .U64("ended", s.ended)
      .Raw("first_time", Number(s.first_time))
      .Raw("last_time", Number(s.last_time))
      .U64("number", s.number)
      .U64("records", s.records)
      .U64("tick_bytes", s.tick_bytes)
      .U64("torn", s.torn)
      .U64("torn_ever", s.torn_ever)
      .Raw("copy_ms", Number(s.copy_last))
      .Raw("copy_ms_mean", Number(s.copy_mean))
      .Raw("copy_ms_worst", Number(s.copy_worst))
      .Done();
}

// setting get <group> <offset> <type> | setting set <group> <offset> <type> <value> |
// setting restore <group> <offset> | setting restore all | setting list: any field of the
// game's settings groups, by the group's name and the field's offset in its instance (see
// build/live/settings-level-full.txt). Types: bool, u8, int, uint, float. The game's own
// value is kept at the first write and put back by restore and when the plugin unloads.
std::string Setting(const Tokens& t) {
  const std::string usage =
      "usage: setting get <group> <offset> <type> | setting set <group> <offset> <type> <value> | "
      "setting restore <group> <offset> | setting restore all | setting list (types: bool u8 int uint float)";
  std::string error;
  const auto offset_of = [](const std::string& text, uint32_t* out) {
    uint64_t value = 0;
    if (!protocol::ParseU64(text, &value) || value > 0xFFFF) return false;
    *out = static_cast<uint32_t>(value);
    return true;
  };
  if (t.size() == 2 && t[1] == "list") {
    std::string list = "[";
    for (const tweaks::Entry& entry : tweaks::List()) {
      if (list.size() > 1) list.push_back(',');
      char offset[16];
      std::snprintf(offset, sizeof(offset), "0x%X", entry.offset);
      list += Reply()
                  .Str("group", entry.group)
                  .Str("offset", offset)
                  .Str("type", tweaks::TypeName(entry.type))
                  .Raw("original", Number(entry.original))
                  .Raw("now", std::isfinite(entry.now) ? Number(entry.now) : std::string("null"))
                  .Done();
    }
    list.push_back(']');
    return Reply().Bool("ok", true).Raw("changed", list).Done();
  }
  if (t.size() == 3 && t[1] == "restore" && t[2] == "all") {
    return Reply().Bool("ok", true).U64("restored", tweaks::RestoreAll()).Done();
  }
  uint32_t offset = 0;
  if (t.size() == 4 && t[1] == "restore") {
    if (!offset_of(t[3], &offset)) return protocol::Error(usage);
    if (!tweaks::Restore(t[2], offset, &error)) return protocol::Error(error);
    return Reply().Bool("ok", true).Done();
  }
  tweaks::Type type = tweaks::Type::Float;
  if (t.size() < 5 || !offset_of(t[3], &offset) || !tweaks::ParseType(t[4], &type)) return protocol::Error(usage);
  if (t[1] == "set" && t.size() == 6) {
    char* end = nullptr;
    const double value = std::strtod(t[5].c_str(), &end);
    if (end == t[5].c_str() || *end != 0) return protocol::Error("not a number: " + t[5]);
    if (!tweaks::Set(t[2], offset, type, value, &error)) return protocol::Error(error);
  } else if (t[1] != "get" || t.size() != 5) {
    return protocol::Error(usage);
  }
  double value = 0;
  uintptr_t address = 0;
  if (!tweaks::Get(t[2], offset, type, &value, &address, &error)) return protocol::Error(error);
  return Reply().Bool("ok", true).Addr("address", address).Raw("value", Number(value)).Done();
}

std::string InputReply() {
  const game_input::State state = game_input::Get();
  const fly::State flight = fly::Get();
  return Reply()
      .Bool("ok", true)
      .Bool("supported", state.supported)
      .Bool("installed", state.installed)
      .Bool("blocked", state.blocked)
      .Bool("locked", state.locked)
      .Bool("legacy", fly::Legacy())
      .Bool("flying", flight.flying)
      .Bool("raw_input", flight.input)
      .Bool("steering", flight.steering)
      .U64("mouse_reads", state.mouse_reads)
      .U64("keyboard_reads", state.keyboard_reads)
      .U64("other_reads", state.other_reads)
      .U64("emptied", state.emptied)
      .U64("key_reads", state.key_reads)
      .U64("key_reads_kept", state.key_reads_kept)
      .U64("cursor_reads", state.cursor_reads)
      .U64("cursor_reads_kept", state.cursor_reads_kept)
      .U64("clips", state.clips)
      .U64("clips_kept", state.clips_kept)
      .U64("moves", state.moves)
      .U64("moves_kept", state.moves_kept)
      .Bool("holds_raw_input", fly::HoldsInput())
      .U64("registrations", state.registrations)
      .U64("registrations_kept", state.registrations_kept)
      .Str("problem", state.problem)
      .Done();
}

// Where the game keeps the state of its mouse's cursor (read in its code, 2026-12-06): a byte
// that is 1 while it gives the cursor a blank shape rather than lowering the display count,
// and that blank shape.
constexpr uintptr_t kCursorShapeMode = 0x1498413EF;
constexpr uintptr_t kBlankCursor = 0x149F60228;

// cursor state: the system's cursor over the game's window, the game's own idea of it, and
// the plugin's part in it (plugin/native_cursor.h).
std::string CursorCommand(const Context& context, const Tokens& t) {
  if (t.size() != 2 || t[1] != "state") return protocol::Error("usage: cursor state");
  Reply reply;
  reply.Bool("ok", true);
  CURSORINFO info{};
  info.cbSize = sizeof(info);
  if (GetCursorInfo(&info)) {
    reply.Bool("showing", (info.flags & CURSOR_SHOWING) != 0)
        .Addr("handle", reinterpret_cast<uintptr_t>(info.hCursor))
        .Raw("at", "[" + std::to_string(info.ptScreenPos.x) + "," + std::to_string(info.ptScreenPos.y) + "]");
  } else {
    reply.Raw("showing", "null").Raw("handle", "null").Raw("at", "null");
  }
  reply.Addr("arrow", reinterpret_cast<uintptr_t>(LoadCursorW(nullptr, IDC_ARROW)));
  // The game's own state: only in the build these addresses belong to, and only by guarded reads.
  uint8_t shape_mode = 0;
  uintptr_t blank = 0;
  if (context.build && kinhook::memory::ReadValue(kCursorShapeMode, &shape_mode)) {
    reply.U64("game_shape_mode", shape_mode);
  } else {
    reply.Raw("game_shape_mode", "null");
  }
  if (context.build && kinhook::memory::ReadValue(kBlankCursor, &blank)) {
    reply.Addr("game_blank_cursor", blank);
  } else {
    reply.Raw("game_blank_cursor", "null");
  }
  const HWND window = reinterpret_cast<HWND>(game_window::Get().window);
  if (window && IsWindow(window)) {
    reply.Addr("window", reinterpret_cast<uintptr_t>(window))
        .U64("window_thread", GetWindowThreadProcessId(window, nullptr))
        .Addr("class_cursor", static_cast<uintptr_t>(GetClassLongPtrW(window, GCLP_HCURSOR)))
        .Addr("window_proc", static_cast<uintptr_t>(static_cast<ULONG_PTR>(GetWindowLongPtrW(window, GWLP_WNDPROC))));
  } else {
    reply.Raw("window", "null").Raw("window_thread", "null").Raw("class_cursor", "null").Raw("window_proc", "null");
  }
  const native_cursor::State s = native_cursor::Get();
  return reply.Bool("hooks", s.hooks)
      .Bool("installed", s.installed)
      .Bool("on_top", s.on_top)
      .Bool("active", s.active)
      .Addr("procedure", s.procedure)
      .Addr("previous", s.previous)
      .U64("begun_on_thread", s.window_thread)
      .Raw("virtual_count", std::to_string(s.virtual_count))
      .Bool("game_wished", s.game_wished)
      .Addr("game_wish", s.game_wish)
      .Addr("found", s.found)
      .Raw("wanted", std::to_string(s.wanted))
      .Str("wanted_name", s.wanted_name)
      .Addr("applied", s.applied)
      .Bool("ours", native_cursor::Showing())
      .U64("begins", s.begins)
      .U64("ends", s.ends)
      .U64("applies", s.applies)
      .U64("posts", s.posts)
      .U64("timeouts", s.timeouts)
      .U64("shows", s.shows)
      .U64("shows_kept", s.shows_kept)
      .U64("sets", s.sets)
      .U64("sets_kept", s.sets_kept)
      .U64("show_thread", s.show_thread)
      .U64("set_thread", s.set_thread)
      .Str("problem", s.problem)
      .Done();
}

// A whole number in [low, high], the whole of the text.
bool ParseWhole(const std::string& text, long low, long high, long* out) {
  char* end = nullptr;
  const long value = std::strtol(text.c_str(), &end, 10);
  if (end == text.c_str() || *end != 0 || value < low || value > high) return false;
  *out = value;
  return true;
}

// left, right or middle, as the mouse event flags for pressing and letting go of it.
bool ParseButton(const std::string& text, DWORD* down, DWORD* up) {
  if (text == "left") {
    *down = MOUSEEVENTF_LEFTDOWN;
    *up = MOUSEEVENTF_LEFTUP;
  } else if (text == "right") {
    *down = MOUSEEVENTF_RIGHTDOWN;
    *up = MOUSEEVENTF_RIGHTUP;
  } else if (text == "middle") {
    *down = MOUSEEVENTF_MIDDLEDOWN;
    *up = MOUSEEVENTF_MIDDLEUP;
  } else {
    return false;
  }
  return true;
}

// A virtual key: a number (0x41 or 65), or a letter or digit standing for its own key.
bool ParseVirtualKey(const std::string& text, WORD* out) {
  if (text.size() == 1 && std::isalnum(static_cast<unsigned char>(text[0]))) {
    *out = static_cast<WORD>(std::toupper(static_cast<unsigned char>(text[0])));
    return true;
  }
  uint64_t value = 0;
  if (!protocol::ParseU64(text, &value) || value == 0 || value > 0xFE) return false;
  *out = static_cast<WORD>(value);
  return true;
}

INPUT MouseEvent(DWORD flags) {
  INPUT input{};
  input.type = INPUT_MOUSE;
  input.mi.dwFlags = flags;
  return input;
}

// Real input, as if from the hands on the mouse and keys: it goes through the system to the
// window in front, through every way the game reads it. Only ever into this game: refused
// unless one of its windows is in front.
std::string SendToGame(INPUT* inputs, UINT count) {
  const HWND front = GetForegroundWindow();
  DWORD pid = 0;
  if (front) GetWindowThreadProcessId(front, &pid);
  if (!front || pid != GetCurrentProcessId()) {
    return protocol::Error("the game is not in front: input is only sent to the game's own window");
  }
  const UINT sent = SendInput(count, inputs, sizeof(INPUT));
  if (sent != count) {
    return protocol::Error("SendInput took " + std::to_string(sent) + " of " + std::to_string(count) + " events (" +
                           std::to_string(GetLastError()) + ")");
  }
  return Reply().Bool("ok", true).U64("sent", sent).Done();
}

// input state | block on|off | move <dx> <dy> | button left|right|middle down|up |
// click left|right|middle | wheel <notches> | key <vk> down|up: what the game reads from the
// mouse and keys, and real input to test it with.
std::string Input(const Tokens& t) {
  const std::string usage = "usage: input state | input block on|off | input move <dx> <dy> | "
                            "input button left|right|middle down|up | input click left|right|middle | "
                            "input wheel <notches> | input key <vk> down|up";
  if (t.size() == 2 && t[1] == "state") return InputReply();
  if (t.size() == 3 && t[1] == "block" && (t[2] == "on" || t[2] == "off")) {
    game_input::Block(t[2] == "on");
    return InputReply();
  }
  if (t.size() == 4 && t[1] == "move") {
    long dx = 0;
    long dy = 0;
    if (!ParseWhole(t[2], -10000, 10000, &dx) || !ParseWhole(t[3], -10000, 10000, &dy)) {
      return protocol::Error("the movement is two whole numbers of mouse counts, -10000 to 10000");
    }
    INPUT input = MouseEvent(MOUSEEVENTF_MOVE);
    input.mi.dx = dx;
    input.mi.dy = dy;
    return SendToGame(&input, 1);
  }
  if (t.size() == 4 && t[1] == "button" && (t[3] == "down" || t[3] == "up")) {
    DWORD down = 0;
    DWORD up = 0;
    if (!ParseButton(t[2], &down, &up)) return protocol::Error("the button is left, right or middle");
    INPUT input = MouseEvent(t[3] == "down" ? down : up);
    return SendToGame(&input, 1);
  }
  if (t.size() == 3 && t[1] == "click") {
    DWORD down = 0;
    DWORD up = 0;
    if (!ParseButton(t[2], &down, &up)) return protocol::Error("the button is left, right or middle");
    INPUT inputs[2] = {MouseEvent(down), MouseEvent(up)};
    return SendToGame(inputs, 2);
  }
  if (t.size() == 3 && t[1] == "wheel") {
    float notches = 0;
    if (!ParseNumber(t[2], &notches) || std::fabs(notches) > 100.0f) {
      return protocol::Error("the wheel turns by a number of notches, -100 to 100 (positive is away from the user)");
    }
    INPUT input = MouseEvent(MOUSEEVENTF_WHEEL);
    input.mi.mouseData = static_cast<DWORD>(std::lround(notches * WHEEL_DELTA));
    return SendToGame(&input, 1);
  }
  if (t.size() == 4 && t[1] == "key" && (t[3] == "down" || t[3] == "up")) {
    WORD key = 0;
    if (!ParseVirtualKey(t[2], &key)) {
      return protocol::Error("the key is a virtual key number (1 to 0xFE), a letter or a digit");
    }
    // The scan code goes too: DirectInput and raw input report keys by it.
    const UINT scan = MapVirtualKeyW(key, MAPVK_VK_TO_VSC_EX);
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = key;
    input.ki.wScan = static_cast<WORD>(scan & 0xFF);
    input.ki.dwFlags = (t[3] == "up" ? KEYEVENTF_KEYUP : 0) | ((scan & 0xFF00) != 0 ? KEYEVENTF_EXTENDEDKEY : 0);
    return SendToGame(&input, 1);
  }
  return protocol::Error(usage);
}

// freecam on | freecam off | freecam state: the engine's free camera, flown by the plugin.
std::string FreeCam(const Context& context, const Tokens& t) {
  const std::string usage = "usage: freecam on | freecam off | freecam state | freecam eyes player|camera|all | "
                            "freecam eyes only <place>... | freecam askers";
  std::string error;
  if (t.size() == 2 && t[1] == "askers") {
    std::string list = "[";
    for (const auto& asker : free_camera::Askers()) {
      if (list.size() > 1) list.push_back(',');
      list += Reply().Addr("place", asker.place).U64("asked", asker.asked).Bool("player", asker.player).Done();
    }
    list.push_back(']');
    return Reply().Bool("ok", true).Raw("askers", list).Done();
  }
  if (t.size() >= 4 && t[1] == "eyes" && t[2] == "only") {
    std::vector<uintptr_t> places;
    for (size_t i = 3; i < t.size(); ++i) {
      uintptr_t place = 0;
      if (!ResolveAddress(context, t[i], &place, &error)) return protocol::Error(error);
      places.push_back(place);
    }
    free_camera::SetEyesOnlyFor(places);
    free_camera::SetEyesWithPlayer(true);
    return Reply().Bool("ok", true).U64("places", places.size()).Done();
  }
  const bool eyes = t.size() == 3 && t[1] == "eyes" && (t[2] == "player" || t[2] == "camera" || t[2] == "all");
  if (!eyes && (t.size() != 2 || (t[1] != "on" && t[1] != "off" && t[1] != "state"))) return protocol::Error(usage);
  if (eyes) {
    // player: the places that ask where the player is. all: every place that asks.
    if (t[2] == "all") {
      free_camera::SetEyesOnlyFor({});
    } else {
      free_camera::SetEyesForPlayerAskers();
    }
    free_camera::SetEyesWithPlayer(t[2] != "camera");
  }
  if (t[1] == "on") free_camera::SetAuto(true);
  if (t[1] == "off") free_camera::SetAuto(false);
  if (t[1] == "on" && !free_camera::Get().on && !free_camera::Enter(&error)) return protocol::Error(error);
  if (t[1] == "off" && !free_camera::Leave(&error)) return protocol::Error(error);
  const free_camera::State state = free_camera::Get();
  if (t[1] != "on" && t[1] != "off" && !state.supported) {
    return protocol::Error("the free camera needs the supported game build");
  }
  return Reply()
      .Bool("ok", true)
      .Bool("on", state.on)
      .Str("eyes", state.eyes_with_player ? "player" : "camera")
      .U64("mode", state.mode)
      .Addr("game_view", state.game_view)
      .Addr("camera", state.camera)
      .Done();
}

// record start | stop | state | view: record mode (plugin/free_camera.h). start and stop are the
// record key's; state is the take's so far; view reads what the player sees through now.
std::string RecordCommand(const Tokens& t) {
  const std::string usage = "usage: record start [for <actor>] | record stop | record state | record view";
  // An actor's take: the way the person's soldier goes becomes his (director::RecordTakeFor).
  int actor = 0;
  if (t.size() == 4 && t[1] == "start" && t[2] == "for") {
    if (!ParseFrame(t[3], &actor) || actor <= 0) return protocol::Error(usage);
    director::RecordTakeFor(actor);
  } else if (t.size() != 2) {
    return protocol::Error(usage);
  }
  std::string error;
  if (t[1] == "view") {
    FlyPose pose;
    float fov = 0;
    if (!free_camera::PlayerView(&pose, &fov)) return protocol::Error("the game does not show the player's view now");
    return Reply()
        .Bool("ok", true)
        .Raw("x", Number(pose.position[0]))
        .Raw("y", Number(pose.position[1]))
        .Raw("z", Number(pose.position[2]))
        .Raw("yaw", Number(pose.yaw))
        .Raw("pitch", Number(pose.pitch))
        .Raw("roll", Number(pose.roll))
        .Raw("fov", Number(fov))
        .Done();
  }
  if (t[1] == "start" && !free_camera::StartRecording(&error)) return protocol::Error(error);
  if (t[1] == "stop" && !free_camera::StopRecording(&error)) return protocol::Error(error);
  if (t[1] != "start" && t[1] != "stop" && t[1] != "state") return protocol::Error(usage);
  const record::State state = record::Get();
  const director::State film = director::Get();
  return Reply()
      .Bool("ok", true)
      .Bool("recording", free_camera::Recording())
      .Raw("elapsed", Number(state.elapsed))
      .Raw("seconds", Number(state.seconds))
      .U64("samples", state.samples)
      .U64("frames", state.frames)
      .U64("missed", state.missed)
      .U64("body", state.body)
      .U64("for", static_cast<uint64_t>(std::max(0, director::TakeActor())))
      .Str("camera", film.camera_name)
      .U64("keys", film.keys.size())
      .U64("length", static_cast<uint64_t>(film.length))
      .Done();
}

// load <path>: loads another copy of the plugin into this process. Only a bf6director*.dll
// that sits in the folder this copy was loaded from is accepted. The new copy starts serving
// the pipe as soon as this one has been told to unload and has let go of it.
std::string Load(const Context& context, const Tokens& t) {
  if (t.size() != 2) return protocol::Error("usage: load <path of a bf6director*.dll next to this one>");
  wchar_t self[MAX_PATH * 2]{};
  wchar_t wanted[MAX_PATH * 2]{};
  const DWORD self_length = GetModuleFileNameW(context.self, self, static_cast<DWORD>(std::size(self)));
  const DWORD wanted_length =
      GetFullPathNameW(Widen(t[1]).c_str(), static_cast<DWORD>(std::size(wanted)), wanted, nullptr);
  if (!self_length || self_length >= std::size(self) || !wanted_length || wanted_length >= std::size(wanted)) {
    return protocol::Error("bad path");
  }
  const std::wstring own(self);
  const std::wstring other(wanted);
  const size_t own_slash = own.find_last_of(L"\\/");
  const size_t other_slash = other.find_last_of(L"\\/");
  if (own_slash == std::wstring::npos || other_slash == std::wstring::npos ||
      _wcsicmp(own.substr(0, own_slash).c_str(), other.substr(0, other_slash).c_str()) != 0 ||
      _wcsnicmp(other.c_str() + other_slash + 1, L"bf6director", 11) != 0 ||
      other.size() < 4 || _wcsicmp(other.c_str() + other.size() - 4, L".dll") != 0) {
    return protocol::Error("only a bf6director*.dll from the plugin's own folder can be loaded");
  }
  if (_wcsicmp(own.c_str(), other.c_str()) == 0) return protocol::Error("that copy is the one already loaded");
  if (GetFileAttributesW(other.c_str()) == INVALID_FILE_ATTRIBUTES) return protocol::Error("file not found");
  const HMODULE module = LoadLibraryW(other.c_str());
  if (!module) return protocol::Error("LoadLibrary failed (" + std::to_string(GetLastError()) + ")");
  log::Line("loaded a second copy: %s", Narrow(other).c_str());
  return Reply().Bool("ok", true).Str("module", Narrow(other)).Done();
}

// preview state | preview clear | preview show on|off
std::string PreviewCommand(const Tokens& t) {
  const std::string usage = "usage: preview state | preview clear | preview show on|off";
  if (t.size() < 2) return protocol::Error(usage);
  if (t[1] == "clear" && t.size() == 2) {
    director::ClearRamPreview();
  } else if (t[1] == "show" && t.size() == 3) {
    if (t[2] != "on" && t[2] != "off") return protocol::Error(usage);
    director::SetRamPreviewEnabled(t[2] == "on");
  } else if (t[1] != "state" || t.size() != 2) {
    return protocol::Error(usage);
  }
  const ui::RamPreviewNow now = director::RamPreviewState();
  std::string ranges = "[";
  for (size_t i = 0; i < now.snap.ranges.size(); ++i) {
    if (i) ranges.push_back(',');
    ranges += "[" + std::to_string(now.snap.ranges[i].first) + "," + std::to_string(now.snap.ranges[i].last) + "]";
  }
  ranges.push_back(']');
  return Reply()
      .Bool("ok", true)
      .Bool("can", now.can)
      .Bool("enabled", now.enabled)
      .Bool("showing", now.showing)
      .Raw("shown_frame", std::to_string(now.shown_frame))
      .U64("generation", now.snap.generation)
      .U64("width", now.snap.width)
      .U64("height", now.snap.height)
      .Raw("cached_frames", std::to_string(now.snap.cached_frames))
      .U64("bytes_used", now.snap.bytes_used)
      .U64("budget_bytes", now.snap.budget_bytes)
      .Raw("ranges", ranges)
      .Done();
}

}  // namespace

std::string Execute(const Context& context, const std::string& line, bool* unload) {
  Tokens t;
  std::string error;
  if (!protocol::Tokenize(line, &t, &error)) return protocol::Error(error);
  if (t.empty()) return protocol::Error("empty command");
  const std::string& name = t[0];

  if (name == "ping") return Ping(context);
  if (name == "info") return Info(context);
  if (name == "mods") return Modules();
  if (name == "r") return Read(context, t);
  if (name == "w") return Write(context, t);
  if (name == "wq") return WriteTyped(context, t, WriteKind::kQword);
  if (name == "wd") return WriteTyped(context, t, WriteKind::kDword);
  if (name == "wb") return WriteTyped(context, t, WriteKind::kByte);
  if (name == "wf") return WriteTyped(context, t, WriteKind::kFloat);
  if (name == "wptr") return WriteTyped(context, t, WriteKind::kPointer);
  if (name == "mem") return Mem(context, t);
  if (name == "str") return ReadString(context, t);
  if (name == "q") return Query(context, t);
  if (name == "scan") return Scan(context, t);
  if (name == "find") return Find(t);
  if (name == "census") return Census(context, t);
  if (name == "probe") return Probe(context, t);
  if (name == "call") return Call(context, t);
  if (name == "vprobe") return TableProbe(context, t);
  if (name == "vcall") return TableCall(context, t);
  if (name == "fly") return Fly(context, t);
  if (name == "freecam") return FreeCam(context, t);
  if (name == "record") return RecordCommand(t);
  if (name == "path") return Path(t);
  if (name == "time") return Time(context, t);
  if (name == "ui") return Ui(t);
  if (name == "window") return WindowCommand(t);
  if (name == "film") return FilmCommand(t);
  if (name == "video") return VideoCommand(t);
  if (name == "preview") return PreviewCommand(t);
  if (name == "still") return StillCommand(t);
  if (name == "booth") return BoothCommand(t);
  if (name == "cast") return CastCommand(t);
  if (name == "look") return Look(t);
  if (name == "keys") return KeysCommand(t);
  if (name == "shelf") return ShelfCommand(t);
  if (name == "actor") return Actor(t);
  if (name == "stage") return StageCommand(t);
  if (name == "ground") return GroundCommand(t);
  if (name == "light") return light_commands::Light(t);
  if (name == "vehicle") return vehicle_commands::Vehicle(t);
  if (name == "weapon") return weapon_commands::Weapon(t);
  if (name == "anim") return Anim(t);
  if (name == "seek") return Seek(t);
  if (name == "watch") return Watch(t);
  if (name == "guard") return Guard(t);
  if (name == "frame") return Frame(context, t);
  if (name == "setting") return Setting(t);
  if (name == "sltap") return SlTap(t);
  if (name == "scene") return SceneTake(t);
  if (name == "area") return Area(t);
  if (name == "sandbox") return Sandbox(t);
  if (name == "flow") return Flow(t);
  if (name == "map") return Map(t);
  if (name == "replay" && t.size() > 1 && t[1] == "census") return ReplayCensus(t);
  if (name == "replay") return t.size() > 1 && t[1] != "tap" ? ReplayPlayer(t) : ReplayTap(context, t);
  if (name == "input") return Input(t);
  if (name == "cursor") return CursorCommand(context, t);
  if (name == "load") return Load(context, t);
  if (name == "log") {
    if (t.size() != 2) return protocol::Error("usage: log <text>");
    log::Line("note: %s", t[1].c_str());
    return Reply().Bool("ok", true).Done();
  }
  // crash terminate|abort: ends the process the way the gate's stand-ins died, so the loop test can
  // see the plugin's last words (plugin/last_words.h). Never in the game.
  if (name == "crash") {
    if (context.build) return protocol::Error("refused: crash is for the stand-in the tests run, never the game");
    if (t.size() != 2 || (t[1] != "terminate" && t[1] != "abort")) return protocol::Error("usage: crash terminate|abort");
    last_words::DieForTest(t[1] == "terminate");
  }
  if (name == "unload") {
    // `unload map`: the game is about to load another map (bf6d map). The film is kept on disk as
    // this map's and none is carried to the next plugin.
    if (t.size() == 2 && t[1] == "map") {
      director::LeaveForAMap();
      mission_flow::LeaveForAMap();
    } else if (t.size() != 1) {
      return protocol::Error("usage: unload [map]");
    }
    *unload = true;
    return Reply().Bool("ok", true).Bool("unloading", true).Done();
  }
  return protocol::Error("unknown command: " + name);
}

}  // namespace bf6d
