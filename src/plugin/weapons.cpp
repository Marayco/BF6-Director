#include "plugin/weapons.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <map>
#include <mutex>
#include <thread>

#include "core/weapon_names.h"
#include "plugin/log.h"
#include "plugin/scratch_memory.h"
#include "plugin/stage.h"
#include "plugin/vtable_probe.h"
#include "plugin/world_time.h"
#include "kinhook/core/memory.hpp"

namespace bf6d::weapons {
namespace {

// Campaign build 1.0.387.51411 (no ASLR: static addresses hold).
constexpr uintptr_t kImage = 0x140000000;
constexpr uintptr_t kImageEnd = 0x14B277000;
constexpr uintptr_t kRegistry = 0x14A02CF68;          // [it]: the map of every loaded ability's record
constexpr uintptr_t kSetTables[] = {0x148772BA0, 0x1486033D8, 0x148602EE0};   // the ability set components
constexpr uintptr_t kBusTable = 0x148831740;          // what an entity fires its outputs through
constexpr uintptr_t kServerAiSoldier = 0x148643910;   // ServerSPAICharacterEntity
constexpr uintptr_t kGive = 0x1411DEDB0;              // (entity, record, set): a weapon picked up
constexpr uintptr_t kTake = 0x14264CB50;              // (set + kContainer, id)
constexpr uintptr_t kContainer = 0x18F0;              // the set's list of abilities: begin +8, end +0x10
constexpr int kMostAbilities = 29;
constexpr uint32_t kMostBuckets = 1 << 16;
constexpr int kMostInBucket = 64;
constexpr auto kPathsFor = std::chrono::seconds(5);
constexpr auto kKeeperPause = std::chrono::milliseconds(500);
// How much of the world's own time a weapon handed over or taken needs before the picture has it: he
// puts one away and draws the other (live 2026-12-14: an M250 was in his hands after 1.0 s of it and
// still settling; a world that stood showed the old one for as long as it stood).
constexpr float kShowSeconds = 1.6f;
constexpr int kPruneEvery = 20;   // keeper passes between looks at who is still in the level

std::atomic<bool> g_supported{false};
std::mutex g_mutex;                    // everything below but the block
std::vector<Wish> g_wishes;
bool g_keeping = false;   // the director keeps its actors: one it changed and no longer wishes for gets his own back
std::map<uintptr_t, WeaponWant> g_wants;   // by client soldier
// Client soldier -> the weapons he carried before the director handed him or took from him anything:
// what "his kit's own" gives back (core/weapon_names.h NextKitStep).
std::map<uintptr_t, std::vector<std::string>> g_own;
std::vector<std::string> g_paths;
std::chrono::steady_clock::time_point g_paths_at{};
State g_state;
std::thread g_keeper;
std::condition_variable g_wake;
bool g_stop = false;
// One weapon is handed over at a time: the block the game reads the soldier's bus and data from is
// one for all.
std::mutex g_give_mutex;
uintptr_t g_block = 0;

template <typename T>
bool Read(uintptr_t address, T* out) {
  return address > 0x10000 && kinhook::memory::ReadSafe(address, out, sizeof(T));
}

uintptr_t Word(uintptr_t address) {
  uintptr_t value = 0;
  return Read(address, &value) ? value : 0;
}

bool InImage(uintptr_t address) { return address >= kImage && address < kImageEnd; }

std::string AsciiAt(uintptr_t address, size_t most = 200) {
  std::string text;
  if (!address) return text;
  for (size_t i = 0; i < most; ++i) {
    char c = 0;
    if (!Read(address + i, &c) || c == 0) break;
    if (c < 32 || c > 126) return {};
    text.push_back(c);
  }
  return text;
}

struct Record {
  uint32_t id = 0;
  std::string path;
  uintptr_t category = 0;
  std::string category_name;
};

// What a record says of itself. False for what does not read as one.
bool ReadRecord(uintptr_t record, Record* out) {
  if (!InImage(Word(record))) return false;
  out->path = AsciiAt(Word(record + 0x18));
  if (out->path.empty()) return false;
  if (!Read(record + 0x118, &out->id)) return false;
  out->category = Word(record + 0xC0);
  out->category_name = out->category ? AsciiAt(Word(out->category + 0x18), 80) : std::string();
  return true;
}

// The categories of what a soldier holds in his hands; a bipod's record lies beside its weapon's
// and is an "UnderbarrelAttachment".
bool Holdable(const std::string& category) {
  return category == "PrimaryWeapon" || category == "Secondary" || category == "Melee Weapon";
}

std::vector<Loaded> ReadRegistry(std::string* error) {
  std::vector<Loaded> out;
  const uintptr_t map = Word(kRegistry);
  const uintptr_t buckets = map ? Word(map + 0x10) : 0;
  uint32_t count = 0;
  if (!buckets || !Read(map + 0x18, &count) || count == 0 || count > kMostBuckets) {
    if (error) *error = "the game's list of abilities is not there (no level loaded?)";
    return out;
  }
  const uintptr_t end = Word(buckets + 8 * static_cast<uintptr_t>(count));
  for (uint32_t i = 0; i < count; ++i) {
    uintptr_t node = Word(buckets + 8 * static_cast<uintptr_t>(i));
    for (int guard = 0; node && node != end && guard < kMostInBucket; ++guard) {
      uint32_t id = 0;
      uintptr_t flag = 0;
      if (!Read(node, &id) || !Read(node + 8, &flag)) break;
      uintptr_t record = Word(node + 0x10);
      if (flag) record = Word(Word(record));   // kept through a handle
      Record read;
      WeaponName name;
      if (record && ReadRecord(record, &read) && read.id == id && ParseWeapon(read.path, &name) && Holdable(read.category_name)) {
        Loaded one;
        one.id = id;
        one.record = record;
        one.path = read.path;
        one.category = read.category_name;
        out.push_back(one);
      }
      node = Word(node + 0x28);
    }
  }
  std::sort(out.begin(), out.end(), [](const Loaded& a, const Loaded& b) { return a.path < b.path; });
  return out;
}

bool IsSet(uintptr_t component) {
  const uintptr_t table = vtable_probe::TableOf(component);
  return std::find(std::begin(kSetTables), std::end(kSetTables), table) != std::end(kSetTables);
}

// The ability set of a server soldier: the component of his with one of the set's tables.
uintptr_t SetOf(uintptr_t server_soldier) {
  const uintptr_t list = Word(server_soldier + 0x68);
  uint8_t count = 0;
  if (!list || !Read(list + 8, &count)) return 0;
  for (uint8_t i = 0; i < count; ++i) {
    const uintptr_t component = Word(list + 0x10 + i * 0x20u + 0x10);
    if (component && IsSet(component)) return component;
  }
  return 0;
}

std::vector<Held> HeldBy(uintptr_t set) {
  std::vector<Held> out;
  const uintptr_t begin = Word(set + kContainer + 8);
  const uintptr_t end = Word(set + kContainer + 0x10);
  if (!begin || end < begin || (end - begin) % 8 != 0 || (end - begin) / 8 > kMostAbilities) return out;
  const int count = static_cast<int>((end - begin) / 8);
  for (int i = 0; i < count; ++i) {
    const uintptr_t ability = Word(begin + 8 * static_cast<uintptr_t>(i));
    if (!ability || !InImage(Word(ability))) continue;
    Held one;
    one.index = i;
    one.ability = ability;
    one.record = Word(ability + 8);
    Record read;
    if (!one.record || !ReadRecord(one.record, &read)) continue;
    one.id = read.id;
    one.path = read.path;
    one.category = read.category_name;
    WeaponName name;
    one.weapon = ParseWeapon(read.path, &name) && Holdable(read.category_name);
    out.push_back(one);
  }
  return out;
}

// His server soldier and his set. False with the reason.
bool Resolve(uintptr_t client_soldier, uintptr_t* server, uintptr_t* set, std::string* error) {
  if (!g_supported.load(std::memory_order_acquire)) {
    if (error) *error = "not this build of the game";
    return false;
  }
  *server = stage::ServerOf(client_soldier);
  if (!*server) {
    if (error) *error = "his soldier is not known to the stage (stage refresh)";
    return false;
  }
  *set = SetOf(*server);
  if (!*set) {
    if (error) *error = "his soldier has nothing to carry weapons in";
    return false;
  }
  return true;
}

const Loaded* Find(const std::vector<Loaded>& loaded, const std::string& path) {
  for (const Loaded& one : loaded) {
    if (SameWeapon(one.path, path)) return &one;
  }
  return nullptr;
}

std::vector<std::string> WeaponsOf(const std::vector<Held>& held) {
  std::vector<std::string> out;
  for (const Held& one : held) {
    if (one.weapon) out.push_back(one.path);
  }
  return out;
}

void KeeperLoop() {
  const auto began = std::chrono::steady_clock::now();
  int passes = 0;
  for (;;) {
    std::vector<Wish> wishes;
    std::vector<uintptr_t> remembered;
    {
      std::unique_lock<std::mutex> lock(g_mutex);
      g_wake.wait_for(lock, kKeeperPause, [] { return g_stop; });
      if (g_stop) return;
      wishes = g_wishes;
      if (g_keeping) {
        // A soldier the director changed whose actor is gone (removed, undone, recast) is nobody's
        // wish any more: he gets his kit's own back, as an actor with no weapon of the film's does.
        std::vector<uint64_t> changed, wished;
        for (const auto& [soldier, own] : g_own) changed.push_back(soldier);
        for (const Wish& wish : wishes) wished.push_back(wish.client_soldier);
        for (uint64_t soldier : ChangedAndUnwished(changed, wished)) wishes.push_back({static_cast<uintptr_t>(soldier), std::string()});
      }
      // A soldier nobody wishes anything for any more is forgotten.
      for (auto it = g_wants.begin(); it != g_wants.end();) {
        const bool wished = std::any_of(wishes.begin(), wishes.end(),
                                        [&](const Wish& wish) { return wish.client_soldier == it->first; });
        it = wished ? std::next(it) : g_wants.erase(it);
      }
      if (++passes % kPruneEvery == 0) {
        for (const auto& [soldier, own] : g_own) remembered.push_back(soldier);
      }
    }
    // And what one carried who has left the level: another soldier may come to stand at his address.
    for (uintptr_t soldier : remembered) {
      if (stage::ServerOf(soldier)) continue;
      std::lock_guard<std::mutex> lock(g_mutex);
      g_own.erase(soldier);
    }
    bool acted = false;
    for (const Wish& wish : wishes) {
      if (!wish.client_soldier) continue;
      uintptr_t server = 0;
      uintptr_t set = 0;
      std::string error;
      if (!Resolve(wish.client_soldier, &server, &set, &error)) continue;   // not there yet: nothing is counted
      const std::vector<std::string> carried = WeaponsOf(HeldBy(set));
      const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
      WeaponStep step;
      {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_stop) return;
        const auto own = g_own.find(wish.client_soldier);
        if (wish.path.empty()) {
          // His kit's own: only one the director changed has anything to get back.
          if (own == g_own.end()) continue;
          step = NextKitStep(own->second, carried);
          if (step.what == WeaponStep::What::Nothing) g_own.erase(own);
        } else {
          if (own == g_own.end()) g_own[wish.client_soldier] = carried;
          step = NextWeaponStep(wish.path, carried);
        }
        const std::string key = wish.path.empty() ? "kit" : wish.path;
        if (!StepNow(&g_wants[wish.client_soldier], key, step.what == WeaponStep::What::Nothing, now)) continue;
      }
      const bool give = step.what == WeaponStep::What::Give;
      const bool done = give ? Give(wish.client_soldier, step.path, &error) : Take(wish.client_soldier, step.path, &error);
      if (done) {
        acted = true;
        log::Line("weapons: %s %s the soldier %p (for %s)", WeaponLabel(step.path).c_str(), give ? "handed to" : "taken from",
                  reinterpret_cast<void*>(wish.client_soldier), WeaponChoiceLabel(wish.path).c_str());
      } else {
        log::Line("weapons: %s could not be %s the soldier %p: %s", WeaponLabel(step.path).c_str(),
                  give ? "handed to" : "taken from", reinterpret_cast<void*>(wish.client_soldier), error.c_str());
      }
    }
    // In a world that stands he would go on holding what he held.
    if (acted) Show();
  }
}
}  // namespace

