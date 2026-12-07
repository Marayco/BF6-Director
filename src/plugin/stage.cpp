#include "plugin/stage.h"

#include <windows.h>
#include <xmmintrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include "core/cast.h"
#include "plugin/actors.h"
#include "plugin/log.h"
#include "plugin/scratch_memory.h"
#include "plugin/seek.h"
#include "plugin/vtable_probe.h"
#include "plugin/world_time.h"
#include "xhook/core/memory.hpp"

namespace bf6d::stage {
namespace {

// Tables and functions of campaign build 1.0.387.51411 (no ASLR: static addresses hold).
constexpr uintptr_t kServerAiSoldier = 0x148643910;    // ServerSPAICharacterEntity
constexpr uintptr_t kServerSoldier = 0x1489A7080;      // ServerSoldierEntity (the person's own)
constexpr uintptr_t kPlayMmEntity = 0x1488B2298;       // PlayMotionMachineExternalStateEntity
constexpr uintptr_t kBrain = 0x148648008;              // the AI brain component
constexpr uintptr_t kServerMmComponent = 0x1488B3218;  // ServerMotionMachineComponent
constexpr uintptr_t kMmPlayer = 0x1488B3AC0;           // its player (the mailbox)
constexpr uintptr_t kClipPlayer = 0x1488B9EE0;         // a state's part that plays one clip
constexpr uintptr_t kTeleport = 0x14502C0D0;           // server soldier slot 128
constexpr uintptr_t kMmBody = 0x1488B3528;             // the motion machine's body, server soldier [+0x208]
constexpr uintptr_t kPlay = 0x143CCBB30;               // player slot 7
constexpr uintptr_t kAbortLayer = 0x143CCBD40;         // player slot 11: (player, layer)
constexpr uintptr_t kKit = 0x148674808;                // the kit an AI spawner's data gives its soldier
constexpr uintptr_t kBrainOnEvent = 0x1437AA230;       // brain slot 5
constexpr uintptr_t kEntityEvent = 0x148588E40;
constexpr uint32_t kPause = 0x0DD8DDF7;
constexpr uint32_t kUnpause = 0xCE2E462C;
constexpr uintptr_t kCharacterSpawner = 0x148643230;   // ServerSPAICharacterSpawnEntity
constexpr uintptr_t kAiSpawner = 0x14862CCA8;          // ServerDiceAISpawnerEntity
constexpr uintptr_t kAiSpawnerOnEvent = 0x141423760;   // its slot 5
constexpr uint32_t kSpawn = 0x0DC320DE;
constexpr uintptr_t kAiManager = 0x14A02BF08;          // [it]: AI players at +0x10/+0x18

constexpr uint32_t kBrainUpdateSlot = 39;   // 30 a second, on the server's AI thread
constexpr uint32_t kCallTimeoutMs = 3000;
constexpr uintptr_t kOwnerOffset = 0x17B0;  // brain and MM component +0x18 = soldier + this
constexpr uintptr_t kPlayerFromComponent = 0x6230;
constexpr float kPairDistance = 0.5f;
constexpr int kTurnAttempts = 8;

std::atomic<bool> g_supported{false};
std::mutex g_mutex;
std::vector<uintptr_t> g_soldiers;   // server soldiers of the last scan
// Client soldier -> his server soldier, once paired by position. Kept while the scan still finds
// him, so that a soldier whose two halves drift apart (a warp) is still found.
std::map<uintptr_t, uintptr_t> g_pairs;
std::vector<Cue> g_cues;
Status g_status;
std::thread g_worker;
std::atomic<bool> g_stop{false};
// The soldiers the stage made itself (Spawn), under g_mutex.
std::vector<Made> g_made;
uintptr_t g_spawner = 0;   // the character spawner the last one came from
// Client soldiers playing a cue the director gave them (Play): until Stop for a cue that loops,
// and for as long as the cue is for one that plays once, counted in the world's own time.
struct Act {
  bool loops = true;
  double left = 0;   // seconds of the world's time
  std::chrono::steady_clock::time_point counted{};
};
std::map<uintptr_t, Act> g_performing;

template <typename T>
bool Read(uintptr_t address, T* out) {
  return address > 0x10000 && xhook::memory::ReadValue(address, out);
}

uintptr_t Word(uintptr_t address) {
  uintptr_t value = 0;
  return Read(address, &value) ? value : 0;
}

bool IsServerSoldier(uintptr_t object) {
  const uintptr_t table = vtable_probe::TableOf(object);
  return table == kServerAiSoldier || table == kServerSoldier;
}

bool ServerPosition(uintptr_t soldier, float out[3]) {
  return xhook::memory::ReadSafe(soldier + 0x240, out, sizeof(float) * 3) && std::isfinite(out[0]);
}

// The first component of `soldier` whose own table is `table` and that names him as its owner.
uintptr_t ComponentOf(uintptr_t soldier, uintptr_t table) {
  const uintptr_t list = Word(soldier + 0x68);
  uint8_t count = 0;
  if (!list || !Read(list + 8, &count)) return 0;
  for (uint8_t i = 0; i < count; ++i) {
    const uintptr_t component = Word(list + 0x10 + i * 0x20u + 0x10);
    if (!component || vtable_probe::TableOf(component) != table) continue;
    if (Word(component + 0x18) == soldier + kOwnerOffset) return component;
  }
  return 0;
}

std::string AsciiAt(uintptr_t address, size_t most) {
  std::string text;
  for (size_t i = 0; i < most; ++i) {
    char c = 0;
    if (!Read(address + i, &c) || c == 0) break;
    if (c < 32 || c > 126) return {};
    text.push_back(c);
  }
  return text;
}

// How long a state plays and whether it starts over: its clip player's length in 60ths of a
// second (+0x70) and its loop flag (+0x78). Read live 2026-12-07 on the Prologue's 26 cues: the
// length was the clip's frames at 60 a second every time (an explosion flinch 90 to 109, the
// squad's kneel 190, the vignettes 1380 to 1980), the flag 1 on the idles and vignettes only.
void StateLength(uintptr_t state, float* seconds, bool* loops) {
  *seconds = 0;
  *loops = true;   // not known: taken to play until it is stopped
  const uintptr_t parts = Word(state + 0x80);
  uint32_t count = 0;
  if (!parts || !Read(parts - 4, &count)) return;
  for (uint32_t i = 0; i < std::min<uint32_t>(count, 8); ++i) {
    const uintptr_t part = Word(parts + i * 8u);
    int32_t sixtieths = 0;
    uint8_t loop = 0;
    if (!part || vtable_probe::TableOf(part) != kClipPlayer) continue;
    if (!Read(part + 0x70, &sixtieths) || !Read(part + 0x78, &loop) || sixtieths <= 0 || sixtieths > 60 * 600) return;
    *seconds = static_cast<float>(sixtieths) / 60.0f;
    *loops = loop != 0;
    return;
  }
}

// The state's name: its first part's sequence name (+0x20), else the first named part.
std::string StateName(uintptr_t state) {
  const uintptr_t parts = Word(state + 0x80);
  uint32_t count = 0;
  if (!parts || !Read(parts - 4, &count)) return {};
  for (uint32_t i = 0; i < std::min<uint32_t>(count, 8); ++i) {
    const uintptr_t part = Word(parts + i * 8u);
    const uintptr_t name = part ? Word(part + 0x20) : 0;
    std::string text = name ? AsciiAt(name, 160) : std::string();
    if (!text.empty()) return text;
  }
  return {};
}

void Scan() {
  const auto started = std::chrono::steady_clock::now();
  std::string error;
  const std::vector<std::string> values = {"0x148643910", "0x1489A7080", "0x1488B2298"};
  if (!seek::Start(values, &error)) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_status.scanning = false;
    g_status.error = "the scan could not start: " + error;
    return;
  }
  for (;;) {
    if (g_stop) {
      seek::Shutdown();
      return;
    }
    const seek::Status s = seek::Get();
    if (!s.scanning) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
  std::vector<uintptr_t> soldiers;
  std::vector<Cue> cues;
  size_t warping = 0;
  for (size_t v = 0; v < values.size(); ++v) {
    std::vector<uintptr_t> hits;
    size_t total = 0;
    if (!seek::Hits(values[v], seek::kMaxHits, &hits, &total)) continue;
    for (uintptr_t hit : hits) {
      if (v < 2) {
        if (IsServerSoldier(hit)) soldiers.push_back(hit);
        continue;
      }
      if (Word(hit) != kPlayMmEntity) continue;
      const uintptr_t data = Word(hit + 0x38);
      const uintptr_t state = data ? Word(data + 0xA8) : 0;
      if (!state || !Word(state + 0x78)) continue;
      if (std::any_of(cues.begin(), cues.end(), [&](const Cue& c) { return c.state == state; })) continue;
      Cue cue;
      cue.state = state;
      cue.params = data + 0x20;
      cue.name = StateName(state);
      if (cue.name.empty()) continue;
      StateLength(state, &cue.seconds, &cue.loops);
      if (!CueStaysInPlace(cue.name)) {
        ++warping;
        continue;
      }
      cues.push_back(cue);
    }
  }
  std::sort(cues.begin(), cues.end(), [](const Cue& a, const Cue& b) { return a.name < b.name; });
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  std::lock_guard<std::mutex> lock(g_mutex);
  // A soldier made while the scan ran may have been missed by it: he is known all the same.
  for (const Made& made : g_made) {
    if (IsServerSoldier(made.server_soldier) &&
        std::find(soldiers.begin(), soldiers.end(), made.server_soldier) == soldiers.end()) {
      soldiers.push_back(made.server_soldier);
    }
  }
  g_soldiers = std::move(soldiers);
  for (auto it = g_pairs.begin(); it != g_pairs.end();) {
    const bool found = std::find(g_soldiers.begin(), g_soldiers.end(), it->second) != g_soldiers.end();
    it = found ? std::next(it) : g_pairs.erase(it);
  }
  g_cues = std::move(cues);
  g_status.scanning = false;
  g_status.ready = true;
  g_status.soldiers = g_soldiers.size();
  g_status.cues = g_cues.size();
  g_status.warping = warping;
  g_status.seconds = seconds;
  g_status.error.clear();
  log::Line("stage: %zu server soldiers, %zu cues in %.1f s", g_status.soldiers, g_status.cues, seconds);
}

// Runs function(args) on the brain's own update. The brain gets a table probe the first time.
// One call at a time: the editor's requests and the keeper of the marks share the game's AI thread.
std::mutex g_call_mutex;
bool OnBrain(uintptr_t brain, uintptr_t function, const uint64_t args[4], std::string* error) {
  std::lock_guard<std::mutex> lock(g_call_mutex);
  // A frozen world's AI does not run: it takes a breath for the call (world_time.h).
  world_time::Breathe(static_cast<int>(kCallTimeoutMs) + 200);
  struct Settled {
    ~Settled() { world_time::Settle(250); }
  } settled;
  if (!vtable_probe::Has(brain)) {
    uint32_t watched = 0;
    if (!vtable_probe::Add(brain, 0, error, &watched)) return false;
  }
  uint64_t value = 0;
  uint32_t fault = 0;
  uint32_t thread = 0;
  switch (vtable_probe::Call(brain, kBrainUpdateSlot, function, args, kCallTimeoutMs, &value, &fault, &thread)) {
    case safe_point::CallStatus::Done:
      return true;
    case safe_point::CallStatus::TimedOut:
      *error = "his brain did not run within 3 s (the world may be frozen): nothing was done";
      return false;
    case safe_point::CallStatus::Faulted: {
      char text[96];
      std::snprintf(text, sizeof(text), "the game's code faulted (0x%08X) and was stopped", fault);
      *error = text;
      return false;
    }
    default:
      *error = "no call point";
      return false;
  }
}

struct Cast {
  uintptr_t soldier = 0;
  uintptr_t brain = 0;
};

bool Resolve(uintptr_t client_soldier, Cast* cast, std::string* error) {
  if (!g_supported) {
    *error = "not the supported build";
    return false;
  }
  cast->soldier = ServerOf(client_soldier);
  if (!cast->soldier) {
    *error = "no server soldier stands where he does (stage refresh first, or he is not an AI soldier)";
    return false;
  }
  cast->brain = ComponentOf(cast->soldier, kBrain);
  if (!cast->brain) {
    *error = "he has no AI brain (the person's own soldier has none)";
    return false;
  }
  return true;
}

}  // namespace

void Init(bool supported_build) { g_supported = supported_build; }

bool Refresh(std::string* error) {
  if (!g_supported) {
    *error = "not the supported build";
    return false;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_status.scanning) {
    *error = "a scan is running";
    return false;
  }
  if (seek::Get().scanning) {
    *error = "another scan (seek) is running";
    return false;
  }
  if (g_worker.joinable()) g_worker.join();
  g_status.scanning = true;
  g_stop = false;
  g_worker = std::thread(Scan);
  return true;
}

Status Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_status;
}

