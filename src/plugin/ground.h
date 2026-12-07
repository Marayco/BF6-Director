#pragma once

// The ground of the level, asked of the game itself.
//
// The engine has a synchronous physics ray cast, 0x142F8EC90 (165 call sites). The free camera's
// walk mode in GameView's update casts it 500 m down from the camera with the Collision preset and
// stands the camera 1.8 m above the hit. This module makes the same call with the preset that sees
// only the level's static world and its terrain (PhysicsQueryPreset_OnlyStaticAndTerrain, so no
// soldier, vehicle or loose prop is in the way), against the client's world, which is the one that
// walk mode reads.
//
// The cast takes a reader's lock on the query system by itself, so it does not mind which thread
// asks. Its result store, though, comes from the calling thread's own scratch memory of the
// engine's, which only the game's threads have. So Cast answers only on a thread that said it is
// one of the game's (GameThread: the editor's frame runs inside the game's present); any other
// thread asks through CastNextFrame, which the next frame carries out.

#include <cstdint>
#include <string>

namespace bf6d::ground {

void Init(bool supported_build);

// For as long as one lives, this thread is taken for one of the game's own.
class GameThread {
 public:
  GameThread();
  ~GameThread();
  GameThread(const GameThread&) = delete;
  GameThread& operator=(const GameThread&) = delete;

 private:
  bool before_;
};

// What the line from `from` to `to` meets first of the level's static world and terrain. False
// when it meets nothing, off a game thread, in another build, or once a cast has faulted.
bool Cast(const float from[3], const float to[3], float hit[3]);

// The ground under a point: the first thing met going straight down from `above` metres over it,
// as far as `below` metres under it.
bool Below(const float point[3], float above, float below, float* height);

// The same cast from a thread that is not the game's: carried out by the next frame (Pump), waited
// for at most `ms`. Never call it holding a lock the frame takes.
bool CastNextFrame(const float from[3], const float to[3], float hit[3], int ms, std::string* error);
// In the frame, on the game's thread, before any lock is taken.
void Pump();

struct State {
  bool supported = false;
  bool usable = false;       // the world, its query system and the preset are there, and no cast faulted
  uint32_t preset = 0;       // the preset's hash in use
  uint64_t casts = 0;
  uint64_t hits = 0;
  uint64_t faults = 0;
  std::string error;
};
State Get();

}  // namespace bf6d::ground
