#include "plugin/anim_library.h"

#include <windows.h>
#include <psapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>

#include "core/anim_names.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::anim_library {
namespace {

// The supported build (no ASLR: static addresses are run-time ones).
constexpr uint64_t kClipTables[3] = {0x14854C688, 0x14854C670, 0x14854C650};   // at +0x00, +0x20, +0x28
constexpr uintptr_t kEmptyName = 0x149840FA4;   // the name of a clip with none
constexpr uint64_t kDctTable = 0x14854EBE0;      // DCT-compressed animation data
constexpr uintptr_t kName = 0x18;
constexpr uintptr_t kRig = 0x38;
constexpr uintptr_t kData = 0x40;
constexpr uintptr_t kScale = 0x50;
constexpr uintptr_t kRate = 0x54;
constexpr uintptr_t kDataClass = 0x08;     // the animation's ClassInfo: its codec
constexpr uintptr_t kDataFrames = 0x34;    // the animation's length, on the base class of every codec
constexpr uintptr_t kDataDofs = 0x48;      // its DofSetList
constexpr uintptr_t kDataSamples = 0x58;   // its ResourceRef: the sample data, 0 (low bits aside) until streamed in

// The engine's table of every asset it has loaded: {u64 key, asset*}, sorted by key, from
// [kAssetTable] to [kAssetTable + 8], under the SRW lock at kAssetLock (its readers take it shared:
// AcquireSRWLockShared / ReleaseSRWLockShared, read statically). The ClipControllerAsset's class ids
// lie in [kClipClass + 0x38, kClipClass + 0x3A] (u16 each; core/clip_table.h for the key's layout).
constexpr uintptr_t kAssetTable = 0x149ACF0A0;
constexpr uintptr_t kAssetLock = 0x149ACF140;
constexpr uintptr_t kClipClass = 0x149217080;
constexpr size_t kLargestTable = size_t{64} << 20;
constexpr int kLockTries = 200;   // a reading waits for the table this many times 5 ms at most

constexpr size_t kPage = 4096;
constexpr size_t kBatchPages = 256;   // pages asked about at once: 1 MB
constexpr size_t kLongestName = 256;
constexpr uint64_t kRestEvery = 64ull << 20;   // after this much read, the thread gives way a moment

struct Region {
  uintptr_t base;
  size_t size;
};

std::mutex g_mutex;   // everything below but the thread's own locals
bool g_supported = false;
std::thread g_thread;
std::atomic<bool> g_running{false};
std::atomic<bool> g_stop{false};
std::atomic<uint64_t> g_planned{0};
std::atomic<uint64_t> g_walked{0};
Status g_status;
Census g_census;
std::vector<Clip> g_clips;   // in name order (ClipNameLess)
std::unordered_map<std::string, size_t> g_by_name;
std::unordered_map<uintptr_t, size_t> g_by_asset;

bool Wanted(const MEMORY_BASIC_INFORMATION& mbi) {
  if (mbi.State != MEM_COMMIT || mbi.Type != MEM_PRIVATE) return false;
  if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
  return (mbi.Protect & 0xFF) == PAGE_READWRITE;
}

std::vector<Region> Regions(uintptr_t skip_begin, uintptr_t skip_end) {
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
    const bool own = base < skip_end && end > skip_begin;
    if (!own && Wanted(mbi)) out.push_back({base, mbi.RegionSize});
    if (end <= cursor) break;
    cursor = end;
  }
  return out;
}

bool Pointer(uintptr_t value) { return value >= 0x10000 && value < 0x800000000000ull && (value & 7) == 0; }

// The table's lock, taken shared as the game's readers take it, and never waited on for long: a
// level that loads holds it while it registers its assets.
class TableLock {
 public:
  explicit TableLock(int tries) {
    auto* lock = reinterpret_cast<PSRWLOCK>(kAssetLock);
    for (int i = 0; i < tries; ++i) {
      if (TryAcquireSRWLockShared(lock)) {
        held_ = true;
        return;
      }
      if (i + 1 < tries) Sleep(5);
    }
  }
  ~TableLock() {
    if (held_) ReleaseSRWLockShared(reinterpret_cast<PSRWLOCK>(kAssetLock));
  }
  TableLock(const TableLock&) = delete;
  TableLock& operator=(const TableLock&) = delete;
  bool held() const { return held_; }

 private:
  bool held_ = false;
};

