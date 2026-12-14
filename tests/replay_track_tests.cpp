#include "core/replay_track.h"

#include <cstring>
#include <vector>

#include "check.h"

using namespace bf6d;
using namespace bf6d::replay_track;

namespace {

constexpr uint64_t kStream = uint64_t{kTransformStream} << replay_take::kStreamShift;
constexpr uint64_t kOther = uint64_t{22} << replay_take::kStreamShift;

// A transform's payload as the game writes it: a u32 0, a parent, flags, the 4x3 from +31.
std::vector<uint8_t> Transform(float place, size_t size = 95) {
  std::vector<uint8_t> payload(size, 0xAB);
  const uint32_t zero = 0;
  std::memcpy(payload.data(), &zero, sizeof(zero));
  float matrix[kMatrixFloats] = {1, 0, 0, 0, 1, 0, 0, 0, 1, place, place + 1, place + 2};
  std::memcpy(payload.data() + kMatrixAt, matrix, sizeof(matrix));
  return payload;
}

replay_take::Object Alive(const std::vector<uint8_t>& payload) {
  replay_take::Object object;
  object.payload = payload;
  return object;
}

struct Said {
  uint64_t id;
  std::vector<uint8_t> payload;
  bool made = false;
  bool ended = false;
};

replay_take::Tick TickOf(double time, uint32_t number, const std::vector<Said>& said) {
  replay_take::Tick tick;
  tick.has_header = true;
  tick.time = time;
  tick.number = number;
  for (const Said& one : said) {
    replay_take::Record record;
    record.time = time;
    record.id = one.id;
    record.ended = one.ended;
    record.payload_at = static_cast<uint32_t>(tick.bytes.size());
    record.payload_size = static_cast<uint32_t>(one.payload.size());
    tick.bytes.insert(tick.bytes.end(), one.payload.begin(), one.payload.end());
    if (one.made) {
      record.blob_at = static_cast<uint32_t>(tick.bytes.size());
      record.blob_size = 4;
      tick.bytes.insert(tick.bytes.end(), 4, 0x77);
    }
    tick.records.push_back(record);
  }
  return tick;
}

// A mover (1), a thing that never moves (2), one made in the take (3), one that ends in it (4),
// one the game writes again and again without a change (5), and an object of another stream.
replay_take::Take SampleTake() {
  replay_take::Take take(size_t{64} << 20);
  replay_take::Live base;
  base.Put(kStream | 1, Alive(Transform(10)));
  base.Put(kStream | 2, Alive(Transform(20)));
  base.Put(kStream | 4, Alive(Transform(40)));
  base.Put(kStream | 5, Alive(Transform(50, 83)));
  base.Put(kOther | 1, Alive(Transform(90)));
  take.SetBase(std::move(base));
  take.Add(TickOf(5.0, 100, {{kStream | 1, Transform(10)}, {kStream | 5, Transform(50, 83)}}));
  take.Add(TickOf(5.5, 101, {{kStream | 1, Transform(11)}, {kStream | 5, Transform(50, 83)}, {kOther | 1, Transform(91)}}));
  take.Add(TickOf(6.0, 102, {{kStream | 1, Transform(11)}, {kStream | 3, Transform(30), true}, {kStream | 5, Transform(50, 83)}}));
  take.Add(TickOf(6.5, 103, {{kStream | 1, Transform(12)}, {kStream | 4, {}, false, true}, {kStream | 5, Transform(50, 83)}}));
  return take;
}

float PlaceOf(const Track& track, size_t object, uint32_t tick) {
  uint32_t size = 0;
  const uint8_t* payload = track.PayloadOf(track.StateAt(object, tick), &size);
  float matrix[kMatrixFloats] = {};
  if (!payload || !TransformOf(payload, size, matrix)) return -1;
  return matrix[9];
}

void ReadsAPlainTransform() {
  std::vector<uint8_t> payload = Transform(7);
  float matrix[kMatrixFloats] = {};
  CHECK(Plain(payload.data(), payload.size()));
  CHECK(TransformOf(payload.data(), payload.size(), matrix));
  CHECK(matrix[0] == 1 && matrix[4] == 1 && matrix[9] == 7 && matrix[11] == 9);
  std::vector<uint8_t> shorter = Transform(7, 83);
  CHECK(TransformOf(shorter.data(), shorter.size(), matrix));

  // Any other size, or a first word that is not 0, is not read as one.
  std::vector<uint8_t> other = Transform(7, 213);
  float untouched[kMatrixFloats] = {5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5};
  CHECK(!TransformOf(other.data(), other.size(), untouched));
  CHECK(untouched[9] == 5);
  std::vector<uint8_t> tagged = Transform(7);
  tagged[0] = 1;
  CHECK(!Plain(tagged.data(), tagged.size()));
  CHECK(!Plain(nullptr, 95));
  CHECK(!Plain(payload.data(), 31));

  const float moved[kMatrixFloats] = {0, 1, 0, 1, 0, 0, 0, 0, 1, -5, -6, -7};
  CHECK(PutTransform(payload.data(), payload.size(), moved));
  CHECK(TransformOf(payload.data(), payload.size(), matrix) && matrix[9] == -5 && matrix[1] == 1);
  CHECK(payload[30] == 0xAB && payload[79] == 0xAB);   // nothing beside the 4x3 is written
  CHECK(!PutTransform(other.data(), other.size(), moved));
}

void GoesBetweenAPayloadAndTheGamesRows() {
  uint8_t linear[kLinearSize];
  std::memset(linear, 0xEE, sizeof(linear));
  const float matrix[kMatrixFloats] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
  ToLinear(matrix, linear);
  float place[3];
  std::memcpy(place, linear + 48, sizeof(place));
  CHECK(place[0] == 10 && place[2] == 12);
  CHECK(linear[12] == 0xEE && linear[63] == 0xEE);   // the gap after each row keeps what it held
  float back[kMatrixFloats] = {};
  FromLinear(linear, back);
  CHECK(std::memcmp(back, matrix, sizeof(matrix)) == 0);
}

void KeepsTheObjectsThatSaySomethingNew() {
  const replay_take::Take take = SampleTake();
  Track track;
  track.Build(take, kTransformStream);
  CHECK(track.ticks() == 4);
  CHECK(track.tick_seconds() == 0.5);
  // 1 moves, 3 is made, 4 ends. 2 never speaks and 5 only repeats itself: both left out.
  CHECK(track.objects() == 3);
  if (track.objects() != 3) return;
  CHECK(track.id(0) == (kStream | 1) && track.id(1) == (kStream | 3) && track.id(2) == (kStream | 4));

  // The mover: what it had before, then each new state from the tick it was said in.
  CHECK(PlaceOf(track, 0, 0) == 10);
  CHECK(PlaceOf(track, 0, 1) == 11);
  CHECK(PlaceOf(track, 0, 2) == 11);
  CHECK(PlaceOf(track, 0, 3) == 12);
  CHECK(PlaceOf(track, 0, 900) == 12);
  CHECK(track.StateAt(0, 1) == track.StateAt(0, 2));   // said again as it was: one state
  CHECK(track.StateAt(0, 0) != track.StateAt(0, 1));

  // Made in tick 2: not there before.
  CHECK(track.StateAt(1, 0) == -1 && track.StateAt(1, 1) == -1);
  CHECK(PlaceOf(track, 1, 2) == 30 && PlaceOf(track, 1, 3) == 30);
  // Ended in tick 3: not there from then on.
  CHECK(PlaceOf(track, 2, 0) == 40 && PlaceOf(track, 2, 2) == 40);
  CHECK(track.StateAt(2, 3) == -1);

  uint32_t size = 0;
  CHECK(track.PayloadOf(-1, &size) == nullptr);
  CHECK(track.PayloadOf(1 << 20, &size) == nullptr);
  CHECK(track.StateAt(99, 0) == -1);
}

void CanKeepTheStillOnesToo() {
  const replay_take::Take take = SampleTake();
  Track track;
  track.Build(take, kTransformStream, true);
  CHECK(track.objects() == 5);
  if (track.objects() != 5) return;
  CHECK(track.id(1) == (kStream | 2));
  CHECK(PlaceOf(track, 1, 0) == 20 && PlaceOf(track, 1, 3) == 20);
  CHECK(PlaceOf(track, 4, 3) == 50);

  // Another stream's objects are another track.
  Track other;
  other.Build(take, 22);
  CHECK(other.objects() == 1 && other.id(0) == (kOther | 1));
  track.Clear();
  CHECK(track.objects() == 0 && track.ticks() == 0);
}

void AClockThatStoodGivesTheGamesTick() {
  replay_take::Take take(size_t{64} << 20);
  take.SetBase(replay_take::Live());
  take.Add(TickOf(9.0, 1, {{kStream | 1, Transform(1)}}));
  take.Add(TickOf(9.0, 2, {{kStream | 1, Transform(2)}}));
  Track track;
  track.Build(take, kTransformStream);
  CHECK(track.tick_seconds() == 1.0 / 30.0);
  CHECK(track.objects() == 1);
}

void ThePlayheadStopsAtEitherEnd() {
  Playhead head;
  head.Reset(10, 0.5);
  CHECK(head.tick() == 0 && !head.playing() && !head.at_end());
  CHECK(!head.Advance(3.0));   // not playing: time goes by, the moment holds
  head.Play(1.0);
  CHECK(!head.Advance(0.25) && head.tick() == 0);
  CHECK(head.Advance(0.25) && head.tick() == 1);
  CHECK(head.Advance(2.0) && head.tick() == 5);
  // The end: it stops on the last tick, and stops playing.
  CHECK(head.Advance(60.0) && head.tick() == 9 && head.at_end() && !head.playing());
  CHECK(!head.Advance(1.0) && head.tick() == 9);
  // Backwards, to the start.
  head.Play(-2.0);
  CHECK(head.playing());
  CHECK(head.Advance(1.0) && head.tick() == 5);
  CHECK(head.Advance(60.0) && head.tick() == 0 && !head.playing());
  // A seek lands inside the take.
  head.Seek(4.75);
  CHECK(head.tick() == 4 && head.at() == 4.75);
  head.Seek(400);
  CHECK(head.tick() == 9);
  head.Seek(-3);
  CHECK(head.tick() == 0);
  // Twice as fast.
  head.Play(2.0);
  CHECK(head.Advance(0.5) && head.tick() == 2);

  // An empty take has no moment to play.
  Playhead none;
  none.Reset(0, 0.5);
  none.Play(1.0);
  CHECK(!none.playing() && none.at_end() && !none.Advance(1.0) && none.tick() == 0);
}

void FindsAnObjectAsTheGameDoes() {
  // The start of a key's search, from the game's own function (values worked by hand).
  CHECK(IdSpread(0) == 0x2AEAA2AB);
  CHECK(IdSpread(1) == 0x15515FBC);
  CHECK(IdSpread(0x0180000000000123) == 0x52E4E0FB);
  CHECK(IdSpread(0x0B00000000004567) == 0x67131805);
  CHECK(IdSpread(0xFFFFFFFFFFFFFFFF) == 0x1FBBF8EA);

  // Chunks of 16, 32, 64 records.
  CHECK(RecordOf(0).chunk == 0 && RecordOf(0).index == 0);
  CHECK(RecordOf(15).chunk == 0 && RecordOf(15).index == 15);
  CHECK(RecordOf(16).chunk == 1 && RecordOf(16).index == 0);
  CHECK(RecordOf(47).chunk == 1 && RecordOf(47).index == 31);
  CHECK(RecordOf(48).chunk == 2 && RecordOf(48).index == 0);
  CHECK(RecordOf(2047).chunk == 7 && RecordOf(2047).index == 15);
  CHECK(RecordOf(100000).chunk == 12 && RecordOf(100000).index == 34480);
}

template <typename T>
T At(const std::vector<uint8_t>& block, uint64_t base, uint64_t address) {
  T value{};
  std::memcpy(&value, block.data() + (address - base), sizeof(value));
  return value;
}

void LaysOutWhatTheReaderIsHanded() {
  const std::vector<uint8_t> a = Transform(1), b = Transform(2, 83), c = Transform(3);
  const Say says[3] = {{kStream | 7, a.data(), 95}, {kStream | 8, b.data(), 83}, {kStream | 9, c.data(), 95}};
  FeedMaps maps;
  maps.compartment_map = 0x1111;
  maps.id_map = 0x2222;
  maps.any_stream = 0x3333;
  maps.view = 0;
  const uint64_t address = 0x7000000;
  std::vector<uint8_t> block(FeedSize(says, 3), 0xCC);
  const uint64_t end = BuildFeed(says, 3, maps, address, block.data());

  const auto q = [&](size_t index) { return At<uint64_t>(block, address, address + index * 8); };
  CHECK(q(0) == 0x1111 && q(1) == 0x2222 && q(2) == 0 && q(3) == 0);
  CHECK(At<uint8_t>(block, address, address + 32) == 0);
  CHECK(At<uint32_t>(block, address, address + 48) == 3 && At<uint32_t>(block, address, address + 80) == 3);
  const uint64_t meta = q(5), tab7 = q(7), tab8 = q(8), commands = q(9), streams = q(11);
  for (uint64_t pointer : {meta, tab7, tab8, commands, streams}) {
    CHECK(pointer >= address + 96 && pointer < address + block.size());
  }
  CHECK(end == commands + 3 * 4);
  // Both id tables: base 0, the same ids.
  CHECK(At<uint32_t>(block, address, tab8 + 8) == 0 && At<uint32_t>(block, address, tab7 + 8) == 0);
  const uint64_t ids = At<uint64_t>(block, address, tab8 + 16);
  CHECK(At<uint64_t>(block, address, tab7 + 16) == ids);
  for (size_t i = 0; i < 3; ++i) {
    CHECK(At<uint64_t>(block, address, ids + i * 8) == says[i].id);
    CHECK(At<uint32_t>(block, address, commands + i * 4) == i);   // kind 0 (say), table 8, index i
    // The reader's own path: entry (index + base) -> +8 the record -> +8 the payload, +24 the blob.
    const uint64_t record = At<uint64_t>(block, address, meta + i * 16 + 8);
    const uint64_t payload = At<uint64_t>(block, address, record + 8);
    CHECK(At<uint64_t>(block, address, record + 24) == 0);
    CHECK(payload + says[i].size <= address + block.size());
    CHECK(std::memcmp(block.data() + (payload - address), says[i].payload, says[i].size) == 0);
  }
  // Every stream's entry is set: a reference to any other object is looked up.
  CHECK(At<uint64_t>(block, address, streams) == 0x3333);
  CHECK(At<uint64_t>(block, address, streams + (kFeedStreams - 1) * 8) == 0x3333);

  // Nothing to say is still a whole context, with no command.
  std::vector<uint8_t> empty(FeedSize(nullptr, 0), 0xCC);
  const uint64_t empty_end = BuildFeed(nullptr, 0, maps, address, empty.data());
  CHECK(At<uint32_t>(empty, address, address + 80) == 0);
  CHECK(empty_end == At<uint64_t>(empty, address, address + 72));
}

}  // namespace

int main() {
  ReadsAPlainTransform();
  GoesBetweenAPayloadAndTheGamesRows();
  KeepsTheObjectsThatSaySomethingNew();
  CanKeepTheStillOnesToo();
  AClockThatStoodGivesTheGamesTick();
  ThePlayheadStopsAtEitherEnd();
  FindsAnObjectAsTheGameDoes();
  LaysOutWhatTheReaderIsHanded();
  return test::Finish("replay_track_tests");
}
