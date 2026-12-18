#include "plugin/stage.h"

#include <windows.h>
#include <intrin.h>
#include <xmmintrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include "core/anim_names.h"
#include "core/cast.h"
#include "core/clip_swap.h"
#include "core/fast_write.h"
#include "core/performance.h"
#include "core/vehicle_spawner.h"
#include "plugin/actors.h"
#include "plugin/anim_library.h"
#include "plugin/log.h"
#include "plugin/mission_area.h"
#include "plugin/playback_trace.h"
#include "plugin/scratch_memory.h"
#include "plugin/seek.h"
#include "plugin/vtable_probe.h"
#include "plugin/world_time.h"
#include "kinhook/core/memory.hpp"
#include "kinhook/hooks/hook_engine.hpp"

namespace bf6d::stage {
namespace {

// Tables and functions of campaign build 1.0.387.51411 (no ASLR: static addresses hold).
constexpr uintptr_t kServerAiSoldier = 0x148643910;    // ServerSPAICharacterEntity
constexpr uintptr_t kServerSoldier = 0x1489A7080;      // ServerSoldierEntity (the person's own)
constexpr uintptr_t kPlayMmEntity = 0x1488B2298;       // PlayMotionMachineExternalStateEntity
constexpr uintptr_t kPlayMmData = 0x1488BAA98;         // its data (entity +0x38), loaded with the level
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
constexpr uint32_t kUnspawn = 0xCE486545;
constexpr uintptr_t kAiManager = 0x14A02BF08;          // [it]: AI players at +0x10/+0x18
constexpr uintptr_t kAssetTable = 0x149ACF0A0;         // {u64 key, asset*} sorted by key: begin here, end at +8
constexpr uintptr_t kKitClassInfo = 0x149303770;       // the kit's class: +0x38/+0x3A its first and last class id
constexpr uintptr_t kCharacter = 0x1488A1F38;          // a character definition (CD_*): who a soldier is built as
constexpr uintptr_t kCharacterComponent = 0x1488A1170; // the client soldier's component that keeps it at +0x60
constexpr uintptr_t kKitReference = 0x14928A910;       // the type of a property record that holds a kit
// For the vehicles (vehicles.h), found by the same scan: their tables are core/vehicle_spawner.h's
// kVehicleSpawnerTable and kSplineFollowerTable.

constexpr uint32_t kBrainUpdateSlot = 39;   // 30 a second, on the server's AI thread
constexpr uint32_t kSpawnerUpdateSlot = 11; // a character spawner's: 30 a second, in a frozen world too
constexpr uint32_t kCallTimeoutMs = 3000;
constexpr uint32_t kPumpTimeoutMs = 500;    // for a spawner that may not be updated at all (OnSpawner)
constexpr uintptr_t kOwnerOffset = 0x17B0;  // brain and MM component +0x18 = soldier + this
constexpr uintptr_t kPlayerFromComponent = 0x6230;
constexpr uintptr_t kAimYawOffset = 0x1584; // server soldier: where he aims (core/cast AimYaw)
// The game's own record of each AI soldier, read by his AI every tick: [kAgents] is the agent
// system, [it + kAgentRecords] an array of one record for each AI slot; a soldier's slot is the int
// at [soldier + kAiControlOffset] + 0x50. The byte at kAgentInState is 1 for as long as a state
// lies in the layer of his mailbox (found live 2026-12-08).
constexpr uintptr_t kAgents = 0x14A02BF10;
constexpr uintptr_t kAgentRecords = 0xC9150;
constexpr uintptr_t kAgentRecordSize = 0x2A0;
constexpr uintptr_t kAgentInState = 0x279;
constexpr uintptr_t kAiControlOffset = 0x1700;
// And of the waypoint path each agent follows (the level's patrol routes): [it + kAgentPaths], one
// entry for each AI slot; +kPathId the path's id (-1: none), +kPathFlags a word of flags, of which
// the game's own Pause sets core/cast kPathPaused (the handlers 0x14241FF20 and 0x14241FEE0 of the
// level's waypoint follower set and clear it, checked against code).
constexpr uintptr_t kAgentPaths = 0xC9840;
constexpr uintptr_t kAgentPathSize = 0x170;
constexpr uintptr_t kPathId = 0x38;
constexpr uintptr_t kPathFlags = 0xA4;
constexpr int kAgentSlots = 128;
constexpr float kPairDistance = 0.5f;
constexpr int kTurnAttempts = 8;

std::atomic<bool> g_supported{false};
std::mutex g_mutex;
std::vector<uintptr_t> g_soldiers;   // server soldiers of the last scan
// Client soldier -> his server soldier, once paired by position. Kept while the scan still finds
// him, so that a soldier whose two halves drift apart (a warp) is still found.
std::map<uintptr_t, uintptr_t> g_pairs;
std::vector<Cue> g_cues;
std::vector<Cue> g_extra_hosts;   // single-part ClipPlayer states from filtered level cues, usable as overflow clip hosts
Status g_status;
std::chrono::steady_clock::time_point g_scanned_at{};   // when the last scan finished, under g_mutex
std::thread g_worker;
std::atomic<bool> g_stop{false};
// The soldiers the stage made itself (Spawn), under g_mutex.
std::vector<Made> g_made;
// Client soldiers the director handed on to the next plugin: they stay when this one leaves.
std::vector<uintptr_t> g_leave_standing;
// The level's character spawners, under g_mutex: those of the soldiers a scan found and those the
// scan found itself. One found once stays known (a scan reads only memory the game has in use, so
// a spawner with no soldier is missed by some); each is checked by its table whenever it is used.
std::vector<uintptr_t> g_spawners;
// The level's vehicle spawners and spline followers, under g_mutex (vehicles.h): the last scan's first,
// then those found before that it missed and that still read as one (IsVehicleSpawner,
// IsSplineFollower), as g_spawners keeps the character spawners; checked again whenever they are used.
std::vector<uintptr_t> g_vehicle_spawners;
std::vector<uintptr_t> g_followers;
// What a spawner was seen to give its soldiers (core/cast ArmsSeen, KitsSeen), under g_mutex. Known
// by where it takes its kit from (FamilyOf): 23 of the Prologue's ambient spawners share one place,
// and what one of them gives the others give.
std::map<uintptr_t, Arms> g_arms;
std::map<uintptr_t, Kits> g_kits;
// The character spawners one of whose soldiers was seen on a waypoint path of the level's (core/cast
// SpawnerSlot::walks), under g_mutex. That goes by the spawner itself, not by where it takes its
// kit from: 3 of the 23 that share one record in the Prologue. Kept once seen: a soldier's path is
// forgotten by the game while a state plays on him and when he is moved.
std::set<uintptr_t> g_walks;
// Spawners that took a Spawn request and built no soldier (e.g. hit Frostbite's 4-player per-spawner cap):
// skipped for 60 s or until their living soldier count drops, so Spawn immediately falls back to another spawner.
struct RefusedSpawner {
  size_t alive = 0;
  std::chrono::steady_clock::time_point at{};
};
std::map<uintptr_t, RefusedSpawner> g_refused_spawners;
// The plugin is going: no new work is taken, and a soldier is not made a second time.
std::atomic<bool> g_leaving{false};
// Client soldiers playing a cue the director gave them (Play): until Stop for a cue that loops,
// and for as long as the cue is for one that plays once, counted in the world's own time.
struct Act {
  bool loops = true;
  double left = 0;   // seconds of the world's time
  std::chrono::steady_clock::time_point counted{};
};
std::map<uintptr_t, Act> g_performing;
// A cue's clock, and the film's hold on it (core/performance.h, CueClock).
//
// A state's clip player part keeps the cue's clock: its length and its start as ints in 60ths of
// a second (+0x70, +0x74) and a loop flag (+0x78). The game shows the cue at
//   loops ? (start + elapsed) mod length : min(length, start + elapsed)
// with `elapsed` counted from the request (decompiled, 0x143CE3260). Measured live 2026-12-08 on a
// squad soldier in the Prologue, on the game's own frames:
//   - with length = start = T and no loop the cue stood at T for as long as it was watched (4.5 s
//     of a running world), and another T written moved the pose at once, with no new request, in
//     a running world and in a frozen one without a breath of its time;
//   - a pose taken up from standing blends in over about 0.3 s of the world's own time: after
//     0.1 s of it he was halfway, after 0.3 s there. A frozen world is let pass that much, or he
//     hangs between the two;
//   - from a held pose, a new request with the length put back 0.14 s later ran on from that
//     moment (held at 40, he was at 60 a third of a second on);
//   - a vignette, whose state has a sequence part before its clip player, held and moved alike.
// The part is the level's: one for each copy of a cue the level holds (the Prologue: three of one
// flinch, four of another, one of each vignette), shared by every soldier at that copy. So each
// soldier of the film's gets a copy of his own while there is one (core/performance ChooseCopy);
// two at one copy show the same moment. What the level gave a part is kept from the first write
// and put back when nobody of the film's is at it; the stage's own plays (a cue by hand, the
// flinch that frees a soldier) take a copy the film is not at.
//
// Client soldier -> the copy of a cue the film has him at; under g_mutex.
struct Role {
  uintptr_t state = 0;
  uintptr_t part = 0;
  bool posed = false;   // held at a moment of it (Pose); else it runs (Perform)
  bool stride = false;
  uintptr_t fading_part = 0;  // the actor's preceding stride, only during a walk/run blend
};
std::map<uintptr_t, Role> g_roles;
// Part -> the clock the level gave it and the one the stage wrote there last, for every part the
// stage has written; under g_mutex.
struct KeptClock {
  CueClock own;
  CueClock last;
};
std::map<uintptr_t, KeptClock> g_own_clocks;
// Held while a part's clock is read, written down and written: the film's thread, the keeper and a
// cue by hand all come here. Taken after g_mailbox_mutex and before g_mutex, never the other way.
std::mutex g_clock_mutex;
// Server soldier -> the state the stage last played on him (a cue, or the flinch that frees him),
// under g_mutex: what lies in his mailbox and is not this, the level played (core/cast
// PlayedByTheLevel).
std::map<uintptr_t, uintptr_t> g_played;
// Held while a cue is asked for and written down as playing, and while what lies in a mailbox is
// looked at and taken out (QuietMade): between the two a cue just asked for would look like one
// that is over, or like the level's.
std::mutex g_mailbox_mutex;
// Server soldier -> where a soldier of the stage's own was last put in his place, and when
// (SettlePlaced), under g_mutex: what the level plays on a new soldier may take him from there after
// he was settled, and he is put back (the keeper).
struct Post {
  float lifted[3] = {0, 0, 0};
  float heading = 0;
  std::chrono::steady_clock::time_point at{};
};
std::map<uintptr_t, Post> g_posts;
// Server soldier -> the state last asked out of his mailbox, and when (QuietMade; core/cast AskOut),
// under g_mutex.
struct AskedOut {
  uintptr_t state = 0;
  std::chrono::steady_clock::time_point at{};
};
std::map<uintptr_t, AskedOut> g_asked_out;
// One soldier is settled at a time: the thread that makes soldiers and the keeper both do it.
// Taken before g_mailbox_mutex, never after.
std::mutex g_settle_mutex;

template <typename T>
bool Read(uintptr_t address, T* out) {
  return address > 0x10000 && kinhook::memory::ReadValue(address, out);
}

uintptr_t Word(uintptr_t address) {
  uintptr_t value = 0;
  return Read(address, &value) ? value : 0;
}

bool IsServerSoldier(uintptr_t object) {
  const uintptr_t table = vtable_probe::TableOf(object);
  return table == kServerAiSoldier || table == kServerSoldier;
}

// A character spawner whose AI spawner answers ([[+0x240]] - 8).
bool IsSpawner(uintptr_t object) {
  if (!object || vtable_probe::TableOf(object) != kCharacterSpawner) return false;
  const uintptr_t handle = Word(object + 0x240);
  const uintptr_t inner = handle ? Word(handle) : 0;
  return inner > 8 && vtable_probe::TableOf(inner - 8) == kAiSpawner;
}

// The level's own record of the kit a spawner gives, 0 when it has none. A spawner placed by a
// prefab of the level's takes its kit from a property of that prefab, not from its AI spawner's
// data: behind the spawner lies a table of pointers to the prefab's property records (40 bytes
// each: the value, then its type), and the one whose type is a kit's (kKitReference) is read when
// a soldier is made. Measured live 2026-12-07 in the Prologue: 23 ambient spawners point (from
// +0x5A8, a pointer with its lowest bit clear) at one record that holds Friendlies_Assault_US,
// while their shared data names Enemy_Assault_SP_Build_Random; with the data's kit changed they
// made the same US soldier, and with the record's changed they made the kit written there (a
// named squad member, an enemy sniper, an enemy rifleman: seen in the game's own frames), armed.
// The squad's four spawners have no such record and give the kit of their data.
std::mutex g_records_mutex;
std::map<uintptr_t, uintptr_t> g_kit_records;   // character spawner -> its record, 0 for none
uintptr_t KitRecordOf(uintptr_t character) {
  {
    std::lock_guard<std::mutex> lock(g_records_mutex);
    const auto known = g_kit_records.find(character);
    if (known != g_kit_records.end() && (known->second == 0 || Word(known->second + 8) == kKitReference)) {
      return known->second;
    }
  }
  uintptr_t record = 0;
  uint64_t words[32];
  for (uintptr_t at = character + 0x2C0; at < character + 0x1000 && !record; at += sizeof(words)) {
    if (!kinhook::memory::ReadSafe(at, words, sizeof(words))) break;
    for (uint64_t word : words) {
      const uintptr_t one = static_cast<uintptr_t>(word & ~uint64_t{1});
      if (one < 0x10000 || one > 0x00007FFFFFFFFFFFull || (one & 7) != 0) continue;
      if (Word(one + 8) != kKitReference || Word(Word(one)) != kKit) continue;
      record = one;
      break;
    }
  }
  std::lock_guard<std::mutex> lock(g_records_mutex);
  g_kit_records[character] = record;
  return record;
}

// What is known of one spawner is known of those that take their kit from the same place: the
// same record of the level's, or the same data of their AI spawners ([ai+0x38]).
uintptr_t FamilyOf(uintptr_t character) {
  if (!IsSpawner(character)) return 0;
  const uintptr_t record = KitRecordOf(character);
  return record ? record : Word(Word(Word(character + 0x240)) - 8 + 0x38);
}

// How many soldiers of a spawner live (its list, +0x250 to +0x258).
size_t ListCount(uintptr_t character) {
  const uintptr_t begin = Word(character + 0x250), end = Word(character + 0x258);
  return begin && end >= begin && end - begin <= 8 * 256 ? static_cast<size_t>((end - begin) / 8) : 0;
}

// A server soldier who lives. One taken away leaves his memory as it was for a while, his table
// included, so an AI soldier counts only while the spawner that made him (+0x130) still lists him.
bool Alive(uintptr_t soldier) {
  const uintptr_t table = vtable_probe::TableOf(soldier);
  if (table == kServerSoldier) return true;
  if (table != kServerAiSoldier) return false;
  const uintptr_t spawner = Word(soldier + 0x130);
  if (!IsSpawner(spawner)) return true;   // made some other way: nothing to check him against
  const uintptr_t begin = Word(spawner + 0x250);
  const size_t count = ListCount(spawner);
  for (size_t i = 0; i < count; ++i) {
    if (Word(begin + 8 * i) == soldier) return true;
  }
  return false;
}

bool ServerPosition(uintptr_t soldier, float out[3]) {
  return kinhook::memory::ReadSafe(soldier + 0x240, out, sizeof(float) * 3) && std::isfinite(out[0]);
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
// A state's clip player part: the first of its parts that is one, 0 when it has none.
uintptr_t ClipPartOf(uintptr_t state) {
  const uintptr_t parts = Word(state + 0x80);
  uint32_t count = 0;
  if (!parts || !Read(parts - 4, &count)) return 0;
  for (uint32_t i = 0; i < std::min<uint32_t>(count, 8); ++i) {
    const uintptr_t part = Word(parts + i * 8u);
    if (part && vtable_probe::TableOf(part) == kClipPlayer) return part;
  }
  return 0;
}

constexpr uintptr_t kClipController = 0x14854C688;   // ClipControllerAsset

// The clip a clip player part plays: its ClipControllerAsset, at +0x28 (or +0x48), 0 when none.
uintptr_t ClipControllerOf(uintptr_t part) {
  for (const uintptr_t at : {uintptr_t{0x28}, uintptr_t{0x48}}) {
    const uintptr_t clip = Word(part + at);
    if (clip && vtable_probe::TableOf(clip) == kClipController && Word(clip + 0x40)) return clip;
  }
  return 0;
}

constexpr int kLongestCue = 60 * 600;   // in 60ths: ten minutes

// The clock that stands in a clip player part now.
bool ReadClock(uintptr_t part, CueClock* out) {
  int32_t length = 0, offset = 0;
  uint8_t loop = 0;
  if (!part || vtable_probe::TableOf(part) != kClipPlayer) return false;
  if (!Read(part + 0x70, &length) || !Read(part + 0x74, &offset) || !Read(part + 0x78, &loop)) return false;
  *out = CueClock{length, offset, loop != 0};
  return true;
}

// The clock the level gave a part: what was kept when the stage first wrote it, else what stands
// there. False when it does not read as a cue's clock (a length of up to ten minutes). A part that
// no longer reads as the stage left it was made anew by a level that came since: what was kept of
// it is dropped, and what stands there is that level's own. With g_clock_mutex held, g_mutex not.
bool OwnClockLocked(uintptr_t part, CueClock* out) {
  CueClock now;
  if (!ReadClock(part, &now)) return false;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto kept = g_own_clocks.find(part);
    if (kept != g_own_clocks.end()) {
      if (now == kept->second.last) {
        *out = kept->second.own;
        return true;
      }
      g_own_clocks.erase(kept);
    }
  }
  *out = now;
  return now.length > 0 && now.length <= kLongestCue;
}

bool OwnClock(uintptr_t part, CueClock* out) {
  std::lock_guard<std::mutex> clocks(g_clock_mutex);
  return OwnClockLocked(part, out);
}

// Whether the film can hold the cue at a moment and start it part-way in: it has a clock, begun at
// 0 as every cue of the Prologue's was (one begun elsewhere is left as the level made it).
bool Holdable(uintptr_t part, CueClock* own) { return part && OwnClock(part, own) && own->offset == 0; }

// Writes a part's clock, in the order that never shows a moment neither clock has: a clock that
// holds (no loop) takes the loop flag off first and one that loops puts it on last, and the length
// goes before the start (while start + elapsed is past the length, the length alone says the moment).
bool WriteClock(uintptr_t part, const CueClock& clock) {
  if (!part || vtable_probe::TableOf(part) != kClipPlayer) return false;
  const int32_t length = clock.length, offset = clock.offset;
  const uint8_t loop = clock.loops ? 1 : 0;
  bool ok = true;
  if (!clock.loops) ok = WriteFast(part + 0x78, &loop, sizeof(loop)) && ok;
  ok = WriteFast(part + 0x70, &length, sizeof(length)) && ok;
  ok = WriteFast(part + 0x74, &offset, sizeof(offset)) && ok;
  if (clock.loops) ok = WriteFast(part + 0x78, &loop, sizeof(loop)) && ok;
  return ok;
}

// A clip's own time scale, the float at +0x50 of its ClipControllerAsset (1 on every clip read so
// far): a 60th of the cue's clock shows that much of the clip. The film cuts a 60th into parts with it
// while it poses a slowed cue (core/performance PoseSubsteps): measured live 2026-12-08 on the back
// flinch, at 0.5 a pose at 40 was the pose at 20 at 1, and 41 one between 20 and 21. The clip is
// the level's, shared by every copy of the cue; what the level gave it is written down the first time
// and put back when no soldier of the film's is at a part that plays it (TidyClocks), and on unload.
// Clip -> its own scale; under g_clock_mutex.
constexpr uintptr_t kClipScale = 0x50;
std::map<uintptr_t, float> g_own_scales;

// Cuts a 60th of `clip` (a ClipControllerAsset) into `substeps` parts (1: as the level made it).
// With g_clock_mutex held. False when its scale does not read as one.
bool CutClipAssetLocked(uintptr_t clip, int substeps) {
  float now = 0;
  if (!clip || !Read(clip + kClipScale, &now) || !(now > 0.001f) || now > 16.0f) return false;
  const auto kept = g_own_scales.find(clip);
  const float own = kept != g_own_scales.end() ? kept->second : now;
  const float want = own / static_cast<float>(std::clamp(substeps, 1, kMostPoseSubsteps));
  if (now == want) return true;
  if (kept == g_own_scales.end()) g_own_scales[clip] = now;
  return WriteFast(clip + kClipScale, &want, sizeof(want));
}

// Cuts a 60th of the clip the part plays into `substeps` parts (1: as the level made it). With
// g_clock_mutex held. False when the part has no clip of its own or its scale does not read as one.
bool CutClipLocked(uintptr_t part, int substeps) {
  return CutClipAssetLocked(part ? ClipControllerOf(part) : 0, substeps);
}

// A clip of the browser's is played through a cue of the level's, its host (core/clip_swap.h): the
// clip is written into the host's clip player part (+0x28) in place of the cue's own, around a parked
// clock. Part -> the level's own clip and clock, and the clip in it now; under g_clock_mutex. While a
// part is swapped, what g_own_clocks keeps as its own is the clip's clock (its length, its loop), so
// that holding, scrubbing and running go as for a cue; the level's is here, and goes back with the clip.
SwapLedger g_swaps;
// Swapped parts nobody is at that keep their clip while the last soldier at it blends out (TidyClocks);
// under g_clock_mutex.
Lingering g_lingering;

// Puts `to` at the part's +0x28 where `expect` stands, in one interlocked step: the engine reads it
// from its own threads. Nothing in here that needs unwinding (__try).
bool ExchangeClip(uintptr_t part, uint64_t expect, uint64_t to) {
  if (part % 8 != 0) return false;
  __try {
    volatile __int64* word = reinterpret_cast<volatile __int64*>(part + 0x28);
    const __int64 was = _InterlockedCompareExchange64(word, static_cast<__int64>(to), static_cast<__int64>(expect));
    return static_cast<uint64_t>(was) == expect;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// Carries out a swap's writes (core/clip_swap SwapWrites) on a part that is a clip player, each
// clip written checked to be a clip. False at the first that fails: the rest are not written.
bool ApplyWrites(uintptr_t part, const std::vector<PartWrite>& writes) {
  if (!part || vtable_probe::TableOf(part) != kClipPlayer) return false;
  for (const PartWrite& write : writes) {
    bool ok = false;
    switch (write.field) {
      case PartWrite::Field::Loop: {
        const uint8_t loop = write.value ? 1 : 0;
        ok = WriteFast(part + 0x78, &loop, sizeof(loop));
        break;
      }
      case PartWrite::Field::Offset: {
        const int32_t offset = static_cast<int32_t>(write.value);
        ok = WriteFast(part + 0x74, &offset, sizeof(offset));
        break;
      }
      case PartWrite::Field::Length: {
        const int32_t length = static_cast<int32_t>(write.value);
        ok = WriteFast(part + 0x70, &length, sizeof(length));
        break;
      }
      case PartWrite::Field::Clip: {
        const uintptr_t clip = static_cast<uintptr_t>(write.value);
        ok = vtable_probe::TableOf(clip) == kClipController && Word(clip + 0x40) &&
             ExchangeClip(part, write.expect, static_cast<uint64_t>(write.value));
        break;
      }
    }
    if (!ok) return false;
  }
  return true;
}

// Gives a swapped part the level's clip and clock back: park, the clip back by compare-exchange, the
// level's clock. Only where it still plays the clip swapped in: a part that plays another was made
// anew by a level that came since, and is that level's. With g_clock_mutex held.
void PutBackLocked(uintptr_t part) {
  const SwapLedger::Swap* swap = g_swaps.Find(part);
  if (!swap) return;
  std::vector<PartWrite> writes;
  const uintptr_t now = vtable_probe::TableOf(part) == kClipPlayer ? Word(part + 0x28) : 0;
  if (!g_swaps.PlanPutBack(part, now, &writes)) {
    log::Line("stage: a cue's part %p plays another clip than the one put in it: left as it is", reinterpret_cast<void*>(part));
  } else if (!ApplyWrites(part, writes)) {
    log::Line("stage: the clip of a cue's part %p could not be put back", reinterpret_cast<void*>(part));
  } else {
    log::Line("stage: a cue's part %p plays its own clip again", reinterpret_cast<void*>(part));
  }
  g_swaps.Forget(part);
  g_lingering.Forget(part);
}

// The clip a cue's part plays as the level made it, and the level's clock of it: what the ledger
// kept of a part a clip of the browser's is swapped into. With g_clock_mutex held.
uintptr_t LevelClipLocked(uintptr_t part) {
  if (const SwapLedger::Swap* swap = g_swaps.Find(part)) return static_cast<uintptr_t>(swap->own_clip);
  return ClipControllerOf(part);
}
bool LevelClockLocked(uintptr_t part, CueClock* out) {
  if (const SwapLedger::Swap* swap = g_swaps.Find(part)) {
    *out = swap->own_clock;
    return true;
  }
  return OwnClockLocked(part, out);
}
bool LevelClock(uintptr_t part, CueClock* out) {
  std::lock_guard<std::mutex> clocks(g_clock_mutex);
  return LevelClockLocked(part, out);
}

// Gives a part a clock of the film's. What the level gave it is written down the first time.
bool SetClock(uintptr_t part, const CueClock& clock) {
  std::lock_guard<std::mutex> clocks(g_clock_mutex);
  CueClock own;
  if (!OwnClockLocked(part, &own) || !WriteClock(part, clock)) return false;
  std::lock_guard<std::mutex> lock(g_mutex);
  g_own_clocks[part] = KeptClock{own, clock};
  return true;
}

// Puts back what the level gave every part that no soldier of the film's is at any more. Only
// where the part still reads as the stage left it: one made anew since is its level's.
void TidyClocks() {
  // A part with a clip of the browser's in it that the last soldier left keeps the clip, held where it
  // was, while his state blends out (core/clip_swap Lingering): how long, by the world as it is now.
  const world_time::State world = world_time::Get();
  const double linger = LingerSeconds(world.found ? world.value : 1.0f, world.frozen);
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  std::lock_guard<std::mutex> clocks(g_clock_mutex);
  std::vector<std::pair<uintptr_t, KeptClock>> free;
  std::vector<uintptr_t> swapped;   // parts with a clip of the browser's in them that nobody is at
  std::vector<uintptr_t> keeping;   // parts someone is at, or that keep their clip a while yet
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto used = [&](uintptr_t part) {
      const bool at_it = std::any_of(g_roles.begin(), g_roles.end(), [&](const auto& role) { return role.second.part == part; });
      if (at_it) g_lingering.Used(part);
      return at_it;
    };
    // Not on unload: everything is the level's again at once.
    const auto lingers = [&](uintptr_t part) {
      return !g_leaving && g_swaps.Find(part) && g_lingering.Keeps(part, seconds, linger);
    };
    for (auto it = g_own_clocks.begin(); it != g_own_clocks.end();) {
      const uintptr_t part = it->first;
      if (used(part) || lingers(part)) {
        keeping.push_back(part);
        ++it;
        continue;
      }
      free.emplace_back(part, it->second);
      it = g_own_clocks.erase(it);
    }
    for (const uint64_t part : g_swaps.Parts()) {
      const uintptr_t at = static_cast<uintptr_t>(part);
      if (used(at) || lingers(at)) {
        keeping.push_back(at);
      } else {
        swapped.push_back(at);
      }
    }
  }
  // A swapped part gets the level's clip back, and its clock with it.
  for (const uintptr_t part : swapped) PutBackLocked(part);
  for (const auto& [part, kept] : free) {
    if (std::find(swapped.begin(), swapped.end(), part) != swapped.end()) continue;
    CueClock now;
    if (ReadClock(part, &now) && now == kept.last && !WriteClock(part, kept.own)) {
      log::Line("stage: the clock of a cue's part %p could not be put back", reinterpret_cast<void*>(part));
    }
  }
  // And the scale of every clip no part of the film's plays any more (one that keeps its clip a while
  // yet keeps the scale it was posed at with it).
  std::vector<uintptr_t> playing = keeping;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const auto& [soldier, role] : g_roles) playing.push_back(role.part);
  }
  std::vector<uintptr_t> clips;
  for (uintptr_t part : playing) {
    if (const uintptr_t clip = ClipControllerOf(part)) clips.push_back(clip);
  }
  for (auto it = g_own_scales.begin(); it != g_own_scales.end();) {
    if (std::find(clips.begin(), clips.end(), it->first) != clips.end()) {
      ++it;
      continue;
    }
    float now = 0;
    if (vtable_probe::TableOf(it->first) == kClipController && Read(it->first + kClipScale, &now) && now != it->second &&
        !kinhook::memory::WriteSafe(it->first + kClipScale, &it->second, sizeof(float))) {
      log::Line("stage: the time scale of a clip %p could not be put back", reinterpret_cast<void*>(it->first));
    }
    it = g_own_scales.erase(it);
  }
}

// A part is to run as the level made it: its own clock again, unless a soldier of the film's other
// than `except` runs under a clock set ahead (he is left his; `except` then starts as far in).
void LetRun(uintptr_t part, uintptr_t except) {
  std::lock_guard<std::mutex> clocks(g_clock_mutex);
  KeptClock kept;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto found = g_own_clocks.find(part);
    if (found == g_own_clocks.end()) return;   // never written: it is as the level gave it
    for (const auto& [soldier, role] : g_roles) {
      if (role.part == part && soldier != except && !role.posed) return;
    }
    kept = found->second;
  }
  CueClock now;
  const bool ours = ReadClock(part, &now) && now == kept.last;
  const bool written = ours && WriteClock(part, kept.own);
  std::lock_guard<std::mutex> lock(g_mutex);
  if (written) {
    g_own_clocks[part].last = kept.own;
  } else if (!ours) {
    g_own_clocks.erase(part);
  }
}