// The table's words (key, asset, key, asset...), copied under its lock.
bool CopyTable(std::vector<uint64_t>* words, std::string* why) {
  TableLock lock(kLockTries);
  if (!lock.held()) {
    *why = "the engine's table of assets stayed locked (a level loading?)";
    return false;
  }
  uintptr_t begin = 0, end = 0;
  if (!kinhook::memory::ReadValue(kAssetTable, &begin) || !kinhook::memory::ReadValue(kAssetTable + 8, &end) || !begin ||
      end < begin || (end - begin) % 16 != 0 || end - begin > kLargestTable) {
    *why = "the engine's table of assets is not where the supported build keeps it";
    return false;
  }
  words->resize((end - begin) / 8);
  if (!words->empty() && !kinhook::memory::ReadSafe(begin, words->data(), end - begin)) {
    *why = "the engine's table of assets could not be read";
    return false;
  }
  return true;
}

bool ClipClassRange(uint16_t* first, uint16_t* last) {
  return kinhook::memory::ReadValue(kClipClass + 0x38, first) && kinhook::memory::ReadValue(kClipClass + 0x3A, last) &&
         *first != 0 && *last >= *first;
}

// The clip's name, or false when it has none a person can read.
bool ReadName(uintptr_t asset, std::string* out) {
  uintptr_t name = 0;
  if (!kinhook::memory::ReadValue(asset + kName, &name) || name == kEmptyName || name < 0x10000) return false;
  char text[kLongestName] = {};
  size_t got = sizeof(text);
  // A name near the end of its page may not have 256 readable bytes after it.
  while (got >= 16 && !kinhook::memory::ReadSafe(name, text, got)) got /= 2;
  if (got < 16) return false;
  const void* nul = std::memchr(text, 0, got);
  if (!nul) return false;
  const size_t length = static_cast<size_t>(static_cast<const char*>(nul) - text);
  if (!PlausibleClipName(text, length)) return false;
  out->assign(text, length);
  return true;
}

bool IsClip(uintptr_t asset) {
  uint64_t tables[3] = {};
  return Pointer(asset) && kinhook::memory::ReadValue(asset, &tables[0]) && kinhook::memory::ReadValue(asset + 0x20, &tables[1]) &&
         kinhook::memory::ReadValue(asset + 0x28, &tables[2]) && tables[0] == kClipTables[0] && tables[1] == kClipTables[1] &&
         tables[2] == kClipTables[2];
}

// One clip read where it stands, or false when it is not a named clip.
bool ReadOne(uintptr_t asset, Clip* clip) {
  if (!IsClip(asset)) return false;
  std::string name;
  if (!ReadName(asset, &name)) return false;
  *clip = Clip{};
  clip->asset = asset;
  clip->name = std::move(name);
  float rate = 0;
  if (kinhook::memory::ReadValue(asset + kRate, &rate) && std::isfinite(rate) && rate >= 1.0f && rate <= 240.0f) clip->fps = rate;
  float scale = 0;
  if (kinhook::memory::ReadValue(asset + kScale, &scale) && std::isfinite(scale)) clip->scale = scale;
  uintptr_t rig = 0;
  if (kinhook::memory::ReadValue(asset + kRig, &rig) && Pointer(rig)) clip->rig = rig;
  uintptr_t data = 0;
  if (!kinhook::memory::ReadValue(asset + kData, &data) || !Pointer(data)) return true;
  uint64_t table = 0, class_info = 0;
  if (!kinhook::memory::ReadValue(data, &table) || !kinhook::memory::ReadValue(data + kDataClass, &class_info)) return true;
  clip->codec = CodecOfClass(class_info);
  // The DCT data's own table says the codec too, where its ClassInfo does not.
  if (clip->codec == ClipCodec::Unknown && table == kDctTable) clip->codec = ClipCodec::Dct;
  if (clip->codec == ClipCodec::Unknown) return true;
  clip->animation = data;
  float frames = 0;
  if (kinhook::memory::ReadValue(data + kDataFrames, &frames) && std::isfinite(frames) && frames > 0 && frames < 1.0e6f) {
    clip->frames = frames;
  }
  uintptr_t dofs = 0;
  if (kinhook::memory::ReadValue(data + kDataDofs, &dofs) && Pointer(dofs)) clip->dofs = dofs;
  uint64_t samples = 0;
  clip->loaded = kinhook::memory::ReadValue(data + kDataSamples, &samples) && (samples & ~uint64_t{3}) != 0;
  clip->sixtieths = ClipSixtieths(clip->frames, clip->scale);
  return true;
}