std::vector<Cue> Cues() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_cues;
}

uintptr_t ServerOf(uintptr_t client_soldier) {
  actors::Actor actor;
  if (!actors::Find(client_soldier, &actor)) return 0;
  std::vector<uintptr_t> soldiers;
  std::map<uintptr_t, uintptr_t> pairs;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    soldiers = g_soldiers;
    pairs = g_pairs;
  }
  const auto paired = pairs.find(client_soldier);
  if (paired != pairs.end() && IsServerSoldier(paired->second)) return paired->second;
  uintptr_t best = 0;
  float best_distance = kPairDistance;
  for (uintptr_t soldier : soldiers) {
    float p[3];
    if (!IsServerSoldier(soldier) || !ServerPosition(soldier, p)) continue;
    const bool taken = std::any_of(pairs.begin(), pairs.end(), [&](const auto& pair) {
      return pair.second == soldier && pair.first != client_soldier;
    });
    if (taken) continue;
    const float dx = p[0] - actor.position[0], dy = p[1] - actor.position[1], dz = p[2] - actor.position[2];
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (distance < best_distance) {
      best_distance = distance;
      best = soldier;
    }
  }
  if (best) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pairs[client_soldier] = best;
  }
  return best;
}

namespace {

// Moves a server soldier to `position` on his brain's update (his slot 128, the teleport).
bool MoveServer(uintptr_t soldier, uintptr_t brain, const float position[3], float h, std::string* error) {
  if (Word(vtable_probe::TableOf(soldier) + 128 * 8) != kTeleport) {
    *error = "his slot 128 is not the teleport";
    return false;
  }
  for (int i = 0; i < 3; ++i) {
    if (!std::isfinite(position[i])) {
      *error = "not a place";
      return false;
    }
  }
  size_t granted = 0;
  const uintptr_t block = scratch_memory::Alloc(64, &granted);
  if (!block) {
    *error = "no memory";
    return false;
  }
  if (!std::isfinite(h)) h = 0;
  // A LinearTransform: right, up, forward, position, each 16 bytes. Forward is the third row,
  // (-sin h, 0, -cos h) for heading h (actors.cpp reads it back that way).
  const float s = std::sin(h), c = std::cos(h);
  const float transform[16] = {-c, 0, s, 0, 0, 1, 0, 0, -s, 0, -c, 0, position[0], position[1], position[2], 1};
  std::memcpy(reinterpret_cast<void*>(block), transform, sizeof(transform));
  const uint64_t args[4] = {soldier, block, 0, 0};
  const bool ok = OnBrain(brain, kTeleport, args, error);
  scratch_memory::Free(block);
  return ok;
}

// Mark, said in the log or not: the keeper of the marks moves a dragged soldier many times a second.
// The move keeps his facing; with a heading he is turned to it as well (Face).
bool MarkAt(uintptr_t client_soldier, const float position[3], std::string* error, bool logged,
            const float* heading = nullptr) {
  Cast cast;
  if (!Resolve(client_soldier, &cast, error)) return false;
  float h = 0;
  actors::Actor actor;
  if (heading) {
    h = *heading;
  } else if (actors::Find(client_soldier, &actor)) {
    h = actor.heading;
  }
  bool ok = MoveServer(cast.soldier, cast.brain, position, h, error);
  // The move keeps his facing whatever the transform says; a heading given is set apart.
  if (ok && heading) ok = Face(client_soldier, h, error);
  if (ok && logged) {
    log::Line("stage: marked %p at %.2f %.2f %.2f", reinterpret_cast<void*>(cast.soldier), position[0], position[1], position[2]);
  }
  return ok;
}

}  // namespace