void StateLength(uintptr_t state, float* seconds, bool* loops) {
  *seconds = 0;
  *loops = true;   // not known: taken to play until it is stopped
  // The level's own clock, also while the film holds the cue at a moment of its own or plays a clip
  // of the browser's through it.
  CueClock own;
  const uintptr_t part = ClipPartOf(state);
  if (!part || !LevelClock(part, &own)) return;
  *seconds = static_cast<float>(own.length) / 60.0f;
  *loops = own.loops;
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

// Whether he has his weapon in his hands: the client soldier's weapons component ([+0x1700]) keeps
// a byte at +0x81 that is 1 while it is put away. Measured live 2026-12-07 on 19 soldiers against
// their pictures: 0 on the seven who held a rifle, 1 on the twelve whose hands were empty (the
// rifle on their back). False when it cannot be read.
bool ClientArmed(uintptr_t client_soldier, bool* armed) {
  const uintptr_t weapons = Word(client_soldier + 0x1700);
  uint8_t away = 0;
  if (!weapons || !Read(weapons + 0x81, &away) || away > 1) return false;
  *armed = away == 0;
  return true;
}

// The character a client soldier was built as: a pointer to his definition (table kCharacter, the
// CD_* assets) at +0x60 of one of his components (table kCharacterComponent; his components are
// listed at [+0x68] as a server soldier's are). Read live 2026-12-07 on six soldiers made of six
// kits: the component was the second of 49 each time, inside the soldier's own memory (at +0x22F0
// or +0x4660) or apart from it, and the character one of the kit's every time (CD_TRT6053BELT_M
// for the enemies' recon kit, CD_CHA6007ROOK for the squad's). 0 when none is read.
uintptr_t CharacterOf(uintptr_t client_soldier) {
  const uintptr_t list = client_soldier ? Word(client_soldier + 0x68) : 0;
  uint8_t count = 0;
  if (!list || !Read(list + 8, &count)) return 0;
  for (uint8_t i = 0; i < count; ++i) {
    const uintptr_t component = Word(list + 0x10 + i * 0x20u + 0x10);
    if (!component || Word(component) != kCharacterComponent) continue;
    const uintptr_t character = Word(component + 0x60);
    return character && Word(character) == kCharacter ? character : 0;
  }
  return 0;
}

// Whether a client soldier is of a kit: his character is the kit's own ([kit+0x50]) or one of its
// list ([kit+0x90], pointers, their count in the four bytes before them). Read live 2026-12-07 on
// the 27 kits the Prologue has loaded: the enemies' and friendlies' kits have a list (64, 4 or 2),
// the named squad's kits their one character, and five kits none at all (the multiplayer game's
// four and one of a cinematic's): of those nothing can be said.
enum class OfKit { NotKnown, Yes, No };
OfKit IsOfKit(uintptr_t kit, uintptr_t client_soldier) {
  if (!kit || Word(kit) != kKit) return OfKit::NotKnown;
  const uintptr_t first = Word(kit + 0x50), list = Word(kit + 0x90);
  uint32_t count = 0;
  if (list && (!Read(list - 4, &count) || count > 256)) count = 0;
  if (!first && count == 0) return OfKit::NotKnown;
  const uintptr_t character = CharacterOf(client_soldier);
  if (!character) return OfKit::NotKnown;
  if (character == first) return OfKit::Yes;
  for (uint32_t i = 0; i < count; ++i) {
    if (Word(list + 8 * i) == character) return OfKit::Yes;
  }
  return OfKit::No;
}

// What the level's own soldiers say of their spawners (further down, with the spawners).
void Learn();
// The keeper looks after every soldier the stage made, kept on a mark or not (further down).
void StartKeeper();

void Scan() {
  const auto started = std::chrono::steady_clock::now();
  std::string error;
  // The level's cues are read from its PlayMotionMachineExternalStateEntity objects and from the
  // data of such entities by itself: the data stays loaded with the level when the entities go
  // (measured live 2026-12-07 in the Prologue: with every AI soldier taken away 6 of 44 entities
  // were left, and all 30 data objects with their states).
  // And the level's vehicle spawners and spline followers (5 and 6), for the vehicles: one scan
  // reads memory once for every value.
  // And the level's fenced areas (7), for plugin/mission_area.
  const std::vector<std::string> values = {"0x148643910", "0x1489A7080", "0x1488B2298", "0x1488BAA98",
                                           "0x148643230", "0x148610108", "0x1486237F8", "0x1485D8948"};
  {
    // Where each spawner takes its kit from is looked up again: a level that came since may have
    // put another spawner where one stood.
    std::lock_guard<std::mutex> lock(g_records_mutex);
    g_kit_records.clear();
  }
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
  std::vector<uintptr_t> spawners;
  std::vector<uintptr_t> vehicle_spawners;
  std::vector<uintptr_t> followers;
  std::vector<Cue> cues;
  std::vector<Cue> extra_hosts;
  size_t warping = 0;
  for (size_t v = 0; v < values.size(); ++v) {
    std::vector<uintptr_t> hits;
    size_t total = 0;
    if (!seek::Hits(values[v], seek::kMaxHits, &hits, &total)) continue;
    if (v == 7) {
      mission_area::Found(hits);   // it checks each hit itself
      continue;
    }
    for (uintptr_t hit : hits) {
      if (v < 2) {
        if (Alive(hit)) soldiers.push_back(hit);
        continue;
      }
      if (v == 4) {
        if (IsSpawner(hit)) spawners.push_back(hit);
        continue;
      }
      if (v == 5 || v == 6) {
        // A hit is any word that holds the value, so its table alone says nothing: a copy on a thread's
        // stack, an entity's memory left behind with its sub-level. What follows it must read as the
        // entity's own too (IsVehicleSpawner, IsSplineFollower).
        if (v == 5 ? IsVehicleSpawner(hit) : IsSplineFollower(hit)) (v == 5 ? vehicle_spawners : followers).push_back(hit);
        continue;
      }
      // An entity keeps its data at +0x38; a hit on the data's table is the data.
      if (Word(hit) != (v == 2 ? kPlayMmEntity : kPlayMmData)) continue;
      const uintptr_t data = v == 2 ? Word(hit + 0x38) : hit;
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
        // A filtered cue whose state contains ONLY a single ClipPlayer part (no WarpPart) can
        // safely host custom browser clips as an overflow host without warping the soldier.
        const uintptr_t parts_arr = Word(state + 0x80);
        uint32_t part_count = 0;
        if (parts_arr && Read(parts_arr - 4, &part_count) && part_count == 1 && ClipPartOf(state) != 0 &&
            std::none_of(extra_hosts.begin(), extra_hosts.end(), [&](const Cue& c) { return c.state == state; })) {
          extra_hosts.push_back(cue);
        }
        continue;
      }
      cues.push_back(cue);
    }
  }
  std::sort(cues.begin(), cues.end(), [](const Cue& a, const Cue& b) { return a.name < b.name; });
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  // Snapshot prior state briefly, then perform all guarded memory checks OUTSIDE g_mutex so
  // stage::Get() on the game's render/tick thread never stalls behind KitRecordOf/FamilyOf scans.
  std::vector<Made> made_snap;
  std::vector<uintptr_t> old_spawners, old_vehicle_spawners, old_followers;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    made_snap = g_made;
    old_spawners = g_spawners;
    old_vehicle_spawners = g_vehicle_spawners;
    old_followers = g_followers;
  }
  for (const Made& made : made_snap) {
    if (Alive(made.server_soldier) &&
        std::find(soldiers.begin(), soldiers.end(), made.server_soldier) == soldiers.end()) {
      soldiers.push_back(made.server_soldier);
    }
  }
  for (uintptr_t soldier : soldiers) spawners.push_back(Word(soldier + 0x130));
  spawners.insert(spawners.end(), old_spawners.begin(), old_spawners.end());
  std::vector<uintptr_t> valid_spawners;
  for (uintptr_t spawner : spawners) {
    if (IsSpawner(spawner) &&
        std::find(valid_spawners.begin(), valid_spawners.end(), spawner) == valid_spawners.end()) {
      valid_spawners.push_back(spawner);
    }
  }
  std::sort(valid_spawners.begin(), valid_spawners.end());
  std::set<uintptr_t> families;
  for (uintptr_t spawner : valid_spawners) families.insert(FamilyOf(spawner));
  std::vector<uintptr_t> kept_spawners, kept_followers;
  for (uintptr_t one : old_vehicle_spawners) {
    if (IsVehicleSpawner(one)) kept_spawners.push_back(one);
  }
  for (uintptr_t one : old_followers) {
    if (IsSplineFollower(one)) kept_followers.push_back(one);
  }
  {
  std::lock_guard<std::mutex> lock(g_mutex);
  // Also preserve any soldier made during the brief window between snapshot and commit.
  for (const Made& made : g_made) {
    if (made.server_soldier &&
        std::find(soldiers.begin(), soldiers.end(), made.server_soldier) == soldiers.end()) {
      soldiers.push_back(made.server_soldier);
    }
  }
  g_soldiers = std::move(soldiers);
  for (auto it = g_pairs.begin(); it != g_pairs.end();) {
    const bool found = std::find(g_soldiers.begin(), g_soldiers.end(), it->second) != g_soldiers.end();
    it = found ? std::next(it) : g_pairs.erase(it);
  }
  g_spawners = std::move(valid_spawners);
  for (auto it = g_arms.begin(); it != g_arms.end();) {
    it = families.count(it->first) ? std::next(it) : g_arms.erase(it);
  }
  for (auto it = g_kits.begin(); it != g_kits.end();) {
    it = families.count(it->first) ? std::next(it) : g_kits.erase(it);
  }
  for (auto it = g_walks.begin(); it != g_walks.end();) {
    it = std::binary_search(g_spawners.begin(), g_spawners.end(), *it) ? std::next(it) : g_walks.erase(it);
  }
  g_cues = std::move(cues);
  g_extra_hosts = std::move(extra_hosts);
  std::set<uintptr_t> unique_parts;
  for (const Cue& c : g_cues) {
    if (const uintptr_t p = ClipPartOf(c.state)) unique_parts.insert(p);
  }
  for (const Cue& c : g_extra_hosts) {
    if (const uintptr_t p = ClipPartOf(c.state)) unique_parts.insert(p);
  }
  g_vehicle_spawners = MergeScanned(std::move(vehicle_spawners), kept_spawners);
  g_followers = MergeScanned(std::move(followers), kept_followers);
  g_status.ready = true;
  g_scanned_at = std::chrono::steady_clock::now();
  g_status.soldiers = g_soldiers.size();
  g_status.cues = g_cues.size();
  g_status.warping = warping;
  g_status.host_pool = unique_parts.size();
  g_status.seconds = seconds;
  g_status.error.clear();
  g_status.spawners = g_spawners.size();
  log::Line("stage: %zu server soldiers, %zu spawners, %zu cues (%zu clip hosts) in %.1f s", g_status.soldiers,
            g_spawners.size(), g_status.cues, g_status.host_pool, seconds);
  }
  Learn();
  // The scan is over only now. Refresh joins the thread before it under g_mutex, and Learn takes
  // that lock: a scan said to be over before Learn let a Refresh in that waited for Learn, which
  // waited for it (found in the audit of 2026-12-09; it would have frozen the game's thread that
  // asked, the Stage page's Refresh among them). After this the thread takes the lock no more.
  std::lock_guard<std::mutex> lock(g_mutex);
  g_status.scanning = false;
  ++g_status.readings;
}

// One call into the game at a time: the editor's requests, the keeper of the marks and the making
// of soldiers share the game's server thread.
std::mutex g_call_mutex;
// The spawner whose update answered last (OnSpawner), and where its search goes on; under
// g_call_mutex.
uintptr_t g_pump = 0;
size_t g_pump_turn = 0;

enum class Called { Done, TimedOut, Failed };

// Runs function(args) where the game itself passes `slot` of `object`'s table, on the game's own
// thread. The object gets a table probe for it (vtable_probe.h); one put on for a call that did not
// run comes off again unless `keep_probe`. With g_call_mutex held. A call that timed out was
// withdrawn: it does not run later.
Called CallOn(uintptr_t object, uint32_t slot, uintptr_t function, const uint64_t args[4], uint32_t timeout_ms,
              bool keep_probe, std::string* error, uint64_t* result = nullptr) {
  // A frozen world's AI does not run: it takes a breath for the call (world_time.h).
  world_time::Breathe(static_cast<int>(timeout_ms) + 200);
  struct Settled {
    ~Settled() { world_time::Settle(250); }
  } settled;
  bool added = false;
  if (!vtable_probe::Has(object)) {
    uint32_t watched = 0;
    if (!vtable_probe::Add(object, 0, error, &watched)) return Called::Failed;
    added = true;
    if (watched <= slot) {
      std::string ignored;
      vtable_probe::Remove(object, &ignored);
      *error = "its table is shorter than the slot asked for";
      return Called::Failed;
    }
  }
  uint64_t value = 0;
  uint32_t fault = 0;
  uint32_t thread = 0;
  const safe_point::CallStatus status = vtable_probe::Call(object, slot, function, args, timeout_ms, &value, &fault, &thread);
  if (status == safe_point::CallStatus::Done) {
    if (result) *result = value;
    return Called::Done;
  }
  if (added && !keep_probe) {
    std::string ignored;
    vtable_probe::Remove(object, &ignored);
  }
  if (status == safe_point::CallStatus::TimedOut) return Called::TimedOut;
  if (status == safe_point::CallStatus::Faulted) {
    char text[96];
    std::snprintf(text, sizeof(text), "the game's code faulted (0x%08X) and was stopped", fault);
    *error = text;
  } else {
    *error = "no call point";
  }
  return Called::Failed;
}

// Runs function(args) on the brain's own update. The brain gets a table probe the first time.
// `result`: what the function returned (rax).
bool OnBrain(uintptr_t brain, uintptr_t function, const uint64_t args[4], std::string* error, uint64_t* result = nullptr) {
  std::lock_guard<std::mutex> lock(g_call_mutex);
  // Only of a soldier who lives and whom the stage knows. One taken away is forgotten under this
  // mutex before he goes (Unspawn), so nothing is asked of a brain that is being destroyed.
  const uintptr_t owner = vtable_probe::TableOf(brain) == kBrain ? Word(brain + 0x18) : 0;
  bool known = false;
  if (owner > kOwnerOffset) {
    const uintptr_t soldier = owner - kOwnerOffset;
    {
      std::lock_guard<std::mutex> inner(g_mutex);
      known = std::find(g_soldiers.begin(), g_soldiers.end(), soldier) != g_soldiers.end();
    }
    known = known && Alive(soldier);
  }
  if (!known) {
    *error = "he is no longer in the level";
    return false;
  }
  switch (CallOn(brain, kBrainUpdateSlot, function, args, kCallTimeoutMs, true, error, result)) {
    case Called::Done:
      return true;
    case Called::TimedOut:
      *error = "his brain did not run within 3 s (the world may be frozen): nothing was done";
      return false;
    default:
      return false;
  }
}

// Runs function(args) on a character spawner's own update (slot 11), on the server's thread.
// Measured live 2026-12-07 in the Prologue: the squad's four spawners pass that slot 30 times a
// second with or without soldiers, in a frozen world too; an ambient one passes it only while it
// has a soldier, and a call handed to an empty one never runs. Any spawner's update will do: a
// Spawn event for an empty ambient spawner sent from another's update made its soldier 0.6 s
// later, and Unspawn works the same way. So the one that answered last is asked first, then
// `first`, then those that have soldiers, then the others in turn.
bool OnSpawner(uintptr_t first, uintptr_t function, const uint64_t args[4], std::string* error,
               uint64_t* result = nullptr) {
  std::vector<uintptr_t> known;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    known = g_spawners;
  }
  std::lock_guard<std::mutex> lock(g_call_mutex);
  std::vector<uintptr_t> order;
  const auto add = [&](uintptr_t one) {
    if (one && IsSpawner(one) && std::find(order.begin(), order.end(), one) == order.end()) order.push_back(one);
  };
  add(g_pump);
  add(first);
  for (uintptr_t one : known) {
    if (ListCount(one) > 0) add(one);
  }
  for (size_t i = 0; i < known.size(); ++i) add(known[(i + g_pump_turn) % known.size()]);
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(kCallTimeoutMs);
  for (uintptr_t one : order) {
    if (g_stop || std::chrono::steady_clock::now() > until) break;
    const bool pump = one == g_pump;
    switch (CallOn(one, kSpawnerUpdateSlot, function, args, pump ? 1000 : kPumpTimeoutMs, false, error, result)) {
      case Called::Done:
        g_pump = one;
        return true;
      case Called::Failed:
        return false;
      case Called::TimedOut:
        if (pump) g_pump = 0;
        ++g_pump_turn;
        break;
    }
  }
  *error = order.empty() ? "this level has no spawner of AI soldiers"
                         : "none of the level's spawners is being updated: nothing was done";
  return false;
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

using TeleportFn = void (*)(uintptr_t, const float*, uint8_t, uint64_t);
kinhook::hooks::InlineHook g_teleport_hook;
std::atomic<uintptr_t> g_teleport_orig{0};
std::array<std::atomic<uintptr_t>, 64> g_guarded_soldiers{};
std::atomic<uint64_t> g_blocked_teleports{0};

void GuardServerSoldier(uintptr_t server_soldier) {
  if (!server_soldier) return;
  for (auto& slot : g_guarded_soldiers) {
    if (slot.load(std::memory_order_relaxed) == server_soldier) return;
  }
  for (auto& slot : g_guarded_soldiers) {
    uintptr_t empty = 0;
    if (slot.compare_exchange_strong(empty, server_soldier, std::memory_order_acq_rel)) return;
  }
}

bool IsGuardedSoldier(uintptr_t server_soldier) {
  if (!server_soldier) return false;
  for (const auto& slot : g_guarded_soldiers) {
    if (slot.load(std::memory_order_acquire) == server_soldier) return true;
  }
  return false;
}

void UnguardServerSoldier(uintptr_t server_soldier) {
  if (!server_soldier) return;
  for (auto& slot : g_guarded_soldiers) {
    uintptr_t cur = server_soldier;
    slot.compare_exchange_strong(cur, 0, std::memory_order_acq_rel);
  }
}

void ClearGuardedSoldiers() {
  for (auto& slot : g_guarded_soldiers) slot.store(0, std::memory_order_release);
}

void DetourTeleport(uintptr_t soldier, const float* transform, uint8_t flag, uint64_t r9) {
  const uintptr_t orig = g_teleport_orig.load(std::memory_order_acquire);
  if (!g_leaving && IsGuardedSoldier(soldier)) {
    const uint64_t count = g_blocked_teleports.fetch_add(1, std::memory_order_relaxed) + 1;
    static std::atomic<int64_t> last_log_ns{0};
    const int64_t now_ns = std::chrono::steady_clock::now().time_since_epoch().count();
    int64_t prev = last_log_ns.load(std::memory_order_relaxed);
    if (count <= 2 || (now_ns - prev > 60'000'000'000LL && last_log_ns.compare_exchange_strong(prev, now_ns))) {
      float tx = 0, ty = 0, tz = 0;
      if (transform) {
        tx = transform[12];
        ty = transform[13];
        tz = transform[14];
      }
      log::Line("stage: blocked game teleport #%llu of %p to (%.2f, %.2f, %.2f) from %p",
                static_cast<unsigned long long>(count), reinterpret_cast<void*>(soldier), tx, ty, tz,
                _ReturnAddress());
    }
    return;
  }
  if (orig) reinterpret_cast<TeleportFn>(orig)(soldier, transform, flag, r9);
}

std::mutex g_teleport_install_mutex;
std::atomic<int64_t> g_teleport_retry_ns{0};

void InstallTeleportGuard() {
  std::lock_guard<std::mutex> lock(g_teleport_install_mutex);
  if (g_leaving || g_teleport_orig.load(std::memory_order_acquire) != 0) return;
  kinhook::hooks::InlineHookConfig config;
  config.name = "ServerSoldier::Teleport";
  config.target = kTeleport;
  config.detour = reinterpret_cast<uintptr_t>(&DetourTeleport);
  // A replacement can start while the previous copy is still draining. Its trampoline
  // belongs to that copy and will disappear when it unloads.
  config.foreign_policy = kinhook::ForeignHookPolicy::FailClosed;
  // 0x14502C0D0 begins with a clean 15-byte straight-line prologue (no branches or RIP-relative ops).
  // Allow a 14-byte absolute jump fallback when Frostbite fills the +-2 GB region around bf6.exe
  // (otherwise Install failed with StatusCode::AllocationFailed = code 9 on 2 of 3 loads).
  config.allow_far_patch = true;
  const kinhook::Status st = g_teleport_hook.Install(config);
  if (st) {
    g_teleport_orig.store(reinterpret_cast<uintptr_t>(g_teleport_hook.Original<TeleportFn>()),
                          std::memory_order_release);
    log::Line("stage: teleport guard installed at 0x%llX", static_cast<unsigned long long>(kTeleport));
  } else {
    log::Line("stage: teleport guard not installed (code %d)", static_cast<int>(st.code));
  }
}

// Retries installing the teleport guard after a hot-swap once the previous DLL has drained and
// released kTeleport (throttled to twice a second).
void EnsureTeleportGuard() {
  if (!g_supported || g_leaving || g_teleport_orig.load(std::memory_order_acquire) != 0) return;
  const int64_t now_ns = std::chrono::steady_clock::now().time_since_epoch().count();
  int64_t prev = g_teleport_retry_ns.load(std::memory_order_relaxed);
  if (now_ns - prev < 500'000'000LL) return;
  if (!g_teleport_retry_ns.compare_exchange_strong(prev, now_ns)) return;
  InstallTeleportGuard();
}

bool RemoveTeleportGuard() {
  std::lock_guard<std::mutex> install_lock(g_teleport_install_mutex);
  std::lock_guard<std::mutex> lock(g_mutex);
  ClearGuardedSoldiers();
  if (g_teleport_orig.load(std::memory_order_acquire) != 0) {
    const kinhook::Status status = g_teleport_hook.Remove(100);
    if (!status) {
      log::Line("stage: teleport guard did not drain (code %d)", static_cast<int>(status.code));
      return false;
    }
    g_teleport_orig.store(0, std::memory_order_release);
  }
  return true;
}

}  // namespace

