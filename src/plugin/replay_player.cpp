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
#include "plugin/replay_tap.h"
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
constexpr size_t kReaderSlot = 15;                       // a stream's Deserialize
constexpr uintptr_t kTransformReader = 0x145100C40;
// The recorder.
constexpr size_t kCreatedMap = 1408;                     // replay id -> handle + 2
constexpr size_t kCompartmentMap = 1416;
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
constexpr size_t kParentAt = 4;                          // in a payload: the parent's replay id

constexpr size_t kMostSays = 4096;                       // handed over in one tick; the rest wait a tick
constexpr int32_t kNothing = -2;                         // an object that was given no state yet
constexpr int32_t kItsOwn = -3;                          // given back what it had before

using TickFn = int64_t (*)(int64_t, int64_t, int64_t, int64_t);
using ReaderFn = uint64_t (*)(uint64_t, uint64_t, uint64_t, uint64_t);

enum class Mode { Off, Showing, Restoring, Failed };

struct Row {
  int32_t given = kNothing;
  uint32_t handle = 0;
  bool known = false;      // the handle was found and checked
  bool saved = false;      // `own` holds what it had before the player touched it
  float own[kMatrixFloats] = {};
};

struct Counts {
  uint64_t game_ticks = 0, no_frame = 0, fed = 0, feeds = 0, odd_returns = 0, written = 0;
  uint32_t touched = 0;
  uint32_t wanted = 0, not_there = 0, other = 0, gone = 0, orphans = 0, game_wrote = 0;
  uint32_t last_fed = 0, last_written = 0, waiting = 0, resting = 0, frame_version = 0;
  double ms_last = 0, ms_worst = 0;
};

bool g_supported = false;
std::mutex g_control;                 // the commands, one at a time
std::mutex g_mutex;                   // everything below; a tick only tries it
bool g_installed = false;             // under g_control
bool g_own_probe = false;
std::atomic<bool> g_active{false};    // the redirected call looks at the player at all
std::atomic<uint64_t> g_busy{0};
replay_track::Track g_track;
bool g_loaded = false;
double g_load_ms = 0;
std::vector<Row> g_rows;
replay_track::Playhead g_head;
Mode g_mode = Mode::Off;
bool g_dry = false;
bool g_in_place = false;              // a state the game wrote in the tick takes the take's transform where it lies
bool g_reader = false;                // objects at rest are handed to the game's reader (never one the game writes)
bool g_restored = true;
std::string g_failure;
Counts g_counts;
uintptr_t g_stream = 0;
uintptr_t g_stream_table = 0;
LARGE_INTEGER g_last_tick{};
bool g_clock_runs = false;
// A tick's work, kept between ticks so that no tick allocates once they have grown.
std::vector<replay_track::Say> g_says;
std::vector<uint32_t> g_said;         // the objects of g_says
std::vector<uint8_t> g_scratch;       // payloads made up for the stop
std::vector<uint8_t> g_feed;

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