bool Mark(uintptr_t client_soldier, const float position[3], std::string* error) {
  return MarkAt(client_soldier, position, error, true);
}

bool MarkFacing(uintptr_t client_soldier, const float position[3], float heading, std::string* error) {
  return MarkAt(client_soldier, position, error, true, &heading);
}

namespace {

// Where the game keeps his facing (decompiled 2026-12-07): every tick his motion machine's
// evaluation (0x143C27480) starts from a transform parameter of its own, turns it by the
// animation's root motion and writes it back; the facing the game shows follows it. The parameter:
// the body [soldier+0x208] (table kMmBody), its parameter map [body+0x1E58], the id at map+0x134
// with its flags at +0x136 and bank at +0x137. Its value sits in the motion machine's data, root
// [body+0x17B0], in one of four frame buffers (6192 bytes apart from root+0x6178, which one at
// root+0xAC88; or one fixed one at +0x4890 past it while body+0x13A5 is set): through the parameter
// object [[ctx0 + bank + 0x200] + 8 * id] its bank number (+0x20) and slot (+0x28) in ctx[2 + bank
// number], whose +0x50 holds 32-byte slots (position, then the rotation x y z w) and +0xA0 the bits
// of those that are set. Returns the rotation's address, after checking that the slot holds a turn
// about the vertical axis and stands where he does.
uintptr_t RotationSlot(uintptr_t soldier, std::string* error) {
  const auto refuse = [error](const char* why) {
    *error = std::string("his facing was not found (") + why + ")";
    return uintptr_t{0};
  };
  const uintptr_t body = Word(soldier + 0x208);
  if (!body || vtable_probe::TableOf(body) != kMmBody) return refuse("no motion machine body");
  const uintptr_t map = Word(body + 0x1E58);
  uint16_t id = 0xFFFF, flags = 0;
  if (!map || !Read(map + 0x134, &id) || !Read(map + 0x136, &flags) || id == 0xFFFF) return refuse("no transform");
  if ((flags & 6) == 0) return refuse("a transform of another kind");
  const uintptr_t root = Word(body + 0x17B0);
  uint8_t fixed = 0;
  int32_t frame = 0;
  if (!root || !Read(body + 0x13A5, &fixed) || !Read(root + 0xAC88, &frame)) return refuse("no data");
  if (!fixed && (frame < 0 || frame > 3)) return refuse("no frame");
  const uintptr_t ctx = root + 0x6178 + (fixed ? 0x4890 : 0x1830 * static_cast<uintptr_t>(frame));
  const uint8_t bank = static_cast<uint8_t>(flags >> 8);
  const uintptr_t banks[3] = {0x210, 0x420, 0};   // as the game reads it: 1 -> +0x420, 2 -> +0, else +0x210
  const uintptr_t object = Word(Word(Word(ctx) + banks[bank == 1 ? 1 : bank == 2 ? 2 : 0] + 0x200) + 8 * id);
  int32_t number = -1;
  uint32_t slot_id = 0xFFFF;
  if (!object || !Read(object + 0x20, &number) || !Read(object + 0x28, &slot_id)) return refuse("no parameter");
  if (number < 0 || number > 2 || slot_id >= 0x10000) return refuse("no slot");
  const uintptr_t store = Word(ctx + 0x10 + 8 * static_cast<uintptr_t>(number));
  const uintptr_t slots = Word(store + 0x50), bits = Word(store + 0xA0);
  uint8_t set = 0;
  if (!slots || !bits || !Read(bits + (slot_id >> 3), &set) || !((set >> (slot_id & 7)) & 1)) return refuse("not set");
  float value[8];
  if (!xhook::memory::ReadSafe(slots + 32 * static_cast<uintptr_t>(slot_id), value, sizeof(value))) return refuse("unreadable");
  float at[3];
  if (!ServerPosition(soldier, at)) return refuse("no position");
  const float dx = value[0] - at[0], dy = value[1] - at[1], dz = value[2] - at[2];
  const float length = value[4] * value[4] + value[5] * value[5] + value[6] * value[6] + value[7] * value[7];
  if (dx * dx + dy * dy + dz * dz > 4.0f) return refuse("it stands elsewhere");
  if (std::fabs(length - 1) > 0.01f || std::fabs(value[4]) > 0.05f || std::fabs(value[6]) > 0.05f) {
    return refuse("not a turn about the vertical");
  }
  return slots + 32 * static_cast<uintptr_t>(slot_id) + 16;
}

// The new turn in one aligned 16-byte store, so the game never reads half of it.
bool StoreTurn(uintptr_t rotation, const float q[4]) {
  if (rotation % 16 != 0) return false;
  __try {
    _mm_store_ps(reinterpret_cast<float*>(rotation), _mm_loadu_ps(q));
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

}  // namespace

bool Face(uintptr_t client_soldier, float heading, std::string* error) {
  Cast cast;
  if (!Resolve(client_soldier, &cast, error)) return false;
  if (!std::isfinite(heading)) {
    *error = "not a heading";
    return false;
  }
  float q[4];
  HeadingRotation(heading, q);
  // Each tick the game copies its parameters between banks twice before the evaluation reads
  // them (0x143C8B170), and a turn written before a copy is lost (measured live: written from his
  // brain's update it was lost every time; from another thread it held). So the turn is written
  // from here, read back after a few ticks, and written again until it holds.
  //
  // In a frozen world that is not enough (measured live 2026-12-07): the first turn after the world
  // froze read back as written and never reached the soldier the person sees, three times out of
  // three, while the same turn written once more did within 0.7 s. So there the turn counts only
  // when his client half shows it, and is written again when it does not.
  const bool frozen = world_time::Get().frozen;
  bool held = false;
  for (int attempt = 0; attempt < kTurnAttempts; ++attempt) {
    world_time::Breathe(400);   // a frozen world's motion machines stand still (world_time.h)
    const uintptr_t rotation = RotationSlot(cast.soldier, error);
    if (!rotation) return false;
    if (!StoreTurn(rotation, q)) {
      *error = "his facing could not be written";
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    float now[4];
    held = xhook::memory::ReadSafe(rotation, now, sizeof(now)) && HeadingApart(HeadingOfRotation(now), heading) < 0.03f;
    if (!held) continue;
    if (!frozen) return true;
    for (int look = 0; look < 14; ++look) {   // up to 0.85 s
      world_time::Breathe(400);
      std::this_thread::sleep_for(std::chrono::milliseconds(60));
      actors::Actor seen;
      if (actors::Find(client_soldier, &seen) && HeadingApart(seen.heading, heading) < 0.05f) return true;
      if (g_stop) return true;
    }
    if (attempt >= 2) return true;   // written three times and kept each time: he is left so
  }
  // Written and kept, though he was not seen to turn: nothing more can be done from here.
  if (held) return true;
  *error = "the game turned him back each time";
  return false;
}

Parts PartsOf(uintptr_t client_soldier) {
  Parts parts;
  parts.soldier = ServerOf(client_soldier);
  if (!parts.soldier) return parts;
  parts.brain = ComponentOf(parts.soldier, kBrain);
  const uintptr_t component = ComponentOf(parts.soldier, kServerMmComponent);
  if (component && vtable_probe::TableOf(component + kPlayerFromComponent) == kMmPlayer) {
    parts.player = component + kPlayerFromComponent;
  }
  return parts;
}

namespace {

uintptr_t PlayerOf(uintptr_t server_soldier) {
  const uintptr_t component = ComponentOf(server_soldier, kServerMmComponent);
  const uintptr_t player = component ? component + kPlayerFromComponent : 0;
  return player && vtable_probe::TableOf(player) == kMmPlayer ? player : 0;
}

bool PlayCue(uintptr_t client_soldier, size_t index, std::string* error) {
  Cast cast;
  if (!Resolve(client_soldier, &cast, error)) return false;
  Cue cue;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (index >= g_cues.size()) {
      *error = "no such cue";
      return false;
    }
    cue = g_cues[index];
  }
  const uintptr_t player = PlayerOf(cast.soldier);
  if (!player) {
    *error = "his motion machine was not found";
    return false;
  }
  const uintptr_t machine = Word(player + 0x210);
  if (!machine || Word(cue.state + 0x78) != machine) {
    *error = "that cue belongs to another kind of motion machine, or the level that had it is gone";
    return false;
  }
  const uint64_t args[4] = {player, cue.state, cue.params, 0};
  const bool ok = OnBrain(cast.brain, kPlay, args, error);
  if (ok) log::Line("stage: cue %s on %p", cue.name.c_str(), reinterpret_cast<void*>(cast.soldier));
  return ok;
}

}  // namespace

bool Play(uintptr_t client_soldier, size_t index, std::string* error) {
  if (!PlayCue(client_soldier, index, error)) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  Act act;
  if (index < g_cues.size() && g_cues[index].seconds > 0) {
    act.loops = g_cues[index].loops;
    act.left = g_cues[index].seconds;
  }
  act.counted = std::chrono::steady_clock::now();
  g_performing[client_soldier] = act;
  return true;
}

bool PlayNamed(uintptr_t client_soldier, const std::string& name, std::string* error) {
  std::vector<size_t> named;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (size_t i = 0; i < g_cues.size(); ++i) {
      if (g_cues[i].name == name) named.push_back(i);
    }
  }
  if (named.empty()) {
    *error = "this level has no cue named " + name;
    return false;
  }
  // A cue of one name is there once for each kind of motion machine: his own takes one of them.
  for (size_t index : named) {
    if (Play(client_soldier, index, error)) return true;
  }
  return false;
}

bool Stop(uintptr_t client_soldier, std::string* error) {
  Cast cast;
  if (!Resolve(client_soldier, &cast, error)) return false;
  const uintptr_t player = PlayerOf(cast.soldier);
  uint8_t layer = 0;
  if (!player || !Read(player + 0x3B8, &layer)) {
    *error = "his motion machine was not found";
    return false;
  }
  if (layer >= 12) {
    *error = "his motion machine plays on no layer of its own";
    return false;
  }
  const uint64_t args[4] = {player, layer, 0, 0};
  const bool ok = OnBrain(cast.brain, kAbortLayer, args, error);
  if (ok) {
    log::Line("stage: stopped what %p played on layer %u", reinterpret_cast<void*>(cast.soldier), static_cast<unsigned>(layer));
    std::lock_guard<std::mutex> lock(g_mutex);
    g_performing.erase(client_soldier);
  }
  return ok;
}

bool Performing(uintptr_t client_soldier) {
  const world_time::State time = world_time::Get();
  std::lock_guard<std::mutex> lock(g_mutex);
  const auto found = g_performing.find(client_soldier);
  if (found == g_performing.end()) return false;
  Act& act = found->second;
  if (act.loops) return true;
  // A cue that plays once is over when the world has run for as long as it is.
  const auto now = std::chrono::steady_clock::now();
  const double scale = time.found ? std::max(0.0f, time.value) : 1.0;
  act.left -= std::chrono::duration<double>(now - act.counted).count() * scale;
  act.counted = now;
  if (act.left > 0) return true;
  g_performing.erase(found);
  return false;
}

namespace {

// Plays the first in-place cue his motion machine takes (core/cast ReleaseCues): it replaces a
// state that holds him. `played` is its name.
bool PlayRelease(uintptr_t client_soldier, const std::atomic<bool>& stop, std::string* played, std::string* error) {
  std::vector<std::string> names;
  for (const Cue& cue : Cues()) names.push_back(cue.name);
  *error = "no cue of the level plays on him";
  for (size_t index : ReleaseCues(names)) {
    if (stop) return false;
    if (PlayCue(client_soldier, index, error)) {
      *played = names[index];
      return true;
    }
  }
  return false;
}

}  // namespace

bool Hold(uintptr_t client_soldier, bool hold, std::string* error) {
  Cast cast;
  if (!Resolve(client_soldier, &cast, error)) return false;
  uint8_t enabled = 0;
  if (!Read(cast.brain + 0x80, &enabled) || !enabled) {
    *error = "his brain does not take a pause now";
    return false;
  }
  size_t granted = 0;
  const uintptr_t block = scratch_memory::Alloc(16, &granted);
  if (!block) {
    *error = "no memory";
    return false;
  }
  const uint64_t table = kEntityEvent;
  const uint32_t id = hold ? kPause : kUnpause;
  std::memcpy(reinterpret_cast<void*>(block), &table, 8);
  std::memcpy(reinterpret_cast<void*>(block + 8), &id, 4);
  const uint64_t args[4] = {cast.brain, block, 0, 0};
  const bool ok = OnBrain(cast.brain, kBrainOnEvent, args, error);
  scratch_memory::Free(block);
  return ok;
}

namespace {

std::mutex g_request_mutex;
std::thread g_runner;
Outcome g_outcome;

template <typename Work>
void Later(Work work) {
  std::lock_guard<std::mutex> lock(g_request_mutex);
  if (g_outcome.busy) return;
  if (g_runner.joinable()) g_runner.join();
  g_outcome.busy = true;
  g_runner = std::thread([work]() {
    std::string note;
    const bool ok = work(&note);
    std::lock_guard<std::mutex> inner(g_request_mutex);
    g_outcome.busy = false;
    g_outcome.failed = !ok;
    g_outcome.note = note;
    ++g_outcome.serial;
  });
}

}  // namespace

void MarkLater(uintptr_t client_soldier, const float position[3], const std::string& name) {
  const float p[3] = {position[0], position[1], position[2]};
  Later([client_soldier, p, name](std::string* note) {
    std::string error;
    if (!Mark(client_soldier, p, &error)) {
      *note = name + " could not be moved: " + error + ".";
      return false;
    }
    *note = name + " is where the camera looks.";
    return true;
  });
}

void PlayLater(uintptr_t client_soldier, size_t cue, const std::string& name) {
  Later([client_soldier, cue, name](std::string* note) {
    std::string error;
    if (!Play(client_soldier, cue, &error)) {
      *note = name + " could not play it: " + error + ".";
      return false;
    }
    note->clear();
    return true;
  });
}

void StopLater(uintptr_t client_soldier, const std::string& name) {
  Later([client_soldier, name](std::string* note) {
    std::string error;
    if (!Stop(client_soldier, &error)) {
      *note = name + " could not be stopped: " + error + ".";
      return false;
    }
    note->clear();
    return true;
  });
}

namespace {

// What the film's clips ask for (Perform, EndPerformance), carried out in the order asked.
struct Asked {
  uintptr_t client_soldier = 0;
  std::string cue;   // empty: end what he plays
};
std::mutex g_script_mutex;
std::condition_variable g_script_wake;
std::deque<Asked> g_script;
std::thread g_script_thread;
bool g_script_stop = false;

void ScriptLoop() {
  for (;;) {
    Asked asked;
    {
      std::unique_lock<std::mutex> lock(g_script_mutex);
      g_script_wake.wait(lock, [] { return g_script_stop || !g_script.empty(); });
      if (g_script_stop) return;
      asked = std::move(g_script.front());
      g_script.pop_front();
    }
    std::string error;
    const bool ok = asked.cue.empty() ? (!Performing(asked.client_soldier) || Stop(asked.client_soldier, &error))
                                      : PlayNamed(asked.client_soldier, asked.cue, &error);
    if (!ok) {
      log::Line("stage: the film asked %p for %s: %s", reinterpret_cast<void*>(asked.client_soldier),
                asked.cue.empty() ? "an end" : asked.cue.c_str(), error.c_str());
    }
  }
}

void Ask(Asked asked) {
  if (!g_supported) return;
  std::lock_guard<std::mutex> lock(g_script_mutex);
  if (g_script_stop || g_script.size() > 64) return;
  g_script.push_back(std::move(asked));
  if (!g_script_thread.joinable()) g_script_thread = std::thread(ScriptLoop);
  g_script_wake.notify_all();
}

}  // namespace

void Perform(uintptr_t client_soldier, const std::string& cue) {
  if (!cue.empty()) Ask({client_soldier, cue});
}

void EndPerformance(uintptr_t client_soldier) { Ask({client_soldier, std::string()}); }

Outcome LastOutcome() {
  std::lock_guard<std::mutex> lock(g_request_mutex);
  return g_outcome;
}

namespace {

// The pair of spawners a soldier of the level came from (stage.h, Spawn).
struct Spawner {
  uintptr_t character = 0;   // the ServerSPAICharacterSpawnEntity that built him
  uintptr_t ai = 0;          // its ServerDiceAISpawnerEntity
  uintptr_t data = 0;        // the character spawner's data: what it makes
  uintptr_t soldier = 0;     // a living soldier of it: his brain's update is where the request is made
  uintptr_t kind = 0;        // the kit its AI spawner gives (stage.h Kinds), 0 when none was read
  std::string kit;           // the kit's path
  bool ready = false;        // it can take a request now
};

size_t ListCount(uintptr_t character) {
  const uintptr_t begin = Word(character + 0x250), end = Word(character + 0x258);
  return begin && end >= begin ? static_cast<size_t>((end - begin) / 8) : 0;
}

size_t AiPlayers() {
  const uintptr_t manager = Word(kAiManager);
  const uintptr_t begin = manager ? Word(manager + 0x10) : 0, end = manager ? Word(manager + 0x18) : 0;
  return begin && end >= begin ? static_cast<size_t>((end - begin) / 8) : 0;
}

bool SpawnerOf(uintptr_t soldier, Spawner* out) {
  const uintptr_t character = Word(soldier + 0x130);
  if (!character || vtable_probe::TableOf(character) != kCharacterSpawner) return false;
  const uintptr_t handle = Word(character + 0x240);
  const uintptr_t inner = handle ? Word(handle) : 0;
  const uintptr_t ai = inner > 8 ? inner - 8 : 0;
  if (!ai || vtable_probe::TableOf(ai) != kAiSpawner) return false;
  out->character = character;
  out->ai = ai;
  out->data = Word(character + 0x40);
  out->soldier = soldier;
  const uintptr_t ai_data = Word(ai + 0x38);
  const uintptr_t kit = ai_data ? Word(ai_data + 0x20) : 0;
  if (kit && vtable_probe::TableOf(kit) == kKit) {
    out->kind = kit;
    out->kit = AsciiAt(Word(kit + 0x18), 200);
  }
  uint8_t enabled = 0, pending = 1, stored = 1, state = 1;
  uint32_t bits = 1, flags = 0;
  int32_t unlimited = 0, alive = 0;
  // Its limit of soldiers alive is read through +0x188: a source of the level's when one is set
  // and live (bit 0x40 of its +0x24), else the int +0x190 points at, the data's own (+0x124).
  const uintptr_t source = Word(character + 0x188);
  const bool own_limit = !source || (Read(source + 0x24, &flags) && (flags & 0x40) == 0);
  out->ready = out->data && own_limit && Read(character + 0x2BC, &enabled) && enabled == 1 &&
               Read(character + 0x2BF, &pending) && pending == 0 && Read(character + 0x2B8, &bits) && bits == 0 &&
               Read(character + 0x230, &stored) && stored == 0 && Read(ai + 0xC0, &state) && state == 0 &&
               Word(character + 0x190) == out->data + 0x124 && Read(out->data + 0x124, &alive) && alive >= 1 &&
               Read(out->data + 0x120, &unlimited) && unlimited == -1;
  return true;
}

bool WriteWord(uintptr_t address, uintptr_t value) {
  return xhook::memory::WriteSafe(address, &value, sizeof(value));
}

bool IsTaken(const std::vector<uintptr_t>& taken, uintptr_t client) {
  return std::find(taken.begin(), taken.end(), client) != taken.end();
}

// Waits until `done` says so, at most `ms`; false when the time ran out or the plugin is going.
template <typename Done>
bool WaitFor(int ms, Done done) {
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  for (;;) {
    if (done()) return true;
    if (g_stop || std::chrono::steady_clock::now() > until) return false;
    world_time::Breathe(300);   // what is waited for happens only while the world's clock moves
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
}

// One made before that no actor has: he is moved to the place and given again.
bool GiveAgain(const float position[3], float heading, const std::vector<uintptr_t>& taken, uint64_t kind, float lift,
               uintptr_t* client) {
  std::vector<Made> made;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    made = g_made;
  }
  for (const Made& one : made) {
    actors::Actor actor;
    if (IsTaken(taken, one.client_soldier) || !actors::Find(one.client_soldier, &actor)) continue;
    if (!IsServerSoldier(one.server_soldier) || (kind != 0 && one.kind != kind)) continue;
    const float lifted[3] = {position[0], position[1] + lift, position[2]};
    std::string error;
    if (!MarkAt(one.client_soldier, lifted, &error, true, &heading)) continue;
    *client = one.client_soldier;
    return true;
  }
  return false;
}

// Makes one soldier more (stage.h, Spawn) and puts him at `position`.
bool Spawn(const float position[3], float heading, const std::vector<uintptr_t>& taken, uint64_t kind, float lift,
           uintptr_t* client, bool* was_made, std::string* error) {
  *was_made = false;
  if (!g_supported) {
    *error = "not the supported build";
    return false;
  }
  if (GiveAgain(position, heading, taken, kind, lift, client)) return true;
  // The level's soldiers, and through them its spawners.
  if (!Get().ready) {
    std::string ignored;
    Refresh(&ignored);
    if (!WaitFor(20000, [] { return Get().ready; })) {
      *error = "the level's soldiers could not be read";
      return false;
    }
  }
  std::vector<uintptr_t> soldiers;
  uintptr_t preferred = 0;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    soldiers = g_soldiers;
    preferred = g_spawner;
  }
  std::vector<Spawner> spawners;
  std::vector<SpawnerChoice> choices;
  for (uintptr_t soldier : soldiers) {
    Spawner one;
    if (vtable_probe::TableOf(soldier) != kServerAiSoldier || !SpawnerOf(soldier, &one)) continue;
    if (!ComponentOf(soldier, kBrain)) continue;
    const bool known = std::any_of(spawners.begin(), spawners.end(),
                                   [&](const Spawner& s) { return s.character == one.character; });
    if (known) continue;
    spawners.push_back(one);
    choices.push_back({one.character, one.kind, one.ready});
  }
  const uint64_t chosen = kind != 0 ? SpawnerOfKind(choices, kind, preferred) : DefaultSpawner(choices, preferred);
  if (chosen == 0) {
    *error = spawners.empty() ? "this level has no spawner of AI soldiers to make one with"
             : kind != 0      ? "no spawner of that kind of soldier can take a request now"
                              : "none of the level's spawners can take a request now";
    return false;
  }
  const Spawner spawner = *std::find_if(spawners.begin(), spawners.end(),
                                        [&](const Spawner& s) { return s.character == chosen; });