void Init(bool supported_build) {
  g_supported = supported_build;
  if (supported_build) InstallTeleportGuard();
}

bool Refresh(std::string* error) {
  if (!g_supported) {
    *error = "not the supported build";
    return false;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_leaving) {
    *error = "the stage is shutting down";
    return false;
  }
  if (g_status.scanning) {
    *error = "a scan is running";
    return false;
  }
  if (seek::Get().scanning) {
    *error = "another scan (seek) is running";
    return false;
  }
  // The scan before said it was over as its last use of g_mutex (Scan), so this join cannot wait for
  // a thread that waits for the lock.
  if (g_worker.joinable()) g_worker.join();
  g_status.scanning = true;
  g_stop = false;
  g_worker = std::thread(Scan);
  return true;
}

Status Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  Status out = g_status;
  if (out.ready) out.age = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_scanned_at).count();
  return out;
}

std::vector<Cue> Cues() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_cues;
}

uintptr_t ServerOf(uintptr_t client_soldier) {
  actors::Actor actor;
  if (!actors::Find(client_soldier, &actor)) return 0;
  // A soldier the stage made is his own server's and no other's (core/cast PairServer): pairing
  // by position once crossed two made from one spawner (2026-12-08), and the keeper and the cues
  // went to the spare while the actor's own soldier was taken 150 m away by the level.
  std::vector<uintptr_t> soldiers;
  std::map<uint64_t, uint64_t> pairs;
  std::vector<MadePair> made;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    soldiers = g_soldiers;
    for (const auto& [client, server] : g_pairs) pairs[client] = server;
    for (const Made& one : g_made) {
      if (one.client_soldier && one.server_soldier) made.push_back({one.client_soldier, one.server_soldier});
    }
  }
  for (const MadePair& pair : made) {
    if (pair.server && std::find(soldiers.begin(), soldiers.end(), pair.server) == soldiers.end()) {
      soldiers.push_back(static_cast<uintptr_t>(pair.server));
    }
  }
  std::vector<ServerAt> servers;
  for (uintptr_t soldier : soldiers) {
    ServerAt at;
    if (!IsServerSoldier(soldier) || !ServerPosition(soldier, at.position)) continue;
    at.id = soldier;
    servers.push_back(at);
  }
  const uintptr_t best =
      static_cast<uintptr_t>(PairServer(client_soldier, actor.position, made, pairs, servers, kPairDistance));
  const auto was = pairs.find(client_soldier);
  const uintptr_t before = was == pairs.end() ? 0 : static_cast<uintptr_t>(was->second);
  if (best != before) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (best) {
      g_pairs[client_soldier] = best;
    } else {
      g_pairs.erase(client_soldier);
    }
    // A first pair is every level soldier's; a pair that changes is worth a line.
    if (before) {
      const bool own = std::any_of(made.begin(), made.end(), [&](const MadePair& m) { return m.client == client_soldier; });
      log::Line("stage: client soldier %p is server %p now (was %p)%s", reinterpret_cast<void*>(client_soldier),
                reinterpret_cast<void*>(best), reinterpret_cast<void*>(before), own ? ", as the stage made him" : ", by position");
    }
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
  const uintptr_t orig = g_teleport_orig.load(std::memory_order_acquire);
  const bool ok = OnBrain(brain, orig ? orig : kTeleport, args, error);
  scratch_memory::Free(block);
  return ok;
}

// Mark, said in the log or not: the keeper of the marks moves a dragged soldier many times a second.
// The move keeps his facing; with a heading he is turned to it as well (Face).
bool MarkAt(uintptr_t client_soldier, const float position[3], std::string* error, bool logged,
            const float* heading = nullptr) {
  EnsureTeleportGuard();
  Cast cast;
  if (!Resolve(client_soldier, &cast, error)) return false;
  GuardServerSoldier(cast.soldier);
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

// The person's server soldier, 0 with the reason. Paired by position, so an AI soldier standing within
// half a metre could be taken for him: his table says whose he is.
uintptr_t OwnServer(std::string* error) {
  const uintptr_t mine = actors::Mine();
  if (!mine) {
    *error = "the person's soldier is not in the level";
    return 0;
  }
  const uintptr_t own = ServerOf(mine);
  if (!own || vtable_probe::TableOf(own) != kServerSoldier) {
    // Right after a swap the stage has not read the level yet (a scan takes about 9 s): one is
    // started, and the next ask finds him.
    const Status status = Get();
    std::string ignored;
    if (!status.scanning && !status.ready) Refresh(&ignored);
    *error = status.scanning || !status.ready ? "the stage is still reading the level's soldiers: try again in a few seconds"
                                              : "the person's soldier has no server half the stage knows of (stage refresh)";
    return 0;
  }
  return own;
}

}  // namespace

bool CanMoveOwn(std::string* error) { return OwnServer(error) != 0; }

uintptr_t OwnServerSoldier() {
  const uintptr_t mine = actors::Mine();
  if (!mine) return 0;
  const uintptr_t own = ServerOf(mine);
  return own && vtable_probe::TableOf(own) == kServerSoldier ? own : 0;
}

bool MoveOwn(uintptr_t via_client_soldier, const float position[3], float heading, std::string* error) {
  const uintptr_t own = OwnServer(error);
  if (!own) return false;
  Cast via;
  if (!Resolve(via_client_soldier, &via, error)) return false;
  if (!MoveServer(own, via.brain, position, heading, error)) return false;
  log::Line("stage: the person's soldier %p moved to %.2f %.2f %.2f", reinterpret_cast<void*>(own), position[0],
            position[1], position[2]);
  return true;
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
// about the vertical axis and stands where he does: near him, or, with `writing` (its place is to
// be written where he goes), no further than a jump may have left it (core/cast SlotNearEnough).
// Without `upright` any turn will do: a vehicle on a slope may lean.
uintptr_t RotationSlot(uintptr_t soldier, std::string* error, bool writing = false, bool upright = true) {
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
  if (!kinhook::memory::ReadSafe(slots + 32 * static_cast<uintptr_t>(slot_id), value, sizeof(value))) return refuse("unreadable");
  float at[3];
  if (!ServerPosition(soldier, at)) return refuse("no position");
  const float length = value[4] * value[4] + value[5] * value[5] + value[6] * value[6] + value[7] * value[7];
  if (!SlotNearEnough(value, at, writing)) {
    // Where, said with it: the frame buffer read (-1 the fixed one), the slot's place and his.
    char why[192];
    std::snprintf(why, sizeof(why), "it stands elsewhere: frame %d slot at %.2f %.2f %.2f, he at %.2f %.2f %.2f",
                  fixed ? -1 : static_cast<int>(frame), value[0], value[1], value[2], at[0], at[1], at[2]);
    return refuse(why);
  }
  if (std::fabs(length - 1) > 0.01f) return refuse("not a turn");
  if (upright && (std::fabs(value[4]) > 0.05f || std::fabs(value[6]) > 0.05f)) {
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

// Where he aims, for a heading (core/cast AimYaw): the float the game's own getter reads
// (server soldier +0xF00, an object in him, slot 9: `movss xmm0, [rcx+0x684]`). While he plays an
// external state the game sets it from his body every tick; with nothing to play it is his AI's own
// (the yaw plus what the AI steers, and a held AI steers nothing) and his body is turned to it.
// False when what is there now is no such yaw: then nothing is written.
bool StoreAim(uintptr_t soldier, float heading) {
  float now = 0;
  if (!Read(soldier + kAimYawOffset, &now) || !std::isfinite(now) || now < -7.0f || now > 7.0f) return false;
  const float yaw = AimYaw(heading);
  __try {
    *reinterpret_cast<volatile float*>(soldier + kAimYawOffset) = yaw;
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

}  // namespace

uintptr_t MachineSlot(uintptr_t server_entity, bool writing, std::string* error) {
  if (!g_supported) {
    *error = "not the supported build";
    return 0;
  }
  const uintptr_t rotation = RotationSlot(server_entity, error, writing, false);
  return rotation ? rotation - 16 : 0;
}

namespace {

// The game's memory as core/vehicle_spawner.h reads it (ReadVehicleSpawnerWords, ReadSplineFollowerWords).
bool ReadGame(uintptr_t address, void* out, size_t size) {
  return address >= 0x10000 && kinhook::memory::ReadSafe(address, out, size);
}

}  // namespace

bool IsVehicleSpawner(uintptr_t object) {
  VehicleSpawnerWords words;
  return ReadVehicleSpawnerWords(object, &ReadGame, &words) && LooksLikeVehicleSpawner(words);
}

bool IsVehicleSpawnerEntity(uintptr_t object) {
  VehicleSpawnerWords words;
  return ReadVehicleSpawnerWords(object, &ReadGame, &words) && LooksLikeVehicleSpawnerEntity(words);
}

bool IsSplineFollower(uintptr_t object) {
  SplineFollowerWords words;
  return ReadSplineFollowerWords(object, &ReadGame, &words) && LooksLikeSplineFollower(words);
}

std::vector<uintptr_t> VehicleSpawners() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_vehicle_spawners;
}

std::vector<uintptr_t> SplineFollowers() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_followers;
}

bool CallOnServer(uintptr_t function, const uint64_t args[4], uint64_t* result, std::string* error) {
  if (!g_supported) {
    *error = "not the supported build";
    return false;
  }
  if (g_leaving) {
    *error = "the plugin is leaving";
    return false;
  }
  return OnSpawner(0, function, args, error, result);
}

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
  //
  // And a soldier with nothing to play is turned by his AI to where he aims (measured live
  // 2026-12-08 on 22 made soldiers: with only the turn above written, 14 of the 15 whose mailbox
  // was empty were turned back within 0.4 s, by a turn on the spot that stops up to 0.4 rad short;
  // with the aim written he turned to it and stayed). So where he aims is written first, each
  // time: his body and his aim then agree and his AI has nothing to turn.
  const bool frozen = world_time::Get().stopped();
  bool held = false;
  for (int attempt = 0; attempt < kTurnAttempts; ++attempt) {
    world_time::Breathe(400);   // a frozen world's motion machines stand still (world_time.h)
    const uintptr_t rotation = RotationSlot(cast.soldier, error);
    if (!rotation) return false;
    StoreAim(cast.soldier, heading);
    if (!StoreTurn(rotation, q)) {
      *error = "his facing could not be written";
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    float now[4];
    held = kinhook::memory::ReadSafe(rotation, now, sizeof(now)) && HeadingApart(HeadingOfRotation(now), heading) < 0.03f;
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

namespace {

// Turns him at once, for a mark that travels with a cue: written once, nothing waited for. One lost
// to the game's copying of its parameters (see Face) is written again on the keeper's next pass.
bool FaceNow(uintptr_t client_soldier, float heading, std::string* error) {
  Cast cast;
  if (!Resolve(client_soldier, &cast, error)) return false;
  if (!std::isfinite(heading)) {
    *error = "not a heading";
    return false;
  }
  const uintptr_t rotation = RotationSlot(cast.soldier, error);
  if (!rotation) return false;
  float q[4];
  HeadingRotation(heading, q);
  StoreAim(cast.soldier, heading);
  if (!StoreTurn(rotation, q)) {
    *error = "his facing could not be written";
    return false;
  }
  return true;
}

}  // namespace

bool MachinePlace(uintptr_t client_soldier, float out[8], uintptr_t* where, const float* write, std::string* error) {
  Cast cast;
  if (!Resolve(client_soldier, &cast, error)) return false;
  const uintptr_t rotation = RotationSlot(cast.soldier, error, write != nullptr);
  if (!rotation) return false;
  *where = rotation - 16;
  if (write) {
    float place[4];
    if (!kinhook::memory::ReadSafe(rotation - 16, place, sizeof(place))) return false;
    for (int i = 0; i < 3; ++i) place[i] = write[i];
    if (!StoreTurn(rotation - 16, place)) {
      *error = "not written";
      return false;
    }
  }
  if (!kinhook::memory::ReadSafe(rotation - 16, out, sizeof(float) * 8)) {
    *error = "unreadable";
    return false;
  }
  return true;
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

bool CallOnBrain(uintptr_t client_soldier, uintptr_t function, const uint64_t args[4], uint64_t* result, std::string* error) {
  Cast cast;
  if (!Resolve(client_soldier, &cast, error)) return false;
  return OnBrain(cast.brain, function, args, error, result);
}

namespace {

uintptr_t PlayerOf(uintptr_t server_soldier) {
  const uintptr_t component = ComponentOf(server_soldier, kServerMmComponent);
  const uintptr_t player = component ? component + kPlayerFromComponent : 0;
  return player && vtable_probe::TableOf(player) == kMmPlayer ? player : 0;
}

// Asks his motion machine to play a state: the player's slot 7, on his brain's update.
bool PlayState(const Cast& cast, uintptr_t player, const Cue& cue, std::string* error) {
  const uintptr_t machine = Word(player + 0x210);
  if (!machine || Word(cue.state + 0x78) != machine) {
    *error = "that cue belongs to another kind of motion machine, or the level that had it is gone";
    return false;
  }
  // Written down before it is asked for: from the request on it is the stage's own, not the level's.
  uintptr_t before = 0;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    before = g_played[cast.soldier];
    g_played[cast.soldier] = cue.state;
    g_asked_out.erase(cast.soldier);   // what is played now was not asked out yet, whatever was before
  }
  const uint64_t args[4] = {player, cue.state, cue.params, 0};
  const bool ok = OnBrain(cast.brain, kPlay, args, error);
  if (ok) {
    log::Line("stage: cue %s on %p", cue.name.c_str(), reinterpret_cast<void*>(cast.soldier));
  } else {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_played[cast.soldier] = before;
  }
  return ok;
}

// The film no longer has him at a cue; his part's clock is the level's again when nobody else of
// the film's is at it. True when it had him at one.
bool DropRole(uintptr_t client_soldier) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_roles.erase(client_soldier)) return false;
    g_performing.erase(client_soldier);
  }
  TidyClocks();
  return true;
}

// For a play that is not the film's (a cue by hand, the flinch that frees a soldier): the copy
// asked for, unless soldiers of the film's are at it and the level has another copy of that cue,
// for the same kind of motion machine, that none is at.
Cue CopyTheFilmIsNotAt(const Cue& asked) {
  const uintptr_t machine = Word(asked.state + 0x78);
  std::lock_guard<std::mutex> lock(g_mutex);
  const auto taken = [&](uintptr_t state) {
    return std::any_of(g_roles.begin(), g_roles.end(), [&](const auto& role) { return role.second.state == state; });
  };
  if (!taken(asked.state)) return asked;
  for (const Cue& cue : g_cues) {
    if (cue.name == asked.name && cue.state != asked.state && !taken(cue.state) && Word(cue.state + 0x78) == machine) return cue;
  }
  return asked;
}

// The copy of the cue of that name the film gives him (core/performance ChooseCopy): the one he
// is at, else one no other soldier of the film's is at, else the least taken. False when the level
// has none his motion machine takes.
bool CopyForTheFilm(uintptr_t client_soldier, uintptr_t machine, const std::string& name, Cue* out) {
  std::vector<uint64_t> swapped;   // parts that carry a clip of the browser's
  {
    std::lock_guard<std::mutex> clocks(g_clock_mutex);
    swapped = g_swaps.Parts();
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  // A copy that carries another actor's clip is his: whoever else came to it would play that clip.
  const auto carries = [&](uintptr_t state) {
    const uintptr_t part = ClipPartOf(state);
    if (!part || std::find(swapped.begin(), swapped.end(), part) == swapped.end()) return false;
    return std::any_of(g_roles.begin(), g_roles.end(),
                       [&](const auto& role) { return role.first != client_soldier && role.second.part == part; });
  };
  std::vector<const Cue*> copies;
  for (const Cue& cue : g_cues) {
    if (cue.name == name && Word(cue.state + 0x78) == machine && !carries(cue.state)) copies.push_back(&cue);
  }
  std::vector<int> others(copies.size(), 0);
  int mine = -1;
  for (const auto& [soldier, role] : g_roles) {
    for (size_t i = 0; i < copies.size(); ++i) {
      if (role.state != copies[i]->state) continue;
      if (soldier == client_soldier) {
        mine = static_cast<int>(i);
      } else {
        ++others[i];
      }
    }
  }
  const int chosen = ChooseCopy(others, mine);
  if (chosen < 0) return false;
  *out = *copies[static_cast<size_t>(chosen)];
  return true;
}

// Plays cue `index` on him as the level made it. Not the film's: what the film had him at ends
// with it, and it is played on a copy the film holds nobody at while there is one.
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
  DropRole(client_soldier);
  return PlayState(cast, player, CopyTheFilmIsNotAt(cue), error);
}

// The state in the layer a soldier's motion machine plays external states on: 0 when it is empty
// (mailbox: the layer in use at +0x3B8, each layer's state at +0x220 + layer * 0x20).
uintptr_t StateInMailbox(uintptr_t player, uint8_t* layer_out) {
  uint8_t layer = 0;
  if (!player || !Read(player + 0x3B8, &layer) || layer >= 12) return 0;
  if (layer_out) *layer_out = layer;
  return Word(player + 0x220 + layer * 0x20u);
}

// Whether the game's record of his AI has him in a state (kAgents): his AI reads it each tick, and
// while it is set it lets go of what it had him at. False when the record cannot be read.
// A server soldier's AI slot: his place in the game's arrays of agents (kAgents). -1 when it
// cannot be read.
int AgentSlot(uintptr_t server_soldier) {
  const uintptr_t control = Word(server_soldier + kAiControlOffset);
  int32_t slot = -1;
  return control && Read(control + 0x50, &slot) && slot >= 0 && slot < kAgentSlots ? slot : -1;
}

bool AiHasHimInState(uintptr_t server_soldier, bool* in_state) {
  const uintptr_t system = Word(kAgents);
  const uintptr_t records = system ? Word(system + kAgentRecords) : 0;
  const int slot = AgentSlot(server_soldier);
  uint8_t byte = 0;
  if (!records || slot < 0) return false;
  if (!Read(records + static_cast<uintptr_t>(slot) * kAgentRecordSize + kAgentInState, &byte) || byte > 1) return false;
  *in_state = byte == 1;
  return true;
}

// Where the game keeps the waypoint path a soldier follows (kAgentPaths), and what stands there:
// false when it cannot be read.
bool PathOf(uintptr_t server_soldier, uintptr_t* entry, int32_t* path, uint32_t* flags) {
  const uintptr_t system = Word(kAgents);
  const uintptr_t paths = system ? Word(system + kAgentPaths) : 0;
  const int slot = AgentSlot(server_soldier);
  if (!paths || slot < 0) return false;
  *entry = paths + static_cast<uintptr_t>(slot) * kAgentPathSize;
  return Read(*entry + kPathId, path) && Read(*entry + kPathFlags, flags);
}

// Sets or clears bits of a word the game changes from its own threads without a lock, in one
// interlocked step: a change of the game's is never lost to it. (This one may be lost to the
// game's, which is why what was set is looked at again.)
bool ChangeBits(uintptr_t address, uint32_t bits, bool set) {
  if (address % 4 != 0) return false;
  __try {
    volatile long* word = reinterpret_cast<volatile long*>(address);
    if (set) {
      _InterlockedOr(word, static_cast<long>(bits));
    } else {
      _InterlockedAnd(word, static_cast<long>(~bits));
    }
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

}  // namespace

bool Play(uintptr_t client_soldier, size_t index, std::string* error) {
  std::lock_guard<std::mutex> mailbox(g_mailbox_mutex);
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
  std::lock_guard<std::mutex> mailbox(g_mailbox_mutex);
  const bool ok = OnBrain(cast.brain, kAbortLayer, args, error);
  if (ok) {
    log::Line("stage: stopped what %p played on layer %u", reinterpret_cast<void*>(cast.soldier), static_cast<unsigned>(layer));
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_performing.erase(client_soldier);
      g_roles.erase(client_soldier);   // the film's hold on him ends with it
    }
    TidyClocks();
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
// state that holds him. `played` is its name. It is played as a cue the director gave him (Play):
// he is left alone for as long as it is, and on a soldier of the stage's own it is taken out of
// his mailbox when it is over.
bool PlayRelease(uintptr_t client_soldier, const std::atomic<bool>& stop, std::string* played, std::string* error) {
  std::vector<std::string> names;
  for (const Cue& cue : Cues()) names.push_back(cue.name);
  *error = "no cue of the level plays on him";
  for (size_t index : ReleaseCues(names)) {
    if (stop) return false;
    if (Play(client_soldier, index, error)) {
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

// What the film's clips ask for (Perform, Pose, EndPerformance), carried out in the order asked.
struct Asked {
  uintptr_t client_soldier = 0;
  std::string cue;     // empty: he ends what the film has him at
  int sixtieths = 0;   // how far into the clip's cue the film is
  int units = 0;       // the same in parts of a 60th (Pose in a slowed world; core/performance PoseSubsteps)
  int substeps = 1;
  bool hold = false;   // he stands at that moment (Pose); else he plays on from it (Perform)
  bool stride = false;
  StrideFade fade;
  std::chrono::steady_clock::time_point at{};
};
// A cue begun part-way in: held at its moment until the game has taken the request, then let run.
struct Begun {
  uintptr_t client_soldier = 0;
  uintptr_t part = 0;
  CueClock own;
  int point = 0;
  std::chrono::steady_clock::time_point asked{}, sent{};
};
std::mutex g_script_mutex;
std::condition_variable g_script_wake;
std::deque<Asked> g_script;
std::thread g_script_thread;
bool g_script_stop = false;
// What the film last could not have of a soldier, said once (the playhead asks many times a second).
std::map<uintptr_t, std::string> g_film_said;

constexpr auto kRequestTaken = std::chrono::milliseconds(120);   // the game has taken a request by then: a tick or two
constexpr float kBlendSeconds = 0.3f;   // a state taken up or left blends over this much of the world's time
constexpr float kBlendPace = 0.5f;      // the share of its speed a frozen world lets it pass at

std::mutex g_said_mutex;   // g_film_said: written by the film's thread, read by commands (FilmNote)

void FilmSaid(uintptr_t client_soldier, const std::string& cue, const std::string& error) {
  const std::string text = cue + ": " + error;
  {
    std::lock_guard<std::mutex> lock(g_said_mutex);
    std::string& said = g_film_said[client_soldier];
    if (said == text) return;
    said = text;
  }
  log::Line("stage: the film asked %p for %s: %s", reinterpret_cast<void*>(client_soldier),
            cue.empty() ? "an end" : cue.c_str(), error.c_str());
}

// --- A clip of the browser's on the film: its label is the clip's path (core/anim_names IsClipPath) ---

// The clip of that path, read again where it stands (plugin/anim_library Lookup: its key in the
// engine's table still gives it), and the clock it plays under: its own length at its own time scale
// (core/clip_table ClipSixtieths; the scale the level gave it where the film has cut it for a slowed
// pose), from its start, starting over when it is an idle or a loop (core/anim_names ClipLoops).
struct PathClip {
  anim_library::Clip clip;
  CueClock clock;
};
std::atomic<int64_t> g_library_asked{0};   // steady ms when a reading of the clips was last started from here

bool ClipOfPath(const std::string& path, PathClip* out, std::string* error) {
  anim_library::Clip clip;
  if (!anim_library::Lookup(path, &clip)) {
    // Not read yet, or read in a level that has gone: read again, at most every ten seconds.
    const anim_library::Status library = anim_library::Get();
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (!library.scanning && now - g_library_asked.load() > 10000) {
      g_library_asked = now;
      anim_library::Scan(nullptr);
    }
    *error = library.done ? "no clip of that name is loaded in this level" : "the level's animations are being read";
    return false;
  }
  if (!clip.loaded || !clip.animation) {
    *error = "that clip's animation is not loaded";
    return false;
  }
  float scale = clip.scale;
  {
    std::lock_guard<std::mutex> clocks(g_clock_mutex);
    const auto kept = g_own_scales.find(clip.asset);
    if (kept != g_own_scales.end()) scale = kept->second;
  }
  const int length = ClipSixtieths(clip.frames, scale);
  if (length <= 0 || length > kLongestCue) {
    *error = "that clip has no length the stage can play";
    return false;
  }
  out->clock = CueClock{length, 0, ClipLoops(path)};
  out->clip = std::move(clip);
  return true;
}

// The cue of the level's he plays a clip of the browser's through, its host (core/clip_swap
// ChooseHost): one his motion machine takes, in place (g_cues has only those), with a clip of its own
// at its part's +0x28 and the level's clock begun at 0. A state whose only part is the clip player
// comes before one with a sequence before it. The one he is at is kept while nobody else of the
// film's is at it; else one nobody plays; else one only the level's soldiers play (they would play
// his clip too). `self`: his server soldier.
bool HostFor(uintptr_t client_soldier, uintptr_t self, uintptr_t machine, Cue* cue_out, uintptr_t* part_out,
             std::string* error, uintptr_t stride_clip = 0) {
  std::vector<std::pair<Cue, bool>> cues;  // (cue, preferred)
  std::map<uintptr_t, int> others_part;    // ClipPlayer part -> other film soldiers using that part
  std::map<uintptr_t, int> others_state;   // state -> other film soldiers at it
  uintptr_t mine = 0;
  uintptr_t mine_part = 0;
  uintptr_t outgoing = 0;
  std::vector<uintptr_t> soldiers;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const Cue& cue : g_cues) {
      if (Word(cue.state + 0x78) != machine) continue;
      if (std::none_of(cues.begin(), cues.end(), [&](const auto& c) { return c.first.state == cue.state; })) {
        cues.push_back({cue, true});
      }
    }
    for (const Cue& cue : g_extra_hosts) {
      if (Word(cue.state + 0x78) != machine) continue;
      if (std::none_of(cues.begin(), cues.end(), [&](const auto& c) { return c.first.state == cue.state; })) {
        cues.push_back({cue, false});
      }
    }
    for (const auto& [soldier, role] : g_roles) {
      if (soldier == client_soldier) {
        mine = role.state;
        mine_part = role.part;
        if (stride_clip && role.stride && ClipControllerOf(role.part) != stride_clip) outgoing = role.part;
      } else {
        ++others_state[role.state];
        if (role.part) ++others_part[role.part];
      }
    }
    soldiers = g_soldiers;
  }
  struct Candidate {
    Cue cue;
    uintptr_t part = 0;
    bool alone = false;      // the clip player is the state's only part
    bool preferred = true;   // clean in-place cue vs single-part overflow host
  };
  std::vector<Candidate> candidates;
  std::set<uintptr_t> seen_parts;
  for (const auto& [cue, preferred] : cues) {
    const uintptr_t part = ClipPartOf(cue.state);
    const uintptr_t clip = part ? Word(part + 0x28) : 0;
    CueClock level;
    if (!clip || vtable_probe::TableOf(clip) != kClipController || !LevelClock(part, &level) || level.offset != 0) continue;
    // Deduplicate by ClipPlayer part so two actors never grab distinct states sharing the same part.
    if (!seen_parts.insert(part).second) continue;
    const uintptr_t parts = Word(cue.state + 0x80);
    uint32_t count = 0;
    candidates.push_back(Candidate{cue, part, parts && Read(parts - 4, &count) && count == 1, preferred});
  }
  std::stable_partition(candidates.begin(), candidates.end(), [](const Candidate& c) { return c.alone; });
  std::vector<HostChoice> choices(candidates.size());
  bool his = false;
  for (size_t i = 0; i < candidates.size(); ++i) {
    const auto os = others_state.find(candidates[i].cue.state);
    const auto op = others_part.find(candidates[i].part);
    choices[i].others = std::max(os == others_state.end() ? 0 : os->second, op == others_part.end() ? 0 : op->second);
    choices[i].mine = candidates[i].cue.state == mine || (mine_part != 0 && candidates[i].part == mine_part);
    choices[i].preferred = candidates[i].preferred;
    his = his || (choices[i].mine && choices[i].others == 0);
  }
  if (!his || outgoing) {
    // What the level's soldiers play now: they would play his clip too.
    std::set<uintptr_t> played;
    for (const uintptr_t soldier : soldiers) {
      if (soldier == self) continue;
      if (const uintptr_t state = StateInMailbox(PlayerOf(soldier), nullptr)) played.insert(state);
    }
    for (size_t i = 0; i < candidates.size(); ++i) choices[i].level_plays = played.count(candidates[i].cue.state) > 0;
  }
  // Swapping the clip in the running state cuts the pose. Give the incoming stride a different
  // state so the game can blend, and let TidyClocks keep the outgoing clip until the fade ends.
  int chosen = -1;
  if (outgoing) {
    std::vector<uint64_t> swapped;
    {
      std::lock_guard<std::mutex> clocks(g_clock_mutex);
      swapped = g_swaps.Parts();
    }
    std::vector<HostChoice> alternate = choices;
    for (size_t i = 0; i < candidates.size(); ++i) {
      const uintptr_t part = candidates[i].part;
      alternate[i].usable = part != outgoing && std::find(swapped.begin(), swapped.end(), part) == swapped.end();
    }
    chosen = ChooseHost(alternate);
  }
  if (chosen < 0) chosen = ChooseHost(choices);
  if (chosen < 0) {
    *error = candidates.empty() ? "no cue of this level can carry a clip for him (scan the stage first)"
                                : "every cue that could carry a clip for him carries another actor's";
    return false;
  }
  *cue_out = candidates[static_cast<size_t>(chosen)].cue;
  *part_out = candidates[static_cast<size_t>(chosen)].part;
  return true;
}

void StartClipWatch();

// Puts his clip into the host's part, under the clock `then` (core/clip_swap.h: the clock parked
// first, the clip by compare-exchange, then `then`). What the level gave the part is written down at
// its first swap; from here on its own clock, as far as holding and running go, is the clip's.
bool SwapIn(uintptr_t part, const PathClip& clip, const CueClock& then, std::string* error) {
  {
    std::lock_guard<std::mutex> clocks(g_clock_mutex);
    CueClock before;
    if (!ReadClock(part, &before)) {
      *error = "the cue that would carry his clip does not read as one";
      return false;
    }
    CueClock level;
    if (!LevelClockLocked(part, &level)) level = CueClock{};
    const uintptr_t now = Word(part + 0x28);
    std::vector<PartWrite> writes;
    if (!g_swaps.Plan(part, now, level, clip.clip.asset, clip.clip.key, then, &writes)) {
      *error = "the cue that would carry his clip plays a clip the stage did not give it";
      return false;
    }
    const bool applied = ApplyWrites(part, writes);
    const uintptr_t standing = Word(part + 0x28);
    if (standing == clip.clip.asset) g_swaps.Done(part);   // in: written down, so that it goes back
    if (!applied) {
      if (standing == now) WriteClock(part, before);
      *error = "his clip could not be written into the cue that carries it";
      log::Line("stage: the clip %s could not be put into the part %p", clip.clip.name.c_str(), reinterpret_cast<void*>(part));
      return false;
    }
    const bool swapped = g_swaps.Find(part) != nullptr;
    std::lock_guard<std::mutex> lock(g_mutex);
    // The cue's own clip, asked for by its path, plays under the level's clock.
    g_own_clocks[part] = KeptClock{swapped ? clip.clock : level, then};
    if (now != standing) {
      log::Line("stage: the clip %s (%d 60ths%s) is in the part %p", clip.clip.name.c_str(), clip.clock.length,
                clip.clock.loops ? ", starting over" : "", reinterpret_cast<void*>(part));
    }
  }
  StartClipWatch();
  return true;
}

// A cue of the level's asked for by its name, at a part that still carries a clip of the browser's
// (his own, from before): the level's clip and clock go back first.
void UnswapForCue(uintptr_t part) {
  std::lock_guard<std::mutex> clocks(g_clock_mutex);
  if (!g_swaps.Find(part)) return;
  PutBackLocked(part);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_own_clocks.erase(part);   // what it kept as its own was the clip's
}

// Every swapped part is looked at four times a second. A clip whose key the engine's table of assets
// no longer gives (its partition unloaded: the clip is freed, and the host's next evaluation would read
// freed memory) is taken out at once, and the soldiers at it end it. A part that is no clip player any
// more (its level went) is forgotten.
std::mutex g_clip_watch_mutex;
std::thread g_clip_watch;
std::atomic<bool> g_clip_watch_stop{false};

void ClipWatchLoop() {
  while (!g_clip_watch_stop) {
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    // A part that kept its clip while a soldier blended out is the level's again once that is over.
    bool lingering = false;
    {
      std::lock_guard<std::mutex> clocks(g_clock_mutex);
      lingering = g_lingering.Any();
    }
    if (lingering) TidyClocks();
    struct Look {
      uintptr_t part = 0;
      uint64_t key = 0;
      uintptr_t clip = 0;
    };
    std::vector<Look> looks;
    {
      std::lock_guard<std::mutex> clocks(g_clock_mutex);
      for (const uint64_t part : g_swaps.Parts()) {
        const SwapLedger::Swap* swap = g_swaps.Find(part);
        looks.push_back(Look{static_cast<uintptr_t>(part), swap->key, static_cast<uintptr_t>(swap->clip)});
      }
    }
    for (const Look& look : looks) {
      const bool part_gone = vtable_probe::TableOf(look.part) != kClipPlayer;
      // A clip with a key in the engine's table is asked of the table. One found in memory has none
      // (the table holds no clips, measured 2026-12-08): it is read again, and one that no longer
      // reads as a clip with its animation loaded (its memory freed and written over) is taken out.
      anim_library::Clip now;
      const bool clip_gone = !part_gone && (look.key ? anim_library::StillThere(look.key, look.clip) == anim_library::Still::No
                                                     : !anim_library::ReadClip(look.clip, &now) || !now.loaded);
      if (!part_gone && !clip_gone) continue;
      std::vector<uintptr_t> at_it;
      {
        std::lock_guard<std::mutex> clocks(g_clock_mutex);
        const SwapLedger::Swap* swap = g_swaps.Find(look.part);
        if (!swap || swap->clip != look.clip) continue;   // changed meanwhile
        if (part_gone) {
          g_swaps.Forget(look.part);
        } else {
          PutBackLocked(look.part);
          g_own_scales.erase(look.clip);   // freed with its level: no scale is written back into it
        }
        std::lock_guard<std::mutex> lock(g_mutex);
        g_own_clocks.erase(look.part);
        for (const auto& [soldier, role] : g_roles) {
          if (role.part == look.part) at_it.push_back(soldier);
        }
      }
      log::Line("stage: %s of the part %p: taken out, %zu soldiers end it",
                part_gone ? "the cue's level went" : "the clip's level went", reinterpret_cast<void*>(look.part), at_it.size());
      for (const uintptr_t soldier : at_it) EndPerformance(soldier);
    }
  }
}

void StartClipWatch() {
  std::lock_guard<std::mutex> lock(g_clip_watch_mutex);
  if (g_leaving || g_clip_watch.joinable()) return;
  g_clip_watch_stop = false;
  g_clip_watch = std::thread(ClipWatchLoop);
}

void StopClipWatch() {
  std::thread watch;
  {
    std::lock_guard<std::mutex> lock(g_clip_watch_mutex);
    g_clip_watch_stop = true;
    watch = std::move(g_clip_watch);
  }
  if (watch.joinable()) watch.join();
}

// He ends what the film has him at; one it has at nothing is left alone (a cue given him by hand
// is his). True when a state was left: it blends out.
bool EndRole(uintptr_t client_soldier) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_roles.count(client_soldier)) return false;
  }
  std::string error;
  if (Stop(client_soldier, &error)) return true;   // his role goes with it
  FilmSaid(client_soldier, std::string(), error);
  DropRole(client_soldier);
  return false;
}

// The game blends the states, but both of their clocks are held by the film.
// Advance the old one in phase with the new one until the overlap ends. Never
// reclaim a retired part or change the shared time scale of another actor.
uintptr_t FollowFadingStride(const Asked& asked, const Role& before, uintptr_t incoming) {
  if (!before.stride || !asked.stride || asked.fade.cue.empty()) return 0;
  const uintptr_t part = before.part == incoming ? before.fading_part : before.part;
  if (!part || part == incoming) return 0;
  anim_library::Clip clip;
  if (!anim_library::Lookup(asked.fade.cue, &clip) || !clip.loaded || !clip.asset) return 0;
  std::lock_guard<std::mutex> clocks(g_clock_mutex);
  const auto* swap = g_swaps.Find(part);
  if (!swap || swap->clip != clip.asset || Word(part + 0x28) != clip.asset) return 0;
  int cut = 1;
  const auto scale = g_own_scales.find(clip.asset);
  if (scale != g_own_scales.end()) {
    float now = 0;
    if (!Read(clip.asset + kClipScale, &now) || !(now > 0.001f)) return 0;
    cut = std::clamp(static_cast<int>(std::lround(scale->second / now)), 1, kMostPoseSubsteps);
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  for (const auto& [soldier, role] : g_roles) {
    if (soldier != asked.client_soldier && (role.part == part || role.fading_part == part)) return 0;
  }
  const auto kept = g_own_clocks.find(part);
  if (kept == g_own_clocks.end()) return 0;
  CueClock now;
  if (!ReadClock(part, &now) || !(now == kept->second.last)) return 0;
  // The fast-walk bridge is tagged as a one-shot by the level. A stride fade
  // supplies a cyclic foot phase even for that asset. Preserve its native clock.
  CueClock cycle = kept->second.own;
  cycle.loops = true;
  const int point = FadingStridePoint(cycle, asked.fade.phase, cut);
  if (point <= 0) return 0;
  const CueClock next = HeldAt(point);
  if (!(now == next) && !WriteClock(part, next)) return 0;
  kept->second.last = next;
  return part;
}

// The film has him stand at a moment of a cue. One who is at that copy already is moved by its
// clock alone; another takes it up, held from the start. True when a state was taken up or left.
bool PoseAt(const Asked& asked, std::string* error) {
  Cast cast;
  if (!Resolve(asked.client_soldier, &cast, error)) return false;
  const uintptr_t player = PlayerOf(cast.soldier);
  const uintptr_t machine = player ? Word(player + 0x210) : 0;
  if (!machine) {
    *error = "his motion machine was not found";
    return false;
  }
  Cue cue;
  uintptr_t part = 0;
  CueClock own;
  bool holdable = false;
  int parts = std::clamp(asked.substeps, 1, kMostPoseSubsteps);
  PathClip path_clip;
  const bool is_path = IsClipPath(asked.cue);
  if (is_path) {
    if (!ClipOfPath(asked.cue, &path_clip, error)) return EndRole(asked.client_soldier);
    // Let the outgoing stride blend into the hit during normal playback/export, but during rapid
    // scrubbing (< 220 ms between clip changes) reuse the actor's active host in-place via SwapIn
    // so dragging fast across gait/clip boundaries never spams dozens of PlayState RPCs or blocks
    // the animation graph on unfinished crossfades.
    static std::mutex switch_mutex;
    static std::map<uintptr_t, std::chrono::steady_clock::time_point> last_switch;
    const auto now = std::chrono::steady_clock::now();
    uintptr_t current_part = 0;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      const auto found = g_roles.find(asked.client_soldier);
      if (found != g_roles.end()) current_part = found->second.part;
    }
    bool rapid_scrub = false;
    if (current_part && ClipControllerOf(current_part) != path_clip.clip.asset) {
      std::lock_guard<std::mutex> sw(switch_mutex);
      auto& prev = last_switch[asked.client_soldier];
      rapid_scrub = prev != std::chrono::steady_clock::time_point{} &&
                    now - prev < std::chrono::milliseconds(220);
      prev = now;
    }
    const bool from_stride =
        !rapid_scrub && (asked.stride || asked.cue.find("Stand_Death_Right_Explosion_02") != std::string::npos);
    if (!HostFor(asked.client_soldier, cast.soldier, machine, &cue, &part, error,
                 from_stride ? path_clip.clip.asset : 0)) {
      return EndRole(asked.client_soldier);
    }
    own = path_clip.clock;
    holdable = true;
  } else {
    if (!CopyForTheFilm(asked.client_soldier, machine, asked.cue, &cue)) {
      *error = "this level has no cue of that name that he can play";
      return EndRole(asked.client_soldier);
    }
    part = ClipPartOf(cue.state);
    UnswapForCue(part);
    holdable = Holdable(part, &own);
  }
  if (!holdable || CuePoint(asked.sixtieths, own.length, own.loops) <= 0) {
    *error = "that cue has no clock to hold it by: it shows when the film plays";
    return EndRole(asked.client_soldier);
  }
  std::lock_guard<std::mutex> mailbox(g_mailbox_mutex);
  Role before;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto found = g_roles.find(asked.client_soldier);
    if (found != g_roles.end()) before = found->second;
  }
  // Cut the target clip's scale BEFORE writing its held clock, and skip SwapIn when `part` already holds
  // this clip (regression, 2026-12-10: calling SwapIn every frame with uncut `asked.sixtieths` strobed
  // part+0x70/+0x74 between point/substeps and point on every tick, causing skeletal ghosting during walks).
  bool already_in_part = false;
  {
    std::lock_guard<std::mutex> clocks(g_clock_mutex);
    const uintptr_t target_clip = is_path ? path_clip.clip.asset : (part ? ClipControllerOf(part) : 0);
    if (parts > 1 && !CutClipAssetLocked(target_clip, parts)) parts = 1;
    if (parts == 1) CutClipAssetLocked(target_clip, 1);
    if (is_path) already_in_part = Word(part + 0x28) == path_clip.clip.asset;
  }
  const int point =
      parts > 1 ? CuePoint(asked.units, own.length * parts, own.loops) : CuePoint(asked.sixtieths, own.length, own.loops);
  if (is_path && !already_in_part) {
    if (!SwapIn(part, path_clip, HeldAt(point), error)) return EndRole(asked.client_soldier);
  } else if (!SetClock(part, HeldAt(point))) {
    *error = "the cue's clock could not be written";
    return false;
  }
  const bool at_it = before.state == cue.state && StateInMailbox(player, nullptr) == cue.state;
  const uintptr_t fading = FollowFadingStride(asked, before, part);
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_roles[asked.client_soldier] = Role{cue.state, part, true, asked.stride, fading};
    if (at_it) g_performing[asked.client_soldier] = Act{};
  }
  if (at_it) {
    // Updating a held stride/clip clock (or in-place SwapIn during fast scrubbing) only evaluates
    // visibly in Frostbite's ANT solver once the simulation ticks briefly.
    if (world_time::Get().stopped()) world_time::Breathe(120);
    return false;
  }
  if (before.part && before.part != part) TidyClocks();
  if (!PlayState(cast, player, cue, error)) {
    DropRole(asked.client_soldier);
    return false;
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  g_performing[asked.client_soldier] = Act{};   // until the film ends it
  return true;
}

// The film has him play a cue on from a moment of it. From its start it is played as the level
// made it; from inside, or by one who stands held at it, it is held at the moment until the game
// has taken the request and then let run (`begun`), so that nothing of the cue's end shows between.
bool PlayFrom(const Asked& asked, std::vector<Begun>* begun, std::string* error) {
  Cast cast;
  if (!Resolve(asked.client_soldier, &cast, error)) return false;
  const uintptr_t player = PlayerOf(cast.soldier);
  const uintptr_t machine = player ? Word(player + 0x210) : 0;
  if (!machine) {
    *error = "his motion machine was not found";
    return false;
  }
  Cue cue;
  uintptr_t part = 0;
  CueClock own;
  bool holdable = false;
  bool clip_changed = false;
  if (IsClipPath(asked.cue)) {
    // A clip of the browser's: into its host first, under its own clock.
    PathClip clip;
    if (!ClipOfPath(asked.cue, &clip, error) || !HostFor(asked.client_soldier, cast.soldier, machine, &cue, &part, error)) {
      return EndRole(asked.client_soldier);
    }
    clip_changed = Word(part + 0x28) != clip.clip.asset;
    if (!SwapIn(part, clip, clip.clock, error)) {
      return EndRole(asked.client_soldier);
    }
    own = clip.clock;
    holdable = true;
  } else {
    if (!CopyForTheFilm(asked.client_soldier, machine, asked.cue, &cue)) {
      *error = "this level has no cue of that name that he can play";
      return EndRole(asked.client_soldier);
    }
    part = ClipPartOf(cue.state);
    UnswapForCue(part);
    holdable = Holdable(part, &own);
  }
  std::lock_guard<std::mutex> mailbox(g_mailbox_mutex);
  Role before;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto found = g_roles.find(asked.client_soldier);
    if (found != g_roles.end()) before = found->second;
  }
  {
    // The game plays it: in whole 60ths, the clip as the level made it.
    std::lock_guard<std::mutex> clocks(g_clock_mutex);
    CutClipLocked(part, 1);
  }
  uint8_t mailbox_layer = 0;
  bool at_it = before.state == cue.state && StateInMailbox(player, &mailbox_layer) == cue.state;
  // Frostbite does not reset a state's elapsed counter if kPlay is sent for the exact same state already
  // sitting in the mailbox (so replaying a non-looping browser clip or switching clips on the same host
  // stayed frozen on the last frame). Abort the layer briefly first so the clip starts cleanly from frame 0.
  if (at_it && (clip_changed || asked.sixtieths == 0)) {
    const uint64_t abort_args[4] = {player, mailbox_layer, 0, 0};
    std::string ignored;
    world_time::Breathe(250);
    if (OnBrain(cast.brain, kAbortLayer, abort_args, &ignored)) {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(180);
      while (!g_stop && StateInMailbox(player, nullptr) == cue.state && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
      }
      at_it = StateInMailbox(player, nullptr) == cue.state;
    }
  }
  const int point = holdable && (asked.sixtieths > 0 || at_it) ? CuePoint(asked.sixtieths, own.length, own.loops) : 0;
  if (point > 0) {
    if (!SetClock(part, HeldAt(point))) {
      *error = "the cue's clock could not be written";
      return false;
    }
  } else if (part) {
    LetRun(part, asked.client_soldier);
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_roles[asked.client_soldier] = Role{cue.state, part, false};
  }
  if (before.part && before.part != part) TidyClocks();
  if (!PlayState(cast, player, cue, error)) {
    DropRole(asked.client_soldier);
    return false;
  }
  {
    // Until the film ends it: a clip longer than its cue holds the cue's last moment to its end.
    std::lock_guard<std::mutex> lock(g_mutex);
    g_performing[asked.client_soldier] = Act{};
  }
  if (point > 0) begun->push_back(Begun{asked.client_soldier, part, own, point, asked.at, std::chrono::steady_clock::now()});
  return true;
}