void Init(bool supported_build) {
  g_supported.store(supported_build, std::memory_order_release);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_state = State{};
  g_state.supported = supported_build;
  g_stop = false;
  if (supported_build && !g_keeper.joinable()) g_keeper = std::thread(KeeperLoop);
}

bool Shutdown() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_stop = true;
    g_wishes.clear();
    g_keeping = false;
  }
  g_wake.notify_all();
  if (g_keeper.joinable()) g_keeper.join();
  g_supported.store(false, std::memory_order_release);
  return true;
}

std::vector<Loaded> List(std::string* error) {
  if (!g_supported.load(std::memory_order_acquire)) {
    if (error) *error = "not this build of the game";
    return {};
  }
  std::vector<Loaded> loaded = ReadRegistry(error);
  std::lock_guard<std::mutex> lock(g_mutex);
  g_state.loaded = loaded.size();
  g_paths.clear();
  for (const Loaded& one : loaded) g_paths.push_back(one.path);
  g_paths_at = std::chrono::steady_clock::now();
  return loaded;
}

std::vector<std::string> Paths() {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_paths_at.time_since_epoch().count() != 0 && std::chrono::steady_clock::now() - g_paths_at < kPathsFor) return g_paths;
  }
  std::string ignored;
  List(&ignored);
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_paths;
}

