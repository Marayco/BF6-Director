# Completeness critique of the Phase 2 notes

A critic read every note in this folder at about 08:00 on 2026-12-07, with the plugin source the
live checks depend on, and wrote what follows. It is kept as written, apart from paths made
relative to the repository. Since then:

- `actors-spawn.md` and `levels-and-loader.md` have their "Checked against decompiled code"
  sections, like the other notes the decompiled pass covered.
- The README no longer contradicts itself on the four points of section 0, item 7.
- The loader note's code check settled three open points of section 3. The cross-launch
  (`-forceCrossLaunch`) starts `SP\SP\bf6.exe` on this install, a path that should not exist, and
  a failed start is a deliberate crash, so it is not to be run (L19, M2). Generic
  `-Group.Field value` arguments are off in this build (L23). `Game.Level` exists, inherited at
  +0x20; the web note that says otherwise is wrong (L12 to L15).
- `Server.IsAiEnabled` is read once per level object, so once per load (L27).

---

I read every note in `docs/research/` at about 08:00 on 2026-12-07, plus the agents' summaries. Where a check depends on a plugin command, I also read the plugin source. Below, the notes are cited by file name. Two things I worked out myself are marked "(verified here)". The contradiction lists in each topic are meant to fill README's empty "Conflicts between the notes" section.

**State of the folder when I read it:**
- **README** has the code-check summary: 173 claims, of which 94 held, 68 held with a correction, 10 were wrong and 1 is still open.
- **Fully corrected:** `actor-paths.md`, `actors-animation.md` and `live-2026-12-06.md` each end with their "Checked against decompiled code" section.
- **Corrections still pending:**
  - `actors-spawn.md` has "corrected below" markers but no such section yet.
  - `levels-and-loader.md` has neither.
- **Never code-checked:** `record-mode.md`, `modbuilder.md`, `type-hash.md` and the three web notes.

## 0. Problems that affect all five topics (fix before the next live session)

1. **`q` is not a read.**
   - `q` runs VirtualQuery. Its reply is addr, base, alloc_base, size, state, type and protect (`Query` in `src/plugin/commands.cpp`).
   - These checks use it as "read the pointer at":
     - actors-animation checks 1-4, 9, 11 and 12, and its own correction section ("expect `q <T+0x158>` = P+0x60");
     - record-mode checks 3, 4, 6, 7, 10 and 11;
     - modbuilder section 4;
     - web-frostbite checks 6-7.
   - Replace each with `r <addr> 8`.
2. **Addresses cannot be added.**
   - `ParseAddress` (`src/core/protocol.cpp:75-95`) accepts only a number or `<module>+<offset>`.
   - So `0x...+0x148` is read as a module named `0x...` and fails safely ("module not loaded").
   - Every `<S+0x148>`, `Z+0x40` or `<T+0x158>` has to be computed by a script. Only actor-paths says so.
3. **Pointers are typed as bytes.**
   - actors-spawn checks 6, 8 and 9 write events with `w E 408e5848...`, and check 10 writes a spawn info with `w`.
   - actor-paths checks 7, 9 and 12 build structs that contain pointers.
   - This is how the 23:23 crash happened (live section 9).
   - Use `mem alloc` + `wptr` + `wd`/`wf`, from one script that packs the values.
4. **What `vcall` actually does** (verified here in `src/plugin/vtable_probe.cpp:50-62`, `src/core/pass_thunk.cpp` and `src/plugin/safe_point.cpp`):
   - The call runs **before** the original slot function, on whichever thread next calls that slot.
   - It runs inside an SEH guard and returns all of rax. A call that nothing picks up is withdrawn when it times out.
   - Consequences:
     - On a client MotionMachine player, a play sent from slot 28 is dropped in the same pass (live code check C13).
     - "Faulted" does not mean safe. Engine locks held at the fault stay held, and a bad pointer written by a call faults later, on another thread.
     - Status functions return their value in AL only, so read just the low byte.