  std::vector<uintptr_t> clients_before;
  for (const actors::Actor& actor : actors::List()) clients_before.push_back(actor.entity);
  Made made;
  made.spawner = spawner.character;
  made.kind = spawner.kind;
  made.spawner_before = ListCount(spawner.character);
  made.players_before = AiPlayers();
  made.clients_before = clients_before.size();
  const auto started = std::chrono::steady_clock::now();

  // The Spawn event, on the brain's update of the spawner's own soldier (the server's AI thread).
  size_t granted = 0;
  const uintptr_t event = scratch_memory::Alloc(16, &granted);
  if (!event) {
    *error = "no memory";
    return false;
  }
  const uint64_t table = kEntityEvent;
  std::memcpy(reinterpret_cast<void*>(event), &table, 8);
  std::memcpy(reinterpret_cast<void*>(event + 8), &kSpawn, 4);
  // Its limit of one soldier alive is lifted for as long as the request takes, and put back.
  const uintptr_t limit = spawner.character + 0x190;
  if (!WriteWord(limit, spawner.data + 0x120)) {
    scratch_memory::Free(event);
    *error = "the spawner could not be written";
    return false;
  }
  const uint64_t args[4] = {spawner.ai, event, 0, 0};
  const bool sent = OnBrain(ComponentOf(spawner.soldier, kBrain), kAiSpawnerOnEvent, args, error);
  const bool built = sent && WaitFor(6000, [&] { return ListCount(spawner.character) > made.spawner_before; });
  WriteWord(limit, spawner.data + 0x124);
  scratch_memory::Free(event);
  if (!sent) return false;
  if (!built) {
    *error = "the game took the request and made no soldier within 6 s";
    uint8_t pending = 0;
    Read(spawner.character + 0x2BF, &pending);
    log::Line("stage: spawner %p made no soldier (pending %u)", reinterpret_cast<void*>(spawner.character),
              static_cast<unsigned>(pending));
    return false;
  }
  made.spawner_after = ListCount(spawner.character);
  made.server_soldier = Word(Word(spawner.character + 0x250) + 8 * made.spawner_before);
  if (!IsServerSoldier(made.server_soldier)) {
    *error = "what the spawner made is not a soldier";
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_soldiers.push_back(made.server_soldier);
    g_status.soldiers = g_soldiers.size();
  }
  // He is moved to his place first: alone there, his client half is told from every other.
  uintptr_t brain = 0;
  if (!WaitFor(3000, [&] { return (brain = ComponentOf(made.server_soldier, kBrain)) != 0; })) {
    *error = "the new soldier has no AI brain";
    return false;
  }
  const float lifted[3] = {position[0], position[1] + lift, position[2]};
  if (!MoveServer(made.server_soldier, brain, lifted, heading, error)) return false;
  const bool seen = WaitFor(6000, [&] {
    float at[3];
    if (!ServerPosition(made.server_soldier, at)) return false;
    for (const actors::Actor& actor : actors::List()) {
      if (actor.player || std::find(clients_before.begin(), clients_before.end(), actor.entity) != clients_before.end()) {
        continue;
      }
      const float dx = actor.position[0] - at[0], dy = actor.position[1] - at[1], dz = actor.position[2] - at[2];
      if (dx * dx + dy * dy + dz * dz > 1.5f * 1.5f) continue;
      made.client_soldier = actor.entity;
      return true;
    }
    return false;
  });
  if (!seen) {
    *error = "the new soldier did not show on the client within 6 s";
    return false;
  }
  made.players_after = AiPlayers();
  made.clients_after = actors::List().size();
  made.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pairs[made.client_soldier] = made.server_soldier;
    g_made.push_back(made);
    g_spawner = spawner.character;
  }
  log::Line("stage: made a soldier: server %p, client %p, spawner %p (its soldiers %zu -> %zu, AI players %zu -> %zu, "
            "client soldiers %zu -> %zu) in %.1f s",
            reinterpret_cast<void*>(made.server_soldier), reinterpret_cast<void*>(made.client_soldier),
            reinterpret_cast<void*>(made.spawner), made.spawner_before, made.spawner_after, made.players_before,
            made.players_after, made.clients_before, made.clients_after, made.seconds);
  // In a frozen world he is there but not drawn until a little of the world's time has passed.
  world_time::Pass(0.12f);
  std::string ignored;
  if (!Face(made.client_soldier, heading, &ignored)) {
    // A soldier of some kinds comes with his facing held by the game (measured live 2026-12-07 on
    // the Prologue's three squad kinds: every turn was undone, with no external state in his
    // player's mailbox). One cue of the level's played to its end frees it for good, and a turn
    // holds from 0.3 s into it; a cue cut short with Stop does not free him.
    std::string played, why;
    if (PlayRelease(made.client_soldier, g_stop, &played, &why)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(350));
      const bool turned = Face(made.client_soldier, heading, &ignored);
      log::Line("stage: the new soldier's facing was held: %s played, %s", played.c_str(),
                turned ? "and he is turned" : ignored.c_str());
    } else {
      log::Line("stage: the new soldier was not turned: %s; %s", ignored.c_str(), why.c_str());
    }
  }
  *client = made.client_soldier;
  *was_made = true;
  return true;
}