// The game has taken the requests: each cue begun part-way in runs on from its moment, set ahead
// by what the asking took (in the world's own time), so that it stays with the film.
void LetRunOn(const std::vector<Begun>& begun) {
  const world_time::State time = world_time::Get();
  const double scale = time.found ? std::max(0.0f, time.value) : 1.0;
  for (const Begun& one : begun) {
    {
      // Only while he is still at it, running: a later play of the stage's own may have taken him.
      std::lock_guard<std::mutex> lock(g_mutex);
      const auto role = g_roles.find(one.client_soldier);
      if (role == g_roles.end() || role->second.part != one.part || role->second.posed) continue;
    }
    const double took = std::chrono::duration<double>(one.sent - one.asked).count();
    const int late = static_cast<int>(std::lround(std::min(2.0, std::max(0.0, took)) * 60.0 * scale)) + 2;   // and a tick
    SetClock(one.part, RunningFrom(one.own, one.point, late));
  }
}

void ScriptLoop() {
  for (;;) {
    std::vector<Asked> batch;
    {
      std::unique_lock<std::mutex> lock(g_script_mutex);
      g_script_wake.wait(lock, [] { return g_script_stop || !g_script.empty(); });
      if (g_script_stop) return;
      batch.assign(g_script.begin(), g_script.end());
      g_script.clear();
    }
    TidyClocks();   // of soldiers that went meanwhile
    bool blends = false;
    std::vector<Begun> begun;
    for (const Asked& asked : batch) {
      std::string error;
      const bool blend = asked.cue.empty() ? EndRole(asked.client_soldier)
                         : asked.hold      ? PoseAt(asked, &error)
                                           : PlayFrom(asked, &begun, &error);
      blends = blends || blend;
      if (!error.empty()) {
        FilmSaid(asked.client_soldier, asked.cue, error);
      } else {
        std::lock_guard<std::mutex> lock(g_said_mutex);
        g_film_said.erase(asked.client_soldier);
      }
    }
    if (!begun.empty()) {
      std::this_thread::sleep_for(kRequestTaken);
      LetRunOn(begun);
    }
    // A frozen world lets the poses blend: they do so only in its own time. Nothing in one that runs.
    // If newer scrub requests are already queued, take a short breath instead of blocking 600 ms.
    if (blends) {
      bool more_queued = false;
      {
        std::lock_guard<std::mutex> lock(g_script_mutex);
        more_queued = !g_script.empty();
      }
      if (more_queued) {
        world_time::Breathe(120);
      } else {
        world_time::Pass(kBlendSeconds, kBlendPace);
      }
    }
  }
}

// The latest thing asked of a soldier takes the place of one still waiting: each says where he
// should be, not how to get there.
void Ask(Asked asked) {
  if (!g_supported) return;
  asked.at = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(g_script_mutex);
  if (g_script_stop) return;
  g_script.erase(std::remove_if(g_script.begin(), g_script.end(),
                                [&](const Asked& one) { return one.client_soldier == asked.client_soldier; }),
                 g_script.end());
  if (g_script.size() > 64) return;
  g_script.push_back(std::move(asked));
  if (!g_script_thread.joinable()) g_script_thread = std::thread(ScriptLoop);
  g_script_wake.notify_all();
}

}  // namespace

void Perform(uintptr_t client_soldier, const std::string& cue, int sixtieths) {
  if (cue.empty()) return;
  Asked asked;
  asked.client_soldier = client_soldier;
  asked.cue = cue;
  asked.sixtieths = std::max(0, sixtieths);
  Ask(std::move(asked));
}

void Pose(uintptr_t client_soldier, const std::string& cue, int units, int substeps, bool stride,
          const StrideFade& fade) {
  if (cue.empty()) return;
  Asked asked;
  asked.client_soldier = client_soldier;
  asked.cue = cue;
  asked.substeps = std::clamp(substeps, 1, kMostPoseSubsteps);
  asked.units = std::max(0, units);
  asked.sixtieths = asked.units / asked.substeps;
  asked.hold = true;
  asked.stride = stride;
  asked.fade = fade;
  Ask(std::move(asked));
}

void EndPerformance(uintptr_t client_soldier) {
  Asked asked;
  asked.client_soldier = client_soldier;
  Ask(std::move(asked));
}

std::string FilmNote(uintptr_t client_soldier) {
  std::lock_guard<std::mutex> lock(g_said_mutex);
  const auto said = g_film_said.find(client_soldier);
  return said == g_film_said.end() ? std::string() : said->second;
}

bool HeldByTheFilm(uintptr_t client_soldier) {
  std::lock_guard<std::mutex> lock(g_mutex);
  const auto role = g_roles.find(client_soldier);
  return role != g_roles.end() && role->second.posed;
}

int ClipSixtiethsOf(const std::string& path) {
  if (!g_supported || path.empty()) return 0;
  PathClip clip;
  std::string ignored;
  return ClipOfPath(path, &clip, &ignored) ? clip.clock.length : 0;
}