5. **Realms** (verified here):
   - `0x98BE5555` is djb2-xor("RealmEx_Server") and `0xBF0F9789` is djb2-xor("RealmEx_Client").
   - So the loader's "queue registered under 0x98BE5555" (levels-and-loader 2.2) is the server realm's queue.
   - The AI's navmesh manager `[0x149F501B8]` is the server's. That answers actor-paths open question 8 and its row "not djb2x of Server or Client".
   - The AI update dereferences null when the thread's realm is neither of these (`0x14237CDD0`, actor-paths code check).
   - Rule: make server calls only from server-owned call points: the server player's slot 28 (as in live section 8), the spawner pass, or AI slot 17.
   - GameView slot 28, the point the loader and free camera use, is called by varying job threads, and nobody has checked their realm.
6. **A level load can corrupt the plugin's own state.**
   - The fly session caches the addresses FreeCamera+0x180 and +0xAC for the whole flight. It writes 64 bytes to them about 250 times a second (`src/plugin/fly.cpp:127-128, 475, 490`).
   - If a load frees the FreeCamera mid-flight, those writes corrupt the heap instead of faulting cleanly.
   - Two other parts are already safe:
     - settings restores look their group up by name each time (`src/plugin/tweaks.cpp:191, 202`);
     - visibility writes only go to soldiers still in the game's class lists (`src/plugin/actors.cpp:148-174`).
   - The loader and empty-map gates therefore need a "level change" guard written in code first:
     - stop the flight and keep it from re-entering;
     - take probes off objects the level owns;
     - end the actor leases;
     - re-resolve everything once the new level is up.
   - Typing "free camera off" by hand is not enough.
7. **README contradicts itself.**
   - Section 1 still says the client request "was taken but showed nothing". The live code check refutes that: the request was thrown away.
   - The opening and section 4 say only the player can answer the admin prompt, and that a loader starts "with the prompt that implies". Its own session plan, and the working notes since 07:12, say `bf6 start` and `bf6 attach` need no prompt.
   - Section 1 says DiceAI spawners assign kit and look. Its own code-check section gives that job to the wave spawner.
   - The table rates R1 scrubbing (a client-side proxy) "high/medium", but that predates finding M1 (the server MotionMachine drives the pose).
8. **The remaining static work needs IDA.** The working rules forbid running IDA beside the game (16 GB of RAM), so the static steps below must wait until the game is closed.

## 1. Actors: spawning, models, weapons, animation playback

**Established**
- **[live] The server mailbox works.**
  - `vcall <server player> 28 0x143CCBB30 <player> <state> <params> 0` moved Prologue soldier #8 48 m into a sit station, then into GivingOrders_B (live section 8).
  - The code check explains why only the server works:
    - consumer A (`0x143CCC440`) applies the server's requests;
    - consumer B (`0x143CCCC90`) throws away a client request whose 4th argument is 0 (live code check: C13, C14, and the row "Refuted as stated").
- **[static, code-checked] Play through the level's PlayMM entity does more than slot 7.**
  - It runs a prepare step `0x143BEDF60` and three registrations with player slots 21, 17 and 19.
  - It checks ownership by comparing player slot 1 (`[player+0x210]`) with `[state+0x78]`.
  - A bare slot-7 call skips all of this, so no completion callbacks arrive. Poll instead, through player `+0x78` (slot 15) (C5/C6/C16/C20, C17).
- **[static, two notes agree] A brain can be held.**
  - The brain's onEvent `0x1437AA230` handles Pause `0x0DD8DDF7` and Unpause `0xCE2E462C` by calling `0x141F8B240([rcx+0x58], rcx+0x48, 1|0)`, but only while byte `+0x80` is set (live code check C21).
  - modbuilder 2.6 independently finds the native behaviour-tree pause `0x141F99A60`. It reaches the same function, with the same `+0x48` argument, under the same `+0x80` test.
- **[live] What a level holds** (live sections 3 and 5):
  - 31 ServerSPAICharacterEntity (`0x148643910`);
  - 32 SPAI character spawners (`0x148643230`);
  - 31 DiceAI spawners (`0x14862CCA8`). Each one's data+0x20 is its kit: +0x28 class, +0x38 spawn context, +0x50 character, +0xA0 agent.
  - 28 GOAP enemies, all of one kit and character;
  - 3 squad mates, on `_Testrange` kits;
  - loaded content: 7 squad characters, 4 enemy types, 7 weapons, plus kits, spawn contexts, skeletons and customization slots.
