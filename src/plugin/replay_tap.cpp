#include "plugin/replay_tap.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <utility>

#include "plugin/log.h"
#include "plugin/vtable_probe.h"

namespace bf6d::replay_tap {
namespace {

// Build 1.0.387.51411. The state stream manager "Render" is a static object; its job descriptions
// are 88 bytes each, the name first and the job's function at +64. rplyStateStreamSerializeEnd's
// description is at manager +5472.
constexpr uintptr_t kManager = 0x14990AD50;
constexpr uintptr_t kManagerTable = 0x1489B5C70;
constexpr uintptr_t kRecorder = kManager + 0x20;          // null while the recorder is off
constexpr uintptr_t kEndJobFunction = kManager + 5536;
constexpr uintptr_t kEndJob = 0x1450F5C30;                // the game's own function
// What the job is handed: the tick, the recorder's database holder, the tick's records. The
// database is two pointers behind the holder (the job's own function reads it so); its table of
// everything alive and its map of blobs kept outside that table are in it.
constexpr size_t kJobHolder = 8;
constexpr size_t kJobTickRecord = 16;
constexpr size_t kDatabaseClip = 2672;
constexpr size_t kDatabaseOutsideBlobs = 6224;

constexpr size_t kBudget = size_t{256} << 20;
constexpr DWORD kQuietMs = 300;                           // no job inside for this long: none is on its way

using JobFn = int64_t (*)(int64_t, int64_t, int64_t, int64_t);

bool g_supported = false;
std::mutex g_control;                      // Start and Stop
std::mutex g_data;                         // g_take and the numbers below it
std::atomic<bool> g_on{false};
std::atomic<bool> g_swapped{false};
std::atomic<int> g_inside{0};
std::atomic<ULONGLONG> g_last_inside{0};   // GetTickCount64 when a job last left
ULONGLONG g_started = 0;
replay_take::Take g_take(kBudget);
replay_take::Live g_now;                   // the base with every tick since applied: what is alive now
bool g_want_base = false;                  // the next tick starts the take anew, from what is alive
uint64_t g_base_refused[6] = {};
double g_base_ms = 0;
uint64_t g_seen = 0;
uint64_t g_kept = 0;
uint64_t g_refused[6] = {};
uint64_t g_no_memory = 0;
uint64_t g_torn_ever = 0;
double g_copy_last = 0;
double g_copy_sum = 0;
double g_copy_worst = 0;

// --- the game's memory, read guarded -----------------------------------------------------------

bool ReadGuarded(void*, uint64_t address, void* out, size_t size) {
  __try {
    std::memcpy(out, reinterpret_cast<const void*>(address), size);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

uintptr_t ReadWord(uintptr_t address) {
  uintptr_t value = 0;
  return ReadGuarded(nullptr, address, &value, sizeof(value)) ? value : 0;
}

// One aligned 8-byte exchange: the slot gets `to` only if it still holds `from`.
bool Swap(uintptr_t address, uintptr_t from, uintptr_t to) {
  __try {
    const LONG64 was = InterlockedCompareExchange64(reinterpret_cast<volatile LONG64*>(address),
                                                    static_cast<LONG64>(to), static_cast<LONG64>(from));
    return static_cast<uintptr_t>(was) == from;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

double Milliseconds(const LARGE_INTEGER& from, const LARGE_INTEGER& to) {
  static const double per_ms = [] {
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(frequency.QuadPart) / 1000.0;
  }();
  return static_cast<double>(to.QuadPart - from.QuadPart) / per_ms;
}

std::string Hex(uintptr_t value) {
  char text[32];
  std::snprintf(text, sizeof(text), "0x%llX", static_cast<unsigned long long>(value));
  return text;
}

// --- on the game's job thread -------------------------------------------------------------------

// The recorder's database, as the job's own function finds it.
uint64_t DatabaseOf(uint64_t job) {
  uint64_t holder = 0, inner = 0, database = 0;
  if (!ReadGuarded(nullptr, job + kJobHolder, &holder, sizeof(holder)) || !holder) return 0;
  if (!ReadGuarded(nullptr, holder + 8, &inner, sizeof(inner)) || !inner) return 0;
  if (!ReadGuarded(nullptr, inner + 8, &database, sizeof(database))) return 0;
  return database;
}

// Starts the take anew from everything alive: the recorder's own table, as it stands before
// this tick's records go into it. Under g_data. False when the table could not be copied whole.
bool TakeBase(uint64_t job) {
  LARGE_INTEGER began, ended;
  QueryPerformanceCounter(&began);
  replay_take::Live live;
  replay_take::Copy result = replay_take::Copy::NoTick;
  try {
    const uint64_t database = DatabaseOf(job);
    uint64_t clip = 0;
    if (database && ReadGuarded(nullptr, database + kDatabaseClip, &clip, sizeof(clip))) {
      result = replay_take::CopyLive(ReadGuarded, nullptr, clip, database + kDatabaseOutsideBlobs, &live);
    }
    if (result == replay_take::Copy::Ok) {
      g_now = live;
      g_take.Clear();
      g_take.SetBase(std::move(live));
    }
  } catch (const std::bad_alloc&) {
    ++g_no_memory;
    return false;
  }
  if (result != replay_take::Copy::Ok) {
    ++g_base_refused[static_cast<size_t>(result)];
    return false;
  }
  QueryPerformanceCounter(&ended);
  g_base_ms = Milliseconds(began, ended);
  return true;
}

// Copies the tick the job is about to pack. Whatever happens in here, the job goes on.
void Keep(uint64_t job, uint64_t tick_record) {
  LARGE_INTEGER began, ended;
  QueryPerformanceCounter(&began);
  replay_take::Tick tick;
  replay_take::Copy result = replay_take::Copy::Ok;
  bool no_memory = false;
  try {
    result = replay_take::CopyTick(ReadGuarded, nullptr, tick_record, &tick);
  } catch (const std::bad_alloc&) {
    no_memory = true;
  }
  std::lock_guard<std::mutex> lock(g_data);
  ++g_seen;
  // No tick is kept before the base it builds on.
  if (g_want_base) {
    if (!TakeBase(job)) return;
    g_want_base = false;
  }
  if (no_memory) {
    ++g_no_memory;
    return;
  }
  if (result != replay_take::Copy::Ok) {
    ++g_refused[static_cast<size_t>(result)];
    return;
  }
  g_torn_ever += tick.torn;
  try {
    g_now.Apply(tick);
    g_take.Add(std::move(tick));
    ++g_kept;
  } catch (const std::bad_alloc&) {
    ++g_no_memory;
  }
  QueryPerformanceCounter(&ended);
  g_copy_last = Milliseconds(began, ended);
  g_copy_sum += g_copy_last;
  if (g_copy_last > g_copy_worst) g_copy_worst = g_copy_last;
}

int64_t EndJob(int64_t job, int64_t a2, int64_t a3, int64_t a4) {
  g_inside.fetch_add(1, std::memory_order_acq_rel);
  if (g_on.load(std::memory_order_acquire)) {
    uint64_t tick_record = 0;
    if (ReadGuarded(nullptr, static_cast<uint64_t>(job) + kJobTickRecord, &tick_record, sizeof(tick_record)) &&
        tick_record) {
      Keep(static_cast<uint64_t>(job), tick_record);
    }
  }
  const int64_t result = reinterpret_cast<JobFn>(kEndJob)(job, a2, a3, a4);
  g_last_inside.store(GetTickCount64(), std::memory_order_release);
  g_inside.fetch_sub(1, std::memory_order_acq_rel);
  return result;
}

bool WriteToFile(void* context, const void* data, size_t size) {
  const HANDLE file = static_cast<HANDLE>(context);
  const auto* bytes = static_cast<const uint8_t*>(data);
  while (size) {
    const DWORD part = size > (64u << 20) ? (64u << 20) : static_cast<DWORD>(size);
    DWORD written = 0;
    if (!WriteFile(file, bytes, part, &written, nullptr) || written != part) return false;
    bytes += part;
    size -= part;
  }
  return true;
}

}  // namespace

void Init(bool supported_build) { g_supported = supported_build; }

bool Start(std::string* error) {
  std::lock_guard<std::mutex> lock(g_control);
  if (!g_supported) {
    *error = "the tap knows where the replay recorder's jobs are kept in build 1.0.387.51411 only";
    return false;
  }
  if (g_swapped.load()) return true;
  // The manager's own table: a table probe on it (the player's, or one put there by hand) keeps
  // the game's aside, and the job description this tap changes is not part of the table.
  if (vtable_probe::TableOf(kManager) != kManagerTable) {
    *error = "the state stream manager is not where it is expected (" + Hex(vtable_probe::TableOf(kManager)) + ")";
    return false;
  }
  const uintptr_t held = ReadWord(kEndJobFunction);
  if (held != kEndJob) {
    *error = "the end-of-tick job's function is " + Hex(held) + ", not the game's own " + Hex(kEndJob);
    return false;
  }
  {
    std::lock_guard<std::mutex> data(g_data);
    g_seen = g_kept = g_no_memory = g_torn_ever = 0;
    for (uint64_t& count : g_refused) count = 0;
    for (uint64_t& count : g_base_refused) count = 0;
    g_copy_last = g_copy_sum = g_copy_worst = 0;
    // A take has no gaps: what was kept before is let go, and the first tick brings a new base.
    g_take.Clear();
    g_now.Clear();
    g_base_ms = 0;
    g_want_base = true;
  }
  g_started = GetTickCount64();
  g_on.store(true, std::memory_order_release);
  if (!Swap(kEndJobFunction, kEndJob, reinterpret_cast<uintptr_t>(&EndJob))) {
    g_on.store(false, std::memory_order_release);
    *error = "the end-of-tick job's function changed while it was being taken";
    return false;
  }
  g_swapped.store(true, std::memory_order_release);
  log::Line("replay tap: on (the recorder's end-of-tick job passes through the plugin; recorder %s)",
            ReadWord(kRecorder) ? "running" : "not switched on");
  return true;
}

bool Stop() {
  std::lock_guard<std::mutex> lock(g_control);
  if (!g_swapped.load()) return true;
  Swap(kEndJobFunction, reinterpret_cast<uintptr_t>(&EndJob), kEndJob);
  g_on.store(false, std::memory_order_release);
  bool clean = ReadWord(kEndJobFunction) != reinterpret_cast<uintptr_t>(&EndJob);
  if (clean) {
    // A job made just before the exchange may still be on its way here: it runs within the
    // tick it was made in. Wait until none has been inside for a while.
    const ULONGLONG put_back = GetTickCount64();
    const ULONGLONG deadline = put_back + 3000;
    clean = false;
    while (GetTickCount64() < deadline) {
      const ULONGLONG now = GetTickCount64();
      const ULONGLONG last = g_last_inside.load(std::memory_order_acquire);
      const ULONGLONG quiet_since = last > put_back ? last : put_back;
      if (g_inside.load(std::memory_order_acquire) == 0 && now - quiet_since >= kQuietMs) {
        clean = true;
        break;
      }
      Sleep(10);
    }
  }
  if (!clean) {
    log::Line("replay tap: a job may still lead into the plugin");
    return false;
  }
  g_swapped.store(false, std::memory_order_release);
  log::Line("replay tap: off, the game's own job function is back");
  return true;
}

State Get() {
  State state;
  state.supported = g_supported;
  state.on = g_swapped.load();
  state.recorder = g_supported && ReadWord(kRecorder) != 0;
  if (state.on) state.seconds = static_cast<double>(GetTickCount64() - g_started) / 1000.0;
  std::lock_guard<std::mutex> lock(g_data);
  state.seen = g_seen;
  state.kept = g_kept;
  std::memcpy(state.refused, g_refused, sizeof(state.refused));
  state.no_memory = g_no_memory;
  state.torn_ever = g_torn_ever;
  state.ticks = g_take.ticks();
  state.bytes = g_take.bytes();
  state.budget = g_take.budget();
  state.dropped = g_take.dropped();
  if (const replay_take::Tick* newest = g_take.FromEnd(0)) {
    state.first_time = g_take[0].time;
    state.last_time = newest->time;
    state.number = newest->number;
    state.records = static_cast<uint32_t>(newest->records.size());
    state.tick_bytes = static_cast<uint32_t>(newest->bytes.size());
    state.torn = newest->torn;
  }
  state.base = g_take.has_base();
  state.base_objects = g_take.base().objects();
  state.base_bytes = g_take.base().bytes();
  state.base_ms = g_base_ms;
  std::memcpy(state.base_refused, g_base_refused, sizeof(state.base_refused));
  state.now_objects = g_now.objects();
  state.now_bytes = g_now.bytes();
  state.orphans = g_now.orphans();
  state.blobless = g_now.blobless();
  state.made = g_now.made();
  state.ended = g_now.ended();
  state.copy_last = g_copy_last;
  state.copy_mean = g_kept ? g_copy_sum / static_cast<double>(g_kept) : 0;
  state.copy_worst = g_copy_worst;
  return state;
}

void Clear() {
  std::lock_guard<std::mutex> lock(g_data);
  g_take.Clear();
  g_now.Clear();
  // While the tap is on, the next tick starts a new take from what is alive then.
  g_want_base = g_swapped.load();
}

void SetBudget(size_t bytes) {
  std::lock_guard<std::mutex> lock(g_data);
  g_take.SetBudget(bytes);
}

bool Repeats(replay_take::Repeat* out) {
  std::lock_guard<std::mutex> lock(g_data);
  const replay_take::Tick* newest = g_take.FromEnd(0);
  const replay_take::Tick* before = g_take.FromEnd(1);
  if (!newest || !before) return false;
  *out = replay_take::Compare(*before, *newest);
  return true;
}

std::vector<replay_take::Share> Shares() {
  std::lock_guard<std::mutex> lock(g_data);
  const replay_take::Tick* newest = g_take.FromEnd(0);
  return newest ? replay_take::Shares(*newest) : std::vector<replay_take::Share>();
}

bool WithTake(void (*use)(const replay_take::Take& take, void* context), void* context, std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (g_swapped.load()) {
    *error = "the tap is on: turn it off first (replay tap off), a take is played once it is whole";
    return false;
  }
  std::lock_guard<std::mutex> lock(g_data);
  if (g_take.ticks() == 0) {
    *error = "the take is empty: record one first (replay tap on, then replay tap off)";
    return false;
  }
  use(g_take, context);
  return true;
}

bool Save(const std::wstring& path, uint64_t* bytes, std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (g_swapped.load()) {
    *error = "the tap is on: turn it off first (writing takes seconds, and a tick must not wait for it)";
    return false;
  }
  std::lock_guard<std::mutex> lock(g_data);
  if (g_take.ticks() == 0) {
    *error = "the take is empty";
    return false;
  }
  const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    *error = "the file could not be made (error " + std::to_string(GetLastError()) + ")";
    return false;
  }
  const bool written = replay_take::WriteTake(g_take, WriteToFile, file);
  LARGE_INTEGER size{};
  GetFileSizeEx(file, &size);
  CloseHandle(file);
  if (!written) {
    DeleteFileW(path.c_str());
    *error = "the file could not be written (disk full?)";
    return false;
  }
  *bytes = static_cast<uint64_t>(size.QuadPart);
  return true;
}

}  // namespace bf6d::replay_tap