namespace {

constexpr uintptr_t kDctAnimation = 0x14854EBE0;     // DctAnimationAsset
constexpr uintptr_t kRawAnimation = 0x148550888;     // RawAnimationAsset ("RAW ")
constexpr uintptr_t kDctBasis = 0x1491E0480;         // the DCT decoder's terms: 8 x 8 x 4 floats
constexpr uint32_t kLargestClip = 8u << 20;

// What was read of each cue, by its name, with the state it was read from: a level loaded since
// has the cue at another place, and it is read again there.
struct ReadTravel {
  uintptr_t state = 0;
  bool ok = false;
  CueTravel travel;
  std::string why;
};
std::mutex g_travel_mutex;
std::map<std::string, ReadTravel> g_travels;

// A raw clip's trajectory (core/root_motion RawClip). The animation counts its channels at +0x64;
// its record (as a DCT clip's, behind the holder at +0x58) is a row of {u32 count, pointer}: the frame
// list at +0 (u16s), the places of the stored channels at +0xC (not needed), each channel's place at
// +0x18 (u16s), the keys at +0x24 and the still channels at +0x30 (counts of 16 bytes).
bool ReadRawTrajectory(uintptr_t animation, float rate, Trajectory* out, std::string* why) {
  uint16_t counts[6] = {};
  const uintptr_t holder = Word(animation + 0x58) & ~uintptr_t{3};
  const uintptr_t record = holder ? Word(holder + 0x20) : 0;
  uint32_t listed = 0, place_count = 0, key_blocks = 0, still_blocks = 0;
  uintptr_t frames_at = 0, places_at = 0, keys_at = 0, still_at = 0;
  if (!kinhook::memory::ReadSafe(animation + 0x64, counts, sizeof(counts)) || !record || !Read(record, &listed) ||
      !Read(record + 0x4, &frames_at) || !Read(record + 0x18, &place_count) || !Read(record + 0x1C, &places_at) ||
      !Read(record + 0x24, &key_blocks) || !Read(record + 0x28, &keys_at) || !Read(record + 0x30, &still_blocks) ||
      !Read(record + 0x34, &still_at) || !places_at || !keys_at || place_count == 0 || place_count > 4096 ||
      listed > 65536 || uint64_t{key_blocks} * 16 > kLargestClip || uint64_t{still_blocks} * 16 > kLargestClip) {
    *why = "the cue's clip data was not found";
    return false;
  }
  std::vector<uint16_t> places(place_count), frames(listed);
  std::vector<float> keys(size_t{key_blocks} * 4), still(size_t{still_blocks} * 4);
  if (!kinhook::memory::ReadSafe(places_at, places.data(), places.size() * sizeof(uint16_t)) ||
      (key_blocks && !kinhook::memory::ReadSafe(keys_at, keys.data(), keys.size() * sizeof(float))) ||
      (still_blocks && (!still_at || !kinhook::memory::ReadSafe(still_at, still.data(), still.size() * sizeof(float)))) ||
      (listed && (!frames_at || !kinhook::memory::ReadSafe(frames_at, frames.data(), frames.size() * sizeof(uint16_t))))) {
    *why = "the cue's clip data could not be read";
    return false;
  }
  RawClip raw;
  raw.moving_floats = counts[0];
  raw.moving_vectors = counts[1];
  raw.moving_rotations = counts[2];
  raw.still_floats = counts[3];
  raw.still_vectors = counts[4];
  raw.still_rotations = counts[5];
  raw.places = places.data();
  raw.place_count = places.size();
  raw.keys = keys.data();
  raw.key_floats = keys.size();
  raw.still = still.data();
  raw.still_floats_stored = still.size();
  raw.frames = listed ? frames.data() : nullptr;
  raw.frame_count = frames.size();
  return DecodeRawTrajectory(raw, rate, out, why);
}

// The trajectory of a clip's root (its ClipControllerAsset), its length from its last key.
bool ReadClipTravel(uintptr_t clip, CueTravel* out, std::string* why, bool fall = false) {
  const uintptr_t animation = Word(clip + 0x40);
  const uintptr_t table = vtable_probe::TableOf(animation);
  if (table != kDctAnimation && table != kRawAnimation) {
    *why = "the cue's clip is kept in a form the director does not read";
    return false;
  }
  float rate = 0;
  if (!Read(clip + 0x54, &rate) || !(rate > 1.0f && rate < 1000.0f)) {
    *why = "the cue's clip has no rate";
    return false;
  }
  if (table == kRawAnimation) {
    CueTravel travel;
    if (!ReadRawTrajectory(animation, rate, &travel.trajectory, why)) return false;
    if (fall ? !KeepFallHeight(&travel.trajectory) : !Grounded(travel.trajectory)) {
      *why = "the cue's root leaves the ground (a seat, a crate)";
      return false;
    }
    travel.length = static_cast<int>(std::lround(travel.trajectory.keys.back().frame / rate * 60.0f));
    *out = std::move(travel);
    return true;
  }
  const uintptr_t holder = Word(animation + 0x58) & ~uintptr_t{3};
  const uintptr_t record = holder ? Word(holder + 0x20) : 0;
  uintptr_t frames_at = 0, data_at = 0;
  uint32_t listed = 0, size = 0;
  if (!record || !Read(record, &listed) || !Read(record + 4, &frames_at) || !Read(record + 0xC, &size) ||
      !Read(record + 0x10, &data_at) || !frames_at || !data_at || size < 12 || size > kLargestClip) {
    *why = "the cue's clip data was not found";
    return false;
  }
  std::vector<uint8_t> data(size);
  if (!kinhook::memory::ReadSafe(data_at, data.data(), size)) {
    *why = "the cue's clip data could not be read";
    return false;
  }
  const size_t keys = static_cast<size_t>(data[0] | (data[1] << 8));
  // The record's count at +0 is how many frames it lists; 0 (its frame pointer then the data's own,
  // seen live on deaths, sharp turns and leans): none, a key on every frame (core/root_motion DctClip).
  std::vector<uint16_t> frames(listed ? keys : 0);
  static float basis[8 * 8 * 4];
  if ((listed && !kinhook::memory::ReadSafe(frames_at, frames.data(), keys * sizeof(uint16_t))) ||
      !kinhook::memory::ReadSafe(kDctBasis, basis, sizeof(basis))) {
    *why = "the cue's keys could not be read";
    return false;
  }
  CueTravel travel;
  if (!DecodeDctTrajectory(DctClip{data.data(), data.size(), listed ? frames.data() : nullptr, frames.size(), basis}, rate,
                           &travel.trajectory, why)) {
    return false;
  }
  if (fall ? !KeepFallHeight(&travel.trajectory) : !Grounded(travel.trajectory)) {
    *why = "the cue's root leaves the ground (a seat, a crate)";
    return false;
  }
  travel.length = static_cast<int>(std::lround(travel.trajectory.keys.back().frame / rate * 60.0f));
  *out = std::move(travel);
  return true;
}

// A cue's: the clip the level gave its part (not one of the browser's swapped in for an actor), with
// the level's clock.
bool ReadTravelOf(uintptr_t state, CueTravel* out, std::string* why) {
  const uintptr_t part = ClipPartOf(state);
  uintptr_t clip = 0;
  CueClock own;
  bool clocked = false;
  if (part) {
    std::lock_guard<std::mutex> clocks(g_clock_mutex);
    clip = LevelClipLocked(part);
    clocked = LevelClockLocked(part, &own);
  }
  if (!clip) {
    *why = "the cue has no clip of its own";
    return false;
  }
  CueTravel travel;
  if (!ReadClipTravel(clip, &travel, why)) return false;
  if (clocked) {
    travel.length = own.length;
    travel.loops = own.loops;
  }
  *out = std::move(travel);
  return true;
}

}  // namespace

bool TravelOf(const std::string& cue, CueTravel* out, std::string* why) {
  std::string ignored;
  if (!why) why = &ignored;
  if (!g_supported) {
    *why = "not the supported build of the game";
    return false;
  }
  // A clip of the browser's: read from the clip itself, under its own clock (ClipOfPath).
  if (IsClipPath(cue)) {
    PathClip clip;
    if (!ClipOfPath(cue, &clip, why)) return false;
    std::lock_guard<std::mutex> lock(g_travel_mutex);
    ReadTravel& known = g_travels[cue];
    if (known.state != clip.clip.asset) {
      known = ReadTravel{};
      known.state = clip.clip.asset;
      const bool fall = cue.find("_Death_") != std::string::npos && cue.find("Explosion") != std::string::npos;
      known.ok = ReadClipTravel(clip.clip.asset, &known.travel, &known.why, fall);
      if (known.ok) {
        known.travel.length = clip.clock.length;
        known.travel.loops = clip.clock.loops;
        const Travel end = TravelInto(known.travel, known.travel.length / 60.0);
        log::Line("stage: %s takes him %.2f m ahead and %.2f m to his left, turned %.1f degrees", clip.clip.name.c_str(),
                  end.ahead, end.side, end.turn * 57.29578f);
      } else {
        log::Line("stage: %s: no travel (%s)", clip.clip.name.c_str(), known.why.c_str());
      }
    }
    if (!known.ok) {
      *why = known.why;
      return false;
    }
    *out = known.travel;
    return true;
  }
  uintptr_t state = 0;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const Cue& one : g_cues) {
      if (one.name == cue) {
        state = one.state;
        break;
      }
    }
  }
  if (!state) {
    *why = "the level has no cue of that name";
    return false;
  }
  std::lock_guard<std::mutex> lock(g_travel_mutex);
  ReadTravel& known = g_travels[cue];
  if (known.state != state) {
    known = ReadTravel{};
    known.state = state;
    known.ok = ReadTravelOf(state, &known.travel, &known.why);
    if (known.ok) {
      const Travel end = TravelInto(known.travel, known.travel.length / 60.0);
      log::Line("stage: %s takes him %.2f m ahead and %.2f m to his left, turned %.1f degrees (%zu keys)", cue.c_str(),
                end.ahead, end.side, end.turn * 57.29578f, known.travel.trajectory.keys.size());
    } else {
      log::Line("stage: %s: no travel (%s)", cue.c_str(), known.why.c_str());
    }
  }
  if (!known.ok) {
    *why = known.why;
    return false;
  }
  *out = known.travel;
  return true;
}

std::vector<ClipSwap> ClipSwaps() {
  std::vector<ClipSwap> out;
  if (!g_supported) return out;
  {
    std::lock_guard<std::mutex> clocks(g_clock_mutex);
    for (const uint64_t part : g_swaps.Parts()) {
      const SwapLedger::Swap* swap = g_swaps.Find(part);
      ClipSwap one;
      one.part = static_cast<uintptr_t>(part);
      one.own_clip = static_cast<uintptr_t>(swap->own_clip);
      one.clip = static_cast<uintptr_t>(swap->clip);
      one.key = swap->key;
      one.own_clock = swap->own_clock;
      ReadClock(one.part, &one.clock);
      out.push_back(std::move(one));
    }
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (ClipSwap& one : out) {
      for (const Cue& cue : g_cues) {
        if (ClipPartOf(cue.state) == one.part) {
          one.host = cue.name;
          break;
        }
      }
      for (const auto& [soldier, role] : g_roles) {
        if (role.part == one.part) one.soldiers.push_back(soldier);
      }
    }
  }
  for (ClipSwap& one : out) {
    anim_library::Clip clip;
    if (anim_library::ReadClip(one.clip, &clip)) one.clip_name = clip.name;
  }
  return out;
}

ActorRig RigOf(uintptr_t client_soldier) {
  ActorRig rig;
  Cast cast;
  std::string ignored;
  if (!g_supported || !Resolve(client_soldier, &cast, &ignored)) return rig;
  const uintptr_t player = PlayerOf(cast.soldier);
  const uintptr_t machine = player ? Word(player + 0x210) : 0;
  if (!machine) return rig;
  std::vector<uintptr_t> states;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const Cue& cue : g_cues) {
      if (Word(cue.state + 0x78) == machine && std::find(states.begin(), states.end(), cue.state) == states.end()) {
        states.push_back(cue.state);
      }
    }
  }
  const auto add = [](std::vector<uint64_t>* list, uintptr_t value) {
    if (value >= 0x10000 && std::find(list->begin(), list->end(), value) == list->end()) list->push_back(value);
  };
  for (const uintptr_t state : states) {
    const uintptr_t part = ClipPartOf(state);
    uintptr_t clip = 0;
    if (part) {
      std::lock_guard<std::mutex> clocks(g_clock_mutex);
      clip = LevelClipLocked(part);
    }
    if (!clip) continue;
    const uintptr_t animation = Word(clip + 0x40);
    add(&rig.rigs, Word(clip + 0x38));
    if (animation) add(&rig.dofs, Word(animation + 0x48));
  }
  return rig;
}

FilmHold FilmHolds() {
  FilmHold hold;
  std::lock_guard<std::mutex> lock(g_mutex);
  for (const auto& [soldier, role] : g_roles) {
    if (role.posed) {
      ++hold.posed;
    } else {
      ++hold.playing;
    }
  }
  hold.clocks = g_own_clocks.size();
  return hold;
}

Outcome LastOutcome() {
  std::lock_guard<std::mutex> lock(g_request_mutex);
  return g_outcome;
}

namespace {

// The pair of spawners the level makes a soldier with (stage.h, Spawn).
struct Spawner {
  uintptr_t character = 0;   // the ServerSPAICharacterSpawnEntity that builds the soldier
  uintptr_t ai = 0;          // its ServerDiceAISpawnerEntity
  uintptr_t data = 0;        // the character spawner's data: its limits
  uintptr_t ai_data = 0;     // the AI spawner's data: its +0x20 is a kit
  uintptr_t record = 0;      // the level's record of its kit (KitRecordOf), 0 for none
  uintptr_t family = 0;      // FamilyOf: what is known of it is known under this
  uintptr_t kind = 0;        // the kit it gives as it stands (stage.h Kinds), 0 when none was read
  std::string kit;           // the kit's path
  size_t alive = 0;          // its soldiers that live
  bool ready = false;        // it can take a request now
};

// A spawner's living soldiers (+0x250 to +0x258).
std::vector<uintptr_t> SoldiersOf(uintptr_t character) {
  std::vector<uintptr_t> soldiers;
  const uintptr_t begin = Word(character + 0x250);
  const size_t count = ListCount(character);
  for (size_t i = 0; i < count; ++i) {
    const uintptr_t soldier = Word(begin + 8 * i);
    if (IsServerSoldier(soldier)) soldiers.push_back(soldier);
  }
  return soldiers;
}

size_t AiPlayers(uintptr_t manager = Word(kAiManager)) {
  const uintptr_t begin = manager ? Word(manager + 0x10) : 0, end = manager ? Word(manager + 0x18) : 0;
  return begin && end >= begin ? static_cast<size_t>((end - begin) / 8) : 0;
}

bool AiPlayerPoolFull() {
  // In the supported campaign build, the allocator refused new soldiers with 99 players
  // and an empty pool, then made one as soon as a slot was released.
  constexpr size_t kAiPlayerLimit = 99;
  const uintptr_t manager = Word(kAiManager);
  uintptr_t begin = 0, end = 0;
  return manager && AiPlayers(manager) >= kAiPlayerLimit &&
         Read(manager + 0x438, &begin) && Read(manager + 0x440, &end) && begin && begin == end;
}

bool ReadSpawner(uintptr_t character, Spawner* out) {
  if (!IsSpawner(character)) return false;
  *out = Spawner();
  out->character = character;
  out->ai = Word(Word(character + 0x240)) - 8;
  out->data = Word(character + 0x40);
  out->ai_data = Word(out->ai + 0x38);
  out->record = KitRecordOf(character);
  out->family = out->record ? out->record : out->ai_data;
  const uintptr_t kit = out->record ? Word(out->record) : out->ai_data ? Word(out->ai_data + 0x20) : 0;
  if (kit && Word(kit) == kKit) {
    out->kind = kit;
    out->kit = AsciiAt(Word(kit + 0x18), 200);
  }
  out->alive = ListCount(character);
  uint8_t enabled = 0, pending = 1, stored = 1, state = 1;
  uint32_t bits = 1, flags = 0;
  int32_t unlimited = 0, alive = 0;
  // Its limit of soldiers alive is read through +0x188: a source of the level's when one is set
  // and live (bit 0x40 of its +0x24), else the int +0x190 points at, the data's own (+0x124).
  // Read live 2026-12-07 on the Prologue's 32 spawners after each had taken its soldiers away:
  // every one read as ready here, and made a soldier again.
  const uintptr_t source = Word(character + 0x188);
  const bool own_limit = !source || (Read(source + 0x24, &flags) && (flags & 0x40) == 0);
  out->ready = out->data && own_limit && Read(character + 0x2BC, &enabled) && enabled == 1 &&
               Read(character + 0x2BF, &pending) && pending == 0 && Read(character + 0x2B8, &bits) && bits == 0 &&
               Read(character + 0x230, &stored) && stored == 0 && Read(out->ai + 0xC0, &state) && state == 0 &&
               Word(character + 0x190) == out->data + 0x124 && Read(out->data + 0x124, &alive) && alive >= 1 &&
               Read(out->data + 0x120, &unlimited) && unlimited == -1;
  return true;
}

bool WriteWord(uintptr_t address, uintptr_t value) {
  return kinhook::memory::WriteSafe(address, &value, sizeof(value));
}

// The kit a spawner gives its next soldier is written where the spawner reads it (its record of
// the level's, and its AI spawner's data when that names a kit), and put back afterwards.
struct KitSwap {
  uintptr_t record = 0, record_was = 0;
  uintptr_t data_at = 0, data_was = 0;
  bool Put(const Spawner& spawner, uintptr_t kit) {
    if (Word(kit) != kKit) return false;
    const uintptr_t at = spawner.ai_data ? spawner.ai_data + 0x20 : 0;
    const uintptr_t named = at ? Word(at) : 0;
    if (named && Word(named) == kKit) {
      if (!WriteWord(at, kit)) return false;
      data_at = at;
      data_was = named;
    }
    if (spawner.record) {
      const uintptr_t was = Word(spawner.record);
      if (Word(was) != kKit || Word(spawner.record + 8) != kKitReference || !WriteWord(spawner.record, kit)) {
        Back();
        return false;
      }
      record = spawner.record;
      record_was = was;
    }
    return record || data_at;
  }
  void Back() {
    if (record) WriteWord(record, record_was);
    if (data_at) WriteWord(data_at, data_was);
    record = data_at = 0;
  }
};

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

// A 16-byte event {table, id, 0} for the game's event handlers, in memory the game may read.
struct Event {
  uintptr_t at = 0;
  explicit Event(uint32_t id) {
    size_t granted = 0;
    at = scratch_memory::Alloc(16, &granted);
    if (!at) return;
    const uint64_t table = kEntityEvent;
    std::memset(reinterpret_cast<void*>(at), 0, 16);
    std::memcpy(reinterpret_cast<void*>(at), &table, 8);
    std::memcpy(reinterpret_cast<void*>(at + 8), &id, 4);
  }
  ~Event() {
    if (at) scratch_memory::Free(at);
  }
  Event(const Event&) = delete;
  Event& operator=(const Event&) = delete;
};

// The soldiers are gone, or about to go: nothing of the stage's holds them any more.
void Forget(const std::vector<uintptr_t>& servers) {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (uintptr_t soldier : servers) {
    g_soldiers.erase(std::remove(g_soldiers.begin(), g_soldiers.end(), soldier), g_soldiers.end());
    for (auto it = g_pairs.begin(); it != g_pairs.end();) {
      if (it->second == soldier) {
        g_performing.erase(it->first);
        g_roles.erase(it->first);   // his part's clock is put back at the next tidying
        it = g_pairs.erase(it);
      } else {
        ++it;
      }
    }
    g_made.erase(std::remove_if(g_made.begin(), g_made.end(), [&](const Made& m) { return m.server_soldier == soldier; }),
                 g_made.end());
    g_played.erase(soldier);
    g_posts.erase(soldier);
    g_asked_out.erase(soldier);
  }
  g_status.soldiers = g_soldiers.size();
}

// A soldier the stage made who is no longer a soldier, or whom his spawner no longer lists, is
// gone (the level took him away, or went itself): he is forgotten.
void Prune() {
  std::vector<Made> made;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    made = g_made;
  }
  std::vector<uintptr_t> gone;
  for (const Made& one : made) {
    if (!IsServerSoldier(one.server_soldier)) {
      gone.push_back(one.server_soldier);
      continue;
    }
    if (!IsSpawner(one.spawner)) continue;   // not to be read just now: he is kept
    const std::vector<uintptr_t> listed = SoldiersOf(one.spawner);
    if (std::find(listed.begin(), listed.end(), one.server_soldier) == listed.end()) gone.push_back(one.server_soldier);
  }
  if (!gone.empty()) Forget(gone);
}

// The level's spawners that give a kit, as core/cast ChooseSlot takes them.
std::vector<SpawnerSlot> ReadSlots(std::vector<Spawner>* spawners) {
  Prune();
  std::vector<uintptr_t> known;
  std::vector<Made> made;
  std::map<uintptr_t, Arms> arms;
  std::map<uintptr_t, Kits> kits;
  std::set<uintptr_t> walks;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    known = g_spawners;
    made = g_made;
    arms = g_arms;
    kits = g_kits;
    walks = g_walks;
  }
  std::vector<SpawnerSlot> slots;
  std::vector<uintptr_t> walking;   // spawners seen for the first time with a soldier on a path
  for (uintptr_t character : known) {
    Spawner one;
    if (!ReadSpawner(character, &one) || one.kind == 0 || one.kit.empty()) continue;
    SpawnerSlot slot;
    slot.id = character;
    slot.kit = one.kit;
    slot.alive = static_cast<int>(one.alive);
    slot.walks = walks.count(character) != 0;
    for (uintptr_t soldier : SoldiersOf(character)) {
      const bool ours = std::any_of(made.begin(), made.end(), [&](const Made& m) { return m.server_soldier == soldier; });
      slot.ours += ours ? 1 : 0;
      // One of its soldiers on a path of the level's, the level's own or one made there: what it
      // makes next is put on that path too (core/cast SpawnerSlot::walks).
      uintptr_t entry = 0;
      int32_t path = -1;
      uint32_t flags = 0;
      if (!slot.walks && PathOf(soldier, &entry, &path, &flags) && path != -1) {
        slot.walks = true;
        walking.push_back(character);
      }
    }
    slot.ready = one.ready;
    if (const auto found = arms.find(one.family); found != arms.end()) slot.arms = found->second;
    if (const auto found = kits.find(one.family); found != kits.end()) slot.kits = found->second;
    slots.push_back(std::move(slot));
    if (spawners) spawners->push_back(std::move(one));
  }
  if (!walking.empty()) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_walks.insert(walking.begin(), walking.end());
  }
  return slots;
}

// What the level's own soldiers say of their spawners, as they stand now (core/cast ArmsSeen,
// KitsSeen): a first guess, taken only for a family of spawners nothing is known of yet. A family
// is taken to arm when one of its soldiers has his weapon out, and to give the kit asked when one
// of them is of the kit it names. That none is says nothing: a soldier a director made there
// before, of another kit, would speak against a spawner that gave him just what was asked
// (measured live 2026-12-07: one such soldier left at the Engineer's spawner had it read as
// ignoring its kit). Only a soldier the stage made itself settles that a spawner ignores the kit.
void Learn() {
  struct Said {
    bool arms = false, armed = false;
    bool kits = false, given = false;
  };
  std::map<uintptr_t, Said> said;
  for (const actors::Actor& actor : actors::List()) {
    if (actor.player) continue;
    const uintptr_t server = ServerOf(actor.entity);
    Spawner spawner;
    if (!server || !ReadSpawner(Word(server + 0x130), &spawner) || !spawner.family) continue;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (std::any_of(g_made.begin(), g_made.end(), [&](const Made& m) { return m.server_soldier == server; })) continue;
    }
    Said& one = said[spawner.family];
    bool armed = false;
    if (ClientArmed(actor.entity, &armed)) {
      one.arms = true;
      one.armed = one.armed || armed;
    }
    const OfKit of = IsOfKit(spawner.kind, actor.entity);
    if (of != OfKit::NotKnown) {
      one.kits = true;
      one.given = one.given || of == OfKit::Yes;
    }
  }
  std::lock_guard<std::mutex> lock(g_mutex);
  for (const auto& [family, one] : said) {
    if (one.arms) {
      const auto known = g_arms.find(family);
      g_arms[family] = ArmsSeen(known == g_arms.end() ? Arms::Unknown : known->second, one.armed, false);
    }
    if (one.kits && one.given) {
      const auto known = g_kits.find(family);
      g_kits[family] = KitsSeen(known == g_kits.end() ? Kits::Unknown : known->second, true, false);
    }
  }
}

// What Unspawn says when a spawner was asked and its soldiers are still there.
constexpr char kStayed[] = "the spawner took the request and its soldiers stayed";