- **[live] Cinematics** (live section 6):
  - A cinematic actor is a `Glacier_Soldier` blueprint plus a kit.
  - The timeline's actor tracks name MotionMachine external states.
  - There are 9 TimelineEntity (`0x1489E1260`).
- **[static, code-checked] Clip swaps are global.**
  - `0x143CE3260` resolves node+0x28 again on every evaluation.
  - So swapping a clip at ClipControllerAsset+0x40 shows at once on every MotionMachine node that uses it (C34).
  - The 23:23 crash was the mistyped pointer, read at `0x143CE334C` (C35).
- **[static, code-checked] Timeline animation tracks:**
  - The time written into a track's block is absolute only while block flags 0x02, 0x04 and 0x08, and bit 0 of +0xDD, are all clear.
  - The clip is entry +0x00 of the 0x68-byte entries at block+0x20.
  - Reference counts are not atomic (C19, C23, C12).
- **[static, correction section not yet in the note]**
  - Route 1: a character spawner uses the spawn info at +0x1C0 when +0x230 is set.
  - Teleport is slot 128 `0x14502C0D0`. The slot's content is confirmed (live code check C1/C2). The AI's own teleport path `0x142438F60` cancels the walk and clears the queue before calling it (actor-paths code check).

**Contradictions and claims without evidence**
- **Client-only ANT.**
  - actors-animation 2.1, web-frostbite 2.5 and web-cinematics 2.1 say ANT runs on the client only, so nothing on the server fights a client pose.
  - Live section 8 and M1 contradict that, yet README still ranks R1 as the editor's scrubbing route.
