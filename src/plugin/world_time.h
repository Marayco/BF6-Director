#pragma once

// The speed of the game's world: freeze it, slow it down, speed it up, put it back.
//
// The host keeps a time scale, a float: 1 is normal, 0 stops the simulation while the game
// goes on drawing and the camera goes on moving. In the supported game build the plugin
// finds it by itself (the TimeScale of the SimulationTime settings group); anywhere else it
// is told where it is with Use. The first change remembers the host's own value, and
// Restore, or the plugin leaving, puts it back.

#include <cstdint>
#include <string>

namespace bf6d::world_time {

struct State {
  bool found = false;       // there is a time scale to hold
  uintptr_t address = 0;
  float value = 0;          // what is there now
  bool held = false;        // the plugin has changed it
  bool frozen = false;
  float scale = 1.0f;       // what it is held at (0 when frozen)
  float resume = 1.0f;      // what a frozen world goes back to
  float game = 1.0f;        // the host's own value, for Restore
  bool breathing = false;          // frozen, and let run a little for the stage's work (Breathe)
  bool timeline_frozen = false;   // paused on a vehicle explosion or settled flight: simulation and emitters held still
  bool effects_only = false;      // a replacement aircraft is still lifting under a paused effect
  float timescale = 1.0f;          // what the scale is multiplied by when written (SetTimescale)
  bool effect_window = false;     // normal simulation under a fast timeline around a burst
  float emitter_factor = 1.0f;    // EmitterSystem.TimeScale factor keeping particles at true film time
  // The requested clock still drives film poses and wheel travel if the solver needs extra time.
  float motion_scale() const { return held && !stopped() ? scale * timescale : value; }
  bool stopped() const { return frozen || timeline_frozen; }
};

// Call once after the plugin has identified its host.
void Init(bool supported_build);
// Puts the host's own time scale back. Call before the plugin leaves.
void Shutdown();

// Says where the time scale is: a float that reads as a sane scale. For a host that is not
// the supported build, and for research.
bool Use(uintptr_t address, std::string* error);

// A world that freezes from running breathes for kFreezeSettleMs first (core/time_control.h), so
// the soldiers the person sees are not left behind the next time one moves.
bool Freeze(std::string* error);
bool Resume(std::string* error);
bool Toggle(std::string* error);
// 0 or less freezes; nothing runs faster than core/time_control.h allows.
bool SetScale(float scale, std::string* error);
// One preset faster (+1) or slower (-1).
bool Step(int steps, std::string* error);
// The film's playback speed (core/film.h Document::speed, host_timescale): what is written is the
// scale times it, so a world at 1 runs at the film's speed. A frozen world stays frozen, a breath
// keeps its own pace; the scale itself (and what the World page shows) does not change.
bool SetTimescale(float timescale, bool needs_motion, std::string* error, bool effect_window = false,
                  bool cleaning = false);
// Back to the host's own value. True when there was nothing to put back, too.
bool Restore(std::string* error);
// A frozen world takes a breath: for milliseconds from now it runs at a 200th of its speed, and
// then stands still again. The game's AI and its motion machines only work while the world's
// clock moves (measured live 2026-12-07: a soldier turned or moved in a frozen world stayed as
// he was until it ran; at a scale of 0.001 he followed at once), so the stage breathes for as
// long as it has a soldier to move, turn or stop. The world still counts as frozen meanwhile.
// Nothing happens when it is not frozen. A later call makes the breath longer, never shorter.
void Breathe(int milliseconds);
// A frozen world lets `seconds` of its own time pass, at a tenth of its speed (so it takes ten
// times as long, 5 s at most), and then breathes on. A soldier just made is not drawn until some
// of the world's time has passed (measured live 2026-12-07: not after 25 ms of it, however many
// ticks went by; drawn after 75 ms). Waits for it; false, at once, when the world is not frozen.
// `pace`: the share of its speed it passes at, for work that should not take ten times as long (a
// pose that blends in, stage.cpp): between a breath's and the world's own.
bool Pass(float seconds, float pace = 0.1f);
// The breath ends at most milliseconds from now: the work it was taken for is done.
void Settle(int milliseconds);
// Holds both SimulationTime and EmitterSystem.TimeScale at 0 while the film stands paused on a
// vehicle explosion or settled aircraft, without changing the user's World > Frozen setting. Off restores both cleanly.
void SetTimelineFreeze(bool on, bool effects_only = false);
bool TimelineFrozen();
// Instantaneous freeze used exclusively by multi-pass export while capturing a companion matte frame
// on the exact same film instant (never races with SetTimelineFreeze and never breathes).
void SetPassFreeze(bool on);
// Clears cached settings pointers and transient freeze latches when the level reloads or unloads.
void InvalidateCaches();
// How it stands. Cheap enough for every frame of the editor: the time scale is read where it
// was found last, for up to a second and while it reads as one, rather than looked up again.
State Get();

}  // namespace bf6d::world_time