std::vector<Held> Of(uintptr_t client_soldier, std::string* error) {
  uintptr_t server = 0;
  uintptr_t set = 0;
  if (!Resolve(client_soldier, &server, &set, error)) return {};
  return HeldBy(set);
}

std::string HeldLike(uintptr_t client_soldier, const std::string& path) {
  std::string ignored;
  const std::vector<Held> held = Of(client_soldier, &ignored);
  // The same weapon first (its record need not be looked up), then what shares its category.
  for (const Held& one : held) {
    if (SameWeapon(one.path, path)) return one.path;
  }
  const std::vector<Loaded> loaded = ReadRegistry(&ignored);
  const Loaded* wished = Find(loaded, path);
  if (!wished) return {};
  const uintptr_t category = Word(wished->record + 0xC0);
  for (const Held& one : held) {
    if (one.weapon && category && Word(one.record + 0xC0) == category) return one.path;
  }
  return {};
}

void Show() { world_time::Pass(kShowSeconds, 1.0f); }

std::string FirstOf(uintptr_t client_soldier) {
  std::string ignored;
  std::string best;
  int best_slot = 99;
  for (const Held& one : Of(client_soldier, &ignored)) {
    if (!one.weapon) continue;
    const int slot = static_cast<int>(SlotOfWeapon(one.path));
    if (slot < best_slot) {
      best = one.path;
      best_slot = slot;
    }
  }
  return best;
}
bool Give(uintptr_t client_soldier, const std::string& path, std::string* error) {
  std::string local;
  if (!error) error = &local;
  uintptr_t server = 0;
  uintptr_t set = 0;
  if (!Resolve(client_soldier, &server, &set, error)) return false;
  const auto failed = [&](const std::string& why) {
    *error = why;
    std::lock_guard<std::mutex> lock(g_mutex);
    ++g_state.failed;
    g_state.note = why;
    return false;
  };
  if (vtable_probe::TableOf(server) != kServerAiSoldier) return failed("only a soldier the game's AI plays can be handed a weapon");
  const std::vector<Loaded> loaded = ReadRegistry(error);
  const Loaded* wished = Find(loaded, path);
  if (!wished) return failed("the game has no such weapon loaded here: " + path);
  // What an entity fires its outputs through: the call reads these two words of the entity it is
  // given and nothing else of it.
  const uintptr_t bus = Word(server + 0x38);
  const uintptr_t data = Word(server + 0x40);
  if (!bus || vtable_probe::TableOf(bus) != kBusTable || !data) return failed("his soldier does not read as expected (no bus)");
  std::lock_guard<std::mutex> give(g_give_mutex);
  if (!g_block) {
    size_t granted = 0;
    g_block = scratch_memory::Alloc(0x40, &granted);
    if (!g_block) return failed("no memory for the call");
  }
  uintptr_t words[8] = {0, 0, 0, 0, 0, 0, bus, data};
  if (!kinhook::memory::WriteSafe(g_block, words, sizeof(words))) return failed("the call's block cannot be written");
  const uint64_t args[4] = {g_block, wished->record, set, 0};
  uint64_t result = 0;
  if (!stage::CallOnBrain(client_soldier, kGive, args, &result, error)) return failed(*error);
  std::lock_guard<std::mutex> lock(g_mutex);
  ++g_state.given;
  return true;
}