std::mutex g_spawn_mutex;
std::thread g_spawn_thread;
Spawned g_spawned;

}  // namespace

void SpawnLater(const float position[3], float heading, const std::vector<uintptr_t>& taken, uint64_t kind, float lift,
                uintptr_t park, const float* park_at) {
  const std::array<float, 3> p = {position[0], position[1], position[2]};
  const std::array<float, 3> aside = park_at ? std::array<float, 3>{park_at[0], park_at[1], park_at[2]} : p;
  if (!park_at) park = 0;
  std::lock_guard<std::mutex> lock(g_spawn_mutex);
  if (g_spawned.busy) return;
  if (g_spawn_thread.joinable()) g_spawn_thread.join();
  g_spawned.busy = true;
  if (!std::isfinite(lift) || lift < 0) lift = 0.3f;
  g_spawn_thread = std::thread([p, aside, park, heading, taken, kind, lift]() {
    std::string error;
    uintptr_t client = 0;
    bool made = false;
    if (park) {
      // Whoever stood there steps aside first; when he cannot, the next still comes.
      std::string why;
      if (!MarkAt(park, aside.data(), &why, false)) log::Line("stage: the soldier in the way stayed: %s", why.c_str());
    }
    const bool ok = Spawn(p.data(), heading, taken, kind, lift, &client, &made, &error);
    if (!ok) log::Line("stage: no soldier made: %s", error.c_str());
    std::lock_guard<std::mutex> inner(g_spawn_mutex);
    g_spawned.busy = false;
    g_spawned.failed = !ok;
    g_spawned.note = ok ? std::string() : "No new soldier: " + error + ".";
    g_spawned.client_soldier = ok ? client : 0;
    g_spawned.made = made;
    ++g_spawned.serial;
  });
}