- **actors-animation check 11** expects a ClientMotionMachineComponent (`0x1488B4060`) at state+0x78. It is the motion-machine asset, which the engine compares with player+0x210 (live section 7, C5).
- **actors-spawn check 4** expects the player table `0x14884DAB0`. The live player class is ServerLicenseePlayer, table `0x1485CE7B8` (live section 3).
- **web-portal-sdk check 1** expects 0 DiceAI spawners ("MP types") and cutscene sequence characters. Live: 31 spawners and 0 sequence characters.
- **TimelineEntity counts disagree:** about 178 (the working notes' earlier census, web-cinematics check 6) versus 9 (live section 4). Nobody explains the difference; the two counts used different methods.
- **Kit choice:**
  - live: one kit per DiceAI spawner at data+0x20;
  - actors-spawn 2.7: a cursor over a list;
  - the code check now says the cursor belongs to the wave spawner, so README section 1 and actors-spawn route 2 are stale.
- **"Unspawn without a death":**
  - "no ragdoll" is only inferred;
  - the code check adds that Unspawn removes every soldier of the spawner, never just one.
- **Event struct size:**
  - web-portal-sdk gives `{0x148588E40, id}`; the correct form is 16 bytes, `{table, id, u32 0}`.
  - Handlers that expect a ServerPlayerEvent need 0x28 bytes, with the player handle at +0x20 (C3). For example, the DiceAI spawner's `0x3EF4AA0B` ignores a plain event.
  - No note lists which other DiceAI events need the longer form.
- **Unproven README claims** (no live evidence):
  - "Very likely" for spawning.
  - "looks can be re-applied on a live soldier". This one is also gated by `CustomizationSettings.AllowQuickCustomization` (+0x90), whose value nobody has read.

**Unanswered questions that matter**
- **Who owns each AI soldier:** the DiceAI spawner, the SPAI character spawner, or both? Server soldier +0x130 names the spawner that made it.
  - Unspawning at the wrong layer may make the DiceAI state machine (+0xC0) respawn the soldier, or leave it holding a dangling handle.
- **Brain hold:**
  - What sets the brain's +0x80?
  - Does a paused brain stop GOAP from issuing new states and moves, and from aiming and firing?
  - Nothing else in the gate works without a reliable hold.
- **States that stay in place:** which of the 44 external states keep the soldier where he stands? A station state walks him to the station (live section 8).
- **The reload cue:**
  - The project gate's "reload" has no route in any note.
  - Portal's SetAiInput does not exist in this build (modbuilder 2.5).
  - Lead: the engine drives AI soldiers through input states (record-mode 2.2: levels at EIS +0x500 + 4×i), but nobody has found the reload action's index.
- **Frozen world:** is animation evaluated at TimeScale 0? Scrubbing with the world frozen depends on it.
- **Visibility:** can a timeline track un-hide a soldier the director hid? A track with data +0x8B set copies flag 0x80 into entity +0x13C (C15), which is the byte the plugin writes to hide soldiers.
- **Per-actor clips:** a swap at +0x40 is global, so a clip for one actor needs a copied state and clip node in plugin memory. Nobody has studied what that copy needs.
- **Models and weapons from other missions:**
  - Every mission load is a full reload (code check: `KeepResourcesOverTransitions` is off).
  - So another mission's content needs bundles streamed by name (actors-spawn 2.11). That has not been examined.
- **Gaze:** modbuilder's AI focus call (`0x14237EEB0` → `0x142431C70`, add-only) is untested.

**Next steps, ranked by value per hour**
1. **Ownership and brain map.** About 45 min; read-only.
   - One `seek` for:
     - the server soldier (`0x1489A7080`);
     - both spawner tables;
     - brain components (`0x1488759E0`);
     - AI control components (`0x14873E730`).
   - For the 3 squad mates and 3 enemies, read:
     - +0x130 (spawner) and +0xF8 (player);
     - `[+0x1700]+0x50` (AI slot);
     - the brain's +0x80.
   - Add the one read that the live code check says settles the client MotionMachine path.
2. **Hold a squad mate.** About 30 min; call into the engine; changes the screen.
   - Send Pause/Unpause to `0x1437AA230`, with a 16-byte event in `mem alloc` memory.
   - Call it from a server call point.
   - Watch for 10 s while the mission carries on.
3. **Mark.** About 30 min; call into the engine; changes the screen.
   - Cancel any walk the soldier has.
   - Call `0x14502C0D0(soldier, &transform, 0)`, with the transform in `mem alloc` memory.
4. **Cue.** About 30 min; call into the engine; changes the screen.
   - Use the proven mailbox play with a state that stays in place.
   - Then, read-only, sample an NPC's input-state levels while it reloads by itself, to find the reload index.
5. **Spawn.** About 2 h; call into the engine; changes the screen.
   - Use route 1 on a spawner that owns one soldier, since Unspawn removes all of a spawner's soldiers.
   - Before the first soldier, do the code check's extra reads: +0x2BE, +0x240 and `InitialSpawnDelay`.
6. **Static, with the game closed.** Read the DiceAI spawner's state machine and its manager, and list which DiceAI events need a ServerPlayerEvent.

## 2. Empty standalone maps

**Established**
- **[live] Campaign structure.**
  - There is one level, `GLA_SP_Campaign/Main`, with 18 DSubs.
  - Sub-levels are named by purpose: ART, DSN, NAV and VFX.
  - 17 SubLevelControlBeats (`0x148713980`) name the Prologue's DSN beats and NAV sub-levels (live section 4).
- **[live] What was loaded during the census:** the Prologue's 10 ServerSubLevelEntity (`0x1488482A0`) were 5 ART, 2 VFX and 2 Tools, with **no DSN and no NAV** (live section 4).
- **[static] Levers:**
  - `Server.IsAiEnabled` (+0x157) has one reader, `0x140E47C13`.
  - The DSub control handler `0x1435F3680` takes Preload, StreamIn and StreamOut (levels-and-loader 2.5 and 2.9).
- **[live, earlier sessions] What the plugin can already remove:** soldiers (+0x13C), the HUD (+0x1D7), the ground and particles. Static models cannot be removed through settings (the working notes).

**Contradictions and claims without evidence**
- **"Empty map = mission root + ART (+ NAV), without DSN".** live section 1 and README section 3 call it "very likely", but the census contradicts it.
  - During the census, no DSN sub-level entity was loaded.
  - Yet 31 AI soldiers, 44 PlayMM entities and 5 sequence containers were live.
  - So one of three things is true:
    - those objects belong to the DSub root or to ART;
    - DSN content does not take the form of a ServerSubLevelEntity;
    - the seek missed it.
  - Drop "very likely" until ownership has been read.
- **When IsAiEnabled is read:** README says "read when a level starts"; levels-and-loader only says "read once" and leaves the timing open (its open question 8).
- **`Game.Level`:** levels-and-loader check 3 reads it at +0x20; web-frostbite says the field does not exist.

**Unanswered questions that matter**
- Which sub-level or blueprint owns each spawner, each PlayMM entity, each timeline, and the navmesh? Paths need NAV to stay loaded.
- With AI off, does the mission flow stall, fail or restart?
- Does StreamOut of a beat remove that beat's soldiers cleanly, and can it be undone without a reload?

**Next steps**
1. **Ownership read.** About 1 h; read-only.
   - From each spawner, PlayMM entity and TimelineEntity, walk to its sub-level or blueprint (entity bus +0x38, its data, names at +0xC8, as live section 4 did).
   - Read the state of each of the 17 beats.
2. **The same read later in the mission.** About 15 min; read-only. Do DSN or NAV sub-level entities appear once beats activate?
3. **A "practically empty" place now.** Plugin only; a write.
   - Packages what already works (all soldiers hidden, HUD off, world frozen) as a World preset.
4. **AI off after the loader works.** A write and a call into the engine; changes the screen and ends the mission.
   - Set IsAiEnabled to 0 and reload.
   - Count the soldiers and watch the mission for 2 minutes.
5. **StreamOut of one DSN beat.** A call into the engine, medium-high risk. Only once steps 1-2 show what each beat holds.

## 3. A loader straight into a level

**Established**
- **[static; README says it was code-checked]**
  - One function, `0x1435AF390(setup, byte, bool)`, posts a LevelSetup to the server realm's queue with a 0.6 s delay. The setup holds +0x00 level, +0x08 layer pairs, +0x18 start point and +0x20 DSub.
  - The running setup sits at `[[0x149875B30]+0xB8]+0x148` and stays set after the first level.
  - Every load from the plugin is a full reload.
  - The post needs a block of its own: copy with `0x147412210`, set the DSub with `0x140C52160`, post, then free.
- **[static] Level events:**
  - The level-control handler `0x140E0ED70` takes LoadLevel `0xE9F0E7F5` and RestartLevel `0x3037A544` (hashes verified here).
  - The mission table is `SinglePlayerLevels.Levels` (+0x20).
- **[static] Cold start and front end:**
  - `-forceCrossLaunch <DSub>` writes a launch context and restarts the game itself with `-launchExperience` (chain from `0x1404EB5FA`; CreateProcessA at `0x1410F2A6E`).
  - "Press any key" can be skipped with `BFUI.AutoTestSkipPressStart` (+0x6E), read at `0x146341B45`.
- **[live] Starting the game:**
  - A start without administrator rights stalls on the logo (live section 10, two runs).
  - Since 07:12, `bf6 start` and `bf6 attach` run elevated without a prompt. `bf6 attach` is verified; `bf6 start` has never been run through to a running game.

**Contradictions and claims without evidence**
- **levels-and-loader check 11 vs its own route 1:** the check posts the running setup `<S+0x148>` itself and rewrites its DSub string in place, from GameView slot 28. Route 1 in the same note, and the README code check, say never to do that.
- **`-Group.Field` arguments:**
  - levels-and-loader 2.7 says they are off (Lua `0x144F47170` sets `allowCommandlineSettings = false`).
  - web-frostbite and web-cinematics say they work.
  - Only check 10 can settle it.
- **`-dataPath`** is built as the module's folder + `SP\` (`0x1410F2560`).
  - When `SP\bf6.exe` restarts itself, that may come out as `SP\SP\`.
  - web-frostbite rates cross-launch low risk; levels-and-loader rates it medium. Neither gives evidence.
- **MaxSimFps:** web-frostbite proposes 10000 for faster loads, but record-mode finds nothing that reads it.
- **The admin prompt:** README section 4 and live section 10 say a relaunch needs the player's prompt. That is out of date since the elevated tasks were installed.
- **Mission count:** the web says 9 missions; live shows 8 missions + SP_Invasion + 9 transitions.

**Unanswered questions that matter**
- Which thread and realm the post must run on, and what its second argument does.
- How long a full reload takes.
- What of the plugin survives a load: GameView, FreeCamera, the camera manager's view (its probe and the eyes redirect), table probes, the animation library's pointers, the director's leases.
- Intro movies and shader compilation have no known skip switch.
- Whether the start task still works with extra arguments.
- Whether a DSub given at start ever reaches the first level (levels-and-loader route 5, check 3).

**Next steps**
1. **Reads.** About 30 min; read-only. levels-and-loader checks 1-7, rewritten with computed addresses.
2. **Plugin code, no risk to the game.** About half a day.
   - Write the level-change guard from section 0, point 6.
   - Then a `level restart | load <dsub>` command that builds its own LevelSetup copy.
   - Test the guard in the stand-in host.
3. **Restart the running mission through it.** About 30 min; call into the engine; ends the player's mission, so tell them first. Call from a server-realm call point.
4. **Load another DSub from the mission table.** A call into the engine.
5. **Cold start.** A launch, so only once the user says launches are fine.
   - Pass `-forceCrossLaunch` from `scripts/elevated.ps1`; editing that script needs no admin prompt.
   - Then run checks 4 and 7.

## 4. Record mode with real time

**Established**
- **[static, not code-checked] The engine's recorders are inert or for developers only** (record-mode 2.1):
  - SequenceRecorderInterfaceEntity leaves +0x48 empty (`0x1421DDF09`).
  - Koreo writes .dbx files into `Source\InputRecordings\`.
  - ServerRecordVehicleTrack slot 8 is a bare `ret`.
  - The demo recorder is compiled out.
- **[static, not code-checked] Input and time** (record-mode 2.2-2.3):
  - AI soldiers are driven through an input-override vector: +0x2D0/+0x2D8, setter `0x140E0A580`, loop `0x14216A930`, levels at EIS +0x500.
  - Nothing reads MaxSimFps, ForceDeltaTime, DebugFrameDelayMs or ForceUseSleepTimer.
  - SlowMotionEntity (`0x1485C93B0`) writes TimeScale, and its destructor writes 1.0.
- **[live, earlier sessions] Route A's ingredients already exist:**
  - GameView slot 28 runs 30 times a second at any TimeScale.
  - The Streamline constants arrive about 160 times a second with the rendered camera. This was measured in the free camera only.
  - EvaluatedCamera +0x50 holds the player's camera; soldier +0x13F0 holds the soldier's transform.
  - `fly::Place` followed a camera path to within 1 mm.

**Contradictions and claims without evidence**
- **Recorders and time levers:**
  - web-frostbite and web-cinematics say the recorders record and that ForceDeltaTime/MaxSimFps are levers.
  - record-mode says the recorders are inert and nothing reads those settings.
  - record-mode's reading is more specific, but it was not code-checked either.
- **The tick clock:** "slot 28 is called once per tick" and "a film frame is a tick" are inferences. Slot 28 is an empty stub called by varying job threads.
- **"High" confidence for the camera take:** it rests on free-camera measurements; nobody has measured the Streamline constants in first person.
- **First person:** the user set it aside ("we will discuss first person later on"). README rightly lists it as their decision, but route A's steps assume it.

**Unanswered questions that matter**
- **What a take is for.**
  - The world does not repeat, so a first-person take cannot be re-shot from another angle.
  - Takes only become repeatable when the film drives the scene: actors on cues, or a restart.
  - Ask the user what they want.
- **Slow motion:** slot 28 stays at 30 a second when TimeScale changes, so film time has to add up TimeScale tick by tick.
- **Other gaps:**
  - which field of view follows aiming;
  - hitches;
  - how fast route B's replay drifts.

**Next steps**
1. **A `take start|stop|state` command in the plugin.** About half a day.
   - Recording is read-only: it samples the FreeCamera at slot 28 and the Streamline tap each frame.
   - Playback is the free-camera write camera paths already make.
   - Test it against a 3-key film.
2. **Ask the user four questions in one message.** About 5 min:
   - which key records;
   - whether the director's look stays on during a take;
   - whether first person is only for takes;
   - whether the camera alone is enough, or the soldier should perform the take again.
3. **record-mode checks 3 and 11, rewritten with `r`.** About 20 min; read-only.
4. **Checks 1-2, after the user answers.** About 30 min; a write that hands the game its input back and changes the screen.
5. **Later: route B.** Point the player's server soldier at an input state with every level at 0. This writes into the simulation.

## 5. Paths for placed actors

**Established** (actor-paths code check: 21 confirmed, 3 wrong, 14 partly right, 1 open)
- **Navigation mesh:**
  - Drake is Recast/Detour; its DNAV, DNMS and DTLR magics sit at `0x1428EDD3D` and nearby.
  - The AI's navmesh manager `[0x149F501B8]` is the server realm's (section 0, point 5).
- **Agents:**
  - The agent system is `[0x14A02BF10]`; path followers are at `[S+0xC91E0]`, stride 0x12D0, table `0x1487436A8`.
  - `[soldier+0x1700]+0x50` and follower +0x10 are both the AI slot (0..0x7F). modbuilder was right here and actor-paths' "agent id" was wrong.
- **The follower's calls:**
  - requestMove `0x14243C2F0`:
    - mode 0 replaces, mode 1 appends, and the queue holds 4;
    - it returns 0 for a bad mode, a full queue or a dead slot.
  - Status `0x14243C560`:
    - the result is in AL only;
    - finished entries read 3, 4 or 5 for about 3 updates, then 0.
  - Cancel `0x14243C500`: the request reads 0 afterwards, not 6.
  - Projection `0x142607060`: test the byte it returns.
- **Threading:**
  - requestMove takes no lock, so it must run inside the AI update.
  - That update is slot 17 (`0x14237ACA0`) of table `0x14873E2A0`, which sits at +0x40 of a 0x130-byte object made by `0x142383DA0`.
- **Also:**
  - Waypoint followers pause and resume by flipping bit 0x200 at `[S+0xC9840]+slot×0x170+0xA4`.
  - The speed enum runs 0-6 and the stance enum 0-3.

**Contradictions and claims without evidence**
- **Agent id vs slot:** settled; it is the slot.
- **Check 5's search bytes are wrong.**
  - `a0e2738401000000` encodes `0x18473E2A0`; the table is `a0e2734801000000`.
  - Better: `seek 0x14873E2A0`, or use `[0x149857190]` only if it points at that table.
- **Check 9** must set R+0x58 to all ff.
- **Check 13** should expect 0, not 6.
- **Memory command:** "the plugin has no memory command" (actor-paths section 4) is out of date since plugin 0.14.2.
- **Motion matching:** "starts, turns and stops come from motion matching" (README section 2) is an inference.
- **Placed actors:**
  - Route A needs a live AI slot, a body and a registry entry.
  - Nobody knows whether an actor the director spawns will have one (actor-paths open question 5).
  - So "paths for placed actors" depends on how actors end up being placed.

**Unanswered questions that matter**
- **Slot 17:**
  - its rate and thread;
  - whether the engine calls it through the table, which a probe needs.
- **The brain:**
  - Does it overwrite our request? A mode-0 request from the brain replaces ours.
  - Does pausing it leave the path follower running?
- **Picking a mark:**
  - the 15-argument ray cast needs plugin code;
  - depth needs DLSS;
  - stepping along the camera ray with navmesh projections needs only projections.
- **Arriving and chaining:**
  - which way an actor faces, and in what stance, on arrival;
  - whether an appended path starts without a stop (`0x14243BD50` and `0x14243CE80` are not traced).

**Next steps**
1. **Checks 1-5, corrected.** About 40 min; read-only plus one table probe.
   - Confirm the navmesh is present, and read S and P.
   - Map slots to soldiers through the agent record (S+0x20+slot×0x168; +0x10 is the entity) and the slot bitset at S+8.
   - Measure slot 17's rate and thread.
2. **Checks 6-8.** About 30 min; call into the engine, functions that only read.
   - One status read and two projections, with `mem alloc` buffers.
3. **Check 9 on the squad mate held in topic 1.** About 30 min; call into the engine; changes the screen.
   - Send him to a projected point.
   - Expect status 2, then 3 or 0.
4. **Checks 10, 12 and 13:** brain takeover, the queue, cancel. About 45 min; calls into the engine; changes the screen.
5. **Picking by navmesh stepping, in the plugin.** About half a day; one call into the engine per pick.
6. **Static, with the game closed.** Trace how the next path is prepared, for appends without a stop.

## Overall ranking

| Topic | Feasibility (1 = most) | Value to the user (1 = most) | Basis |
|---|---|---|---|
| Actors on the level's own soldiers: hold, mark, cue | 2 | 1 | Mailbox proven live; the brain pause found by two independent static reads; teleport slot confirmed |
| Paths | 3 | 2 | Whole chain code-checked; one call point left to find; AI soldiers only |
| Empty map + loader (one feature to the user: "straight into an empty place") | loader 4, empty map 6 | 3 | Loader: one call, code-checked, needs the level-change guard, and a cold start needs a launch. Empty map: needs the loader, and "drop DSN" conflicts with the census |
| Record mode (camera take) | 1 | 4 | Plugin-only reads, but it gives the film a clock and a camera move, not a scene that repeats |
| Actors, own spawns | 5 | part of actors | Never tried; part of the chain re-attributed; Unspawn removes a whole spawner |
| Any clip, scrubbing | 7 | part of actors | A client-side proxy (R1) may lose to the server's MotionMachine; a per-actor clip needs copied engine data |
| Any model, weapon or map | 8 | part of actors | Only loaded content; full reload per mission; no weapon swap found |

## Proposed order of work for the coming days

1. **Before any live call, fix the check scripts and README.**
   - Scripts:
     - no `q` reads, and computed addresses;
     - packed pointers;
     - the ServerLicenseePlayer table;
     - the all-ff mask;
     - slot, not agent id;
     - corrected search bytes.
   - README: fix section 1, section 4 and the opening.
   - **Milestone:** one script file per session that runs without a single hand-typed address.
2. **Read-only session (about 2 h).**
   - **Milestone:** an address sheet with every route's starting objects confirmed live.
   - It also settles four contradictions:
     - who owns each soldier (DiceAI or SPAI spawner);
     - which sub-level owns the NPCs;
     - the TimelineEntity count;
     - which path the client MotionMachine takes.
3. **The project gate on a squad mate (half a day).**
   - Hold him, teleport him to the camera's mark, give a state cue, then run him to a second mark.
   - If the reload input has not been found, a state stands in for the reload; say which.
   - **Milestone:** "one soldier, one mark, one cue" (`docs/2026-12-06-feasibility.md`) passes twice in a row without a crash.
4. **In parallel, plugin-only work: the level-change guard and `take`.**
   - **Milestones:**
     - the guard passes in the stand-in host;
     - a take of a 3-key film matches the film's path to 1 mm.
5. **Paths in the editor.**
   - **Milestone:**
     - a click sets a mark, and the held actor walks there with his own walk;
     - a shift-click queues a second mark;
     - the film keeps what it sent.
6. **Loader.**
   - **Milestone:**
     - the Prologue restarts from the plugin;
     - the plugin comes back intact: free camera, editor, no stale writes;
     - then a different mission loads.
   - While the intro cinematic plays, read its tracks (actors-animation checks 2, 3 and 6) to answer the scrubbing question.
7. **Empty map.**
   - **Milestone:** the Prologue with 0 NPCs after an AI-off reload, and the mission not failing within 2 minutes.
8. **The director's own spawns.**
   - **Milestone:** twice, a soldier spawned at a picked mark and removed again, with every other soldier untouched.
9. **Later:**
   - per-actor clips and scrubbing on the server MotionMachine (R2 there; R1 only if the intro shows client tracks win);
   - models and weapons through kits and customization;
   - the cold-start loader through the elevated start task, once the user agrees to launches.

Throughout: tell the player before anything on their screen changes, and do the static (IDA) steps only while the game is closed.