bool Take(uintptr_t client_soldier, const std::string& path, std::string* error) {
  std::string local;
  if (!error) error = &local;
  uintptr_t server = 0;
  uintptr_t set = 0;
  if (!Resolve(client_soldier, &server, &set, error)) return false;
  if (vtable_probe::TableOf(server) != kServerAiSoldier) {
    *error = "only a soldier the game's AI plays";
    return false;
  }
  uint32_t id = 0;
  for (const Held& one : HeldBy(set)) {
    if (one.weapon && SameWeapon(one.path, path)) id = one.id;
  }
  if (!id) {
    *error = "he does not carry that";
    return false;
  }
  const uint64_t args[4] = {set + kContainer, id, 0, 0};
  uint64_t result = 0;
  const bool done = stage::CallOnBrain(client_soldier, kTake, args, &result, error);
  std::lock_guard<std::mutex> lock(g_mutex);
  if (done) {
    ++g_state.taken;
  } else {
    ++g_state.failed;
    g_state.note = *error;
  }
  return done;
}

void Keep(const std::vector<Wish>& wishes, bool keeping) {
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_wishes = wishes;
    g_keeping = keeping;
    g_state.wishes = wishes.size();
  }
  g_wake.notify_all();
}

State Get() {
  std::lock_guard<std::mutex> lock(g_mutex);
  return g_state;
}

}  // namespace bf6d::weapons