// The twelve floats of a transform into a state's four rows; the gaps keep what they held.
bool WriteRows(uint64_t state, const float in[kMatrixFloats]) {
  __try {
    for (size_t row = 0; row < 4; ++row) {
      std::memcpy(reinterpret_cast<void*>(state + row * 16), in + row * 3, 3 * sizeof(float));
    }
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

bool CallReader(uintptr_t reader, uint64_t stream, uint64_t context, uint64_t* result) {
  __try {
    *result = reinterpret_cast<ReaderFn>(reader)(stream, context, 0, 0);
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
  uint64_t compartment_map = 0;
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
  game->compartment_map = Word(recorder + kCompartmentMap);
  const uint64_t body = game->id_map ? Word(game->id_map + kMapBody) : 0;
  if (!body || !game->compartment_map) {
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

// The object's state in the live view, now. False when it is not in the game any more.
bool Find(const Game& game, uint64_t id, Row* row, uint64_t* state) {
  if (row->known && !IsRecordOf(row->handle, id)) row->known = false;
  if (!row->known) {
    uint64_t value = 0;
    if (!Lookup(game, id, &value)) return false;
    const uint32_t low = static_cast<uint32_t>(value);
    if (low < 2 || low - 2 >= kPages * kPageStates || !IsRecordOf(low - 2, id)) return false;
    row->handle = low - 2;
    row->known = true;
  }
  const uint64_t page = Word(game.slot + 8 * uint64_t{row->handle / kPageStates});
  if (!page) return false;
  *state = Word(page + 8 * uint64_t{row->handle % kPageStates});
  return *state != 0;
}

void Fail(const char* problem) {
  g_mode = Mode::Failed;
  g_failure = problem;
  g_head.Pause();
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

  uint32_t wanted = 0, not_there = 0, other = 0, gone = 0, orphans = 0, game_wrote = 0, written = 0, waiting = 0;
  uint32_t resting = 0;
  g_says.clear();
  g_said.clear();
  size_t scratch_used = 0;
  if (restoring && g_scratch.size() < g_rows.size() * kRecordSize) {
    // Room for every payload made up below: the says point into it, so it must not move.
    try {
      g_scratch.resize(g_rows.size() * kRecordSize);
    } catch (const std::bad_alloc&) {
      Fail("no memory to put the world back");
      return;
    }
  }

  for (size_t i = 0; i < g_rows.size(); ++i) {
    Row& row = g_rows[i];
    int32_t want = kItsOwn;
    const uint8_t* payload = nullptr;
    uint32_t size = 0;
    bool plain = true;
    if (restoring) {
      if (!row.saved || row.given == kItsOwn) continue;
      // What it was last given, with the transform it had before in it.
      const uint8_t* last = g_track.PayloadOf(row.given, &size);
      if (!last || size > kRecordSize || !replay_track::Plain(last, size)) continue;
      uint8_t* made = g_scratch.data() + scratch_used;
      std::memcpy(made, last, size);
      replay_track::PutTransform(made, size, row.own);
      payload = made;
    } else {
      want = g_track.StateAt(i, tick);
      if (want < 0) {
        ++not_there;
        continue;
      }
      payload = g_track.PayloadOf(want, &size);
      plain = replay_track::Plain(payload, size);
    }
    const uint64_t id = g_track.id(i);
    uint64_t state = 0;
    uint32_t from = 0;
    if (!Find(game, id, &row, &state) || !Half(state + kStateFrom, &from)) {
      ++gone;
      continue;
    }
    // Written in this tick (by the game, or by a second end-of-tick call after ours)?
    const bool fresh = from == game.version;
    if (fresh) ++game_wrote;
    if (!plain) {
      ++other;   // a state of a kind that is not played
      continue;
    }
    ++wanted;

    if (fresh) {
      // The reader must not be handed it again. Its fresh state can take the transform where it lies.
      if (restoring) {
        row.given = kItsOwn;   // the game's own state stands
        continue;
      }
      if (dry || !g_in_place) continue;
      float matrix[kMatrixFloats];
      if (replay_track::TransformOf(payload, size, matrix) && WriteRows(state, matrix)) {
        ++written;
        row.given = want;
      }
      continue;
    }

    if (row.given == want) continue;

    // Due: the take wants another state for it than the one it has, and the game did not write it
    // in this tick, so there is no fresh state to take it. Only the game's reader could make one,
    // and an object the game ever writes itself must never go through the reader (it wrote the
    // object again a tick later, and died). So this happens only when the reader was asked for.
    if (!g_reader && !restoring) {
      ++resting;
      continue;
    }
    if (g_says.size() >= kMostSays) {
      ++waiting;
      continue;
    }
    uint64_t parent = 0, parent_value = 0;
    std::memcpy(&parent, payload + kParentAt, sizeof(parent));
    if (parent && !Lookup(game, parent, &parent_value)) {
      ++orphans;
      continue;
    }
    if (dry) {
      g_said.push_back(static_cast<uint32_t>(i));   // counted, not handed over
      row.given = want;
      continue;
    }
    if (!row.saved) {
      uint8_t linear[replay_track::kLinearSize];
      if (!ReadGuarded(state, linear, sizeof(linear))) {
        ++gone;
        continue;
      }
      replay_track::FromLinear(linear, row.own);
      row.saved = true;
      ++g_counts.touched;
    }
    if (restoring) scratch_used += kRecordSize;
    replay_track::Say say;
    say.id = id;
    say.payload = payload;
    say.size = size;
    g_says.push_back(say);
    g_said.push_back(static_cast<uint32_t>(i));
    row.given = want;
  }

  uint32_t fed = dry ? static_cast<uint32_t>(g_said.size()) : 0;
  if (!g_says.empty()) {
    replay_track::FeedMaps maps;
    maps.compartment_map = game.compartment_map;
    maps.id_map = game.id_map;
    maps.any_stream = g_stream;
    maps.view = 0;
    g_feed.resize(replay_track::FeedSize(g_says.data(), g_says.size()));
    const uint64_t address = reinterpret_cast<uint64_t>(g_feed.data());
    const uint64_t end = replay_track::BuildFeed(g_says.data(), g_says.size(), maps, address, g_feed.data());
    uint64_t result = 0;
    if (!CallReader(kTransformReader, g_stream, address, &result)) {
      Fail("the game's reader faulted on what it was handed");
      return;
    }
    ++g_counts.feeds;
    if (result != end) ++g_counts.odd_returns;
    fed = static_cast<uint32_t>(g_says.size());
    g_counts.fed += fed;
  }
  g_counts.written += written;
  g_counts.wanted = wanted;
  g_counts.not_there = not_there;
  g_counts.other = other;
  g_counts.gone = gone;
  g_counts.orphans = orphans;
  g_counts.game_wrote = game_wrote;
  g_counts.last_fed = fed;
  g_counts.last_written = written;
  g_counts.waiting = waiting;
  g_counts.resting = resting;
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
  g_own_probe = false;
  if (!vtable_probe::Has(kManager)) {
    uint32_t watched = 0;
    if (!vtable_probe::Add(kManager, 0, error, &watched)) return false;
    g_own_probe = true;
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
  }
  g_active.store(true, std::memory_order_release);
  if (!vtable_probe::Redirect(kManager, kEndOfTickSlot, reinterpret_cast<uintptr_t>(&EndOfTick), error)) {
    g_active.store(false, std::memory_order_release);
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_mode = Mode::Off;
    }
    std::string ignored;
    if (g_own_probe) vtable_probe::Remove(kManager, &ignored);
    return false;
  }
  g_installed = true;
  log::Line("replay player: showing a take (%zu objects, %zu ticks); the manager's end of tick passes through",
            g_rows.size(), g_track.ticks());
  return true;
}

}  // namespace

void Init(bool supported_build) { g_supported = supported_build; }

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
  if (g_dry == dry) return;
  g_dry = dry;
  // What a dry look counted as given was never given.
  for (Row& row : g_rows) {
    if (!row.saved) row.given = kNothing;
  }
}

void SetInPlace(bool on) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_in_place = on;
}

void SetReader(bool on) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_reader = on;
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
  g_installed = false;
  bool restored = false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    restored = g_mode == Mode::Off;
    g_restored = restored;
    if (g_mode != Mode::Failed) g_mode = Mode::Off;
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
  state.fed = g_counts.fed;
  state.feeds = g_counts.feeds;
  state.odd_returns = g_counts.odd_returns;
  state.written = g_counts.written;
  state.in_place = g_in_place;
  state.reader = g_reader;
  state.touched = g_counts.touched;
  state.wanted = g_counts.wanted;
  state.not_there = g_counts.not_there;
  state.other = g_counts.other;
  state.gone = g_counts.gone;
  state.orphans = g_counts.orphans;
  state.game_wrote = g_counts.game_wrote;
  state.last_fed = g_counts.last_fed;
  state.last_written = g_counts.last_written;
  state.waiting = g_counts.waiting;
  state.resting = g_counts.resting;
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
