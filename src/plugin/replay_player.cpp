#include "plugin/replay_player.h"

#include <windows.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <new>
#include <utility>
#include <vector>

#include "core/replay_track.h"
#include "plugin/log.h"
#include "plugin/replay_census.h"
#include "plugin/replay_tap.h"
#include "plugin/scene_take.h"
#include "plugin/vtable_probe.h"

namespace bf6d::replay_player {
namespace {

using replay_track::kMatrixFloats;

// Build 1.0.387.51411.
constexpr uintptr_t kManager = 0x14990AD50;
constexpr uintptr_t kManagerTable = 0x1489B5C70;
constexpr uint32_t kEndOfTickSlot = 31;
constexpr uintptr_t kEndOfTick = 0x1450F4B10;            // (manager, view, 0)
constexpr uintptr_t kReplay = kManager + 0x20;           // -> a holder -> the recorder
constexpr uintptr_t kStreams = kManager + 4264;          // the first stream of the list
constexpr size_t kStreamNext = 16;
constexpr size_t kReaderSlot = 15;                       // a stream's reader: tells the transform stream
constexpr uintptr_t kTransformReader = 0x145100C40;
// The recorder.
constexpr size_t kCreatedMap = 1408;                     // replay id -> handle + 2
// An id map: its body at +8.
constexpr size_t kMapBody = 8;
constexpr size_t kMapMask = 200;
constexpr size_t kMapKeys = 216;
constexpr size_t kMapValues = 224;
constexpr size_t kMapAdded = 240;
// The transform stream.
constexpr size_t kViewSlot = 0x60;                       // view 0's pages of states, then the open frame
constexpr size_t kPool = 0xB8;                           // the records, in chunks
constexpr size_t kRecordSize = 96;
constexpr size_t kRecordId = 0x40;
constexpr size_t kRecordView = 0x59;
constexpr uint32_t kPages = 128;
constexpr uint32_t kPageStates = 2048;
constexpr size_t kOpenFrame = 0x400;
constexpr size_t kFrameVersion = 0x428;
constexpr size_t kStateFrom = 0x80;                      // the frame version it was made in
// The stream's main interface starts 16 bytes before the stream the manager lists. Its slot 7 is the
// game's own setter of a transform: (interface, handle + 2, four rows of 16 bytes). It begins a
// write the way every writer of the game does: an object already written in this tick keeps its
// state, another gets a new one, and the tick's list of changes hears of it.
constexpr size_t kMainBefore = 0x10;
constexpr uintptr_t kMainTable = 0x1489B6210;
constexpr uint32_t kSetSlot = 7;
constexpr uintptr_t kSet = 0x1450E7FD0;

constexpr size_t kMostSets = 4096;                       // set in one tick; the rest wait a tick
constexpr uint32_t kHandles = kPages * kPageStates;
using TickFn = int64_t (*)(int64_t, int64_t, int64_t, int64_t);
using SetFn = int64_t (*)(int64_t, int64_t, int64_t, int64_t);

enum class Mode { Off, Showing, Restoring, Failed };

struct Row {
  uint32_t handle = 0;
  bool known = false;      // the handle was found and checked
  bool mapped = false;     // g_object_of[handle] names this row
  bool saved = false;      // `own` holds what it had before the player touched it
  float own[kMatrixFloats] = {};
};

struct Counts {
  uint64_t game_ticks = 0, no_frame = 0, set = 0;
  uint32_t touched = 0;
  uint32_t wanted = 0, not_there = 0, other = 0, gone = 0, game_wrote = 0;
  uint32_t differ = 0, last_set = 0, waiting = 0, frame_version = 0;
  double ms_last = 0, ms_worst = 0;
};

bool g_supported = false;
std::mutex g_control;                 // the commands, one at a time
std::mutex g_mutex;                   // everything below; a tick only tries it
bool g_installed = false;             // under g_control
bool g_own_probe = false;
bool g_own_main_probe = false;
std::atomic<bool> g_active{false};    // the redirected call looks at the player at all
std::atomic<uint64_t> g_busy{0};
replay_track::Track g_track;          // not changed while installed: the setter reads it without the lock
bool g_loaded = false;
double g_load_ms = 0;
std::vector<Row> g_rows;
replay_track::Playhead g_head;
Mode g_mode = Mode::Off;
bool g_dry = false;
bool g_swap = true;                   // the game's own writes of a shown object carry the take's transform
bool g_restored = true;
std::string g_failure;
Counts g_counts;
uintptr_t g_stream = 0;
uintptr_t g_stream_table = 0;
LARGE_INTEGER g_last_tick{};
bool g_clock_runs = false;
// For the game's own calls of the setter, which come on its threads at any moment of a tick: which
// object of the track a handle is (-1: none), the tick that is shown, and whether to swap at all.
// The table is made once and kept.
std::atomic<int32_t>* g_object_of = nullptr;
std::atomic<int32_t> g_shown_tick{-1};
std::atomic<bool> g_swapping{false};
std::atomic<uint64_t> g_swapped{0};

// Under g_mutex.
void Publish() {
  g_swapping.store(g_mode == Mode::Showing && !g_dry && g_swap, std::memory_order_release);
}
// --- the game's memory, read and written guarded ----------------------------------------------------

bool ReadGuarded(uint64_t address, void* out, size_t size) {
  __try {
    std::memcpy(out, reinterpret_cast<const void*>(address), size);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

uint64_t Word(uint64_t address) {
  uint64_t value = 0;
  return ReadGuarded(address, &value, sizeof(value)) ? value : 0;
}

bool Half(uint64_t address, uint32_t* out) { return ReadGuarded(address, out, sizeof(*out)); }

bool CallSet(uint64_t main, uint32_t handle, const uint8_t* rows) {
  __try {
    reinterpret_cast<SetFn>(kSet)(static_cast<int64_t>(main), static_cast<int64_t>(handle) + 2,
                                  reinterpret_cast<int64_t>(rows), 0);
    return true;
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

// --- what a tick needs of the game ------------------------------------------------------------------

struct Game {
  uint64_t id_map = 0;
  uint64_t keys = 0;
  uint64_t values = 0;
  uint64_t added = 0;
  uint32_t mask = 0;
  uint64_t slot = 0;
  uint64_t frame = 0;
  uint32_t version = 0;
};

// False with `problem` set when the game is no longer what the player was started on.
bool Resolve(Game* game, const char** problem) {
  const uint64_t holder = Word(kReplay);
  const uint64_t recorder = holder ? Word(holder) : 0;
  if (!recorder) {
    *problem = "the game's recorder is not there";
    return false;
  }
  game->id_map = Word(recorder + kCreatedMap);
  const uint64_t body = game->id_map ? Word(game->id_map + kMapBody) : 0;
  if (!body) {
    *problem = "the recorder's maps are not there";
    return false;
  }
  game->keys = Word(body + kMapKeys);
  game->values = Word(body + kMapValues);
  game->added = Word(body + kMapAdded);
  if (!Half(body + kMapMask, &game->mask) || !game->keys || !game->values ||
      (game->mask & (game->mask + 1)) != 0) {
    *problem = "the recorder's map of ids does not read as one";
    return false;
  }
  if (Word(g_stream) != g_stream_table || Word(g_stream_table + kReaderSlot * 8) != kTransformReader) {
    *problem = "the transform stream is no longer where it was (another level?)";
    return false;
  }
  game->slot = Word(g_stream + kViewSlot);
  if (!game->slot) {
    *problem = "the transform stream has no live view";
    return false;
  }
  game->frame = Word(game->slot + kOpenFrame);
  if (game->frame && !Half(game->frame + kFrameVersion, &game->version)) game->frame = 0;
  return true;
}

// The recorder's map, searched as the game's own function does.
bool Lookup(const Game& game, uint64_t id, uint64_t* value) {
  const uint64_t key = id + game.added;
  uint32_t at = replay_track::IdSpread(key) & game.mask;
  for (int tries = 0; tries < 512; ++tries) {
    uint64_t held = 0;
    if (!ReadGuarded(game.keys + uint64_t{at} * 8, &held, sizeof(held)) || !held) return false;
    if (held == key) return ReadGuarded(game.values + uint64_t{at} * 8, value, sizeof(*value));
    at = (at + 1) & game.mask;
  }
  return false;
}

// The record of `handle` is the live view's object `id`.
bool IsRecordOf(uint32_t handle, uint64_t id) {
  const replay_track::RecordPlace place = replay_track::RecordOf(handle);
  const uint64_t chunk = Word(g_stream + kPool + 8 * uint64_t{place.chunk} + 8);
  if (!chunk) return false;
  const uint64_t record = chunk + kRecordSize * uint64_t{place.index};
  uint64_t held = 0;
  uint8_t view = 0xFF;
  return ReadGuarded(record + kRecordId, &held, sizeof(held)) && held == id &&
         ReadGuarded(record + kRecordView, &view, sizeof(view)) && view == 0;
}

// Which handle the game's own calls of the setter find this row under. Under g_mutex.
void Map(Row* row, size_t index, bool on) {
  if (row->mapped) g_object_of[row->handle].store(-1, std::memory_order_relaxed);
  row->mapped = on;
  if (on) g_object_of[row->handle].store(static_cast<int32_t>(index), std::memory_order_relaxed);
}

// The object's state in the live view, now. False when it is not in the game any more.
bool Find(const Game& game, uint64_t id, size_t index, Row* row, uint64_t* state) {
  if (row->known && !IsRecordOf(row->handle, id)) {
    Map(row, index, false);
    row->known = false;
  }
  if (!row->known) {
    uint64_t value = 0;
    if (!Lookup(game, id, &value)) return false;
    const uint32_t low = static_cast<uint32_t>(value);
    if (low < 2 || low - 2 >= kHandles || !IsRecordOf(low - 2, id)) return false;
    row->handle = low - 2;
    row->known = true;
  }
  if (!row->mapped) Map(row, index, true);
  const uint64_t page = Word(game.slot + 8 * uint64_t{row->handle / kPageStates});
  if (!page) return false;
  *state = Word(page + 8 * uint64_t{row->handle % kPageStates});
  return *state != 0;
}
void Fail(const char* problem) {
  g_mode = Mode::Failed;
  g_failure = problem;
  g_head.Pause();
  Publish();
  log::Line("replay player: stopped working: %s", problem);
}
// --- a tick, on the game's thread --------------------------------------------------------------------

// One end of tick of the live view, its frame still open. Under g_mutex.
void Work() {
  LARGE_INTEGER began, ended;
  QueryPerformanceCounter(&began);
  Game game;
  const char* problem = nullptr;
  if (!Resolve(&game, &problem)) {
    Fail(problem);
    return;
  }
  ++g_counts.game_ticks;
  if (!game.frame) {
    ++g_counts.no_frame;
    return;
  }
  const bool restoring = g_mode == Mode::Restoring;
  const bool dry = g_dry && !restoring;
  if (!restoring) {
    if (g_clock_runs) g_head.Advance(Milliseconds(g_last_tick, began) / 1000.0);
    g_last_tick = began;
    g_clock_runs = true;
  }
  const uint32_t tick = g_head.tick();
  g_shown_tick.store(static_cast<int32_t>(tick), std::memory_order_relaxed);
  const uint64_t main = g_stream - kMainBefore;

  uint32_t wanted = 0, not_there = 0, other = 0, gone = 0, game_wrote = 0, differ = 0, set = 0, waiting = 0;
  for (size_t i = 0; i < g_rows.size(); ++i) {
    Row& row = g_rows[i];
    float want[kMatrixFloats];
    if (restoring) {
      if (!row.saved) continue;
      std::memcpy(want, row.own, sizeof(want));
    } else {
      const int32_t state_at = g_track.StateAt(i, tick);
      if (state_at < 0) {
        ++not_there;
        continue;
      }
      uint32_t size = 0;
      const uint8_t* payload = g_track.PayloadOf(state_at, &size);
      if (!payload || !replay_track::TransformOf(payload, size, want)) {
        ++other;   // a state of a kind that is not played
        continue;
      }
    }
    uint64_t state = 0;
    uint32_t from = 0;
    uint8_t rows[replay_track::kLinearSize];
    if (!Find(game, g_track.id(i), i, &row, &state) || !Half(state + kStateFrom, &from) ||
        !ReadGuarded(state, rows, sizeof(rows))) {
      ++gone;
      continue;
    }
    if (from == game.version) ++game_wrote;   // written in this tick, by the game or by the player
    ++wanted;
    float have[kMatrixFloats];
    replay_track::FromLinear(rows, have);
    if (std::memcmp(have, want, sizeof(want)) == 0) {
      if (restoring) row.saved = false;
      continue;
    }
    ++differ;
    if (dry) continue;
    if (set >= kMostSets) {
      ++waiting;
      continue;
    }
    if (!restoring && !row.saved) {
      std::memcpy(row.own, have, sizeof(have));
      row.saved = true;
      ++g_counts.touched;
    }
    replay_track::ToLinear(want, rows);   // the gaps between the rows keep what the state held
    if (!CallSet(main, row.handle, rows)) {
      Fail("the game's setter of a transform faulted");
      return;
    }
    ++set;
    if (restoring) row.saved = false;
  }

  g_counts.set += set;
  g_counts.wanted = wanted;
  g_counts.not_there = not_there;
  g_counts.other = other;
  g_counts.gone = gone;
  g_counts.game_wrote = game_wrote;
  g_counts.differ = differ;
  g_counts.last_set = set;
  g_counts.waiting = waiting;
  g_counts.frame_version = game.version;
  if (restoring && waiting == 0) {
    g_mode = Mode::Off;
    g_restored = true;
  }
  QueryPerformanceCounter(&ended);
  g_counts.ms_last = Milliseconds(began, ended);
  if (g_counts.ms_last > g_counts.ms_worst) g_counts.ms_worst = g_counts.ms_last;
}
void Tick() {
  std::unique_lock<std::mutex> lock(g_mutex, std::try_to_lock);
  if (!lock.owns_lock()) {
    g_busy.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (g_mode != Mode::Showing && g_mode != Mode::Restoring) return;
  try {
    Work();
  } catch (const std::bad_alloc&) {
    Fail("no memory for a tick's work");
  }
}

// What the manager's end-of-tick slot leads to while the player is installed.
int64_t EndOfTick(int64_t manager, int64_t view, int64_t a3, int64_t a4) {
  vtable_probe::Inside inside;
  if ((view & 0xFF) == 0 && g_active.load(std::memory_order_acquire)) Tick();
  return reinterpret_cast<TickFn>(kEndOfTick)(manager, view, a3, a4);
}

// What the transform stream's setter leads to while the player is installed: the game's own writers,
// on their threads. A write of an object the take is showing carries the take's transform instead of
// the game's, so the two do not take turns. Everything else passes as it came. No lock: the track
// does not change while installed, and the rest is read whole.
int64_t OnSet(int64_t main, int64_t value, int64_t data, int64_t a4) {
  vtable_probe::Inside inside;
  if (data && g_swapping.load(std::memory_order_acquire)) {
    const uint32_t handle = static_cast<uint32_t>(value) - 2;
    const int32_t tick = g_shown_tick.load(std::memory_order_relaxed);
    const int32_t object = handle < kHandles ? g_object_of[handle].load(std::memory_order_relaxed) : -1;
    if (object >= 0 && tick >= 0) {
      uint32_t size = 0;
      const int32_t state_at = g_track.StateAt(static_cast<size_t>(object), static_cast<uint32_t>(tick));
      const uint8_t* payload = state_at >= 0 ? g_track.PayloadOf(state_at, &size) : nullptr;
      float want[kMatrixFloats];
      if (payload && replay_track::TransformOf(payload, size, want)) {
        alignas(16) uint8_t rows[replay_track::kLinearSize];
        std::memcpy(rows, reinterpret_cast<const void*>(data), sizeof(rows));
        replay_track::ToLinear(want, rows);
        g_swapped.fetch_add(1, std::memory_order_relaxed);
        return reinterpret_cast<SetFn>(kSet)(main, value, reinterpret_cast<int64_t>(rows), a4);
      }
    }
  }
  return reinterpret_cast<SetFn>(kSet)(main, value, data, a4);
}
// --- the commands' side -------------------------------------------------------------------------------

struct Loading {
  replay_track::Track track;
  bool still_too = false;
  bool no_memory = false;
};

void BuildFrom(const replay_take::Take& take, void* context) {
  auto* loading = static_cast<Loading*>(context);
  try {
    loading->track.Build(take, replay_track::kTransformStream, loading->still_too);
  } catch (const std::bad_alloc&) {
    loading->no_memory = true;
  }
}

// Under g_control.
bool LoadLocked(bool still_too, std::string* error) {
  if (!g_supported) {
    *error = "the player knows the game's state streams in build 1.0.387.51411 only";
    return false;
  }
  if (g_installed) {
    *error = "a take is being shown: replay stop first";
    return false;
  }
  LARGE_INTEGER began, ended;
  QueryPerformanceCounter(&began);
  Loading loading;
  loading.still_too = still_too;
  if (!replay_tap::WithTake(BuildFrom, &loading, error)) return false;
  if (loading.no_memory) {
    *error = "no memory for the take's track";
    return false;
  }
  QueryPerformanceCounter(&ended);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_track = std::move(loading.track);
  g_rows.assign(g_track.objects(), Row());
  g_head.Reset(g_track.ticks(), g_track.tick_seconds());
  g_loaded = true;
  g_load_ms = Milliseconds(began, ended);
  g_counts = Counts();
  g_restored = true;
  g_failure.clear();
  log::Line("replay player: a track of %zu objects, %zu states, %zu ticks (%.0f ms)", g_track.objects(),
            g_track.states(), g_track.ticks(), g_load_ms);
  return true;
}

// The one stream whose reader is the transforms'.
bool FindStream(std::string* error) {
  uintptr_t found = 0, found_table = 0;
  int count = 0;
  uint64_t node = Word(kStreams);
  for (int walked = 0; node && walked < 1024; ++walked) {
    const uint64_t table = Word(node);
    if (table && Word(table + kReaderSlot * 8) == kTransformReader) {
      found = static_cast<uintptr_t>(node);
      found_table = static_cast<uintptr_t>(table);
      ++count;
    }
    node = Word(node + kStreamNext);
  }
  if (count != 1) {
    *error = "the transform stream was found " + std::to_string(count) + " times among the game's streams";
    return false;
  }
  g_stream = found;
  g_stream_table = found_table;
  return true;
}

// Shows the loaded take: the end-of-tick call passes through the player. Under g_control.
bool Install(std::string* error) {
  if (g_installed) return true;
  if (replay_census::On()) {
    *error = "the census is on the transform stream's calls: replay census off first";
    return false;
  }
  if (scene_take::On()) {
    *error = "a take of the scene or the vehicles' pins are on the transform stream's calls: scene end, scene stop or vehicle pin off first";
    return false;
  }
  if (!g_loaded && !LoadLocked(false, error)) return false;
  const uint64_t holder = Word(kReplay);
  if (!holder || !Word(holder)) {
    *error = "the game's recorder is not running: it is switched on before the game starts (replay_gate.py watch)";
    return false;
  }
  if (vtable_probe::TableOf(kManager) != kManagerTable || Word(kManagerTable + kEndOfTickSlot * 8) != kEndOfTick) {
    *error = "the state stream manager is not what it is expected to be";
    return false;
  }
  if (!FindStream(error)) return false;
  const uintptr_t main = g_stream - kMainBefore;
  if (vtable_probe::TableOf(main) != kMainTable || Word(kMainTable + kSetSlot * 8) != kSet) {
    *error = "the transform stream's setter is not where it is expected";
    return false;
  }
  if (!g_object_of) {
    g_object_of = new (std::nothrow) std::atomic<int32_t>[kHandles];
    if (!g_object_of) {
      *error = "no memory for the player's table of handles";
      return false;
    }
  }
  for (uint32_t i = 0; i < kHandles; ++i) g_object_of[i].store(-1, std::memory_order_relaxed);
  g_shown_tick.store(-1, std::memory_order_relaxed);
  g_swapped.store(0, std::memory_order_relaxed);
  g_own_probe = false;
  g_own_main_probe = false;
  std::string ignored;
  if (!vtable_probe::Has(kManager)) {
    uint32_t watched = 0;
    if (!vtable_probe::Add(kManager, 0, error, &watched)) return false;
    g_own_probe = true;
  }
  if (!vtable_probe::Has(main)) {
    uint32_t watched = 0;
    if (!vtable_probe::Add(main, 0, error, &watched)) {
      if (g_own_probe) vtable_probe::Remove(kManager, &ignored);
      return false;
    }
    g_own_main_probe = true;
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (Row& row : g_rows) row = Row();
    g_counts = Counts();
    g_busy.store(0);
    g_failure.clear();
    g_restored = true;
    g_clock_runs = false;
    g_mode = Mode::Showing;
    Publish();
  }
  g_active.store(true, std::memory_order_release);
  bool tick_in = vtable_probe::Redirect(kManager, kEndOfTickSlot, reinterpret_cast<uintptr_t>(&EndOfTick), error);
  bool set_in = tick_in && vtable_probe::Redirect(main, kSetSlot, reinterpret_cast<uintptr_t>(&OnSet), error);
  if (!tick_in || !set_in) {
    g_active.store(false, std::memory_order_release);
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_mode = Mode::Off;
      Publish();
    }
    if (tick_in) vtable_probe::Restore(kManager, kEndOfTickSlot, &ignored);
    if (g_own_main_probe) vtable_probe::Remove(main, &ignored);
    if (g_own_probe) vtable_probe::Remove(kManager, &ignored);
    return false;
  }
  g_installed = true;
  log::Line("replay player: showing a take (%zu objects, %zu ticks); the end of tick and the transform setter pass through",
            g_rows.size(), g_track.ticks());
  return true;
}

}  // namespace

void Init(bool supported_build) { g_supported = supported_build; }

bool TransformCalls(uintptr_t* main, uintptr_t* table, std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (!g_supported) {
    *error = "the transform stream is the supported build's";
    return false;
  }
  if (g_installed) {
    *error = "the player is showing a take through the transform stream's setter: replay stop first";
    return false;
  }
  if (vtable_probe::TableOf(kManager) != kManagerTable) {
    *error = "the state stream manager is not what it is expected to be";
    return false;
  }
  if (!FindStream(error)) return false;
  const uintptr_t found = g_stream - kMainBefore;
  if (vtable_probe::TableOf(found) != kMainTable) {
    *error = "the transform stream's own calls are not where they are expected";
    return false;
  }
  *main = found;
  *table = kMainTable;
  return true;
}

bool Load(bool still_too, std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  return LoadLocked(still_too, error);
}

bool Play(double rate, std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (!Install(error)) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_mode == Mode::Failed) {
    *error = "the player stopped working (" + g_failure + "): replay stop, then start again";
    return false;
  }
  // From an end, playing starts over from the other one.
  if (rate >= 0 && g_head.at_end()) g_head.Seek(0);
  if (rate < 0 && g_head.at() <= 0) g_head.Seek(static_cast<double>(g_track.ticks()));
  g_head.Play(rate);
  return true;
}

bool Pause(std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (!Install(error)) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  g_head.Pause();
  return true;
}

bool Seek(double tick, std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (!Install(error)) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  g_head.Seek(tick);
  return true;
}

void SetDry(bool dry) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_dry = dry;
  Publish();
}

void SetSwap(bool on) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_swap = on;
  Publish();
}

bool Stop(std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (!g_installed) return true;
  bool wait = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_head.Pause();
    if (g_mode == Mode::Showing && g_counts.touched > 0) {
      g_mode = Mode::Restoring;
      g_restored = false;
      wait = true;
    } else if (g_mode == Mode::Showing) {
      g_mode = Mode::Off;
    }
    Publish();   // the game's own writes are its own again from here
  }
  // The world goes back in the game's own ticks: wait for them.
  for (int waited = 0; wait && waited < 300; ++waited) {
    Sleep(10);
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_mode != Mode::Restoring) wait = false;
  }
  g_active.store(false, std::memory_order_release);
  std::string ignored;
  const bool back = vtable_probe::Restore(kManager, kEndOfTickSlot, &ignored);
  if (back && g_own_probe) vtable_probe::Remove(kManager, &ignored);
  g_own_probe = false;
  const uintptr_t main = g_stream - kMainBefore;
  const bool set_back = vtable_probe::Restore(main, kSetSlot, &ignored);
  if (set_back && g_own_main_probe) vtable_probe::Remove(main, &ignored);
  g_own_main_probe = false;
  g_installed = false;
  bool restored = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    restored = g_mode == Mode::Off;
    g_restored = restored;
    if (g_mode != Mode::Failed) g_mode = Mode::Off;
    Publish();
  }
  log::Line("replay player: stopped; the world %s", restored ? "has its own transforms back" : "was NOT put back");
  if (!restored) {
    *error = "the take is no longer shown, but the objects it moved were not put back (the game's ticks did not "
             "come by, or the player had stopped working)";
    return false;
  }
  return true;
}