// Asks spawners to take all their soldiers away: the game's Unspawn event to each one's AI spawner.
// Measured live 2026-12-07 in the Prologue: 24 soldiers of one spawner were gone 1.15 s later, their
// AI players and their client halves with them, and the spawner made soldiers again afterwards; all
// 67 AI soldiers of the level went this way, and none came back. A table probe is taken off a
// soldier's brain before he goes. `taken` counts the soldiers that went; false when a spawner kept
// its soldiers, with the reason in `error`.
bool Unspawn(const std::vector<uintptr_t>& characters, size_t* taken, std::string* error) {
  *taken = 0;
  struct Asked {
    Spawner spawner;
    std::vector<uintptr_t> soldiers;
    bool sent = false;
  };
  std::vector<Asked> asked;
  std::vector<uintptr_t> all;
  for (uintptr_t character : characters) {
    Asked one;
    if (!g_supported || !ReadSpawner(character, &one.spawner)) {
      *error = "not a spawner of this level";
      return false;
    }
    one.soldiers = SoldiersOf(character);
    if (ListCount(character) == 0) continue;
    all.insert(all.end(), one.soldiers.begin(), one.soldiers.end());
    asked.push_back(std::move(one));
  }
  if (asked.empty()) return true;
  Event event(kUnspawn);
  if (!event.at) {
    *error = "no memory";
    return false;
  }
  // What the stage knows of them, to put back should they stay after all.
  std::vector<Made> made;
  std::map<uintptr_t, uintptr_t> pairs;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const Made& one : g_made) {
      if (std::find(all.begin(), all.end(), one.server_soldier) != all.end()) made.push_back(one);
    }
    for (const auto& pair : g_pairs) {
      if (std::find(all.begin(), all.end(), pair.second) != all.end()) pairs.insert(pair);
    }
  }
  // Where the game keeps the path each of the stage's own follows: what the stage paused there is
  // let go once he is gone (the game uses an agent's records again for the next one it makes).
  std::map<uintptr_t, uintptr_t> paths;
  for (const Made& one : made) {
    uintptr_t entry = 0;
    int32_t path = -1;
    uint32_t flags = 0;
    if (PathOf(one.server_soldier, &entry, &path, &flags)) paths[one.server_soldier] = entry;
  }
  {
    // No call of the stage's is on one of their brains now, and none comes after: they are
    // forgotten before the mutex is let go (OnBrain refuses a soldier the stage does not know).
    std::lock_guard<std::mutex> lock(g_call_mutex);
    Forget(all);
    for (uintptr_t soldier : all) {
      const uintptr_t brain = ComponentOf(soldier, kBrain);
      std::string ignored;
      if (brain && vtable_probe::Has(brain)) vtable_probe::Remove(brain, &ignored);
    }
  }
  const auto started = std::chrono::steady_clock::now();
  for (Asked& one : asked) {
    const uint64_t args[4] = {one.spawner.ai, event.at, 0, 0};
    one.sent = OnSpawner(one.spawner.character, kAiSpawnerOnEvent, args, error);
    if (!one.sent) break;   // no spawner answers: the next would fail the same way
  }
  const auto left = [&] {
    size_t count = 0;
    for (const Asked& one : asked) count += ListCount(one.spawner.character);
    return count;
  };
  const bool sent = std::all_of(asked.begin(), asked.end(), [](const Asked& one) { return one.sent; });
  const bool gone = WaitFor(sent ? 8000 : 2500, [&] { return left() == 0; });
  // Whoever is still listed stays, and is known again as he was; whoever went is forgotten once
  // more (a scan that ended meanwhile may have found him still).
  std::vector<uintptr_t> stayed;
  for (const Asked& one : asked) {
    const std::vector<uintptr_t> listed = SoldiersOf(one.spawner.character);
    stayed.insert(stayed.end(), listed.begin(), listed.end());
  }
  std::vector<uintptr_t> went;
  for (uintptr_t soldier : all) {
    if (std::find(stayed.begin(), stayed.end(), soldier) == stayed.end()) went.push_back(soldier);
  }
  Forget(went);
  for (uintptr_t soldier : went) UnguardServerSoldier(soldier);
  *taken = went.size();
  size_t let_go = 0;
  for (uintptr_t soldier : went) {
    const auto found = paths.find(soldier);
    uint32_t flags = 0;
    if (found == paths.end() || !Read(found->second + kPathFlags, &flags) || (flags & kPathPaused) == 0) continue;
    if (ChangeBits(found->second + kPathFlags, kPathPaused, false)) ++let_go;
  }
  if (let_go) log::Line("stage: %zu paused paths let go with the soldiers that went", let_go);
  if (!stayed.empty()) {
    std::lock_guard<std::mutex> lock(g_mutex);
    for (uintptr_t soldier : stayed) {
      if (std::find(g_soldiers.begin(), g_soldiers.end(), soldier) == g_soldiers.end()) g_soldiers.push_back(soldier);
    }
    for (const Made& one : made) {
      const bool known = std::any_of(g_made.begin(), g_made.end(), [&](const Made& m) { return m.server_soldier == one.server_soldier; });
      if (!known && std::find(stayed.begin(), stayed.end(), one.server_soldier) != stayed.end()) g_made.push_back(one);
    }
    for (const auto& pair : pairs) {
      if (std::find(stayed.begin(), stayed.end(), pair.second) != stayed.end()) g_pairs.insert(pair);
    }
    g_status.soldiers = g_soldiers.size();
  }
  log::Line("stage: %zu of %zu soldiers of %zu spawners taken away in %.1f s", went.size(), all.size(), asked.size(),
            std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
  if (!gone && sent) *error = kStayed;
  return gone;
}

// Takes out of the mailbox of a soldier the stage made what should not lie there (core/cast
// ShouldClearMailbox): what the level plays on him, and a cue of the director's that is over. The
// same call as Stop, and he stands as a soldier with nothing to do, held by his own AI. True when
// there was something and it is gone. Measured live: on four with the level's state (2026-12-07: a
// forklift vignette, two of giving orders, a post 14 m away) the layer was empty within 0.5 s and
// still 30 s later; on seven with a finished flinch (2026-12-08) it was empty within 0.5 s, the
// game's own record of the AI no longer had him in a state, and none moved or turned afterwards.
// One the director borrowed from the level keeps what he has.
enum class Took { Nothing, Cue, Levels };   // what was taken out: the director's cue that was over, or the level's state
Took QuietMade(uintptr_t client_soldier) {
  Cast cast;
  std::string error;
  if (!IsMade(client_soldier) || !Resolve(client_soldier, &cast, &error)) return Took::Nothing;
  const uintptr_t player = PlayerOf(cast.soldier);
  std::lock_guard<std::mutex> mailbox(g_mailbox_mutex);
  const bool performing = Performing(client_soldier);
  uint8_t layer = 0;
  const uintptr_t state = StateInMailbox(player, &layer);
  uintptr_t played = 0;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto found = g_played.find(cast.soldier);
    if (found != g_played.end()) played = found->second;
  }
  if (!ShouldClearMailbox(state, played, performing)) return Took::Nothing;
  // Asked once, it goes when his motion machine next runs: in a frozen world that is when the world
  // moves, and asking again each pass would only hold up the keeper (core/cast AskOut).
  const bool frozen = world_time::Get().stopped();
  {
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(g_mutex);
    AskedOut& asked = g_asked_out[cast.soldier];
    if (!AskOut(state, asked.state, std::chrono::duration<double>(now - asked.at).count(), frozen)) return Took::Nothing;
    asked.state = state;
    asked.at = now;
  }
  const bool levels = PlayedByTheLevel(state, played);
  const std::string name = StateName(state);
  const uint64_t args[4] = {player, layer, 0, 0};
  world_time::Breathe(400);   // his brain does not run in a frozen world (world_time.h)
  if (!OnBrain(cast.brain, kAbortLayer, args, &error)) {
    log::Line("stage: %s on %p (%s) could not be taken out: %s", levels ? "what the level plays" : "the cue that is over",
              reinterpret_cast<void*>(cast.soldier), name.c_str(), error.c_str());
    return Took::Nothing;
  }
  // The layer is empty a few ticks later.
  const bool gone = WaitFor(frozen ? 300 : 800, [&] { return StateInMailbox(player, nullptr) != state; });
  log::Line("stage: %s %s on %p: %s", levels ? "the level played" : "over, the cue", name.c_str(),
            reinterpret_cast<void*>(cast.soldier),
            gone ? "taken out" : frozen ? "asked out; it goes when the world runs" : "asked to stop, and it is still there");
  if (!gone) return Took::Nothing;
  return levels ? Took::Levels : Took::Cue;
}

// Ends what his AI has him at. Some kinds of soldier set off the moment they are made, before
// their AI is held, and a walk begun goes on to its end, held or not (measured live 2026-12-08: a
// squad soldier ran on at 4.7 m/s, 1.6 s after his AI was held and for as long as he was watched).
// A state in his mailbox ends it: his AI lets go of what it had him at as soon as the game's record
// has him in a state (AiHasHimInState), and does not take it up again when the state is taken out.
// So a flinch of the level's is played and taken out again two ticks after the game took note:
// 0.2 s of it, of which nothing shows. Measured: he stood within 0.3 s, for as long as he was
// watched, and his turn held. `with`: the cue. False when no cue plays on him, or it stayed.
bool Still(uintptr_t client_soldier, std::string* with) {
  Cast cast;
  std::string error;
  if (!Resolve(client_soldier, &cast, &error)) return false;
  const uintptr_t player = PlayerOf(cast.soldier);
  if (!player) return false;
  std::vector<std::string> names;
  for (const Cue& cue : Cues()) names.push_back(cue.name);
  std::lock_guard<std::mutex> mailbox(g_mailbox_mutex);
  world_time::Breathe(800);   // his brain does not run in a frozen world (world_time.h)
  bool played = false;
  for (size_t index : ReleaseCues(names)) {
    if (g_stop) return false;
    if (PlayCue(client_soldier, index, &error)) {
      *with = names[index];
      played = true;
      break;
    }
  }
  if (!played) {
    log::Line("stage: nothing ends what the AI of %p has him at: %s", reinterpret_cast<void*>(cast.soldier), error.c_str());
    return false;
  }
  bool noted = false;
  WaitFor(400, [&] {
    bool in_state = false;
    noted = AiHasHimInState(cast.soldier, &in_state) && in_state;
    return noted;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(noted ? 70 : 150));
  uint8_t layer = 0;
  const uintptr_t state = StateInMailbox(player, &layer);
  bool out = state == 0;
  if (state) {
    const uint64_t args[4] = {player, layer, 0, 0};
    out = OnBrain(cast.brain, kAbortLayer, args, &error) && WaitFor(800, [&] { return StateInMailbox(player, nullptr) == 0; });
  }
  if (!out) log::Line("stage: the cue that ends what %p was at stayed in his mailbox: %s", reinterpret_cast<void*>(cast.soldier), error.c_str());
  return out;
}

void PlaceMachineToo(uintptr_t client_soldier, const float position[3]);

// Settles a soldier of the stage's own just put in his place (`lifted`: his mark, and how far over
// it he was put): on it, standing, turned to `heading`, with nothing of the level's on him. What he
// needs is done one thing at a time, in the order of core/cast NextToSettle, each tried twice.
// Measured live 2026-12-08 on the Prologue's 22 kinds: the level played a state of its own on 14 of
// them (five were taken to a post up to 26 m away), four ran off the moment they were made, and all
// 22 stood on their places, turned, afterwards. One just made (`fresh`) has what his AI was at
// ended once, seen to walk or not: in a frozen world a walk does not show until the world runs.
// He stays the soldier given whether it worked or not. Where he was put is kept (g_posts): the
// level's state may still come after this.
// Returns how far from his place he is left, along the ground; -1 when he was not found.
float SettlePlaced(uintptr_t client_soldier, const float lifted[3], float heading, bool fresh) {
  std::lock_guard<std::mutex> settle(g_settle_mutex);
  Cast cast;
  std::string error;
  if (!Resolve(client_soldier, &cast, &error)) return -1;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    Post& post = g_posts[cast.soldier];
    for (int i = 0; i < 3; ++i) post.lifted[i] = lifted[i];
    post.heading = heading;
    post.at = std::chrono::steady_clock::now();
  }
  const uintptr_t player = PlayerOf(cast.soldier);
  // Two looks a couple of ticks of the world's time apart tell a walk (core/cast WalkLookSeconds:
  // in a world that stands it cannot be told, and he counts as standing). `at`: where he is.
  const auto walks = [&](float at[3]) {
    world_time::Breathe(600);
    const world_time::State time = world_time::Get();
    const float scale = time.found ? time.value : 1.0f;
    const float wait = WalkLookSeconds(scale);
    float before[3];
    const auto looked = std::chrono::steady_clock::now();
    if (!ServerPosition(cast.soldier, before)) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(wait > 0 ? static_cast<int>(wait * 1000) : 66));
    if (!ServerPosition(cast.soldier, at)) return false;
    const float seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - looked).count();
    return wait > 0 && Walks(before, at, seconds * scale);
  };
  Standing standing;
  standing.fresh = fresh;
  Tried tried;
  std::string did;   // for the log: what was done to him besides the turn
  while (!g_stop && !g_leaving) {
    float after[3] = {lifted[0], lifted[1], lifted[2]};
    standing.walking = walks(after);
    const float dx = after[0] - lifted[0], dz = after[2] - lifted[2];
    standing.off = std::sqrt(dx * dx + dz * dz);
    uintptr_t played = 0;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      const auto found = g_played.find(cast.soldier);
      if (found != g_played.end()) played = found->second;
    }
    standing.mailbox = ShouldClearMailbox(StateInMailbox(player, nullptr), played, Performing(client_soldier));
    const Settle next = NextToSettle(standing, tried);
    if (next == Settle::Done) break;
    if (next == Settle::ClearMailbox) {
      ++tried.cleared;
      QuietMade(client_soldier);   // or the keeper has, a moment before: what counts is what lies there now
      did += StateInMailbox(player, nullptr) ? ", his mailbox not emptied" : ", his mailbox emptied";
      standing.turned = false;     // what was there may have turned him
    } else if (next == Settle::Still) {
      ++tried.stilled;
      const char* why = standing.walking ? "he walked" : standing.refused ? "a turn did not hold" : "";
      std::string with;
      const bool stilled = Still(client_soldier, &with);
      // What is done to every new soldier is not said each time: only when he walked, or it failed.
      if (*why) {
        did += std::string(stilled ? ", stilled (" : ", not stilled (") + why + ")";
      } else if (!stilled) {
        did += ", not stilled";
      }
      // He comes to rest over the next ticks (0.3 s from a run): looked at before that, he would
      // be taken for walking still.
      if (stilled && standing.walking) {
        WaitFor(800, [&] {
          float at[3];
          return !walks(at);
        });
      }
      standing.turned = false;
      standing.refused = false;
    } else if (next == Settle::PutBack) {
      ++tried.put_back;
      char text[64];
      std::snprintf(text, sizeof(text), ", put back from %.2f m", standing.off);
      if (MarkAt(client_soldier, lifted, &error, false)) {
        // Also move his motion machine's transform slot so the next evaluation tick does not pull him
        // straight back to his previous slot position (seen live 2026-12-10: 251.51 m twice in a row).
        PlaceMachineToo(client_soldier, lifted);
        did += text;
        std::this_thread::sleep_for(std::chrono::milliseconds(150));   // his client half follows
      } else {
        did += ", not put back: " + error;
      }
    } else {
      ++tried.turned;
      standing.turned = Face(client_soldier, heading, &error);
      standing.refused = !standing.turned;
      if (!standing.turned) did += ", a turn did not hold: " + error;
    }
  }
  if (did.empty() && standing.turned) return standing.off;   // as most are: put there, turned, done
  log::Line("stage: settled %p%s; he is %.2f m from his place, %s%s%s", reinterpret_cast<void*>(cast.soldier), did.c_str(),
            standing.off, standing.turned ? "turned" : "NOT turned", standing.walking ? ", WALKING" : "",
            standing.mailbox ? ", with something in his mailbox" : "");
  return standing.off;
}

std::vector<uintptr_t> KeptSoldiers();   // the soldiers the keeper holds on a mark (below)

// One made before that no actor has: he is moved to the place and given again.
bool GiveAgain(const float position[3], float heading, const std::vector<uintptr_t>& taken, uint64_t kind, float lift,
               uintptr_t* client) {
  Prune();
  std::vector<Made> made;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    made = g_made;
  }
  // Nor one the keeper holds on a mark, whoever asks: `stage spawn` passed no actors, and gave an
  // actor's own soldier away (2026-12-08; the keeper put him back 0.6 s later).
  std::vector<uintptr_t> kept = taken;
  for (uintptr_t soldier : KeptSoldiers()) kept.push_back(soldier);
  for (const Made& one : made) {
    actors::Actor actor;
    if (!one.right || !one.client_soldier || IsTaken(kept, one.client_soldier)) continue;
    if (!actors::Find(one.client_soldier, &actor) || !IsServerSoldier(one.server_soldier)) continue;
    if (kind != 0 && one.kind != kind) continue;
    const float lifted[3] = {position[0], position[1] + lift, position[2]};
    std::string error;
    // Moved, he is the one given, turned or not: another made in the same place would stand in him.
    if (!MarkAt(one.client_soldier, lifted, &error, true)) continue;
    // His client half follows within a frame or two: where he is, is read after that.
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    SettlePlaced(one.client_soldier, lifted, heading, false);
    *client = one.client_soldier;
    return true;
  }
  return false;
}

// What a soldier just made turned out to be.
struct Seen {
  OfKit of = OfKit::NotKnown;   // of the kit asked
  int of_after_ms = -1;         // when that could be read
  bool arms_read = false;
  bool armed = false;           // his weapon was in his hands when the watch ended
  int weapon_since_ms = 0;      // since when it was as it ended
  std::string weapon_line;      // how it went, for the log
};

// A new soldier's weapon is not settled as he appears: it showed in his hands 0 to 1.0 s after his
// client half was found (measured live 2026-12-07). It counts once it has been in his hands for
// kWeaponSteadyMs; one who still has none after kWeaponWatchMs came without, unless a state of the
// level's lay in his mailbox meanwhile (core/cast WeaponSeen). A look that says nothing by
// kWeaponGiveUpMs is left at that: nothing is learned of his spawner. Who he was built as is
// waited for as long as kCharacterWaitMs (CharacterOf).
// What cannot be seen here: a soldier of the squad's spawners may put his weapon away minutes
// later (two of three did, the Prologue emptied; what made them is not known), and one made into
// a spawner whose soldier has his put away comes without from the start.
constexpr int kWeaponGiveUpMs = 5000;
constexpr int kCharacterWaitMs = 600;

// The record of a soldier the stage made, changed in place.
template <typename Change>
void ChangeMade(uintptr_t server_soldier, Change change) {
  std::lock_guard<std::mutex> lock(g_mutex);
  for (Made& one : g_made) {
    if (one.server_soldier == server_soldier) change(one);
  }
}

// One soldier of `kit` from the spawner chosen, put at `position`: the level's own chain, run once
// more (stage.h, Spawn). He is in `out` and among the stage's own from the moment the spawner has
// built him, whatever fails after that.
bool MakeAt(const Spawner& spawner, const SlotChoice& choice, uintptr_t kit, const std::string& kit_path,
            const float position[3], float heading, float lift, Made* out, Seen* seen, std::string* error) {
  std::vector<uintptr_t> clients_before;
  for (const actors::Actor& actor : actors::List()) clients_before.push_back(actor.entity);
  const std::vector<uintptr_t> before = SoldiersOf(spawner.character);
  Made made;
  made.spawner = spawner.character;
  made.kind = kit;
  made.kit = kit_path;
  made.spawner_before = ListCount(spawner.character);
  made.players_before = AiPlayers();
  made.clients_before = clients_before.size();
  const auto started = std::chrono::steady_clock::now();

  Event event(kSpawn);
  if (!event.at) {
    *error = "no memory";
    return false;
  }
  // His kit is written where the spawner reads it for as long as the request takes, and the
  // spawner's limit of one soldier alive is lifted while it holds one; both are put back.
  KitSwap swap;
  if (choice.swap_kit && !swap.Put(spawner, kit)) {
    *error = "the spawner's kit could not be written";
    return false;
  }
  const uintptr_t limit_at = spawner.character + 0x190;
  if (choice.lift_limit && !WriteWord(limit_at, spawner.data + 0x120)) {
    swap.Back();
    *error = "the spawner could not be written";
    return false;
  }
  const uint64_t args[4] = {spawner.ai, event.at, 0, 0};
  const bool sent = OnSpawner(spawner.character, kAiSpawnerOnEvent, args, error);
  const bool built = sent && WaitFor(6000, [&] { return ListCount(spawner.character) > made.spawner_before; });
  if (choice.lift_limit) WriteWord(limit_at, spawner.data + 0x124);
  swap.Back();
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
  for (uintptr_t soldier : SoldiersOf(spawner.character)) {
    if (std::find(before.begin(), before.end(), soldier) == before.end()) made.server_soldier = soldier;
  }
  if (!made.server_soldier) {
    *error = "what the spawner made is not a soldier";
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_soldiers.push_back(made.server_soldier);
    g_status.soldiers = g_soldiers.size();
    g_made.push_back(made);
    GuardServerSoldier(made.server_soldier);
    g_played.erase(made.server_soldier);   // nothing was played on him yet, whoever had his memory before
  }
  StartKeeper();
  *out = made;
  uintptr_t brain = 0;
  if (!WaitFor(3000, [&] { return (brain = ComponentOf(made.server_soldier, kBrain)) != 0; })) {
    *error = "the new soldier has no AI brain";
    return false;
  }
  // A soldier of the director's is held: he does what the director says and nothing by himself.
  // (Held, he is still moved, turned and cued: measured live 2026-12-07.)
  uint8_t takes = 0;
  if (Read(brain + 0x80, &takes) && takes) {
    Event pause(kPause);
    const uint64_t hold[4] = {brain, pause.at, 0, 0};
    std::string why;
    if (!pause.at || !OnBrain(brain, kBrainOnEvent, hold, &why)) {
      log::Line("stage: the new soldier is not held: %s", pause.at ? why.c_str() : "no memory");
    }
  }
  // He is moved to his place first: alone there, his client half is told from every other.
  const float lifted[3] = {position[0], position[1] + lift, position[2]};
  if (!MoveServer(made.server_soldier, brain, lifted, heading, error)) return false;
  const bool twin = WaitFor(6000, [&] {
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
  if (!twin) {
    *error = "the new soldier did not show on the client within 6 s";
    return false;
  }
  made.players_after = AiPlayers();
  made.clients_after = actors::List().size();
  made.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pairs[made.client_soldier] = made.server_soldier;
  }
  ChangeMade(made.server_soldier, [&](Made& one) { one = made; });
  // He is not drawn until the director says so (its cast draws what the plugin hid, when he is to
  // be seen): the level may play a state of its own on a new soldier and take him to a post of its
  // own until the stage has taken it out and put him back (measured live 2026-12-08, the Prologue
  // emptied: 9 of 21 new soldiers, up to 28 m away, for about a second).
  actors::SetVisible(made.client_soldier, false);
  // In a frozen world he is there but not drawn, and not yet what he will be, until a little of
  // the world's time has passed.
  world_time::Pass(0.12f);
  // What came: his weapon, and who he was built as. A state the level plays on him as he is made
  // may have him put his weapon away, which says nothing of his spawner (core/cast WeaponSeen): it
  // is taken out here as the keeper would, and the weapon is given the watch again from then on.
  const uintptr_t mailbox = PlayerOf(made.server_soldier);
  const auto looked = std::chrono::steady_clock::now();
  const auto since = [&] {
    return static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - looked).count());
  };
  const auto note = [&](const std::string& what, int at) {
    if (seen->weapon_line.size() < 160) {
      seen->weapon_line += (seen->weapon_line.empty() ? "" : ", ") + what + " from " + std::to_string(at) + " ms";
    }
  };
  int weapon = -1;    // as last read: 1 in his hands, 0 put away
  int busy_at = -1;   // when his mailbox last held a state of the level's; -1: it never did
  WeaponLook look = WeaponLook::Wait;
  WaitFor(kWeaponGiveUpMs, [&] {
    int at = since();
    if (seen->of == OfKit::NotKnown) {
      seen->of = IsOfKit(kit, made.client_soldier);
      if (seen->of != OfKit::NotKnown) seen->of_after_ms = at;
    }
    if (seen->of == OfKit::No) return true;   // not the soldier asked for: his weapon does not matter
    if (mailbox && StateInMailbox(mailbox, nullptr)) {
      if (busy_at < 0) note("a state of the level's on him", at);
      QuietMade(made.client_soldier);
      at = since();
      busy_at = at;
    }
    bool now = false;
    if (ClientArmed(made.client_soldier, &now)) {
      if (weapon != (now ? 1 : 0)) {
        weapon = now ? 1 : 0;
        seen->weapon_since_ms = at;
        note(now ? "in his hands" : "put away", at);
      }
      seen->armed = now;
      look = WeaponSeen(now, at - seen->weapon_since_ms, busy_at < 0 ? at : at - busy_at);
    }
    return look != WeaponLook::Wait && (seen->of != OfKit::NotKnown || at >= kCharacterWaitMs);
  });
  seen->arms_read = look != WeaponLook::Wait;
  if (!seen->arms_read && weapon >= 0) note("not settled when the watch ended", since());
  made.armed = seen->armed;
  made.right = seen->of != OfKit::No;
  ChangeMade(made.server_soldier, [&](Made& one) { one = made; });
  *out = made;
  log::Line("stage: made a soldier: server %p, client %p, spawner %p (its soldiers %zu -> %zu, AI players %zu -> %zu, "
            "client soldiers %zu -> %zu) in %.1f s; kit %s: %s (%d ms); weapon %s",
            reinterpret_cast<void*>(made.server_soldier), reinterpret_cast<void*>(made.client_soldier),
            reinterpret_cast<void*>(made.spawner), made.spawner_before, made.spawner_after, made.players_before,
            made.players_after, made.clients_before, made.clients_after, made.seconds, KitLabel(kit_path).c_str(),
            seen->of == OfKit::Yes ? "his" : seen->of == OfKit::No ? "NOT his (the spawner made its own)" : "not checked",
            seen->of_after_ms, seen->weapon_line.empty() ? "not read" : seen->weapon_line.c_str());
  return true;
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
  // The level's soldiers, and with them its spawners.
  if (!Get().ready) {
    std::string ignored;
    Refresh(&ignored);
    if (!WaitFor(20000, [] { return Get().ready; })) {
      *error = "the level's soldiers could not be read";
      return false;
    }
  }
  uintptr_t kit = static_cast<uintptr_t>(kind);
  std::string kit_path;
  if (kit) {
    if (Word(kit) != kKit) {
      *error = "that kind of soldier is not in this level";
      return false;
    }
    kit_path = AsciiAt(Word(kit + 0x18), 200);
  }
  std::vector<uint64_t> skipped;
  {
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto it = g_refused_spawners.begin(); it != g_refused_spawners.end();) {
      const bool expired = now - it->second.at > std::chrono::seconds(60) || ListCount(it->first) < it->second.alive;
      if (expired) {
        it = g_refused_spawners.erase(it);
      } else {
        skipped.push_back(it->first);
        ++it;
      }
    }
  }
  constexpr int kMaxSpawnerTries = 6;
  int spawner_tries = 0;
  std::vector<uint64_t> reclaim_skip;
  int reclaim_tries = 0;
  for (int attempt = 0;; ++attempt) {
    std::vector<Spawner> spawners;
    std::vector<SpawnerSlot> slots = ReadSlots(&spawners);
    if (AiPlayerPoolFull()) {
      // Protect any spawner that holds a borrowed film actor so we only reclaim unused ambient AI.
      if (reclaim_tries == 0) {
        std::vector<uintptr_t> active_actors = taken;
        for (uintptr_t kept : KeptSoldiers()) active_actors.push_back(kept);
        for (uintptr_t actor_client : active_actors) {
          const uintptr_t server = ServerOf(actor_client);
          const uintptr_t actor_spawner = server ? Word(server + 0x130) : 0;
          if (actor_spawner &&
              std::find(reclaim_skip.begin(), reclaim_skip.end(), actor_spawner) == reclaim_skip.end()) {
            reclaim_skip.push_back(actor_spawner);
          }
        }
      }
      while (AiPlayerPoolFull() && reclaim_tries < 3 && !g_leaving && !g_stop) {
        const uint64_t victim = ChooseReclaimSpawner(slots, reclaim_skip);
        if (!victim) break;
        reclaim_skip.push_back(victim);
        ++reclaim_tries;
        size_t freed = 0;
        std::string reclaim_err;
        if (Unspawn({static_cast<uintptr_t>(victim)}, &freed, &reclaim_err) && freed > 0) {
          WaitFor(2500, [] { return !AiPlayerPoolFull(); });
          log::Line("stage: freed %zu ambient AI soldier(s) from spawner %p to make room in the 99-player pool (now %zu active)",
                    freed, reinterpret_cast<void*>(victim), AiPlayers());
          slots = ReadSlots(&spawners);
          if (!AiPlayerPoolFull()) break;
        }
      }
      if (AiPlayerPoolFull()) {
        *error = "the campaign AI pool is full (99 active AI players)";
        return false;
      }
    }
    if (!kit) {
      // No kind in particular: the level's ordinary soldier.
      kit_path = CommonestKit(slots);
      for (const Spawner& one : spawners) {
        if (one.kit == kit_path) kit = one.kind;
      }
    }
    if (!kit || kit_path.empty()) {
      *error = "this level has no spawner of AI soldiers to make one with";
      return false;
    }
    SlotChoice choice;
    if (!ChooseSlot(slots, kit_path, skipped, &choice)) {
      if (!skipped.empty()) {
        *error = "every ready spawner refused to make a soldier";
      } else {
        *error = "none of the level's spawners can take a request now";
      }
      return false;
    }
    if (choice.kits == Kits::Ignored) {
      *error = "the spawners of this level that can take a request make a soldier of their own, not the kind asked for";
      return false;
    }
    const Spawner spawner = *std::find_if(spawners.begin(), spawners.end(),
                                          [&](const Spawner& s) { return s.character == choice.spawner; });
    // What a soldier does by himself goes by his spawner (core/cast ChooseSlot): said when he does
    // not come from one of the level's ordinary ones.
    if (!choice.ordinary) {
      log::Line("stage: none of the level's ordinary spawners can take a request: a soldier of %s comes from %p (%s)",
                KitLabel(kit_path).c_str(), reinterpret_cast<void*>(spawner.character), KitLabel(spawner.kit).c_str());
    } else if (choice.walks) {
      log::Line("stage: every ordinary spawner that can take a request has its soldiers walk a path: a soldier of %s "
                "comes from %p, the following of his path paused",
                KitLabel(kit_path).c_str(), reinterpret_cast<void*>(spawner.character));
    }
    Made made;
    Seen seen;
    size_t gone = 0;
    std::string ignored;
    if (!MakeAt(spawner, choice, kit, kit_path, position, heading, lift, &made, &seen, error)) {
      // What was built and could not be finished goes again, when it can go alone.
      if (made.server_soldier && choice.alone) Unspawn({spawner.character}, &gone, &ignored);
      // If this spawner built nobody (e.g. hit Frostbite's 4-soldier per-spawner cap), remember it and
      // immediately fall back to the next ready spawner instead of failing the user's add-actor request.
      if (!made.server_soldier && !g_leaving && !g_stop && ++spawner_tries < kMaxSpawnerTries) {
        {
          std::lock_guard<std::mutex> lock(g_mutex);
          g_refused_spawners[spawner.character] = RefusedSpawner{ListCount(spawner.character), std::chrono::steady_clock::now()};
        }
        skipped.push_back(spawner.character);
        log::Line("stage: trying another spawner after %p failed (%s)", reinterpret_cast<void*>(spawner.character),
                  error->c_str());
        --attempt;   // spawner refusal does not consume a kit/weapon attempt
        continue;
      }
      return false;
    }
    // What the spawner gave is known now (core/cast KitsSeen, ArmsSeen).
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      if (seen.of != OfKit::NotKnown) {
        const auto known = g_kits.find(spawner.family);
        g_kits[spawner.family] = KitsSeen(known == g_kits.end() ? Kits::Unknown : known->second, seen.of == OfKit::Yes, true);
      }
      if (seen.arms_read) {
        const auto known = g_arms.find(spawner.family);
        g_arms[spawner.family] = ArmsSeen(known == g_arms.end() ? Arms::Unknown : known->second, seen.armed, true);
      }
    }
    const bool last = attempt + 1 >= kArmedTries || g_leaving || g_stop;
    if (seen.of == OfKit::No) {
      // Not the soldier asked for: he goes when he can go alone, and is never given to an actor.
      if (choice.alone) Unspawn({spawner.character}, &gone, &ignored);
      if (last) {
        *error = "the level's spawners gave a soldier of their own, not the kind asked for";
        return false;
      }
      continue;
    }
    if (seen.arms_read && !seen.armed && !last && WorthMakingAgain(ReadSlots(nullptr), spawner.character, kit_path) &&
        Unspawn({spawner.character}, &gone, &ignored)) {
      log::Line("stage: he came with empty hands: made again elsewhere");
      continue;
    }
    const float lifted[3] = {position[0], position[1] + lift, position[2]};
    SettlePlaced(made.client_soldier, lifted, heading, true);
    *client = made.client_soldier;
    *was_made = true;
    return true;
  }
}

