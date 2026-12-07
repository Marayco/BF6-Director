# Record mode: first person in real time, kept as a take

Research note, 2026-12-07 (overnight pass). Topic: a record mode in which the director's interface
goes away, the person moves in first person while the world runs at its own speed, and the
recording gives the timeline and the camera paths real time instead of frozen time. Target: the
Battlefield 6 campaign executable, build 1.0.387.51411. Nothing here was tried on the running game.
Section 4 lists the live checks that would settle the open points. Clip playback on actors is in the
actors-animation report; walking actors are in the actor-paths report.

Evidence tags:

| Tag | Meaning |
|---|---|
| [static] | Read from the campaign executable (a copy in `re\`) with capstone. Addresses are virtual addresses; image base 0x140000000, no ASLR. |
| [dump] | From the settings dump the lead saved from the running game on 2026-12-06 (`re\settings_dump.txt`). |
| [lead] | Found live by the lead on 2026-12-06 and kept in the project notes. Not re-checked here. |
| [source] | Read from this repository's plugin code (file named). |
| [web] | From the page named in section 6. |
| [inferred] | My reasoning, not observed. |
| [unknown] | Not known. |

Notation: `[A]` is the 8-byte value stored at address A. `A+0x10` is an offset from A. "Slot n" of a
function table is the entry at table + n x 8. djb2x is the hash `h = 5381; h = (h * 33) ^ c`. A
"tick" is one step of the simulation; a "frame" is one presented picture. EIS is an EntryInputState.

## 1. Question and short answer

**Question.** Can the plugin offer a record mode: the editor hides, the person plays in first person
with the world at normal speed, and the recording becomes a take on the timeline, so camera paths
can be built on real time? What does the engine offer for recording? What must the plugin switch
back for first person?

**Short answer.** Yes, with a recorder of the plugin's own (route A). Confidence: high for recording
what the camera saw and playing it back as a camera move in real time; medium for making the
player's soldier perform the take again (route B); low for poses (route C).

- The engine's recorders do not help in retail. The sequence recorder's level-logic entity is built
  with an empty recorder pointer and ignores every event [static]. Koreo's input playback is a
  developer tool that writes its recordings as data-source files into a source-tree folder
  [static, inferred]. The "record" tracks only play curves that a designer keyed [static]. The
  network demo recorder is compiled out [static, inferred].
- Everything a take needs is already within the plugin's reach: a point the game passes 30 times a
  second at simulation rate (GameView slot 28) [lead], the present hook (about 140 a second) [lead],
  and the camera the game hands to Streamline for every frame (position, axes, field of view; about
  160 a second, with the plugin's tap) [lead, web]. A take is the rendered camera per frame plus the
  player's camera and soldier per tick, each stamped with a tick number and the performance
  counter. It goes on the timeline as a camera track that plays in real time.
- The engine drives every AI soldier, and its own (dead) sequence playback, by pointing a soldier's
  per-entry input override at an input state: setter `0x140E0A580`, vector at
  ServerControllableEntity +0x2D0 [static]. The plugin could do the same with the player's recorded
  input, so the player's soldier performs the take again (route B). The world around it will not
  repeat, so that performance drifts [inferred].
- A take cannot rewind the world. NPCs, effects and scripted beats will not happen again on cue
  [inferred]. A take gives the film a clock and a camera move, not a replay of the scene.
- First person needs what `freecam off` already does (raw input back, the game's polls answered for
  real, editor hidden, world speed restored, the person's soldier shown, the game camera) [source].
  The film already stays in memory. Two choices are left to the user: which key records, and whether
  the director's look and a hidden game HUD stay on during a take.

What a take gives back:

| Part of the scene | Back on playback? |
|---|---|
| The camera: position, axes, field of view | Yes, exactly (route A). |
| The film's clock | Yes: the take's ticks and wall time become the timeline's time (route A). |
| The player's soldier | Later, from its recorded input (route B); it drifts from the take. |
| Other soldiers, vehicles, effects, scripted beats | No. The world is not rewound [inferred]. |

## 2. What the engine has

### 2.1 Recorders and playback, class by class

Class names, modules and ClassInfos come from the registration code: each registration passes the
class name and a module name [static]. "CI" is the ClassInfo, "table" the function table.

| # | Class (module) | Addresses | What it does | In retail |
|---|---|---|---|---|
| 1 | SequenceRecorderInterfaceEntity (CriterionSequenceRecorder) | CI 0x149A56260, table 0x1487234E0, create 0x1421E45C0 | Level-logic front end of a sequence recorder. States 0 Disabled, 1 Enabled, 2 PickSequence, 3 Loading, 4 Playback, 5 ReadyToRecord, 6 Recording, 7 Saving (strings 0x1487238E0..0x1487239D0). Event handler 0x1421DF060: 0x5E45617A to state 4; 0x58CA76FA from 5 to 6 and from 6 to 7; 0x172A0D9A to 5; Restart (0x4DB654D2) to 0, then 1. Output CurrentState (0x445D071B) at +0x58. | Inert. Init (slot 17, 0x1421DDEE0) move-assigns an empty shared pointer into the recorder slot +0x48 (0x1421DDF09..0x1421DDF16), and the handler returns at once while +0x48 is null [static]. |
| 2 | SequenceRecorderDataProvider | CI 0x1494E7B20, table 0x148723738, ctor 0x1421DD240 (0xD8 bytes) | Made by that init on the server, kept at +0x70, registered through 0x1421DCF20 / 0x1421DCFA0. Its code names "Playback" and "Tracks". | Exists, feeding a recorder that does not [static]. |
| 3 | SequenceRecordingSession, ServerSequenceRecorderGhost | CI 0x1494E7D40, 0x1494E7DD0 | Reflection records only. | No function table and no constructor [static]. |
| 4 | SequenceRecordingPlayback | CI 0x1494E7CB0, table 0x148723498, ctors 0x1421DFDC0, 0x1421E0240 (0xD30 bytes) | Plays recorded input into a soldier: calls `0x140E0A580(controllable, this+0x130, 0)` at 0x1421E06E7 and 0x1421E086E. Points the player's +0x60 at its own input state when that is null and puts it back on stop. State at +0xD28. | Reached only through the dead recorder [inferred]. The template for route B. |
| 5 | ClientSequenceRecorderGhost | CI 0x1494E79B0, table 0x148723818, ctor 0x1421DBFE0 | Mostly empty functions. | Inert [static]. |
| 6 | MotionMachineSequenceRecorderTrack | CI 0x1494E7A60, table 0x148723600, ctor 0x1421DC620 | A track of the sequence recorder. | Depends on the recorder [inferred]. |
| 7 | RecordingStreamResource | CI 0x1494E8010, table 0x148723B28, ctor 0x1421E7370 (48 bytes) | Holds a recording stream. | Unused without the recorder [inferred]. |
| 8 | KoreoEntity (BFScenarioCreator) | CI 0x1499879B0, table 0x1486B25A0, ctor 0x141E39DE0 (504 bytes) | Reports state only: IsPlaying (0xE41359DB) at +0x1D8, 0xFAE53272 at +0x1E0, IsPaused (0x26E454A9) at +0x1E8. Its event handler is an empty function (0x1404E97A0). | Passive [static]. |
| 9 | ServerInputPlayback (BFScenarioCreator) | CI 0x149343F20, table 0x1486B2550 (named "InputPlaybackGhost"), ctor 0x141E3A920 (0x178 bytes), one instance at [0x149855A18] | Koreo's input playback on the server. Made by 0x141E363B0 when the realm offers Capability_Server (0x40A4510F); 0x141E362E0 checks Capability_Client (0x1B46A053). | Probably made in the campaign [inferred]. A developer tool, see row 10. |
| 10 | ClientInputPlayback (BFScenarioCreator) | CI 0x149343DB0, table 0x1486B27E0, ctor 0x141E374E0 (0x188 bytes), one instance at [0x149855A10], made by 0x141E37C40 | Update 0x141E36460 adds dt (nanoseconds x 1e-9) to a clock at +0xD0 while +0xC8 is set and +0xC9, +0xCA are clear. | Koreo records into KoreoSettings.RecordingFolderDataPath, default `Source\InputRecordings\` (0x1486B2858) [static, dump]. 0x141E3B468 uses ".dbx" and GetSystemTimeAsFileTime [static], so a recording is very likely a time-stamped data-source file for the game's source tree [inferred]. |
| 11 | RecordTrackBase (ExampleGameplay) | CI 0x149289EC0, table 0x1485D5B60 | Abstract: slots 21 and 22 are `_purecall` (import 0x147ABE0E0). | Base class only [static]. |
| 12 | ServerRecordEntryInputTrack (ExampleGameplayServer) | CI 0x149284CA0, table 0x1485D5A58, create 0x140E41F40 (0x16F0 bytes) | A timeline track that PLAYS keyed curves into a soldier's or vehicle's input every tick. It does not capture. Details in 2.2. | Code is live; needs a timeline asset that contains it [inferred]. |
| 13 | ServerRecordVehicleTrack (ExampleGameplayServer) | CI 0x149284D30, table 0x1485D5838 | Slot 8 (the per-tick work) is `ret`. | Inert [static]. |
| 14 | DiceAnimationRecordingTrack (ExampleGameplayClient) | CI 0x149274140, table 0x1485B6890, create 0x140CDED40 (0x90 bytes) | Event handler 0x140CDF010: on 0xFC71AB63 it finds the soldier's animatable (0x140CE4D50, then +0x298 and 0x140CE4F30, or 0x140CE5030 and its slot at +0x308), registers a sink at track+0x68 with slot 0 of [anim+0x48], and reserves a buffer (0x140CE4A70). 0x58331814 unregisters. Per-tick slot 8 is 0x140CDF0D0. | Captures animation output into a buffer [inferred]. Whether the sink does anything in retail [unknown]. Reachable only from a timeline that holds this track. |
| 15 | MotionMachineRecordingTrack, ClientMotionMachineRecordingTrack, ServerMotionMachineRecordingTrack (MotionMachine) | CI 0x1496383D0, 0x149638460, 0x1496384F0; tables 0x1488B67C8, 0x1488B6930, 0x1488B6A20 | Share the channel-modification code (update 0x143CBAD30, events 0x143CB3130). The server one carries an "IRecordingTrack" interface. | No capture code found [static]. |
| 16 | WorldEventPlaybackManagerEntity (GstWorldEvents) | CI 0x149AC42F0, table 0x14887F618 | Event handler empty; init 0x14382D900, deinit 0x14382DA40. | Not a recorder of the player [inferred]; not read further. |
| 17 | ClientComparePlayerEntity, ServerComparePlayerEntity (Battlefield) | CI 0x149975860, 0x14996B1D0; tables 0x148645358, 0x148622C38 | Level logic about players; no recording code seen. | Not relevant [inferred]. |
| 18 | ClientEntryInputOverrideEntity (GameplayClientServer) | CI 0x149AB8E90, table 0x1488509F0 | Handler 0x14360D4C0: events 0xCCAA8BE4 and 0x477BDDD6 call 0x1438F6F60 and 0x1438F6AE0 on the object at [0x149F600B8], with the id at [0x149F35860] and the entity data's +0x20. Those functions sit beside the input-state code. | A level-logic switch for the local input [inferred]. A lead for holding the player's input from level logic, not a recorder. |
| 19 | DemoSettings (settings group) | CI 0x1495E3DC0; RecordDemoFileName +0x20, PlaybackDemoFileName +0x30, TimeDemo +0x38, ForcedDeltaTickCount +0x40, LoopingDemo +0x58 and more [dump] | Referenced only by its registration (0x14740DFD0..0x14740E121) and its field records. No demo recorder class or string ("DemoRecord", "DemoPlayback", ".demo") in the executable. | The network demo recorder is compiled out [static, inferred]. |
| 20 | ReplaySettings (settings group) | CI 0x1496CBA60; Enable +0x72 (False), heap sizes, clip sizes, FramesPerClip +0x68 [dump] | Read by render code: 0x1450EF1B0 (beside the string "Render"), 0x1450F2880, 0x145105950. | A render-side capture system, not gameplay [inferred]. |

The recorder event ids (0x58CA76FA and the others) are not djb2x of any string in the executable or
of the usual event words [static]; their names are [unknown].

### 2.2 How the engine drives a soldier from an input state

This is the engine's way to feed a soldier input that does not come from a person, and it is live:
the AI uses it.

- The setter: `0x140E0A580(controllable, input, entry)` grows the vector at controllable
  +0x2D0/+0x2D8 when needed and stores `input` in slot `entry` [static]. ServerControllableEntity:
  CI 0x14999B940, table 0x148719890; the vector is set up in 0x1421686C0 [static]. The server
  soldier (CI 0x149AE2780, table 0x1489A7080) is one [static, lead].
- The per-tick loop (0x14216A930, with part 0x14216A52C) does, for each entry [static]:
  - With an override set: it writes the override's timing (+0xAF4 and +0xAF8 from the update info's
    +8 and +0xC, and +0xB00) and hands the override to the controllable's function at table +0x380.
  - Without one: player = [entry - 0x40 + 0x50]; it checks player +0xC0 == this controllable, copies
    player +0x60 (the player's input state) with 0x1438F7540, and hands the copy on the same way.
  - An observer list at [0x14960B7D0] (switch at 0x14960B7D8) is called for every input.
- So the loop refreshes an override's timing by itself every tick. A buffer of the plugin's would
  only need its levels and aim filled [inferred].

Who calls the setter [static]:

| Caller | What it sets |
|---|---|
| 0x142397D33 (DiceAI) | the AI's own input state at controller +0x20, entry 0. Every AI soldier is driven this way. |
| 0x1421E06E7, 0x1421E086E | SequenceRecordingPlayback (row 4 above) |
| 0x140E42260 | ServerRecordEntryInputTrack (row 12) |
| 0x140E15D60, 0x140E1A250, 0x140E1B3C7 | ExampleGameplayServer code |
| 0x1426E7977, 0x1426E7C31 | module [unknown] |

EntryInputState layout [static]:

| Offset | Content |
|---|---|
| +0x500 + 4 x i | analog level of action i (float). 0x1438F7710 clamps to -1..1. |
| EIS + [0x1491E9BE0] + 0x30 and + 0x34 | aim yaw (0..2 pi) and pitch (-pi..pi), radians; bit 0 of + 0x3C says they are set. [0x1491E9BE0] is a 32-bit offset filled at start-up (0 in the file, 26 code references). |
| digital bits | written by 0x1438F7F60 from a 24-bit mask; start index [0x149876CA0]; counts at [0x149876C80], [0x149876C90], [0x149876C94] (filled at start-up). |
| +0xA00..+0xA50 | cleared by the copy constructor 0x1438F7540, which then calls 0x143905490 and 0x1438F7490. |
| +0xAF4, +0xAF8, +0xB00 | timing, written each tick by the loop. |
| about 0xB20 | total size [inferred]. |

Action names map to indexes through `0x1438F79B0(input, hash, value)` and the table at [0x14960B748]
(count at [0x14960B750]) [static]. The hashes are djb2x of the names, checked: EIAPitch 0xD30E818E,
EIAYaw 0x8D79A3E7, EIARoll 0x3CB631F5, EIAThrottle 0xE5A74AE0, EIAFire 0x3CAF8530 [static].

ServerRecordEntryInputTrack, slot 8 (0x140E42260), shows how a designer's curves reach a soldier
[static]:

- It reads child value tracks (each value at child +0x98): +0x16B0 fire, +0x16B8 pitch, +0x16C0 yaw,
  +0x16C8 roll, +0x16D0 throttle, +0x16D8 digital bits (converted to an integer, & 0xFFFFFF),
  +0x16E0 aim yaw (kept only within 0..2 pi, constant 0x148A59104), +0x16E8 aim pitch (kept only
  within -pi..pi, constants 0x148A59B80 and 0x148A58E9C).
- It sets them on its own input state at +0x70, writes 1/30 (0x3D088889) at +0xB64, copies the state
  to +0xB90 (0x1438F5280) and calls `0x140E0A580(target, track+0xB90, [track+0x68])`.
- Events (slot 20, 0x140E425A0): 0xB8DEB0A5 starts; 0xB9D8CE6D clears the override; 0xFC71AB63,
  0x58331814 and 0x795A83E1 go to its functions at table +0xA8, +0xB0 and +0xB8. Bind (slot 21,
  0x140E42680) accepts only a ServerControllableEntity (is-a check against CI 0x14999B940) and takes
  the entry from +0xD8.
- The RecordEntryInputType enum (strings 0x1485DCDF0..0x1485DCF00) names the same channels:
  AimingPitch, FireInput, YawInput, PitchInput, ThrottleInput, RollInput, AimingYaw,
  DigitalBitFlagsInput.

This settles a point the actor-paths report left open: the track plays input; it does not record.

### 2.3 Time: ticks, frames and the wall clock

**Rates.**

- The simulation ticks 30 times a second. GameView slot 28 is called 30 times a second in normal play
  and still 30 times a second with TimeScale 0 [lead]. The record track writes a step of 1/30
  (0x3D088889) [static]. The render-frames track steps 1/30 s per frame (constant 0x148A57EF0)
  [static]. Presents run at about 140 a second [lead].
- 0x1410495E0 multiplies TimeScale by 1/60 when it is at least 1.5e-5 [static], so some system
  steps 60 times a second [inferred]. The actors-animation report found the animation system at
  1/60 s.

**The simulation rate.** `0x1404F1D20(game, hz)` sets it [static]:

- game +0x678 = hz, and SimulationTime.ForceSimRate (+0x34) = hz;
- [game+0x4D0] +0x18 = hz and +0x20 = 1e9 / hz (nanoseconds per tick);
- in the tick info of the root context (below): +4 = hz, +8 and +0xC = 1/hz in seconds (floats);
- then it calls 0x1433C7C50 on `[[0x14986C4F0]+0x40] + [0x149593088]`.

"game" here is the object of two related function tables; the entries of the second sit 0x120
bytes after those of the first (tick parameters at 0x14851E7A8 and 0x147C168C8). The sim-rate
function is the second table's entry at 0x147C168C0; the first has 0x1404ECE60 there, which also
writes ForceSimRate [static]. Both entries sit at table +0xC8 if the tables start at 0x14851E6D8 and
0x147C167F8 [inferred], which fits the callers: the settings listener 0x1404F6380 (registered for
"SimulationTime" by 0x1404EE410) jumps to the slot at +0xC8 with the new rate when ForceSimRate
differs from game +0x678, and message 0x43853F22 does the same when
SynchronizeServerAndClientTickFrequencies is set [static]. Message 0xD56C6561 (handler 0x1404ECD50)
writes ForceSimRate and notifies the settings manager (0x1421B1850) [static]. A plain memory write
of ForceSimRate fires no listener [inferred].

**The tick info.** `[0x14986C4F8]` is the root context; its constructor 0x14359895C sets its table to
0x1488470B0 and stores it there [static]. Slot 2 of that table (0x143373210) returns
`[[root+8] + [0x149AF0050] + 0x48]` when the byte at `[root+8] + [0x149AF0050] + 0xC0` is set
[static]. The offset at 0x149AF0050 is assigned at start-up (0x140472D80 writes -1 and links it into
a list of 0xD0-byte blocks) [static]. In that tick info, +4 holds the rate and +8, +0xC the tick
length, as above. Other fields, and whether it holds a tick counter, are [unknown] (live check 3).

**Tick parameters, every frame.** `0x1404F2190(game, out)` (the entries at 0x14851E7A8 and
0x147C168C8 of the two game tables) fills [static]:

| Field | Value |
|---|---|
| out+0 | a mode: 2 by default, 0 or 1 by the state of game +0x550 and +0x5D0 (loading, judging by the sleep below [inferred]) |
| out+4 | TimeScale x (game+0x681 ? 0 : 1) |
| out+8 | max(1, MaxVirtualTicks) |
| out+0x10 | DedicatedServerSleepInMsDuringLoading x 1,000,000 (only while loading) |

So the engine reads TimeScale afresh every frame, and the byte at game +0x681 is a pause of the
engine's own [static; meaning inferred].

**SimulationTime fields and their readers.** The code reaches the settings instance through one cache
(0x149840990, refreshed by 0x1404F5670 when the generation number at 0x1491EBDD0 changes; 39
references) and through the change listener [static]. "None found" below covers those two ways only.

| Field | Offset [dump] | Readers and writers [static] |
|---|---|---|
| TimeScale | +0x20 | read: 0x1404F2190 (tick parameters), 0x1410495E0, 0x144A6A360, 0x1450A7F18, the render-frames track (0x1453F4CC2, 0x1453F5EC2). Written: SlowMotionEntity (below). |
| MaxSimFps | +0x24 | none found |
| MaxVirtualTicks | +0x28 | 0x1404F2190, 0x144F4BFA0 (both use at least 1) |
| DedicatedServerSleepInMsDuringLoading | +0x2C | 0x1404F2190 |
| DebugFrameDelayMs | +0x30 | none found |
| ForceSimRate | +0x34 | read: listener 0x1404F6380, 0x144F423D0. Written: the two sim-rate entries 0x1404F1D20 and 0x1404ECE60, and the handler of message 0xD56C6561 (0x1404ECD50). |
| ForceDeltaTime | +0x38 | none found |
| SynchronizeServerAndClientTickFrequencies | +0x3C | 0x1404F1C80 (message 0x43853F22 passes the rate on to the game's slot at +0xC8) |
| ForceUseSleepTimer | +0x3D | none found |

**The campaign's own slow motion.** SlowMotionEntity (ExampleGameplayCommon; CI 0x149950CB0, table
0x1485C93B0, second table at +0x40, 0x1485C9390) [static]:

- Its update 0x140DAD0A0 eases its scale (+0x50) toward its target (+0x54), at rates from its data
  (+0x20 going down, +0x24 going up; seconds, at least 0.001), and writes max(scale, 0.0001) to
  TimeScale. At the target it writes once more and stops updating.
- 0x140DAF30F also writes TimeScale from +0x50.
- Its destructor 0x140DACF60 writes 1.0 to TimeScale.

So the director's freeze and the campaign's slow motion share one field. While a slow-motion entity
eases, it overwrites the director's value each update; when one is destroyed (a sub-level unloads),
it sets the world running at 1.0 [inferred from the code]. During a take, a scripted slow motion
slows the world's clock against the wall clock; the take should note TimeScale per tick.

**Render frames.** The render-frames track's handler (0x1453F47A0) passes "renderframes"
(0x1489E1188) to the settings manager's string function 0x1421AFC70 and calls [0x149245C58] at
table +0x40 and +0x38; on stop it puts the old value back [static]. Its clock (0x1453F4CC2) counts
frames at +0x78, keeps its time at +0x7C and adds 1/30 s x TimeScale per frame [static]. When it is
done it can post "Shutdown" ("Quit requested") [static]. This is the engine's own fixed-step render,
reachable only from a timeline that contains the track [inferred]. Which key "renderframes" is set
on, and whether it works in retail, are [unknown]; web-frostbite-modding covers the track.

**What this means for a take.**

- Simulation time advances 1/30 s x TimeScale per tick [inferred from the above]. At TimeScale 1 and
  with no hitch, ticks and the wall clock agree. When the game falls behind, MaxVirtualTicks limits
  the catch-up ticks, and simulation time falls behind the wall clock [inferred].
- Where to read the game's clock each tick: count the passes at GameView slot 28 (the plugin's own
  tick number), read TimeScale there, take the tick length from the tick info (+8), and stamp the
  performance counter. Where the engine keeps its own running simulation time is [unknown].
- A film at 30 fps puts one film frame on each tick at TimeScale 1 [inferred]. The film's frames and
  the world's ticks are then one clock, which also suits a frame-by-frame render later.
- ForceDeltaTime has no reader [static, within the scope above], so it very likely does nothing
  [inferred]. A fixed-step world for frame-by-frame rendering would come from stepping TimeScale one
  tick at a time (untested), or from the render-frames regulator (untested).

### 2.4 What to sample for a faithful take

| What | Where | Rate | Bytes a sample (packed) | Bytes a second |
|---|---|---|---|---|
| Rendered camera | Streamline constants, through the plugin's tap on slSetConstants (slot 0x149F73708) [lead]: cameraPos, cameraUp, cameraRight, cameraFwd, cameraFOV in radians, near, far, a `reset` flag, the frame token [web, lead] | about 140-160 | 48 (counter 8, frame 4, tick 4, position 12, rotation 16, fov 4) | about 7 KB |
| Player's camera | EvaluatedCamera: world transform +0x50 (position +0x80), field of view +0xD8 and +0xFC [lead]; the view's active camera at +0x2B0 in mode 2 [lead] | 30 | 48 | 1.4 KB |
| Player's soldier | ClientSoldierEntity: rotation rows at +0x13F0, position at +0x1420 [lead] | 30 | 32 (tick, position, rotation) | 1 KB |
| World speed | SimulationTime +0x20 | 30 | 4 | 0.1 KB |
| Player's input, whole | server player +0x60 to its EntryInputState [static] | 30 | about 2.8 KB (0xB20) | about 85 KB (5 MB a minute) |
| Player's input, levels and aim | EIS +0x500 up to at most +0xA00, aim as in 2.2 [static] | 30 | up to 1.3 KB | up to 40 KB |
| Other soldiers (31 in the level measured) | as the player's soldier [lead] | 30 | 32 each | about 30 KB |
| Weapon | weapons component at soldier +0x1700 [lead]; fields [unknown]. Firing is in EIAFire and the digital bits [static]. | 30 | [unknown] | [unknown] |
| Pose | animatables at soldier +0x1230 and +0x1300 [lead]; bone buffer [unknown] | - | - | - |

A ten-minute take of the view and the player's soldier is about 6 MB; with the whole input, about
57 MB [inferred from the table]. Today the plugin's tap keeps position, forward, field of view and
the projection [source: `src/plugin/sl_tap.h`]; the up and right vectors are in the same Streamline
structure [web], and a take needs them for roll. No function was found that sets a soldier's pose
from outside, so recording poses is only worth it once route C exists [inferred].

The animation follows the input: the engine animates a soldier from its input state through its
MotionMachine [inferred]. Recording the input (route B) is the cheapest way to get the player's
soldier's animation back.

### 2.5 First person: what the plugin switches today

`free_camera::Leave` [source: `src/plugin/free_camera.cpp`] already does almost all of what a take
needs. The `freecam off` command also turns the automatic return to the free camera off
(`SetAuto(false)`) [source: `src/plugin/commands.cpp`].

| Step | What it gives back | For a take |
|---|---|---|
| `fly::Stop()` | the raw mouse and keyboard registrations to the game | needed |
| `game_input::Block(false)` | real answers to the game's GetAsyncKeyState, GetKeyState and GetCursorPos; its ClipCursor and SetCursorPos work again | needed |
| `overlay::Show(false)` | the editor hidden (the "director HUD") | needed |
| `world_time::Restore` | TimeScale back to the game's own | needed (real time) |
| `director::Stop()` | stops a playing film; the film stays in memory | needed; the take is added to this film |
| `director::RestoreLook()` | every look setting back to the game's; every soldier the plugin hid drawn again, the person's own too | the person's soldier: needed. The look: the user's choice (open question). |
| game view mode 2 | the game's camera | needed |
| `SetAuto(false)` (command only) | no return to the free camera every 2 s | needed while recording |

F8 and F2 bring the free camera and the editor back from first person [source], which makes either a
natural "stop recording" key. `Enter` starts the free camera at the player's view
(`FlightStarted`: "the camera starts where it is, not where the film was left") [source], so after a
take the director picks up where the take ended.

## 3. Routes, ranked

| Rank | Route | Real time on the timeline | What plays back | Risk | Cost |
|---|---|---|---|---|---|
| 1 | A. The plugin's take of the view | at once | the camera, exactly | low: reads only | small |
| 2 | B. The player's input performed again | with A | the player's soldier, drifting | medium: writes into the simulation | medium |
| 3 | C. Transforms and poses written each tick | with A | soldiers, if a pose can be set | high | large |
| - | D. The engine's recorders | no | - | - | not usable |

### Route A: the plugin's own take (recommended first)

How it works in the plugin:

1. Record (a timeline button and a key; see open questions): the steps of 2.5, with the film kept and
   the look as the user chooses; `SetAuto(false)` for the length of the take. The take's clock starts
   at the next tick.
2. Each frame: the rendered camera from the Streamline tap (position, up, right, forward, field of
   view, `reset`, frame token), stamped with the performance counter and the latest tick number.
3. Each tick (a table probe at GameView slot 28): tick number, performance counter, TimeScale, the
   player's camera (EvaluatedCamera +0x50 and field of view), the player's soldier (+0x13F0);
   optionally the input (route B) and the other soldiers.
4. Stop (F8 or F2): the take goes into the film as an item of its own, with its samples, starting at
   the playhead where recording began.
5. Playback: the film's clock samples the take (position interpolated, rotation slerped between the
   two frame samples around the film time) and places the free camera with `fly::Place`, the way
   camera paths are placed now [lead]. Keys can be made from a take by keeping only the samples a
   curve needs within an error limit [inferred].

Clock: film time = (tick - first tick) / 30 s at TimeScale 1. The performance counter places the
frame samples between ticks and shows hitches. With the film at 30 fps, one film frame is one tick
[inferred].

The take's file can follow MGSV Director's take: a header with the tick rate, the game build, the
plugin version and the executable's SizeOfImage (0xB277000 here), then tick-stamped samples. The
build check refuses a take from another build, as the plugin refuses other builds.

- Known: every address it reads was read live before [lead].
- Unknown: whether the Streamline constants come every frame in first person (live check 2); which
  field of view follows aiming down sights (live check 5); whether slot 28 is exactly one call per
  tick [inferred].
- Risk: low. Reads only, plus the switches `freecam off` already makes [source].
- First experiment: no first person needed. Add `take start | stop | state` that fills a ring buffer
  from the tap and from slot 28. Record while a three-key film plays in the free camera, then compare
  the take with the film's own path: positions should agree to about 1 mm, as the camera-path test did
  [lead]. Then do the same in first person (live checks 1 and 2).

### Route B: the player's input performed again

How: record the player's input state each tick (server player +0x60, or only its levels and aim). On
playback, keep two input-state buffers in plugin memory (`mem alloc`), fill the next one each tick,
and point entry 0 of the player's server soldier at it: by `0x140E0A580(soldier, buffer, 0)`, the call
SequenceRecordingPlayback makes, or by an aligned 8-byte write of the pointer if entry 0 already
exists. The loop refreshes the timing fields itself (2.2). Clear entry 0 to stop.

- Known: the setter, the loop and the layout above [static]; the AI is driven this way [static].
- Unknown: the start. The soldier must stand where the take began; the teleport lead (server soldier
  slot 128, `0x14502C0D0`) is untried. Whether the client side of the player's soldier follows the
  server or fights it with its own prediction [unknown]. How fast the replay drifts [unknown].
  Thread rules for calling the setter outside the AI's update [unknown].
- Risk: medium. It writes into the simulation; a bad pointer crashes the game. Pointers go in with
  `wptr`, never typed as bytes [lead].
- First experiment, after live checks 6 and 7 (read only): with the user watching, give entry 0 of the
  player's server soldier a copy of its own input state with every level at 0. Make the copy with
  the engine's own copy function (0x1438F7540, through `vcall`) rather than a raw memory copy, in
  case the state holds pointers [inferred]. While the person holds W, the server soldier should
  stand still (the client side may jitter if it predicts: part of what the test shows); clearing
  entry 0 should give the soldier back.

### Route C: transforms and poses written each tick

Writing a soldier's transform each tick is untested (the transform at +0x13F0 has only been read
[lead]), and nothing known sets a pose. The leads are those of the actors-animation report: the
timeline proxy (FBProxyController, ctor 0x1408BF6D0, owner block time at +0xD4) and MotionMachine
external states (play through 0x143CCBB30). Highest cost; not needed for record mode now.

### Route D: the engine's recorders

Not usable (2.1). The only part worth borrowing is how SequenceRecordingPlayback injects input,
which is route B.

## 4. Live checks for the lead

In priority order. Addresses with offsets are added by hand. `seek <table>` starts a search; its
objects come from `seek hits <table>`. Checks 1, 2, 5 and 9 change what the user sees or the world:
tell the user first.

1. **First person and back, with the film kept** (changes the screen). `film state` (note the keys).
   `freecam off`: expect the editor gone, the game's camera, `input state` with `blocked` and
   `raw_input` false, `cursor state` with `active` false (if it stays active, the Windows cursor
   shows over first person), the person's soldier drawn. Let the person move. Then `freecam on`:
   expect `film state` to show the same keys. Confirms that 2.5 is all a take needs.
2. **The rendered camera in first person** (same trip as 1). `sltap on` before `freecam off`. In first
   person, `sltap state` twice 1 s apart: expect `constants` to rise by about 140-160 a second and
   the camera position to match the EvaluatedCamera's world position (check 4) to within a few
   centimetres; field of view 0.9599 rad (55 degrees) when not aiming. `sltap off` afterwards. If the
   constants stop in first person, the take falls back to the present hook and the EvaluatedCamera.
3. **The tick info** (read only).
   `q 0x14986C4F8` = R; `q R` should be 0x1488470B0; `q R+8` = C; `r 0x149AF0050 4` = off (not
   0xFFFFFFFF); `r C+off+0xC0 1` not 0; `q C+off+0x48` = T; `r T 0x40`. Expect +0x04 = 0x1E (30) and
   +0x08, +0x0C = 0x3D088889 (1/30). Read `r T 0x40` again 1 s later: a field that grew by about 30 is
   a tick counter, one that grew by about 1.0 a simulation clock. If none, the plugin counts ticks
   itself at slot 28.
4. **The player's camera in first person** (read only, during 1). `q 0x149876348` = M (camera
   manager); `q M+0x08` = B (its array of views); `q B` = the view (`q <view>` should be 0x148851538);
   `q <view>+0x2B0` = E; `q E` should be 0x1486F7DB0 (EvaluatedCamera). `r E+0x50 0x40` twice: the
   position at +0x80 follows the person.
5. **Which field of view follows aiming** (needs the person: "aim down sights for five seconds").
   `r E+0xD8 4` and `r E+0xFC 4` while aiming and not; also the Streamline field of view. Expect one
   to change from 55 [unknown which].
6. **The player's input state** (read only). `seek 0x1489A7080` = S (expect one hit, the player's
   server soldier). `q S+0xF8` = P (`q P` should be 0x1485CE7B8); `q P+0xC0` should be S; `q P+0x60`
   = I. `r I+0x500 0x100` with the person standing still, then holding W: a few floats move toward
   1.0. `r 0x1491E9BE0 4` = A; `r I+A+0x30 8`: yaw within 0..2 pi and pitch within -pi..pi that follow
   the mouse.
7. **The override vectors** (read only). `q S+0x2D0` and `q S+0x2D8`: expect equal (empty) for the
   player, or one entry that is 0. `seek 0x148643910`, pick one AI server soldier X: `q X+0x2D0` = V,
   `q V` not 0 (the AI's input state). Confirms the injection path of route B.
8. **Slow motion in the level** (read only). `seek 0x1485C93B0`: SlowMotionEntity objects. For each,
   `r <hit>+0x50 8` (scale, target). If any exist, a director freeze can be undone when one eases or
   is destroyed.
9. **ForceDeltaTime** (changes the world). `setting set SimulationTime 0x38 float 0.0083`, then watch
   a soldier move for 5 s (`actor soldiers`) and the slot 28 rate (`vprobe list`). Expect no change.
   `setting restore SimulationTime 0x38`.
10. **The engine's recorders are absent or inert** (read only). `seek 0x1487234E0` (sequence recorder
    entity): expect no hit, or +0x48 = 0 on each. `seek 0x148723498` (sequence playback),
    `seek 0x1485D5A58` (record input track), `seek 0x1485B6890` (animation recording track): expect
    no hits. `q 0x149855A18`, `q 0x149855A10`, `q 0x149855A08` (Koreo's server playback, client
    playback, system): if the client one exists, `r <it>+0xC8 3` should read 0 0 0 (not playing).
11. **SimulationTime through the engine's cache** (read only). `setting get SimulationTime 0x20
    float` replies with the field's `address`; `q 0x149840990` should be that address - 0x20 (= X).
    `r X+0x20 0x20`: TimeScale 1.0 at +0x20, MaxVirtualTicks at +0x28, ForceSimRate at +0x34 (30 or
    0), ForceDeltaTime at +0x38, as they stand.

## 5. Open questions

- For the user: which key records? MGSV Director starts and stops a recording with F8, but here F8
  enters the free camera. F8 or F2 already make a natural "stop".
- For the user: during a take, keep the director's look (depth of field, sharpening, the look preset)
  or go back to the game's? Hide the game's HUD (`Render.RenderPlaneOverlayEnable` +0x1D7 or
  `RimeSettings.DrawEnable` +0x61, both measured) [lead]?
- For the user: record mode brings first person back, which was set aside for now. Is first person
  only for takes?
- For the user: is the camera enough for now, or should a take also make the player's soldier perform
  again (route B)?
- Does the world repeat well enough from a checkpoint to line a second pass up with a take? How to
  start a checkpoint from the plugin [unknown].
- The tick info's other fields, and where the engine keeps its running simulation time [unknown].
- Whether the Streamline constants come every frame in first person with DLSS off [unknown until
  live check 2].
- The field of view that follows aiming down sights [unknown until live check 5].
- Whether a buffer of the plugin's in the override vector is safe across a level or sub-level change,
  and on which thread the setter may be called [unknown].
- Whether the client side of the player's soldier follows a server-side input override without
  corrections [unknown].
- The names of the recorder and override event ids [unknown].
- The key the render-frames track sets "renderframes" on, and whether that regulator works in retail
  [unknown].

## 6. Sources

- [static] The campaign executable, build 1.0.387.51411 (copy in `re\`), read with capstone through
  one-off scripts in the style of `tools\research` (not committed). Settings fields from the dump in
  `re\settings_dump.txt`.
- [source] This repository: `src/plugin/free_camera.cpp` (`Enter`, `Leave`, `SetAuto`, the watcher),
  `src/plugin/commands.cpp` (command names and usage), `src/plugin/director.cpp` (`Stop`,
  `RestoreLook`, `FlightStarted`), `src/plugin/sl_tap.h` (what the tap keeps).
- [lead] The project's live notes of 2026-12-06 and [live-2026-12-06](live-2026-12-06.md).
- Related reports: [actors-animation](actors-animation.md) (timeline proxy, external states, ANT at
  1/60 s), [actor-paths](actor-paths.md) (the record input track, listed there as use unknown),
  [web-frostbite-modding](web-frostbite-modding.md) (the render-frames track, the Demo group),
  [web-cinematics-campaign](web-cinematics-campaign.md) (Koreo, the wall-clock take idea).
- [web] NVIDIA Streamline SDK, `sl::Constants` (cameraPos, cameraUp, cameraRight, cameraFwd,
  cameraFOV in radians, `reset`):
  https://github.com/NVIDIAGameWorks/Streamline/blob/main/include/sl_consts.h
- MGSV Director, the sibling project: its take format (header with tick rate and build, tick-stamped
  transform samples) and its record key.
