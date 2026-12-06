# BF6 Director: feasibility and first plan

Date: 2026-12-06. Status: research only. Nothing has been injected into the game and the game
has not been launched for this report. Every engine finding below is static (read from the
executable on disk) unless it says otherwise.

## Question

Can Battlefield 6's campaign become a filming sandbox on the level of MGSV Director: place
actors, give them motion, key cameras, control the look, and render frame by frame? The
target shots are men going to war, people running and talking, reloading in a panic, people
giving up, helicopters, air strikes and jets flying overhead.

## Short answer

Worth pursuing as a staged bet. The engine already contains most of the machinery a Director
suite needs, more than MGSV's did. Two things are unproven and decide everything: taking
control of a character (place it, hold it, move it) and making it play an animation on cue.
The smallest test at the end of this document targets exactly those two.

## Target build

- Campaign-only build, `bf6.exe` file version 1.0.387.51411, PE timestamp 2025-11-04,
  176,898,408 bytes. It starts without EA Javelin Anticheat.
- Direct3D 12 only (`Engine.Render.Core2.PlatformPcDx12`).
- The executable is not packed: `.text` is 112 MB of plain code, strings are readable, and
  it has dedicated `typeinfo` (5.3 MB) and `fieldinf` (2.2 MB) reflection sections.
- About 31 GB of game data. No high-resolution texture package is installed, and nothing
  here depends on one.
- The version is frozen, which suits reverse engineering: offsets found once stay valid.

Constraints that follow from the build:

- The retail game loads Javelin (kernel level, Secure Boot) for every mode. Getting a tool
  past it is out of scope for this project and will not be worked on. BF6 Director is
  therefore a private tool for this build unless EA ships a campaign launch without
  anticheat.
- No Battlefield Portal, no multiplayer and no spectator mode on this build. The supported
  tools (below) need a retail copy.

## What the executable shows

### Reflection and names

- 584,331 functions in `.pdata`.
- 9,593 named type records (4,747 distinct names) recovered from static initialisers that
  call one name-to-GUID function (RVA `0x487e810`). These are the runtime classes: entities,
  components, tracks. Each record gives size, parent and creator functions.
  `ClientSoldierEntity` is `0x1850` bytes; `FreeCamera` is `0x250` bytes with parent `Camera`.
- Data classes keep only 32-bit name hashes. The hash is not DJB2, FNV-1, FNV-1a or CRC32
  (tested against 4,000 known name/hash pairs), so field names of data classes are not
  recovered yet.
- 370 settings groups with 5,083 named fields, each with its offset and type. These are the
  console-variable classes. Settings instances are registered by name with one global manager
  (seen in the DiceAI module initialiser: `register(manager, "DiceAISettings", instance, ...)`),
  so they can be found at runtime without hooking any game code.

Offsets come from pairing the name table index with the field array order. Types line up
(bools where bools are expected, floats for `TimeScale`), but no offset has been confirmed
against a running game.

### Settings that matter for filming

| Need | Group and fields |
|---|---|
| Slow motion, freeze, fixed step | `SimulationTimeSettings`: `TimeScale`, `ForceDeltaTime`, `ForceSimRate`, `MaxSimFps` |
| Lens | `GameRenderSettings`: `ForceFov`, `FovMultiplier` |
| Depth of field | `GlobalPostProcessSettings`: `ForceDofEnable`, `ForceDofFocusDistance`, `ForceDofBlurFactor` and 60 more |
| Motion blur | `WorldRenderSettingsBase`: `MotionBlurEnable`, `MotionBlurForceOn`, `MotionBlurScale`, `MotionBlurFixedShutterTime`, `MotionBlurMaxSampleCount` |
| Sun and sky | `VisualEnvironmentSettings`: `SunRotationX`, `SunRotationY`, `SkyRotationPhi` |
| Stills | `ClientSettings`: `ScreenshotToFile`, `ScreenshotFilename`; `GameRenderSettings.RegisterScreenshotConsoleCommands` |
| Engine demo system | `DemoSettings`: `RecordDemoFileName`, `PlaybackDemoFileName`, `TakeScreenshotOnFrame`, `ForcedDeltaTickCount` |
| Animation detail | `AntSettings`: `ForcePoseUpdate`, `ForceLodDistance` |
| Cutscenes | `ServerGameSettings.DisableCutscenes` |

