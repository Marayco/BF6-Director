#include "plugin/commands.h"

#include <tlhelp32.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "core/pointer_census.h"
#include "core/protocol.h"
#include "plugin/director.h"
#include "plugin/log.h"
#include "plugin/fly.h"
#include "plugin/world_time.h"
#include "plugin/free_camera.h"
#include "plugin/overlay.h"
#include "plugin/safe_point.h"
#include "plugin/vtable_probe.h"
#include "xhook/core/memory.hpp"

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
  if (!xhook::memory::ReadSafe(address, buffer.data(), buffer.size())) {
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
  if (!xhook::memory::WriteSafe(address, bytes.data(), bytes.size())) {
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
    if (!xhook::memory::ReadSafe(cursor, buffer, chunk)) {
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
  xhook::target::ModuleInfo owner;
  if (mbi.Type == MEM_IMAGE && xhook::target::QueryModuleByAddress(address, &owner)) {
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
  std::vector<xhook::target::PatternByte> parsed;
  if (!xhook::target::ParsePattern(t[1], &parsed) || parsed.empty()) {
    return protocol::Error("bad pattern");
  }
  const char* section = t.size() > 2 && t[2] != "*" ? t[2].c_str() : nullptr;
  const auto hits = xhook::target::ScanModuleSection(context.exe, t[1], section,
                                                     static_cast<size_t>(max_hits));
  std::string list = "[";
  for (const uintptr_t hit : hits) {
    if (list.size() > 1) list.push_back(',');
    list += "\"" + xhook::HexAddress(hit) + "\"";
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
        if (!xhook::memory::ReadSafe(at, buffer, want)) continue;  // changed under us
        scanned += want < kChunk ? want : kChunk;
        const uint8_t* p = buffer;
        const uint8_t* end = buffer + want - needle_size + 1;
        while (p < end && count < max_hits) {
          p = static_cast<const uint8_t*>(std::memchr(p, needle[0], static_cast<size_t>(end - p)));
          if (!p) break;
          const uintptr_t hit = at + static_cast<uintptr_t>(p - buffer);
          if (hit % align == 0 && std::memcmp(p, needle, needle_size) == 0) {
            if (list.size() > 1) list.push_back(',');
            list += "\"" + xhook::HexAddress(hit) + "\"";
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
    xhook::memory::ReadSafe(low + offset, scratch + offset, want);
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
        if (!xhook::memory::ReadSafe(at, buffer, want)) continue;  // changed under us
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
    list += "[\"" + xhook::HexAddress(static_cast<uintptr_t>(entry.value)) + "\"," + std::to_string(entry.count) + ",[";
    for (size_t i = 0; i < entry.samples.size(); ++i) {
      if (i) list.push_back(',');
      list += "\"" + xhook::HexAddress(static_cast<uintptr_t>(entry.samples[i])) + "\"";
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
  log::Line("call %s(%s, %s, %s, %s) at probe %s", xhook::HexAddress(function).c_str(),
            xhook::HexAddress(static_cast<uintptr_t>(args[0])).c_str(),
            xhook::HexAddress(static_cast<uintptr_t>(args[1])).c_str(),
            xhook::HexAddress(static_cast<uintptr_t>(args[2])).c_str(),
            xhook::HexAddress(static_cast<uintptr_t>(args[3])).c_str(), xhook::HexAddress(probe).c_str());
  switch (safe_point::Call(probe, function, args, kTimeoutMs, &value, &fault, &thread)) {
    case safe_point::CallStatus::Done:
      return Reply().Bool("ok", true).Addr("value", value).U64("thread", thread).Done();
    case safe_point::CallStatus::NoProbe:
      return protocol::Error("no probe at " + xhook::HexAddress(probe) + ": add one first");
    case safe_point::CallStatus::TimedOut:
      return protocol::Error("the probe was not passed within 3000 ms; the call was withdrawn and did not run");
    case safe_point::CallStatus::Faulted:
      log::Line("call faulted with exception %s", xhook::HexAddress(fault).c_str());
      return protocol::Error("the call faulted with exception " + xhook::HexAddress(fault));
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
  log::Line("call %s(%s, %s, %s, %s) at slot %u of %s", xhook::HexAddress(function).c_str(),
            xhook::HexAddress(static_cast<uintptr_t>(args[0])).c_str(),
            xhook::HexAddress(static_cast<uintptr_t>(args[1])).c_str(),
            xhook::HexAddress(static_cast<uintptr_t>(args[2])).c_str(),
            xhook::HexAddress(static_cast<uintptr_t>(args[3])).c_str(), static_cast<unsigned>(slot),
            xhook::HexAddress(object).c_str());
  switch (vtable_probe::Call(object, static_cast<uint32_t>(slot > 0xFFFF ? 0xFFFF : slot), function, args, kTimeoutMs,
                             &value, &fault, &thread)) {
    case safe_point::CallStatus::Done:
      return Reply().Bool("ok", true).Addr("value", value).U64("thread", thread).Done();
    case safe_point::CallStatus::NoProbe:
      return protocol::Error("no table probe on " + xhook::HexAddress(object) + " with that slot: add one first");
    case safe_point::CallStatus::TimedOut:
      return protocol::Error("the slot was not called within 3000 ms; the call was withdrawn and did not run");
    case safe_point::CallStatus::Faulted:
      log::Line("call faulted with exception %s", xhook::HexAddress(fault).c_str());
      return protocol::Error("the call faulted with exception " + xhook::HexAddress(fault));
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

// fly on <transform address> [field of view address] | fly off | fly state |
// fly speed <metres a second> | fly fov <degrees> | fly to <x> <y> <z> [<yaw> <pitch> <roll>]
std::string Fly(const Context& context, const Tokens& t) {
  const std::string usage = "usage: fly on <transform address> [field of view address] | fly off | fly state | "
                            "fly speed <metres a second> | fly fov <degrees> | fly hold on|off | "
                            "fly to <x> <y> <z> [<yaw> <pitch> <roll>, in radians]";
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
      .Done();
}

// ui on | ui off | ui state: the editor's interface, drawn into the frames the host presents.
std::string Ui(const Tokens& t) {
  if (t.size() != 2 || (t[1] != "on" && t[1] != "off" && t[1] != "state")) {
    return protocol::Error("usage: ui on | ui off | ui state");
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
      .U64("presents", state.presents)
      .U64("frames", state.frames)
      .U64("skipped", state.skipped)
      .Addr("swap_chain", state.swap_chain)
      .Addr("queue", state.queue)
      .U64("width", state.width)
      .U64("height", state.height)
      .U64("buffers", state.buffers)
      .U64("format", state.format)
      .U64("thread", state.thread)
      .Raw("monitor", "[" + Number(state.monitor[0]) + "," + Number(state.monitor[1]) + "," + Number(state.monitor[2]) +
                          "," + Number(state.monitor[3]) + "]")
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
  return Reply()
      .Bool("ok", true)
      .U64("fps", static_cast<uint64_t>(state.fps))
      .U64("length", static_cast<uint64_t>(state.length))
      .U64("playhead", static_cast<uint64_t>(state.playhead))
      .Raw("time", Number(state.time))
      .Bool("playing", state.playing)
      .Bool("held", state.held)
      .U64("camera", static_cast<uint64_t>(state.camera))
      .Str("camera_name", state.camera_name)
      .U64("cameras", static_cast<uint64_t>(state.cameras))
      .Raw("keys", keys)
      .Done();
}

// film state | key | unkey [frame] | playhead <frame> | play [start] | stop | clear |
// length <frames> | move <from> <to>: the film the editor shows, for the camera in use.
std::string FilmCommand(const Tokens& t) {
  const std::string usage = "usage: film state | film key | film unkey [frame] | film playhead <frame> | "
                            "film play [start] | film stop | film clear | film length <frames> | film move <from> <to>";
  if (t.size() < 2) return protocol::Error(usage);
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
  } else if (verb == "playhead" && t.size() == 3) {
    if (!ParseFrame(t[2], &a)) return protocol::Error("not a frame: " + t[2]);
    done = director::SetPlayhead(a, &error);
  } else if (verb == "play" && t.size() == 2) {
    done = director::Play(&error);
  } else if (verb == "play" && t.size() == 3 && t[2] == "start") {
    done = director::PlayFromStart(&error);
  } else if (verb == "stop" && t.size() == 2) {
    director::Stop();
  } else if (verb == "clear" && t.size() == 2) {
    director::Clear();
  } else if (verb == "length" && t.size() == 3) {
    if (!ParseFrame(t[2], &a)) return protocol::Error("not a number of frames: " + t[2]);
    done = director::SetLength(a, &error);
  } else if (verb == "move" && t.size() == 4) {
    if (!ParseFrame(t[2], &a) || !ParseFrame(t[3], &b)) return protocol::Error("not frames: " + t[2] + " " + t[3]);
    done = director::MoveKey(a, b, &error);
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

// frame stats: the mean colour of the next frame the host presents, before the editor is
// drawn over it.
std::string Frame(const Tokens& t) {
  if (t.size() != 2 || t[1] != "stats") return protocol::Error("usage: frame stats");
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
  if (t[1] == "on" && !free_camera::Enter(&error)) return protocol::Error(error);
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
  if (name == "path") return Path(t);
  if (name == "time") return Time(context, t);
  if (name == "ui") return Ui(t);
  if (name == "film") return FilmCommand(t);
  if (name == "look") return Look(t);
  if (name == "frame") return Frame(t);
  if (name == "load") return Load(context, t);
  if (name == "log") {
    if (t.size() != 2) return protocol::Error("usage: log <text>");
    log::Line("note: %s", t[1].c_str());
    return Reply().Bool("ok", true).Done();
  }
  if (name == "unload") {
    *unload = true;
    return Reply().Bool("ok", true).Bool("unloading", true).Done();
  }
  return protocol::Error("unknown command: " + name);
}

}  // namespace bf6d
