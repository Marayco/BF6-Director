#pragma once

// A vehicle's engine and wheels. Measured live 2026-12-10:
//   - A helicopter's rotors turn at its motion machine's float "RPM" (store 0, sent to the client): the
//     UH-60's main rotor about 2 turns a minute for each, the tail rotor five times as fast. The game runs a
//     piloted UH-60 at 284.
//   - The engine model updates RPM only while the body moves: with "DriverOccupied" set it runs up to its
//     own speed in about 3 s (0 to 182 in 2.5 s, then 284), without it RPM falls to 0 at once. At rest it
//     leaves RPM as it is, so a value written there stays. However, setting DriverOccupied latches the
//     engine awake so an airborne helicopter falls under gravity instead of sleeping at its mark, and
//     writing velocity to a hovering helicopter resets its internal engine accumulator from 0.
//   - The wheels and tracks turn only when its physics moves the body: given a velocity ("LinearVelocity"
//     and "AngularVelocity") its wheels and tracks roll (4 m/s: 5.7 rad/s on a Marauder with motion blur
//     and tire dust; track angular velocity and dust on an Abrams), while slot writes alone never turn them.
//
// So the keeper drives a rotorcraft's "RPM" directly (smoothly ramping up or down both at rest and in
// flight, without waking airborne physics), and gives a ground vehicle gliding along its drive the linear
// and angular velocity of its track (core/drive_plan.h TrackMotion), zeroing them cleanly on stop.

#include <string>

namespace bf6d {

// Whether it has rotors to turn: it flies (core/vehicle_kinds.h VehicleMover::Air) and is no jet.
bool TurnsRotors(const std::string& path);

inline constexpr float kRotorRpm = 284.0f;          // the UH-60's, as the game runs it
inline constexpr double kSpinUpSeconds = 3.5;       // from a standstill to kRotorRpm
inline constexpr double kSpinDownSeconds = 9.0;     // from kRotorRpm to a standstill

// Its RPM `seconds` after `now`, going to `target`: a straight ramp at kRotorRpm / kSpinUpSeconds a second
// up and kRotorRpm / kSpinDownSeconds down, never past `target`. A reading that is no number counts as 0.
float EngineRpmAfter(float now, float target, double seconds);

// The speed to run a kind's engine at: `learned` (what the game ran it at, SteadyRpm) when it is one a
// rotor turns at, else kRotorRpm.
float GovernedRpm(float learned);
// Whether an engine the game runs has settled: RPM read now and `before`, `seconds` apart, within 1.
bool SteadyRpm(float before, float now, double seconds);

}  // namespace bf6d