### Systems present, by type name

- Camera: a developer `FreeCamera` class with its own input concepts (move, rotate including
  roll, FOV, speed, set target, Maya-style input, timeline scrub forward and back), 223 types
  in the `Cameras` module, `ClientCameraCutEntity`, `ClientBFModBuilderCameraEntity`.
- Sequencer: the `Timeline` and `GameplayTimeline` modules (114 types), including
  `ANTBoneAnimationTrack`, `ANTControlTrack`, `AnimationPoseTrack`, `PhysicalCameraTrack`,
  `CameraFocusDistanceTrack`, `ShotDirectorTrack`, `LightTrack`, `VisualEnvironmentTrack`,
  `RenderFramesTrack`, `KeyedTransformLayer`, `LookAtLayerTrack`, `GroundAttachTransformLayer`.
  This is the system the campaign's own scenes run on.
- Recording: `SequenceRecordingSession`, `SequenceRecorderInterfaceEntity`,
  `MotionMachineRecordingTrack`, `DiceAnimationRecordingTrack`, `ServerRecordVehicleTrack`,
  `ClientInputPlayback`.
- Characters: `ClientSPAICharacterSpawnEntity`, `ClientCharacterSpawnEntity`,
  `BlueprintSpawnEntity`, `ServerBFSPEncounterWaveSoldierEntity`, `ClientBFSPSquadManagerEntity`,
  `ClientSoldierEmoteComponent`, `ClientFaceposerEntity`, `ClientVoiceOverAnimationComponent`.
- AI movement: `ServerDiceAIWaypointFollowerEntity`, `ServerDiceAISquadFormationEntity`,
  `ServerDiceAISquadOrdersEntity`, `CharacterExoticSplineFollowerEntity`.
- Aircraft and vehicles: `DiceAIHelicopterLocomotion`, `DiceAIHelicopterPathfollower`,
  `DiceAIAirplaneLocomotion`, `DiceAIStrafeRunManeuver`, `VehicleExoticSplineFollowerEntity`,
  `ClientBFVehicleSpawnEntity`, `ServerBFSPEncounterWaveTransportVehicleEntity`.
- Crowds: 73 `Crowd*` and `Swarm*` types with animation behaviours.
- Lights and weather: `PbrSpotLightEntity`, `PbrSphereLightEntity`, `PbrRectangularLightEntity`,
  `ClientWeatherSequencerEntity`, `SkyCelestialRotationComponent`.
- Time: `SlowMotionEntity`, `TimeScaleController`.
- The Portal runtime is compiled in (`BFModBuilder` module with Lua, JS, spawn, spatial and
  auto-player plugins), but none of the Portal script function names appear as strings, so
  there is no named shortcut to its spawn and AI calls.

A type name proves the code is in the binary. It does not prove the feature is reachable or
enabled in this build. That is what the live test is for.

### What could not be read

- Animation inventory. The data manifests hold hashed names only and the archives are
  compressed, so there is no list of clips. Whether the campaign has the surrender, panic or
  talking animations wanted is unknown. No type name mentions surrender, hostage or hands up.
- Which vehicles and characters each campaign level loads.

## Supported tools (retail copy only)

From the public Portal SDK type definitions (622 script functions) and EA's guides:

- AI soldiers: spawn from placed spawners, move-to and waypoint behaviours, stance, move
  speed (walk to sprint), forced fire, per-input triggers including reload, parachute.
- Vehicles: AH-64, AH-6, UH-60, F-16, F-22, Su-57, JAS 39, tanks, boats; force a player or
  AI into a seat.
- Effects: artillery and air-strike explosions, Mk 82 detonations, jet wash, smoke columns,
  fire; sound and voice-over events.
- Camera: first person, third person, free and fixed cameras per player; screen effects for
  depth of field, colour correction, fog, film grain, motion blur and vignette.
- Spectator mode (August 2026): free camera for designated spectators in custom lobbies,
  piloted on Conquest and Battle Royale Quads.
- Missing: any animation or emote call, time of day, keyed camera paths, frame-by-frame
  rendering, campaign levels and campaign animation.

Portal is a way to shoot helicopters, jets and strikes on multiplayer maps today with no
reverse engineering. It cannot be the suite.