// One piece of work at a time on a thread of the stage's own: a soldier made, a spawner's soldiers
// taken away, the level cleared. The work returns what to write down when it is over, which is
// done in the same breath as the stage is free again.
std::mutex g_spawn_mutex;
std::thread g_spawn_thread;
bool g_working = false;
Spawned g_spawned;
Cleared g_cleared;

bool StartWork(std::function<std::function<void()>()> work) {
  std::lock_guard<std::mutex> lock(g_spawn_mutex);
  if (g_working || g_leaving || !g_supported) return false;
  if (g_spawn_thread.joinable()) g_spawn_thread.join();
  g_working = true;
  g_spawn_thread = std::thread([work = std::move(work)]() {
    const std::function<void()> written = work();
    std::lock_guard<std::mutex> inner(g_spawn_mutex);
    if (written) written();
    g_working = false;
  });
  return true;
}

// Every spawner of the level that has soldiers takes them away. `only_ours`: only those that hold
// none but the director's own. A spawner in `spared` keeps its soldiers (it takes all or none).
bool TakeAway(bool only_ours, const std::vector<uintptr_t>& spared, size_t* spawners, size_t* soldiers, std::string* error) {
  *spawners = *soldiers = 0;
  std::vector<uintptr_t> which;
  if (only_ours) {
    for (const SpawnerSlot& slot : ReadSlots(nullptr)) {
      if (MayUnspawn(slot)) which.push_back(static_cast<uintptr_t>(slot.id));
    }
  } else {
    std::vector<uintptr_t> known;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      known = g_spawners;
    }
    for (uintptr_t character : known) {
      if (IsSpawner(character) && ListCount(character) > 0) which.push_back(character);
    }
  }
  which.erase(std::remove_if(which.begin(), which.end(),
                             [&](uintptr_t one) { return std::find(spared.begin(), spared.end(), one) != spared.end(); }),
              which.end());
  if (which.empty()) return true;
  const bool ok = Unspawn(which, soldiers, error);
  for (uintptr_t character : which) *spawners += ListCount(character) == 0 ? 1 : 0;
  return ok;
}

}  // namespace

bool SpawnLater(const float position[3], float heading, const std::vector<uintptr_t>& taken, uint64_t kind, float lift,
                uintptr_t park, const float* park_at) {
  const std::array<float, 3> p = {position[0], position[1], position[2]};
  const std::array<float, 3> aside = park_at ? std::array<float, 3>{park_at[0], park_at[1], park_at[2]} : p;
  if (!park_at) park = 0;
  if (!std::isfinite(lift) || lift < 0) lift = 0.3f;
  return StartWork([p, aside, park, heading, taken, kind, lift]() -> std::function<void()> {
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
    return [ok, error, client, made]() {
      g_spawned.failed = !ok;
      g_spawned.note = ok ? std::string() : "No new soldier: " + error + ".";
      g_spawned.client_soldier = ok ? client : 0;
      g_spawned.made = made;
      ++g_spawned.serial;
    };
  });
}

Spawned LastSpawn() {
  std::lock_guard<std::mutex> lock(g_spawn_mutex);
  Spawned out = g_spawned;
  out.busy = g_working;
  return out;
}

bool UnspawnLater(const std::vector<uint64_t>& spawners) {
  std::vector<uintptr_t> which;
  for (uint64_t spawner : spawners) which.push_back(static_cast<uintptr_t>(spawner));
  return StartWork([which]() -> std::function<void()> {
    size_t taken = 0;
    std::string error;
    if (!Unspawn(which, &taken, &error)) log::Line("stage: soldiers stayed: %s", error.c_str());
    return {};
  });
}

bool ClearLevelLater(const std::vector<uintptr_t>& keep) {
  return StartWork([keep]() -> std::function<void()> {
    // The film's soldiers that go with the level end what they play first: a clip of the browser's
    // in a cue of the level's goes back with it.
    std::vector<uintptr_t> going;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      for (const auto& [soldier, role] : g_roles) {
        if (!IsTaken(keep, soldier)) going.push_back(soldier);
      }
    }
    for (const uintptr_t soldier : going) {
      std::string ignored;
      Stop(soldier, &ignored);
    }
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      for (const uintptr_t soldier : going) {
        g_roles.erase(soldier);
        g_performing.erase(soldier);
      }
    }
    TidyClocks();
    // Every soldier of the level first, as it stands now: their spawners are found through them.
    std::string ignored;
    Refresh(&ignored);
    WaitFor(20000, [] { return !Get().scanning; });
    // The spawners of the soldiers that are to stay keep all they have: a spawner takes all its
    // soldiers away or none. One of the level's that shares his spawner with a kept one stays too.
    // A kept soldier's spawner is told by the stage's own record of him (one it made), else by his
    // paired server half, and only then by a look: a look can miss him while a wave spawns, and his
    // spawner then went with the level's (the audit of 2026-12-09).
    std::vector<uintptr_t> spared;
    for (uintptr_t client : keep) {
      uintptr_t spawner = 0, server = 0;
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (const Made& one : g_made) {
          if (one.client_soldier == client && one.spawner) spawner = one.spawner;
        }
        if (const auto pair = g_pairs.find(client); pair != g_pairs.end()) server = pair->second;
      }
      if (!IsSpawner(spawner)) {
        if (!server) server = ServerOf(client);
        spawner = server ? Word(server + 0x130) : 0;
      }
      if (IsSpawner(spawner)) {
        spared.push_back(spawner);
      } else {
        log::Line("stage: the spawner of kept soldier %p is not known: the clear may take him", reinterpret_cast<void*>(client));
      }
    }
    size_t spawners = 0, soldiers = 0;
    std::string error;
    TakeAway(false, spared, &spawners, &soldiers, &error);
    // Their client halves go a moment after them.
    size_t left = 0;
    WaitFor(3000, [&] {
      left = 0;
      for (const actors::Actor& actor : actors::List()) left += actor.player || IsTaken(keep, actor.entity) ? 0 : 1;
      return left == 0;
    });
    log::Line("stage: the level was cleared: %zu soldiers of %zu spawners taken away, %zu left, %zu kept%s%s", soldiers,
              spawners, left, keep.size(), error.empty() ? "" : "; ", error.c_str());
    return [spawners, soldiers, left, error, kept = !spared.empty()]() {
      g_cleared.spawners = spawners;
      g_cleared.soldiers = soldiers;
      g_cleared.left = left;
      g_cleared.failed = left > 0;
      const std::string cause = left == 0        ? std::string()
                                : !error.empty() ? error
                                : kept           ? std::string("no spawner of the level's has them, or theirs has a soldier that was kept")
                                                 : std::string("no spawner of the level's has them");
      // The same in the words the editor shows: a spawner that was asked and kept its soldiers is
      // the level holding on to them (the Prologue's squad, 2026-12-08).
      g_cleared.why = left == 0          ? std::string()
                      : error == kStayed ? std::string("the level holds on to them")
                      : !error.empty()   ? error
                      : kept             ? std::string("nothing in the level takes them away, or they came with one of the film's actors")
                                         : std::string("nothing in the level takes them away");
      g_cleared.note = left == 0 ? std::string()
                                 : std::to_string(left) + (left == 1 ? " soldier stays: " : " soldiers stay: ") + cause + ".";
      ++g_cleared.serial;
    };
  });
}

Cleared LastClear() {
  std::lock_guard<std::mutex> lock(g_spawn_mutex);
  Cleared out = g_cleared;
  out.busy = g_working;
  return out;
}

std::vector<SpawnerSlot> Spawners() { return g_supported ? ReadSlots(nullptr) : std::vector<SpawnerSlot>(); }

namespace {

struct KitFound {
  uintptr_t kit = 0;
  std::string path;
};

// Every kit the game has loaded that names a character. The game's table of assets ([kAssetTable]
// to [kAssetTable + 8], 16 bytes an asset: a key, then the asset) holds them under the kit's class
// id, bits 32 to 47 of the key. Read live 2026-12-07 in the Prologue: 27 kits; the four of the
// multiplayer game and one of a cinematic's name no character ([kit+0x50] is empty), and a soldier
// of such a kit is made with nothing of him drawn.
std::vector<KitFound> LoadedKits() {
  std::vector<KitFound> kits;
  const uintptr_t begin = Word(kAssetTable), end = Word(kAssetTable + 8);
  uint16_t first = 0, last = 0;
  if (!begin || end <= begin || (end - begin) % 16 != 0 || end - begin > (size_t{64} << 20)) return kits;
  if (!Read(kKitClassInfo + 0x38, &first) || !Read(kKitClassInfo + 0x3A, &last) || first == 0 || last < first) return kits;
  std::vector<uint64_t> words(2 * 4096);
  for (uintptr_t at = begin; at < end;) {
    const size_t bytes = std::min<size_t>(words.size() * 8, end - at);
    if (!kinhook::memory::ReadSafe(at, words.data(), bytes)) break;
    for (size_t i = 0; i + 1 < bytes / 8; i += 2) {
      const uint16_t id = static_cast<uint16_t>(words[i] >> 32);
      const uintptr_t asset = static_cast<uintptr_t>(words[i + 1]);
      if (id < first || id > last || asset < 0x10000 || Word(asset) != kKit) continue;
      if (!Word(asset + 0x50)) continue;
      KitFound found;
      found.kit = asset;
      found.path = AsciiAt(Word(asset + 0x18), 200);
      const bool known = std::any_of(kits.begin(), kits.end(), [&](const KitFound& k) { return k.kit == asset || k.path == found.path; });
      if (!found.path.empty() && !known) kits.push_back(std::move(found));
    }
    at += bytes;
  }
  return kits;
}

std::mutex g_kits_mutex;
std::vector<KitFound> g_loaded_kits;
std::chrono::steady_clock::time_point g_kits_read{};

}  // namespace

std::vector<Kind> Kinds() {
  if (!g_supported) return {};
  std::vector<Spawner> spawners;
  const std::vector<SpawnerSlot> slots = ReadSlots(&spawners);
  std::vector<Made> made;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    made = g_made;
  }
  std::vector<KitFound> loaded;
  {
    std::lock_guard<std::mutex> lock(g_kits_mutex);
    const auto now = std::chrono::steady_clock::now();
    if (g_loaded_kits.empty() || now - g_kits_read > std::chrono::seconds(5)) {
      g_loaded_kits = LoadedKits();
      g_kits_read = now;
    }
    loaded = g_loaded_kits;
  }
  // With no table to read, the kits the level's spawners give.
  if (loaded.empty()) {
    for (const Spawner& one : spawners) {
      if (std::none_of(loaded.begin(), loaded.end(), [&](const KitFound& k) { return k.kit == one.kind; })) {
        loaded.push_back({one.kind, one.kit});
      }
    }
  }
  // A soldier of any kind comes from any spawner that gives the kit it is asked for.
  const size_t ready = static_cast<size_t>(std::count_if(slots.begin(), slots.end(), [](const SpawnerSlot& slot) {
    return slot.ready && slot.kits != Kits::Ignored;
  }));
  std::vector<Kind> kinds;
  for (const KitFound& one : loaded) {
    if (!KitOffered(one.path) || Word(one.kit) != kKit) continue;
    Kind kind;
    kind.id = one.kit;
    kind.kit = one.path;
    kind.name = KitLabel(one.path);
    kind.spawners = static_cast<size_t>(
        std::count_if(slots.begin(), slots.end(), [&](const SpawnerSlot& slot) { return slot.kit == one.path; }));
    kind.ready = ready;
    kind.made = static_cast<size_t>(std::count_if(made.begin(), made.end(), [&](const Made& m) {
      return m.kind == kind.id && m.right && m.client_soldier != 0;
    }));
    kinds.push_back(std::move(kind));
  }
  std::sort(kinds.begin(), kinds.end(), [](const Kind& a, const Kind& b) { return a.name != b.name ? a.name < b.name : a.kit < b.kit; });
  return kinds;
}

std::vector<Made> MadeSoldiers() {
  Prune();
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_made;
}

bool Adopt(uintptr_t client_soldier, uintptr_t server_soldier, uintptr_t spawner, uint64_t kind, const std::string& kit) {
  if (!client_soldier || !server_soldier || !spawner || !IsServerSoldier(server_soldier)) return false;
  if (IsSpawner(spawner)) {
    const std::vector<uintptr_t> listed = SoldiersOf(spawner);
    if (std::find(listed.begin(), listed.end(), server_soldier) == listed.end()) return false;
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    const bool known = std::any_of(g_made.begin(), g_made.end(), [&](const Made& m) {
      return m.server_soldier == server_soldier || m.client_soldier == client_soldier;
    });
    if (known) return false;
    Made made;
    made.client_soldier = client_soldier;
    made.server_soldier = server_soldier;
    made.spawner = spawner;
    made.kind = kind;
    made.kit = kit;
    made.right = true;   // he played an actor: he was of the kit asked for
    made.armed = true;
    g_made.push_back(made);
    GuardServerSoldier(server_soldier);
    if (std::find(g_soldiers.begin(), g_soldiers.end(), server_soldier) == g_soldiers.end()) {
      g_soldiers.push_back(server_soldier);
      g_status.soldiers = g_soldiers.size();
    }
  }
  log::Line("stage: soldier %p (server %p) made before is the director's", reinterpret_cast<void*>(client_soldier),
            reinterpret_cast<void*>(server_soldier));
  StartKeeper();
  return true;
}

void LeaveStanding(const std::vector<uintptr_t>& client_soldiers) {
  std::lock_guard<std::mutex> lock(g_mutex);
  g_leave_standing = client_soldiers;
}

bool IsMade(uintptr_t client_soldier) {
  std::lock_guard<std::mutex> lock(g_mutex);
  return client_soldier != 0 &&
         std::any_of(g_made.begin(), g_made.end(), [&](const Made& m) { return m.client_soldier == client_soldier; });
}