Spawned LastSpawn() {
  std::lock_guard<std::mutex> lock(g_spawn_mutex);
  return g_spawned;
}

std::vector<Kind> Kinds() {
  std::vector<uintptr_t> soldiers;
  std::vector<Made> made;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    soldiers = g_soldiers;
    made = g_made;
  }
  std::vector<Kind> kinds;
  std::vector<uintptr_t> seen;
  for (uintptr_t soldier : soldiers) {
    Spawner one;
    if (vtable_probe::TableOf(soldier) != kServerAiSoldier || !SpawnerOf(soldier, &one) || one.kind == 0) continue;
    if (std::find(seen.begin(), seen.end(), one.character) != seen.end()) continue;
    seen.push_back(one.character);
    auto kind = std::find_if(kinds.begin(), kinds.end(), [&](const Kind& k) { return k.id == one.kind; });
    if (kind == kinds.end()) {
      Kind fresh;
      fresh.id = one.kind;
      fresh.kit = one.kit;
      fresh.name = KitLabel(one.kit);
      kinds.push_back(fresh);
      kind = kinds.end() - 1;
    }
    ++kind->spawners;
    if (one.ready && ComponentOf(soldier, kBrain)) ++kind->ready;
  }
  for (Kind& kind : kinds) {
    kind.made = static_cast<size_t>(
        std::count_if(made.begin(), made.end(), [&](const Made& m) { return m.kind == kind.id; }));
  }
  // The level's ordinary soldier first, then by name.
  std::sort(kinds.begin(), kinds.end(), [](const Kind& a, const Kind& b) {
    return a.spawners != b.spawners ? a.spawners > b.spawners : a.name < b.name;
  });
  return kinds;
}