// The scan of 0.11.0: the clips whose pages the game's working set holds.
std::vector<uintptr_t> ScanWorkingSet(uint64_t* read_bytes) {
  const size_t buffer_size = kBatchPages * kPage;
  auto* buffer = static_cast<uint8_t*>(VirtualAlloc(nullptr, buffer_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  std::vector<Region> regions;
  if (buffer) {
    const uintptr_t own = reinterpret_cast<uintptr_t>(buffer);
    regions = Regions(own, own + buffer_size);
  }
  uint64_t planned = 0;
  for (const Region& region : regions) planned += region.size;
  g_planned.store(planned);
  g_walked.store(0);

  std::vector<uintptr_t> found;
  uint64_t read = 0;
  uint64_t since_rest = 0;
  static PSAPI_WORKING_SET_EX_INFORMATION pages[kBatchPages];
  for (const Region& region : regions) {
    for (uintptr_t at = region.base; at < region.base + region.size && !g_stop.load(); at += buffer_size) {
      const size_t count = static_cast<size_t>(std::min<uintptr_t>(kBatchPages, (region.base + region.size - at) / kPage));
      g_walked.fetch_add(count * kPage);
      if (count == 0) break;
      for (size_t i = 0; i < count; ++i) {
        pages[i] = {};
        pages[i].VirtualAddress = reinterpret_cast<void*>(at + i * kPage);
      }
      if (!QueryWorkingSetEx(GetCurrentProcess(), pages, static_cast<DWORD>(count * sizeof(pages[0])))) continue;
      // Runs of pages that are in memory now: only those are read.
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
            if (words[w] == kClipTables[0]) found.push_back(run + w * sizeof(uint64_t));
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
  if (buffer) VirtualFree(buffer, 0, MEM_RELEASE);
  *read_bytes = read;
  return found;
}

void Run() {
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
  const auto started = std::chrono::steady_clock::now();

  // First the engine's table; the scan only when it cannot be read.
  std::vector<AssetEntry> entries;
  std::string table_error;
  size_t table_entries = 0;
  uint16_t first_class = 0, last_class = 0;
  bool from_table = false;
  uint64_t read = 0;
  {
    std::vector<uint64_t> words;
    if (!ClipClassRange(&first_class, &last_class)) {
      table_error = "the clip's class ids could not be read";
    } else if (CopyTable(&words, &table_error)) {
      table_entries = words.size() / 2;
      read = words.size() * 8;
      entries = EntriesOfClass(words.data(), table_entries, first_class, last_class);
      from_table = true;
    }
  }
  // Measured live 2026-12-08 in the Prologue: the table holds 19612 assets of 13 partitions and not
  // one clip, under the clip's class id or any other. Then the clips are found in memory.
  if (from_table && std::none_of(entries.begin(), entries.end(), [](const AssetEntry& e) { return IsClip(static_cast<uintptr_t>(e.asset)); })) {
    table_error = "the engine's table of assets holds no clips: they were found in memory";
    from_table = false;
    entries.clear();
  }
  if (!from_table) {
    for (const uintptr_t asset : ScanWorkingSet(&read)) entries.push_back({0, asset});
  }

  Census census;
  census.entries = table_entries;
  census.first_class = first_class;
  census.last_class = last_class;
  std::set<uint16_t> partitions;
  std::vector<Clip> clips;
  std::unordered_map<std::string, size_t> by_name;
  g_planned.store(entries.size());
  g_walked.store(0);
  for (size_t i = 0; i < entries.size() && !g_stop.load(); ++i) {
    g_walked.store(i);
    const AssetEntry& entry = entries[i];
    if (!IsClip(static_cast<uintptr_t>(entry.asset))) continue;
    ++census.clips;
    if (entry.key) partitions.insert(AssetPartition(entry.key));
    Clip clip;
    if (!ReadOne(static_cast<uintptr_t>(entry.asset), &clip)) continue;
    clip.key = entry.key;
    // The same clip in two partitions: the one that can be played is kept.
    const auto known = by_name.find(clip.name);
    if (known != by_name.end()) {
      if (!clips[known->second].loaded && clip.loaded) clips[known->second] = std::move(clip);
      continue;
    }
    by_name.emplace(clip.name, clips.size());
    clips.push_back(std::move(clip));
  }
  // A reading of the working set finds only the pages the game touched lately (1,264 clips, then
  // 1,052 and 1,182 in one level, 2026-12-08: the rifle's walk cycle came and went). A clip found
  // before that still reads as itself where it stood is kept.
  if (!from_table && !g_stop.load()) {
    std::vector<Clip> before;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      before = g_clips;
    }
    for (const Clip& old : before) {
      if (by_name.count(old.name)) continue;
      Clip now;
      if (!ReadOne(old.asset, &now) || now.name != old.name) continue;
      now.key = old.key;
      by_name.emplace(now.name, clips.size());
      clips.push_back(std::move(now));
    }
  }
  for (const Clip& clip : clips) {
    ++census.named;
    if (clip.loaded) ++census.loaded;
    ++census.by_codec[static_cast<int>(clip.codec)];
  }
  census.partitions = partitions.size();
  std::sort(clips.begin(), clips.end(), [](const Clip& a, const Clip& b) { return ClipNameLess(a.name, b.name); });
  std::unordered_map<std::string, size_t> names;
  std::unordered_map<uintptr_t, size_t> assets;
  for (size_t i = 0; i < clips.size(); ++i) {
    names.emplace(clips[i].name, i);
    assets.emplace(clips[i].asset, i);
  }

  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_stop.load()) {
    g_clips = std::move(clips);
    g_by_name = std::move(names);
    g_by_asset = std::move(assets);
    g_census = census;
    g_status.done = true;
    g_status.clips = g_clips.size();
    g_status.read_bytes = read;
    g_status.seconds = seconds;
    g_status.from_table = from_table;
    g_status.table_entries = table_entries;
    g_status.error = table_error;
    ++g_status.generation;
  }
  g_running.store(false);
}

void JoinFinished() {
  if (g_thread.joinable() && !g_running.load()) g_thread.join();
}

// The clip the last reading found at `index`, read again where it stands.
bool Fresh(const Clip& kept, Clip* out) {
  Clip now;
  if (!ReadOne(kept.asset, &now) || now.name != kept.name) return false;
  now.key = kept.key;
  if (kept.key && StillThere(kept.key, kept.asset) == Still::No) return false;
  *out = std::move(now);
  return true;
}

}  // namespace

void Init(bool supported_build) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_supported = supported_build;
  g_status.supported = supported_build;
}