## Approaches

1. **Injected plugin on the campaign build (recommended).** Same shape as MGSV Director: a
   proxy loader, a native plugin built on xHook, an ImGui editor, portable core for projects
   and timelines. It is the only route to campaign levels, campaign animation and frame-exact
   rendering. Cost: all actor and animation control must be reverse engineered.
2. **Portal scripts plus spectator camera on a retail copy.** Supported and safe, good for
   vehicle and air shots. No timeline, no animation choice, no deterministic render. Useful
   beside approach 1, not instead of it.
3. **Drive the engine's own sequencer** instead of writing a timeline player: build or
   retarget `Timeline` objects with ANT, camera and light tracks at runtime. Potentially the
   strongest result (the engine does blending, root motion and frame rendering itself), but
   the least certain. Treat it as an experiment inside approach 1 once actors are controllable.

## Shot ideas against the evidence

| Shot | Outlook | Why |
|---|---|---|
| Men going to war | Likely once actor control works | Squad manager, formations, transport vehicle waves, crowd system |
| Running | Likely | Waypoint followers, spline followers, AI move speeds |
| Talking | Partial | Voice-over and face posing exist but are bound to campaign conversations; custom dialogue is not in sight |
| Reloading in a panic | Reload on cue is likely; the panic quality is unknown | AI input for reload exists; the clip set cannot be listed yet |
| People giving up | Unproven, the weakest | No surrender system by name; would need a campaign clip or a hand-posed track. MGSV does this natively |
| Helicopters | Likely where a level loads them | AI helicopter locomotion and path following |
| Air strikes | Likely as an aircraft pass plus effects | Strafe-run manoeuvres, strike effects |
| Jets overhead | Likely where a level loads them | AI airplane locomotion, vehicle spline followers |

## Plan

Each phase ends in something visible in the game. Stop at any gate that fails.

1. **Foothold.** Proxy loader beside the campaign executable, xHook-based plugin, build
   fingerprint check (refuse any executable other than 1.0.387.51411), log file. D3D12
   present hook and ImGui come only after the puppet test passes.
2. **Camera and time.** Free camera, lens, time scale and fixed step through the settings
   manager; HUD off.
3. **Puppet test** (below).
4. **Actor slots.** Spawn owned soldiers and vehicles from blueprints the level has loaded;
   leases, cleanup and scene recovery as in MGSV Director.
5. **Motion.** Animation on cue, paths, then the sequencer experiment.
6. **Editor, projects, rendering.** Carry over the MGSV Director designs: outliner, timeline,
   scene files, frame-by-frame capture.

xHook is the only hooking layer (no MinHook). Prefer its vtable and settings-based routes
over inline patches where the engine offers them.

## The smallest test: one soldier, one mark, one cue

In one campaign level, with one injected DLL and hotkeys only (no editor):

1. Fly a free camera and set the time scale to 0.25.
2. Pick the nearest friendly soldier, put him on the spot the camera is looking at, and hold
   him there for ten seconds while the mission carries on around him.
3. On a key press, make him reload. On another, make him run to a second spot.

Pass: all three happen on command, twice in a row, without a crash. Then BF6 is a sandbox,
and the rest is engineering already done once for MGSV.

Fail at step 2: BF6 is a free camera target only; film it as gameplay or use Portal.
Fail at step 3 only: actors can be placed but not directed; viable for static staging and
vehicle shots, not for the character shots listed above.

Step 1 is close to certain and is not the test. It only makes steps 2 and 3 observable.

## Open questions

- Does the retail build honour `SimulationTimeSettings` and the forced DoF settings, or are
  they compiled out?
- Is `FreeCamera` instantiated anywhere in this build, or must the plugin own the camera?
- What animation clips does the campaign ship? Needs an asset index (Oodle plus the bundle
  format) or runtime enumeration.
- The name hash function for data class fields.
- A full IDA auto-analysis of the executable has not been run (it needs several hours and
  most of the machine's memory). A database with no auto-analysis exists and decompiles
  functions on demand.

## Reproducing the static findings

Scripts are in `tools/research/`. Outputs go to `re/`, which is ignored by git and must never
be committed (it holds a copy of the executable, the IDA database and dumps derived from it).