bool Unload(std::string* error) {
  std::lock_guard<std::mutex> control(g_control);
  if (g_installed) {
    *error = "a take is being shown: replay stop first";
    return false;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  g_track.Clear();
  g_rows.clear();
  g_rows.shrink_to_fit();
  g_head.Reset(0, 0);
  g_loaded = false;
  return true;
}

State Get() {
  State state;
  state.supported = g_supported;
  {
    std::lock_guard<std::mutex> control(g_control);
    state.installed = g_installed;
  }
  state.busy = g_busy.load(std::memory_order_relaxed);
  std::lock_guard<std::mutex> lock(g_mutex);
  state.loaded = g_loaded;
  state.playing = g_head.playing();
  state.dry = g_dry;
  state.at_end = g_loaded && g_head.at_end();
  state.failed = g_mode == Mode::Failed;
  state.failure = g_failure;
  state.restored = g_restored;
  state.objects = g_track.objects();
  state.states = g_track.states();
  state.ticks = g_track.ticks();
  state.bytes = g_track.bytes();
  state.tick_seconds = g_track.tick_seconds();
  state.load_ms = g_load_ms;
  state.playhead = g_head.at();
  state.rate = g_head.rate();
  state.game_ticks = g_counts.game_ticks;
  state.no_frame = g_counts.no_frame;
  state.swap = g_swap;
  state.set = g_counts.set;
  state.swapped = g_swapped.load(std::memory_order_relaxed);
  state.touched = g_counts.touched;
  state.wanted = g_counts.wanted;
  state.not_there = g_counts.not_there;
  state.other = g_counts.other;
  state.gone = g_counts.gone;
  state.game_wrote = g_counts.game_wrote;
  state.differ = g_counts.differ;
  state.last_set = g_counts.last_set;
  state.waiting = g_counts.waiting;
  state.frame_version = g_counts.frame_version;
  state.ms_last = g_counts.ms_last;
  state.ms_worst = g_counts.ms_worst;
  return state;
}

void Shutdown() {
  std::string ignored;
  Stop(&ignored);
}

}  // namespace bf6d::replay_player