namespace {

constexpr float kStray = 0.4f;     // metres off his mark, along the ground, before he is put back
constexpr float kMoved = 0.02f;    // metres a mark moves before he is moved with it
constexpr float kTurned = 0.005f;      // radians a mark's facing turns before he is turned with it
constexpr float kTurnedAway = 0.05f;   // radians he turns away from it (3 degrees) before he is turned back
constexpr auto kPatience = std::chrono::milliseconds(1500);   // between putting one soldier back
// A travelling mark is followed as core/cast CarryTravel says; he is looked at once a step has had
// this long to show, and his keeper comes round this often while one travels.
constexpr auto kTravelShown = std::chrono::milliseconds(400);
constexpr auto kTravelPass = std::chrono::milliseconds(4);
constexpr auto kRescan = std::chrono::seconds(15);

std::mutex g_keep_mutex;
std::condition_variable g_marks_changed;
std::condition_variable g_marks_done;
uint64_t g_marks_revision = 0;
uint64_t g_marks_applied = 0;
std::atomic<bool> g_marks_retry{false};
std::vector<Keep> g_marks;
Kept g_kept;

std::vector<uintptr_t> KeptSoldiers() {
  std::lock_guard<std::mutex> lock(g_keep_mutex);
  std::vector<uintptr_t> soldiers;
  for (const Keep& mark : g_marks) soldiers.push_back(mark.client_soldier);
  return soldiers;
}
std::thread g_keeper;
std::atomic<bool> g_keeper_stop{false};
std::atomic<uint32_t> g_put_back{0};   // counted up by PutBackAll

struct Held {
  float sent[3] = {0, 0, 0};   // the mark he was last put on
  float lift = 0;              // how far above it
  bool ever = false;
  bool jump_pending = false;   // validate the last seek before repeating a lost jump
  std::chrono::steady_clock::time_point check_floor_at{};
  bool was_travelling = false; // last pass glided him: sync ServerPosition when the travel ends
  std::chrono::steady_clock::time_point at{};
  float turned = 0;            // the heading he was last turned to
  bool ever_turned = false;
  std::chrono::steady_clock::time_point turned_at{};
  Tug tug;                     // the level taking him back (core/cast ShouldRelease)
  Pin pin;                     // one of the director's own the game holds off his mark (core/cast NextForPinned)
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

// After a teleport by the keeper, his motion machine's own place goes with him: while a cue is posed
// on him (the stride of a glided walk) the machine keeps the place a glide last wrote and takes him
// back to it after any teleport (measured live 2026-12-08: a walk scrubbed 4 m back, 78 moves, he
// never left the spot; the place written by hand moved him at once). Where he has no such place
// (no motion machine found), the teleport alone.
void PlaceMachineToo(uintptr_t client_soldier, const float position[3]) {
  float ignored[8];
  uintptr_t where = 0;
  std::string unwritten;
  if (MachinePlace(client_soldier, ignored, &where, position, &unwritten)) return;
  // Said at most once in 2 s (2026-12-08: a walking actor's mark moved, he stayed off it and the
  // log said nothing of why).
  static std::mutex said_mutex;
  static std::chrono::steady_clock::time_point said{};
  std::lock_guard<std::mutex> lock(said_mutex);
  const auto now = std::chrono::steady_clock::now();
  if (said != std::chrono::steady_clock::time_point{} && now - said < std::chrono::seconds(2)) return;
  said = now;
  log::Line("stage: %p moved, but his motion machine's place was not (%s)", reinterpret_cast<void*>(client_soldier),
            unwritten.empty() ? "no reason given" : unwritten.c_str());
}

// A travelling mark (Keep::travels) that jumped (core/cast Carry::Jump), or one whose soldier cannot
// glide: he is teleported to where it has gone, and turned to its heading.
void TravelOn(const Keep& mark, float lift, Held* h) {
  std::string error;
  bool ok = true;
  // Turned before he is moved, and with every move: a turn written just after his brain's update
  // (where a move returns) is lost to the game's copying every time (measured live 2026-12-08: 53
  // turns so written during a stumble, none shown), one written between updates holds, and one the
  // game lost is not left lost.
  const float lifted[3] = {mark.position[0], mark.position[1] + lift, mark.position[2]};
  bool turned = true;
  if (mark.faced) {
    std::string turn_err;
    turned = FaceNow(mark.client_soldier, mark.heading, &turn_err);
    h->turned = mark.heading;
    h->ever_turned = true;
    h->turned_at = std::chrono::steady_clock::now();
  }
  // Always move even if FaceNow failed (proposal 11: skipping the teleport left him stuck off his
  // path and retried every 4 ms).
  if (mark.faced) {
    Cast cast;
    ok = Resolve(mark.client_soldier, &cast, &error) && MoveServer(cast.soldier, cast.brain, lifted, mark.heading, &error);
  } else {
    ok = MarkAt(mark.client_soldier, lifted, &error, false);
  }
  const float machine_pos[3] = {mark.position[0], mark.position[1] + std::min(std::max(0.0f, lift), 0.02f),
                                mark.position[2]};
  if (ok) PlaceMachineToo(mark.client_soldier, machine_pos);
  if (world_time::Get().stopped()) world_time::Breathe(120);
  for (int i = 0; i < 3; ++i) h->sent[i] = mark.position[i];
  h->lift = lift;
  h->at = std::chrono::steady_clock::now();
  std::lock_guard<std::mutex> lock(g_keep_mutex);
  if (ok) {
    ++g_kept.moves;
    if (mark.faced && turned) ++g_kept.turns;
  } else {
    ++g_kept.failures;
    g_kept.error = error;
  }
}

// A travelling mark followed smoothly (core/cast Carry::Glide): his place and his turn are written
// into his motion machine's own transform (RotationSlot; the 16 bytes before the turn are his place),
// from this thread, between his brain's updates. The game takes him on from there at its next tick
// and his client half follows as it follows any walk. Measured live 2026-12-08 (a stumble played at
// a film speed of 0.25, his place written as the film went): server and client halves both went
// the 1.35 m of the cue's travel and never stepped back; teleported, the client went 1.73 m, 51
// steps of it backwards. His height stays the game's; only the rise of the floor under the mark since
// the last step is added to it. False when that transform is not found: he is then teleported.
bool Glide(const Keep& mark, Held* h, std::string* error) {
  Cast cast;
  if (!Resolve(mark.client_soldier, &cast, error)) return false;
  // A frozen world's motion machines stand still: it takes a breath, or he is not taken on (measured
  // live 2026-12-08: a scrub over his clip in a frozen world, 72 steps written, he never moved).
  world_time::Breathe(400);
  // Its place is written where he goes: one a jump left behind is brought back with him.
  const uintptr_t rotation = RotationSlot(cast.soldier, error, true);
  if (!rotation) return false;
  float place[4];
  if (!kinhook::memory::ReadSafe(rotation - 16, place, sizeof(place))) {
    *error = "his place in his motion machine is unreadable";
    return false;
  }
  place[0] = mark.position[0];
  // Always anchor directly to ground height + non-negative lift (never a relative delta against
  // h->sent[1], which could carry a prior airborne RollHeight offset below terrain on fast scrubs).
  place[1] = mark.position[1] + std::max(0.0f, mark.lift);
  place[2] = mark.position[2];
  if (mark.faced) StoreAim(cast.soldier, mark.heading);
  if (!StoreTurn(rotation - 16, place)) {
    *error = "his place in his motion machine could not be written";
    return false;
  }
  const auto now = std::chrono::steady_clock::now();
  if (mark.faced) {
    float q[4];
    HeadingRotation(mark.heading, q);
    if (!StoreTurn(rotation, q)) {
      *error = "his facing could not be written";
      return false;
    }
    h->turned = mark.heading;
    h->ever_turned = true;
    h->turned_at = now;
  }
  for (int i = 0; i < 3; ++i) h->sent[i] = mark.position[i];
  h->lift = mark.lift;
  h->at = now;
  return true;
}

// One pass over a travelling mark: glided, teleported or left (core/cast CarryTravel).
void FollowTravelling(const Keep& mark, float lift, Held* h, std::chrono::steady_clock::time_point now,
                      bool force_retry = false) {
  TravelStep step;
  step.moved = Apart(mark.position, h->sent);
  if (mark.lift > 0) step.moved = std::max(step.moved, std::fabs(mark.lift - h->lift));
  step.turned = mark.faced ? HeadingApart(mark.heading, h->turned) : 0;
  // Where a cue puts him is exact: once a step has had time to show, he is looked at, and carried
  // again when he stands off it (a step the game lost, a turn written as a cue was taken up: measured
  // live 2026-12-08, the playhead brought back into a clip from past it, that turn did not show once
  // in eleven).
  const auto shown = h->jump_pending || (mark.lift > 0 && mark.lift <= 0.02f)
                         ? std::chrono::milliseconds(85) : kTravelShown;
  const bool settled = force_retry || (now - h->at > shown && now - h->turned_at > shown);
  // Each glide restarts the normal pose check. A slow-motion roll can glide
  // on every tick while the simulation pulls the actor through the road.
  // Check the floor separately, never the airborne part of the intended arc.
  const bool check_floor = mark.grounded_reaction && now >= h->check_floor_at;
  if (check_floor) h->check_floor_at = now + std::chrono::milliseconds(32);
  if (settled || check_floor) {
    actors::Actor actor;
    if (actors::Find(mark.client_soldier, &actor)) {
      if (settled) {
        step.off = std::hypot(actor.position[0] - mark.position[0], actor.position[2] - mark.position[2]);
        if (mark.lift > 0 && mark.lift <= 0.02f)
          step.height_off = std::fabs(actor.position[1] - (mark.position[1] + mark.lift));
        step.turned_off = mark.faced ? HeadingApart(actor.heading, mark.heading) : 0;
      }
      if (check_floor && std::hypot(actor.position[0] - mark.position[0], actor.position[2] - mark.position[2]) <= kGlideReach)
        step.below_floor = mark.reaction_floor - actor.position[1];
    }
  }
  // While the particle clock is held and a walk is catching up, the old
  // interpolated position is not a new request to teleport. Keep gliding
  // to the unchanged mark instead of repeatedly restarting interpolation.
  if (step.moved <= kGlideMoved && step.off > kGlideReach && step.off <= 2.0f &&
      !mark.grounded_reaction && world_time::Get().effects_only)
    step.off = kGlideReach;
  const Carry carry = CarryTravel(step);
  if (carry != Carry::Nothing || step.below_floor > 0.05f)
    log::Trace("carry actor=%llu mode=%d moved=%.4f off=%.4f vertical=%.4f below=%.4f settled=%d",
               static_cast<unsigned long long>(mark.client_soldier), static_cast<int>(carry), step.moved, step.off,
               step.height_off, step.below_floor, settled);
  if (carry == Carry::Nothing) {
    if (now - h->at > shown && now - h->turned_at > shown) h->jump_pending = false;
    return;
  }
  // A scrub can leave the animation at its old mark despite a successful jump.
  // Retry a nearby missed mark once through the normal playback movement.
  const bool retry = h->jump_pending && step.moved <= kGlideMoved && step.off > kGlideReach && step.off <= 30.0f;
  h->jump_pending = false;
  if (carry == Carry::Glide || retry) {
    std::string error;
    if (Glide(mark, h, &error)) {
      std::lock_guard<std::mutex> lock(g_keep_mutex);
      ++g_kept.glides;
      return;
    }
    // No transform of his own to write: teleported, as before there was a glide. Said at most once in
    // 2 s for each soldier, with how many went unsaid meanwhile (until 2026-12-08 five lines in all for
    // every soldier together, so the refusals that teleported actor 2 mid-film were never logged).
    static std::mutex said_mutex;
    static std::map<uintptr_t, std::pair<std::chrono::steady_clock::time_point, uint32_t>> said;
    std::lock_guard<std::mutex> said_lock(said_mutex);
    auto& [last, unsaid] = said[mark.client_soldier];
    if (last == std::chrono::steady_clock::time_point{} || now - last >= std::chrono::seconds(2)) {
      log::Line("stage: %p cannot glide (%s): teleported %.3f m (%u refusals unsaid since the last)",
                reinterpret_cast<void*>(mark.client_soldier), error.c_str(), step.moved, unsaid);
      last = now;
      unsaid = 0;
    } else {
      ++unsaid;
    }
  }
  TravelOn(mark, lift, h);
  h->check_floor_at = h->at + std::chrono::milliseconds(160);
  h->jump_pending = true;
}

// A soldier of the stage's own does not walk the level's paths: the following of his waypoint
// path is paused as the game's own Pause does it (core/cast ShouldPausePath), for every soldier
// the stage made, 50 times a second on a thread of its own. Holding his AI does not stop a path.
// Measured live in the Prologue, 2026-12-08, at a spawner whose soldiers patrol (path 38, six
// nodes): a soldier made there walked it at 1.75 m/s, his AI held and his mailbox empty, up to
// 14 m from his place, and the level played a state on him at its nodes; one made with the bit set
// 0.4 s after he was built never left his place; two who were walking had no move asked of them
// 0.25 s after it was set and stood half a metre on. The game forgets a path while a state plays
// on him and when he is moved, and sets him off anew, the bit cleared, whenever a soldier is made
// at his spawner: so it is looked at again and again.
// The spawner of a soldier seen on a path is written down (g_walks): the next soldier comes from
// another while there is one (core/cast ChooseSlot).
std::thread g_holder;
std::atomic<bool> g_holder_stop{false};

void HoldPaths(std::map<uintptr_t, std::chrono::steady_clock::time_point>* said) {
  struct Paused {
    uintptr_t soldier = 0, spawner = 0;
    int32_t path = -1;
    uint32_t flags = 0;
    bool first = false;   // the first soldier of his spawner seen on a path
  };
  std::vector<Paused> paused;
  {
    // Under the stage's lock: a soldier about to be taken away is forgotten first (Unspawn), and
    // is then no longer among these.
    std::lock_guard<std::mutex> lock(g_mutex);
    for (const Made& one : g_made) {
      uintptr_t entry = 0;
      int32_t path = -1;
      uint32_t flags = 0;
      if (!IsServerSoldier(one.server_soldier) || !PathOf(one.server_soldier, &entry, &path, &flags) || path == -1) continue;
      const bool first = g_walks.insert(one.spawner).second;
      if (!ShouldPausePath(path, flags)) continue;
      if (ChangeBits(entry + kPathFlags, kPathPaused, true)) paused.push_back({one.server_soldier, one.spawner, path, flags, first});
    }
  }
  if (paused.empty()) return;
  const auto now = std::chrono::steady_clock::now();
  for (const Paused& one : paused) {
    // Said once for a soldier while it goes on: the game may set him off many times over.
    auto& last = (*said)[one.soldier];
    if (now - last > std::chrono::seconds(2)) {
      log::Line("stage: %p was set off along the level's path %d (flags %#x): its following is paused%s",
                reinterpret_cast<void*>(one.soldier), one.path, one.flags,
                one.first ? "; the soldiers of his spawner walk a path, the next comes from another" : "");
    }
    last = now;
  }
  std::lock_guard<std::mutex> lock(g_keep_mutex);
  g_kept.paths += paused.size();
}

void HolderLoop() {
  std::map<uintptr_t, std::chrono::steady_clock::time_point> said;
  while (!g_holder_stop) {
    HoldPaths(&said);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
}

void KeepLoop() {
  std::map<uintptr_t, Held> held;
  auto scanned = std::chrono::steady_clock::time_point{};
  auto swept = std::chrono::steady_clock::time_point{};
  uint32_t put_back = g_put_back.load();
  while (!g_keeper_stop) {
    // Asked to put everyone on his mark again: as if none had been put there yet.
    if (const uint32_t asked = g_put_back.load(); asked != put_back) {
      put_back = asked;
      for (auto& one : held) one.second.ever = false;
    }
    std::vector<Keep> marks;
    uint64_t revision = 0;
    {
      std::lock_guard<std::mutex> lock(g_keep_mutex);
      revision = g_marks_revision;
      marks = g_marks;
    }
    const bool force_retry = g_marks_retry.exchange(false);
    for (auto it = held.begin(); it != held.end();) {
      const bool kept = std::any_of(marks.begin(), marks.end(), [&](const Keep& k) { return k.client_soldier == it->first; });
      it = kept ? std::next(it) : held.erase(it);
    }
    const auto now = std::chrono::steady_clock::now();
    EnsureTeleportGuard();
    const Status status = Get();
    if (!marks.empty() && !status.ready && !status.scanning && now - scanned > kRescan) {
      std::string ignored;
      Refresh(&ignored);
      scanned = now;
    }
    bool busy = false;
    bool travelling = false;   // a mark a cue takes along: its soldier glides after it (FollowTravelling)
    if (status.ready) {
      for (const Keep& mark : marks) {
        if (g_keeper_stop) break;
        {
          Cast cast;
          std::string ignored;
          if (Resolve(mark.client_soldier, &cast, &ignored)) GuardServerSoldier(cast.soldier);
        }
        Held& h = held[mark.client_soldier];
        const bool performing = Performing(mark.client_soldier);
        // What the level plays on a soldier of the director's own is stopped (it comes a second or
        // so after he is made, and may come after he was placed), and a cue of the director's is
        // taken out of his mailbox when it is over: where either took him from his mark or turned
        // him, the next passes put him back and turn him.
        if (QuietMade(mark.client_soldier) != Took::Nothing) {
          h.ever_turned = false;
          h.at = {};
          busy = true;
          std::lock_guard<std::mutex> lock(g_keep_mutex);
          ++g_kept.quieted;
          continue;
        }
        const float lift = std::isfinite(mark.lift) && mark.lift >= 0 ? mark.lift : 0.3f;
        // Walked by the game (Keep::walking): left alone, his mark taken as where he was put, so that
        // when the walk is over he is kept where it ended without a move, and put back only if he
        // ends more than kStray off it, the patience counted from then.
        if (mark.walking) {
          for (int i = 0; i < 3; ++i) h.sent[i] = mark.position[i];
          h.lift = lift;
          h.ever = true;
          h.turned = mark.heading;
          h.ever_turned = true;
          h.at = h.turned_at = now;
          h.tug.put_backs.clear();
          continue;
        }
        // Taken along by a cue: moved and turned with his mark as it goes, nothing else.
        if (mark.travels && h.ever) {
          busy = travelling = true;   // looked at again soon: the mark goes on
          h.was_travelling = true;
          FollowTravelling(mark, lift, &h, now, force_retry);
          continue;
        }
        const bool just_finished_travel = h.was_travelling;
        h.was_travelling = false;
        if (!performing && ShouldRelease(h.tug, Seconds(now), IsMade(mark.client_soldier))) {
          Release(mark, &h);
          busy = true;
          continue;
        }
        // Moved with his mark; and put down again once the floor under a mark he was dropped onto
        // from a guess is known (in a frozen world he would hang where he was dropped from).
        // When a glided walk/clip just finished, sync ServerPosition + MotionMachine onto the final spot
        // so the server half never snaps him back to where the walk started (or his spawner 250 m away).
        bool move = !h.ever || just_finished_travel || Apart(mark.position, h.sent) > kMoved || h.lift - lift > 0.1f;
        // A mark moved starts a pin over: the game may let him have the new place.
        if (move) h.pin = Pin{};
        bool strayed = false;
        float facing = mark.heading;
        if (!move && now - h.at > kPatience) {
          actors::Actor actor;
          if (actors::Find(mark.client_soldier, &actor)) {
            const float dx = actor.position[0] - mark.position[0], dz = actor.position[2] - mark.position[2];
            move = strayed = std::sqrt(dx * dx + dz * dz) > kStray;
            if (!mark.faced) facing = actor.heading;
            // He strayed with his mark where it was: count it, the level may be taking him back.
            if (move && !performing) {
              h.tug.put_backs.push_back(Seconds(now));
              if (h.tug.put_backs.size() > 8) h.tug.put_backs.erase(h.tug.put_backs.begin());
            }
          }
        }
        if (!move) {
          if (mark.aiming && mark.faced) {
            if (!h.ever_turned || HeadingApart(mark.heading, h.turned) > kTurned ||
                (now - h.turned_at > std::chrono::milliseconds(120) &&
                 [&]() {
                   actors::Actor actor;
                   return actors::Find(mark.client_soldier, &actor) &&
                          HeadingApart(actor.heading, mark.heading) > kTurnedAway;
                 }())) {
              if (world_time::Get().stopped()) world_time::Breathe(400);
              std::string aim_err;
              if (FaceNow(mark.client_soldier, mark.heading, &aim_err)) {
                h.turned = mark.heading;
                h.ever_turned = true;
                h.turned_at = now;
                busy = travelling = true;
                std::lock_guard<std::mutex> lock(g_keep_mutex);
                ++g_kept.turns;
              }
            }
          } else if (mark.faced && Turn(mark, &h, now, performing)) {
            busy = true;
          }
          continue;
        }
        const float lifted[3] = {mark.position[0], mark.position[1] + lift, mark.position[2]};
        // One of the director's own who left his mark with the mark where it was may be walking:
        // a walk his AI began goes on when a frozen world runs again, and putting him back does not
        // end it (measured live 2026-12-08: put back three times in 6 s, 7 m off each time). So he
        // is settled as when he was placed, which ends it.
        if (strayed && !performing && IsMade(mark.client_soldier)) {
          // One the game holds off his mark is not settled again and again for nothing (core/cast
          // NextForPinned; regression 2026-12-09: 707 settles in 3.5 hours, none held).
          const PinStep step = NextForPinned(h.pin, Seconds(now));
          if (step == PinStep::Wait) continue;
          if (step == PinStep::Release) {
            Release(mark, &h);
            NoteRelease(&h.pin);
            busy = true;
            continue;
          }
          const bool was_pinned = PinnedNow(h.pin);
          const float off = SettlePlaced(mark.client_soldier, lifted, facing, false);
          if (off >= 0) NoteSettle(&h.pin, off <= kStray, Seconds(std::chrono::steady_clock::now()));
          if (PinnedNow(h.pin) && !was_pinned) {
            log::Line("stage: %p is held %.2f m off his mark by the game: %d settles in a row did not hold; a release "
                      "is tried, then he is settled again after %.0f s, longer each time",
                      reinterpret_cast<void*>(mark.client_soldier), off, kPinTries, kPinRest);
          } else if (was_pinned && !PinnedNow(h.pin)) {
            log::Line("stage: %p is on his mark again", reinterpret_cast<void*>(mark.client_soldier));
          }
          for (int i = 0; i < 3; ++i) h.sent[i] = mark.position[i];
          h.lift = lift;
          h.ever = true;
          h.ever_turned = true;
          h.turned = mark.heading;
          h.at = h.turned_at = std::chrono::steady_clock::now();
          busy = true;
          std::lock_guard<std::mutex> lock(g_keep_mutex);
          ++g_kept.moves;
          continue;
        }
        std::string error;
        const bool ok = MarkAt(mark.client_soldier, lifted, &error, false);
        const float machine_pos[3] = {mark.position[0], mark.position[1] + std::min(std::max(0.0f, lift), 0.02f),
                                      mark.position[2]};
        if (ok) PlaceMachineToo(mark.client_soldier, machine_pos);
        if (world_time::Get().stopped()) world_time::Breathe(120);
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
      {
        const size_t pinned = static_cast<size_t>(
            std::count_if(held.begin(), held.end(), [](const auto& one) { return PinnedNow(one.second.pin); }));
        std::lock_guard<std::mutex> lock(g_keep_mutex);
        g_kept.pinned = pinned;
      }
      // The stage's soldiers that no mark keeps (the spares, the one shown in the catalog, one
      // whose actor has no mark): what lies in their mailboxes is taken out as well, on every pass
      // while a soldier is new and once a second after (core/cast SweepDue). One the level's state
      // took from where he had been put is put back there and turned again.
      const double since = std::chrono::duration<double>(now - swept).count();
      for (const Made& made : MadeSoldiers()) {
        if (g_keeper_stop) break;
        const bool kept = std::any_of(marks.begin(), marks.end(),
                                      [&](const Keep& k) { return k.client_soldier == made.client_soldier; });
        if (kept || !made.client_soldier) continue;
        Post post;
        bool posted = false;
        {
          std::lock_guard<std::mutex> lock(g_mutex);
          const auto found = g_posts.find(made.server_soldier);
          if ((posted = found != g_posts.end())) post = found->second;
        }
        const double age = posted ? std::chrono::duration<double>(now - post.at).count() : 1e9;
        if (!SweepDue(age, since)) continue;
        const Took took = QuietMade(made.client_soldier);
        if (took == Took::Nothing) continue;
        busy = true;
        if (took == Took::Levels && posted) SettlePlaced(made.client_soldier, post.lifted, post.heading, false);
        std::lock_guard<std::mutex> lock(g_keep_mutex);
        ++g_kept.quieted;
      }
      if (since >= 1.0) swept = now;
    }
    // New film samples wake the keeper immediately, including the first
    // frame after a stationary mark. Keep periodic readback for missed moves.
    std::unique_lock<std::mutex> lock(g_keep_mutex);
    if (revision > g_marks_applied) {
      g_marks_applied = revision;
      g_marks_done.notify_all();
    }
    g_marks_changed.wait_for(lock, travelling ? kTravelPass : std::chrono::milliseconds(busy ? 15 : 100),
                             [&] { return revision != g_marks_revision || g_marks_retry.load() || g_keeper_stop.load(); });
  }
}

void StartKeeper() {
  std::lock_guard<std::mutex> lock(g_keep_mutex);
  if (g_leaving) return;
  if (!g_keeper.joinable()) {
    g_keeper_stop = false;
    g_keeper = std::thread(KeepLoop);
  }
  if (!g_holder.joinable()) {
    g_holder_stop = false;
    g_holder = std::thread(HolderLoop);
  }
}

}  // namespace

uint64_t KeepMarks(const std::vector<Keep>& marks) {
  if (!g_supported) return 0;
  uint64_t revision = 0;
  {
    std::lock_guard<std::mutex> lock(g_keep_mutex);
    g_marks = marks;
    revision = ++g_marks_revision;
    g_kept.marks = marks.size();
  }
  g_marks_changed.notify_one();
  if (!marks.empty()) StartKeeper();
  return revision;
}

bool WaitMarks(uint64_t revision, int ms) {
  if (!g_supported || revision == 0) return true;
  std::unique_lock<std::mutex> lock(g_keep_mutex);
  if (!g_keeper.joinable()) return true;
  return g_marks_done.wait_for(lock, std::chrono::milliseconds(std::max(0, ms)),
                               [&] { return g_marks_applied >= revision || g_keeper_stop.load(); });
}

bool WaitMarksPosed(uint64_t revision, int ms) {
  if (!g_supported || revision == 0) return true;
  using Clock = std::chrono::steady_clock;
  const Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(std::max(0, ms));
  std::vector<Keep> marks;
  {
    std::unique_lock<std::mutex> lock(g_keep_mutex);
    if (!g_keeper.joinable()) return true;
    const bool applied = g_marks_done.wait_until(
        lock, deadline, [&] { return g_marks_applied >= revision || g_keeper_stop.load(); });
    if (!applied || g_keeper_stop.load()) return false;
    marks = g_marks;
  }
  std::vector<Keep> live_marks;
  live_marks.reserve(marks.size());
  for (const Keep& m : marks) {
    if (m.walking || !m.client_soldier) continue;
    Cast cast;
    std::string ignored;
    // Skip dead/unresolvable soldiers (e.g. killed by a vehicle blast mid-shot) so export never
    // stalls 500 ms per frame waiting on a corpse with no server half.
    if (!Resolve(m.client_soldier, &cast, &ignored)) continue;
    live_marks.push_back(m);
  }
  if (live_marks.empty()) return true;
  Clock::time_point next_retry = Clock::now() + std::chrono::milliseconds(60);
  while (true) {
    bool all_ok = true;
    for (const Keep& m : live_marks) {
      float actual[3] = {};
      float actual_heading = 0;
      if (!actors::Place(m.client_soldier, actual, &actual_heading)) continue;
      const float dist_tol = m.travels ? 0.35f : 0.50f;
      const bool check_face = (m.travels || m.aiming) && m.faced;
      if (!ActorPosedWithin(m.position, m.heading, check_face, actual, actual_heading, dist_tol, 0.25f)) {
        all_ok = false;
        break;
      }
    }
    if (all_ok) return true;
    const Clock::time_point now = Clock::now();
    if (now >= deadline || g_keeper_stop.load()) {
      if (log::Tracing()) {
        for (const Keep& m : live_marks) {
          float actual[3] = {};
          float actual_heading = 0;
          if (!actors::Place(m.client_soldier, actual, &actual_heading)) continue;
          const float dist_tol = m.travels ? 0.35f : 0.50f;
          const bool check_face = (m.travels || m.aiming) && m.faced;
          if (!ActorPosedWithin(m.position, m.heading, check_face, actual, actual_heading, dist_tol, 0.25f)) {
            log::Trace("export_actor_late soldier=%p travels=%d target=%.3f,%.3f,%.3f at=%.3f,%.3f,%.3f h=%.3f ah=%.3f",
                       reinterpret_cast<void*>(m.client_soldier), m.travels ? 1 : 0,
                       m.position[0], m.position[1], m.position[2], actual[0], actual[1], actual[2],
                       m.heading, actual_heading);
          }
        }
      }
      return false;
    }
    if (now >= next_retry) {
      g_marks_retry.store(true);
      g_marks_changed.notify_one();
      next_retry = now + std::chrono::milliseconds(60);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(4));
  }
}

void PutBackAll() { ++g_put_back; }

Kept KeptState() {
  std::lock_guard<std::mutex> lock(g_keep_mutex);
  return g_kept;
}

bool Shutdown() {
  // No new work from here on; what is being done is finished (a soldier half made is no better
  // than one made).
  g_leaving = true;
  g_keeper_stop = true;
  std::thread keeper;
  {
    std::lock_guard<std::mutex> lock(g_keep_mutex);
    keeper = std::move(g_keeper);
    g_marks.clear();
  }
  g_marks_changed.notify_all();
  g_marks_done.notify_all();
  if (keeper.joinable()) keeper.join();
  std::thread script;
  {
    std::lock_guard<std::mutex> lock(g_script_mutex);
    g_script_stop = true;
    script = std::move(g_script_thread);
  }
  g_script_wake.notify_all();
  if (script.joinable()) script.join();
  StopClipWatch();
  // What the film still has soldiers at ends with it, and every cue's clock is the level's again,
  // with its own clip where a clip of the browser's was swapped in.
  if (g_supported) {
    std::vector<uintptr_t> held;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      for (const auto& [soldier, role] : g_roles) held.push_back(soldier);
    }
    for (uintptr_t soldier : held) {
      std::string ignored;
      Stop(soldier, &ignored);
    }
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      g_roles.clear();
    }
    TidyClocks();
  }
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
  // The paths are held until the last soldier was made: only then does their watch end.
  g_holder_stop = true;
  std::thread holder;
  {
    std::lock_guard<std::mutex> lock(g_keep_mutex);
    holder = std::move(g_holder);
  }
  if (holder.joinable()) holder.join();
  // The director's own soldiers go with the director, where they can go without taking one of
  // the level's along: a copy of the plugin that comes after this one would take them for the
  // level's (the person saw soldiers placed in an earlier session standing about).
  if (g_supported) {
    size_t spawners = 0, soldiers = 0;
    std::string error;
    // Those handed on to the next plugin with the film stay (LeaveStanding), and so does whoever shares
    // a spawner with them (a spawner goes whole).
    std::vector<uintptr_t> spared;
    {
      std::lock_guard<std::mutex> lock(g_mutex);
      for (const Made& one : g_made) {
        if (std::find(g_leave_standing.begin(), g_leave_standing.end(), one.client_soldier) != g_leave_standing.end()) {
          spared.push_back(one.spawner);
        }
      }
    }
    if (!spared.empty()) log::Line("stage: leaving: %zu soldiers stay for the next plugin", spared.size());
    const bool ok = TakeAway(true, spared, &spawners, &soldiers, &error);
    if (soldiers > 0 || !ok) {
      log::Line("stage: leaving: %zu soldiers of the director's taken away%s%s", soldiers, ok ? "" : "; ", ok ? "" : error.c_str());
    }
    // The spawner whose update carried the stage's calls gets its own table back now, not with
    // the plugin's last probes: a copy that came meanwhile does not know a spawner that carries
    // another's table.
    std::lock_guard<std::mutex> lock(g_call_mutex);
    std::string ignored;
    if (g_pump && vtable_probe::Has(g_pump)) vtable_probe::Remove(g_pump, &ignored);
    g_pump = 0;
  }
  g_stop = true;
  if (g_worker.joinable()) g_worker.join();
  return RemoveTeleportGuard();
}

}  // namespace bf6d::stage