bool Scan(std::string* error) {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (!g_supported) {
    if (error) *error = "not the supported build of the game: its clips cannot be read";
    return false;
  }
  if (g_running.load()) return true;
  JoinFinished();
  g_stop.store(false);
  g_planned.store(0);
  g_walked.store(0);
  g_running.store(true);
  g_thread = std::thread(Run);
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
  }
  return status;
}

Census TableCensus() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_census;
}

std::vector<Clip> Find(const std::string& filter, size_t most, size_t* matching) {
  std::lock_guard<std::mutex> lock(g_mutex);
  std::vector<Clip> out;
  size_t count = 0;
  for (const Clip& clip : g_clips) {
    if (!ClipMatches(clip.name, filter)) continue;
    ++count;
    if (out.size() < most) out.push_back(clip);
  }
  if (matching) *matching = count;
  return out;
}

bool Lookup(const std::string& name, Clip* out) {
  Clip kept;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto found = g_by_name.find(name);
    if (found == g_by_name.end()) return false;
    kept = g_clips[found->second];
  }
  return Fresh(kept, out);
}

bool LookupAsset(uintptr_t asset, Clip* out) {
  Clip kept;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto found = g_by_asset.find(asset);
    if (found == g_by_asset.end()) return false;
    kept = g_clips[found->second];
  }
  return Fresh(kept, out);
}

bool ReadClip(uintptr_t asset, Clip* out) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_supported) return false;
  }
  return ReadOne(asset, out);
}

Still StillThere(uint64_t key, uintptr_t asset) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_supported) return Still::Unknown;
  }
  if (!key || !asset) return Still::No;
  uint64_t found = 0;
  {
    TableLock lock(3);
    if (!lock.held()) return Still::Unknown;
    uintptr_t begin = 0, end = 0;
    if (!kinhook::memory::ReadValue(kAssetTable, &begin) || !kinhook::memory::ReadValue(kAssetTable + 8, &end) || !begin ||
        end < begin || (end - begin) % 16 != 0 || end - begin > kLargestTable) {
      return Still::Unknown;
    }
    const EntryReader read = [begin](size_t index, AssetEntry* entry) {
      uint64_t pair[2] = {};
      if (!kinhook::memory::ReadSafe(begin + index * 16, pair, sizeof(pair))) return false;
      entry->key = pair[0];
      entry->asset = pair[1];
      return true;
    };
    found = AssetOfKey((end - begin) / 16, read, key);
  }
  if (found != asset) return Still::No;
  return IsClip(asset) ? Still::Yes : Still::No;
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

}  // namespace bf6d::anim_library