std::vector<Made> MadeSoldiers() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_made;
}

bool IsMade(uintptr_t client_soldier) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return std::any_of(g_made.begin(), g_made.end(), [&](const Made& m) { return m.client_soldier == client_soldier; });
}

namespace {

constexpr float kStray = 0.4f;     // metres off his mark, along the ground, before he is put back
constexpr float kMoved = 0.02f;    // metres a mark moves before he is moved with it
constexpr float kTurned = 0.005f;      // radians a mark's facing turns before he is turned with it
constexpr float kTurnedAway = 0.05f;   // radians he turns away from it (3 degrees) before he is turned back
constexpr auto kPatience = std::chrono::milliseconds(1500);   // between putting one soldier back
constexpr auto kRescan = std::chrono::seconds(15);

std::mutex g_keep_mutex;
std::vector<Keep> g_marks;
Kept g_kept;
std::thread g_keeper;
std::atomic<bool> g_keeper_stop{false};
std::atomic<uint32_t> g_put_back{0};   // counted up by PutBackAll

struct Held {
  float sent[3] = {0, 0, 0};   // the mark he was last put on
  float lift = 0;              // how far above it
  bool ever = false;
  std::chrono::steady_clock::time_point at{};
  float turned = 0;            // the heading he was last turned to
  bool ever_turned = false;
  std::chrono::steady_clock::time_point turned_at{};
  Tug tug;                     // the level taking him back (core/cast ShouldRelease)
};

double Seconds(std::chrono::steady_clock::time_point at) {
  return std::chrono::duration<double>(at.time_since_epoch()).count();
}

// A soldier the level keeps snapping back to a post of its own (and turning back) is in a looping
// state of the level's; one in-place cue replaces it (measured live 2026-12-07 on Soldier 21 of the
// Prologue: on his mark and turning since, with his AI running). The first cue his motion machine
// takes is played.
void Release(const Keep& mark, Held* h) {
  std::string error;
  std::string played;
  const bool ok = PlayRelease(mark.client_soldier, g_keeper_stop, &played, &error);
  if (!ok && g_keeper_stop) return;
  h->tug.released_at = Seconds(std::chrono::steady_clock::now());
  h->tug.put_backs.clear();
  h->tug.failed_turns = 0;
  h->ever_turned = false;   // turned again on the next pass
  std::lock_guard<std::mutex> lock(g_keep_mutex);
  if (ok) {
    ++g_kept.releases;
    log::Line("stage: released %p from the level's hold with %s", reinterpret_cast<void*>(mark.client_soldier),
              played.c_str());
  } else {
    ++g_kept.failures;
    g_kept.error = "the level keeps taking him back, and " + error;
    log::Line("stage: could not release %p: %s", reinterpret_cast<void*>(mark.client_soldier), error.c_str());
  }
}

// Turns a kept soldier to his mark's facing when it changed, or when he has turned away from it
// (a cue may turn him). True when a turn was tried.
bool Turn(const Keep& mark, Held* h, std::chrono::steady_clock::time_point now, bool performing) {
  bool turn = !h->ever_turned || HeadingApart(mark.heading, h->turned) > kTurned;
  // A cue may hold his facing for as long as it plays: he is not turned back against it.
  if (!turn && !performing && now - h->turned_at > kPatience) {
    actors::Actor actor;
    turn = actors::Find(mark.client_soldier, &actor) && HeadingApart(actor.heading, mark.heading) > kTurnedAway;
  }
  if (!turn) return false;
  std::string error;
  const bool ok = Face(mark.client_soldier, mark.heading, &error);
  h->turned = mark.heading;
  h->ever_turned = true;
  h->turned_at = std::chrono::steady_clock::now();
  h->tug.failed_turns = ok || performing ? 0 : h->tug.failed_turns + 1;
  std::lock_guard<std::mutex> lock(g_keep_mutex);
  if (ok) {
    ++g_kept.turns;
  } else {
    ++g_kept.failures;
    g_kept.error = error;
    log::Line("stage: keeping a facing: %s", error.c_str());
  }
  return true;
}

float Apart(const float a[3], const float b[3]) {
  const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

void KeepLoop() {
  std::map<uintptr_t, Held> held;
  auto scanned = std::chrono::steady_clock::time_point{};
  uint32_t put_back = g_put_back.load();
  while (!g_keeper_stop) {
    // Asked to put everyone on his mark again: as if none had been put there yet.
    if (const uint32_t asked = g_put_back.load(); asked != put_back) {
      put_back = asked;
      for (auto& one : held) one.second.ever = false;
    }
    std::vector<Keep> marks;
    {
      std::lock_guard<std::mutex> lock(g_keep_mutex);
      marks = g_marks;
    }
    for (auto it = held.begin(); it != held.end();) {
      const bool kept = std::any_of(marks.begin(), marks.end(), [&](const Keep& k) { return k.client_soldier == it->first; });
      it = kept ? std::next(it) : held.erase(it);
    }
    const auto now = std::chrono::steady_clock::now();
    const Status status = Get();
    if (!marks.empty() && !status.ready && !status.scanning && now - scanned > kRescan) {
      std::string ignored;
      Refresh(&ignored);
      scanned = now;
    }
    bool busy = false;
    if (status.ready) {
      for (const Keep& mark : marks) {
        if (g_keeper_stop) break;
        Held& h = held[mark.client_soldier];
        const bool performing = Performing(mark.client_soldier);
        if (!performing && ShouldRelease(h.tug, Seconds(now))) {
          Release(mark, &h);
          busy = true;
          continue;
        }
        const float lift = std::isfinite(mark.lift) && mark.lift >= 0 ? mark.lift : 0.3f;
        // Moved with his mark; and put down again once the floor under a mark he was dropped onto
        // from a guess is known (in a frozen world he would hang where he was dropped from).
        bool move = !h.ever || Apart(mark.position, h.sent) > kMoved || h.lift - lift > 0.1f;
        if (!move && now - h.at > kPatience) {
          actors::Actor actor;
          if (actors::Find(mark.client_soldier, &actor)) {
            const float dx = actor.position[0] - mark.position[0], dz = actor.position[2] - mark.position[2];
            move = std::sqrt(dx * dx + dz * dz) > kStray;
            // He strayed with his mark where it was: count it, the level may be taking him back.
            if (move && !performing) {
              h.tug.put_backs.push_back(Seconds(now));
              if (h.tug.put_backs.size() > 8) h.tug.put_backs.erase(h.tug.put_backs.begin());
            }
          }
        }
        if (!move) {
          if (mark.faced && Turn(mark, &h, now, performing)) busy = true;
          continue;
        }
        const float lifted[3] = {mark.position[0], mark.position[1] + lift, mark.position[2]};
        std::string error;
        const bool ok = MarkAt(mark.client_soldier, lifted, &error, false);
        for (int i = 0; i < 3; ++i) h.sent[i] = mark.position[i];
        h.lift = lift;
        h.ever = true;
        h.ever_turned = false;   // turned again on the next pass
        h.at = std::chrono::steady_clock::now();
        busy = true;
        std::lock_guard<std::mutex> lock(g_keep_mutex);
        if (ok) {
          ++g_kept.moves;
        } else {
          ++g_kept.failures;
          g_kept.error = error;
          log::Line("stage: keeping a mark: %s", error.c_str());
          // A soldier the last scan did not see: the next scan may.
          if (std::chrono::steady_clock::now() - scanned > kRescan) {
            std::string ignored;
            if (Refresh(&ignored)) scanned = std::chrono::steady_clock::now();
          }
        }
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(busy ? 15 : 100));
  }
}

}  // namespace

void KeepMarks(const std::vector<Keep>& marks) {
  if (!g_supported) return;
  std::lock_guard<std::mutex> lock(g_keep_mutex);
  g_marks = marks;
  g_kept.marks = marks.size();
  if (!marks.empty() && !g_keeper.joinable()) {
    g_keeper_stop = false;
    g_keeper = std::thread(KeepLoop);
  }
}

void PutBackAll() { ++g_put_back; }

Kept KeptState() {
  std::lock_guard<std::mutex> lock(g_keep_mutex);
  return g_kept;
}

void Shutdown() {
  g_keeper_stop = true;
  std::thread keeper;
  {
    std::lock_guard<std::mutex> lock(g_keep_mutex);
    keeper = std::move(g_keeper);
    g_marks.clear();
  }
  if (keeper.joinable()) keeper.join();
  g_stop = true;
  if (g_worker.joinable()) g_worker.join();
  std::thread script;
  {
    std::lock_guard<std::mutex> lock(g_script_mutex);
    g_script_stop = true;
    script = std::move(g_script_thread);
  }
  g_script_wake.notify_all();
  if (script.joinable()) script.join();
  std::thread spawner;
  {
    std::lock_guard<std::mutex> lock(g_spawn_mutex);
    spawner = std::move(g_spawn_thread);
  }
  if (spawner.joinable()) spawner.join();
  std::thread runner;
  {
    std::lock_guard<std::mutex> lock(g_request_mutex);
    runner = std::move(g_runner);
  }
  if (runner.joinable()) runner.join();
}

}  // namespace bf6d::stage
