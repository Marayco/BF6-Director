#include "plugin/stage.h"

#include <windows.h>
#include <xmmintrin.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>

#include "core/cast.h"
#include "plugin/actors.h"
#include "plugin/log.h"
#include "plugin/scratch_memory.h"
#include "plugin/seek.h"
#include "plugin/vtable_probe.h"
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
constexpr uintptr_t kTeleport = 0x14502C0D0;           // server soldier slot 128
constexpr uintptr_t kMmBody = 0x1488B3528;             // the motion machine's body, server soldier [+0x208]
constexpr uintptr_t kPlay = 0x143CCBB30;               // player slot 7
constexpr uintptr_t kBrainOnEvent = 0x1437AA230;       // brain slot 5
constexpr uintptr_t kEntityEvent = 0x148588E40;
constexpr uint32_t kPause = 0x0DD8DDF7;
constexpr uint32_t kUnpause = 0xCE2E462C;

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

// Mark, said in the log or not: the keeper of the marks moves a dragged soldier many times a second.
// The move keeps his facing; with a heading he is turned to it as well (Face).
bool MarkAt(uintptr_t client_soldier, const float position[3], std::string* error, bool logged,
            const float* heading = nullptr) {
  Cast cast;
  if (!Resolve(client_soldier, &cast, error)) return false;
  if (Word(vtable_probe::TableOf(cast.soldier) + 128 * 8) != kTeleport) {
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
  float h = 0;
  actors::Actor actor;
  if (heading) {
    h = *heading;
  } else if (actors::Find(client_soldier, &actor)) {
    h = actor.heading;
  }
  if (!std::isfinite(h)) h = 0;
  // A LinearTransform: right, up, forward, position, each 16 bytes. Forward is the third row,
  // (-sin h, 0, -cos h) for heading h (actors.cpp reads it back that way).
  const float s = std::sin(h), c = std::cos(h);
  const float transform[16] = {-c, 0, s, 0, 0, 1, 0, 0, -s, 0, -c, 0, position[0], position[1], position[2], 1};
  std::memcpy(reinterpret_cast<void*>(block), transform, sizeof(transform));
  const uint64_t args[4] = {cast.soldier, block, 0, 0};
  bool ok = OnBrain(cast.brain, kTeleport, args, error);
  scratch_memory::Free(block);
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
  for (int attempt = 0; attempt < kTurnAttempts; ++attempt) {
    const uintptr_t rotation = RotationSlot(cast.soldier, error);
    if (!rotation) return false;
    if (!StoreTurn(rotation, q)) {
      *error = "his facing could not be written";
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    float now[4];
    if (xhook::memory::ReadSafe(rotation, now, sizeof(now)) && HeadingApart(HeadingOfRotation(now), heading) < 0.03f) {
      return true;
    }
  }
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

bool Play(uintptr_t client_soldier, size_t index, std::string* error) {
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
  const uintptr_t component = ComponentOf(cast.soldier, kServerMmComponent);
  const uintptr_t player = component ? component + kPlayerFromComponent : 0;
  if (!player || vtable_probe::TableOf(player) != kMmPlayer) {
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

Outcome LastOutcome() {
  std::lock_guard<std::mutex> lock(g_request_mutex);
  return g_outcome;
}

namespace {

constexpr float kStray = 0.4f;     // metres off his mark, along the ground, before he is put back
constexpr float kMoved = 0.02f;    // metres a mark moves before he is moved with it
constexpr float kLift = 0.3f;      // metres above his mark he is put, to fall onto the ground
constexpr float kTurned = 0.005f;      // radians a mark's facing turns before he is turned with it
constexpr float kTurnedAway = 0.05f;   // radians he turns away from it (3 degrees) before he is turned back
constexpr auto kPatience = std::chrono::milliseconds(1500);   // between putting one soldier back
constexpr auto kRescan = std::chrono::seconds(15);

std::mutex g_keep_mutex;
std::vector<Keep> g_marks;
Kept g_kept;
std::thread g_keeper;
std::atomic<bool> g_keeper_stop{false};

struct Held {
  float sent[3] = {0, 0, 0};   // the mark he was last put on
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
  std::vector<std::string> names;
  for (const Cue& cue : Cues()) names.push_back(cue.name);
  std::string error = "no cue of the level plays on him";
  bool ok = false;
  std::string played;
  for (size_t index : ReleaseCues(names)) {
    if (g_keeper_stop) return;
    if (Play(mark.client_soldier, index, &error)) {
      ok = true;
      played = names[index];
      break;
    }
  }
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
bool Turn(const Keep& mark, Held* h, std::chrono::steady_clock::time_point now) {
  bool turn = !h->ever_turned || HeadingApart(mark.heading, h->turned) > kTurned;
  if (!turn && now - h->turned_at > kPatience) {
    actors::Actor actor;
    turn = actors::Find(mark.client_soldier, &actor) && HeadingApart(actor.heading, mark.heading) > kTurnedAway;
  }
  if (!turn) return false;
  std::string error;
  const bool ok = Face(mark.client_soldier, mark.heading, &error);
  h->turned = mark.heading;
  h->ever_turned = true;
  h->turned_at = std::chrono::steady_clock::now();
  h->tug.failed_turns = ok ? 0 : h->tug.failed_turns + 1;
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
  while (!g_keeper_stop) {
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
        if (ShouldRelease(h.tug, Seconds(now))) {
          Release(mark, &h);
          busy = true;
          continue;
        }
        bool move = !h.ever || Apart(mark.position, h.sent) > kMoved;
        if (!move && now - h.at > kPatience) {
          actors::Actor actor;
          if (actors::Find(mark.client_soldier, &actor)) {
            const float dx = actor.position[0] - mark.position[0], dz = actor.position[2] - mark.position[2];
            move = std::sqrt(dx * dx + dz * dz) > kStray;
            // He strayed with his mark where it was: count it, the level may be taking him back.
            if (move) {
              h.tug.put_backs.push_back(Seconds(now));
              if (h.tug.put_backs.size() > 8) h.tug.put_backs.erase(h.tug.put_backs.begin());
            }
          }
        }
        if (!move) {
          if (mark.faced && Turn(mark, &h, now)) busy = true;
          continue;
        }
        const float lifted[3] = {mark.position[0], mark.position[1] + kLift, mark.position[2]};
        std::string error;
        const bool ok = MarkAt(mark.client_soldier, lifted, &error, false);
        for (int i = 0; i < 3; ++i) h.sent[i] = mark.position[i];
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
  g_stop = true;  if (g_worker.joinable()) g_worker.join();
  std::thread runner;
  {
    std::lock_guard<std::mutex> lock(g_request_mutex);
    runner = std::move(g_runner);
  }
  if (runner.joinable()) runner.join();
}

}  // namespace bf6d::stage
