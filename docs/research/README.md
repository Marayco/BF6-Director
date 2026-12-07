# Research, Phase 2 (night of 2026-12-06)

The user's overnight assignment: research, not an install, of five things.

1. **Actors**, the most important: any NPC model doing any of the game's animations, on any map,
   with any character model and customizable weapons.
2. **Paths for placed actors**: a walk, paths queued like an RTS game, smooth transitions.
3. **Empty maps**: no NPCs, no missions, only the place, ready for directing.
4. **A loader**: start the game straight into a place, skipping the menus and the rest.
5. **Record mode**: no director interface, move in first person while recording, so the timeline
   and camera paths get real time instead of frozen time.

How it was done: seven agents read the campaign executable statically (capstone over its
`.pdata` functions, strings, function tables and the type tables), three searched the web, a
critic read all of it, and the lead tested in the running game until 23:23. Each note in this
folder tags every claim: **[live]** seen in the running game, **[static]** read from the
executable, **[web]** from a public source, **[inferred]** a reading, not proven.

**What the night proved in the game, and what it did not.** One thing was proven live: a level
soldier can be made to play an animation state chosen by the director, through the engine's own
door for scripted one-shots ([live notes](live-2026-12-06.md), section 8). At 23:23 the game
crashed on a pointer the lead typed wrong (section 9 of the same note), and a relaunch without
the player stopped on the logo (section 10): the install runs as administrator. Since the morning
of 2026-12-07, two scheduled tasks set up with one prompt start the game and attach the plugin
with those rights and no prompt (`bf6 start`, `bf6 attach`). The live checks the notes ask for are
the first job of the next session. Every route below is ranked from static evidence until then,
read again against decompiled code (see "Checked against decompiled code" and "Conflicts between
the notes" below, and the [critique](critique.md)).

## Where each question stands

| Question | Short answer | Best route | Confidence |
|---|---|---|---|
| Actors: put one in the scene | Probably, by driving the spawners the level already has (`Spawn`/`Unspawn` events on table slot 5), with a spawn transform the director writes. `Unspawn` takes away every soldier of a spawner, so the director borrows a spawner that owns one. | Borrow a character spawner ([actors-spawn](actors-spawn.md), route 1) | Medium: every step read, none tried |
| Actors: play any animation | Yes for the states the level has (proven, on the server's MotionMachine). For any clip, with scrubbing and frame-exact renders: a timeline proxy the director drives by time, if a pose set on the client is not overruled by the server's MotionMachine, which drives the pose. | External states now; the timeline proxy for the editor ([actors-animation](actors-animation.md), R2 and R1) | High for the states; low for scrubbing until the intro cinematic's tracks are read |
| Actors: any model, any weapon | Only what the level has loaded at first: in the Prologue 7 squad characters, 4 enemy types, 7 weapons and their kits. Looks might be re-applied on a live soldier (gated by `CustomizationSettings.AllowQuickCustomization`, not read); no weapon swap found yet. Other missions' content comes with the loader, as a full reload. | Kits and spawn contexts; customization ([actors-spawn](actors-spawn.md), routes 2, 5, 6) | Low |
| Paths | Probably, by handing the path to the game's own AI (a Recast/Detour navigation mesh and a path follower per AI slot with replace and append), which should bring the game's own starts, turns and stops. Works on soldiers the AI drives; whether the director's own soldiers will have an AI slot is open. | Drive the AI path follower ([actor-paths](actor-paths.md), route A) | Medium |
| Empty maps | No empty map ships. The campaign is one level with every mission a sub-level, and each mission is split by purpose: art, scripted beats, navigation, effects [live]. A mission without its scripted-beat sub-levels, and AI off, may be one; but the Prologue's soldiers and ambient states were live while none of its loaded sub-level entities was a scripted-beat one, so who owns them must be read first. | AI off at load, `Server.IsAiEnabled`; sub-level choice later ([levels-and-loader](levels-and-loader.md), route 4) | Low until tried |
| Loader | The plugin can do what the campaign does to start a mission: copy the running level setup, set the mission, post it; every such load is a full reload. The game's own cold start into a mission (`-forceCrossLaunch`) is expected to crash this install. | A "load mission" command in the plugin ([levels-and-loader](levels-and-loader.md), route 1) | Medium |
| Record mode | Yes, with a recorder of the plugin's own: the camera the game renders each frame and the player's camera and soldier each tick, kept as a take that plays back on the timeline in real time. The engine's own recorders are dead in retail. The world is not rewound: a take gives the film a clock and a camera move, not a replay of the scene. | The plugin's take of the view ([record-mode](record-mode.md), route A) | High for the camera; medium for the player's soldier performing the take again (route B) |

## 1. Actors

**Proven tonight [live].** Every soldier's server-side MotionMachine has a mailbox object. A play
request written into it, from the game's own thread through a table probe, made a level soldier
leave his vignette and play a sit-station state (he walked 48 m to the station and sat), then his
own standing-orders state. The same request on the client side showed nothing: the decompiled
code shows the client throws such a request away. The level has 44 such states placed as ambient
life (sit stations, patrol idles, discussions, vignettes), each one a ready, blended, game-made
animation.

**What the engine has, put together.**

- A cinematic is the engine's own actor system: per character a soldier blueprint
  (`Glacier_Soldier`) and a kit (character definition, class, weapon, AI agent), plus a timeline
  whose animation tracks play MotionMachine external states on them [live]. Timeline animation
  tracks evaluate a clip at an absolute time written into a small block each tick, forward or
  backward, with a weight curve per entry [static].
- Spawning is event-driven: a `Spawn` event queues a spawner, and a server pass makes one soldier
  a frame from the spawner's template through one core routine (`0x14216D360`). A spawner carries
  an optional spawn transform; `Unspawn` takes all its soldiers away, without a death as far as
  the code shows [static].
- The campaign's own AI spawners (DiceAI) each hold a kit in their data (class, spawn context,
  character, AI agent); the level's 31 were read live [live]. How a DiceAI spawner makes its
  soldier goes through a state machine and a manager not yet read; the kit cursor and spawn job
  first credited to it belong to the wave spawner [static].

**Routes, best first.**

1. **Put a soldier in the scene:** borrow one of the level's character spawners, write the
   director's transform into its spawn info, send `Spawn`; `Unspawn` to remove
   ([actors-spawn](actors-spawn.md), route 1). A wave spawner can pick among its kits by a cursor
   before it spawns (route 2, as corrected). Move a soldier afterwards with the server soldier's
   teleport (table slot 128), after cancelling any walk, as the AI's own teleport does.
2. **Play a state now:** the mailbox call proven tonight. It plays states the soldier's motion
   machine has; the engine blends in and out. It runs on the game's clock, so it does not scrub.
3. **Play any clip:** swap the clip of an idle state's clip player and play that state (a test
   aid; the swap is global and must be undone). Not yet tried: the crash came from a mistyped
   pointer, not from the swap.
4. **Scrub and render frame by frame:** drive a timeline proxy: write the film time into the
   block the timeline's animation track feeds, then plug such a proxy into the director's own
   actor ([actors-animation](actors-animation.md), R1). Steps 1 and 2 of it only read and write
   floats on the engine's own objects; step 3 builds engine objects by hand (the riskiest part of
   the whole plan).
5. **Models and weapons:** pick among the kits and character definitions the level has loaded;
   re-apply a look on a live soldier through its customization component; weapons only through
   the kit for now ([actors-spawn](actors-spawn.md), routes 5 and 6). Characters and weapons of
   other missions need their mission loaded (section 4).

**Not known yet.** Who owns each AI soldier, the DiceAI spawner or the character spawner (the
server soldier's +0x130 names it), so which one to `Unspawn`; what sets the brain's +0x80, without
which `Pause` does nothing; whether a soldier made without a player gets an AI brain and a look;
whether the AI walks off or overrides what the director asks; whether soldiers' body graphs have
the timeline proxy variable; whether animation is evaluated while the world is frozen (scrubbing
in a frozen world needs it); which input index is a reload (the project's test cue).

## 2. Paths for placed actors

The campaign AI has the whole chain: the "Drake" navigation mesh (Recast/Detour), a path follower
per agent that takes waypoints, a speed and "replace or append", with status and cancel; the
locomotion looks like motion matching, which is what makes starts, turns and stops look natural
[static]. The best route hands the user's path to that follower from inside the AI's own update
(a table probe on the AI update object), with a click as "replace" and shift-click as "append"
([actor-paths](actor-paths.md), route A). Points come from the mouse through the engine's own
physics ray cast, snapped to the navigation mesh. The fallback is the plugin's own curve with a
walk clip, which slides feet unless speed and turns are matched to the clip (route B).

Open: whether the soldier's own brain takes the path back (it may need pausing; the brain takes
a `Pause` event), and the exact thread for the call.

## 3. Empty maps

- The campaign ships one level, `GLA_SP_Campaign`, and 18 sub-levels ("DSubs") under it: eight
  missions, the invasion, and nine transitions [live]. Missions are split into sub-levels by
  purpose: `SUB_ART_*` (set dressing), `SUB_DSN_*` (scripted beats: the gameplay), `SUB_NAV_*`
  (navigation mesh), `SUB_VFX_*` (effects) [live]. So "only the place" may be a mission's root and
  ART (and NAV for walking actors) without its DSN sub-levels [inferred]. But while the Prologue's
  31 soldiers and 44 ambient states were live, its 10 loaded sub-level entities were 5 ART, 2 VFX
  and 2 tools ones, none DSN or NAV [live], so what owns the soldiers must be read before this is
  trusted.
- Levers: `Server.IsAiEnabled` (read once per load), the layer pairs in the level setup,
  the sub-level events `StreamIn`/`StreamOut`, and what the plugin already does (hide soldiers,
  hide the interface, freeze time) ([levels-and-loader](levels-and-loader.md), route 4).
- Portal (BF6's official modding kit) can only add to a map, never remove; in multiplayer data the
  game-mode logic sits in its own layers [web] ([web-portal-sdk](web-portal-sdk.md)).
- Three multiplayer maps' data are installed; whether the campaign executable can load them is
  unknown.

## 4. A loader

- **From inside the game:** a plugin command that does what the campaign's own mission start
  does: copy the running level setup, set the mission's DSub, post the load (`0x1435AF390`) on a
  game thread ([levels-and-loader](levels-and-loader.md), route 1). It also gives "restart this
  mission". Every such load is a full reload. The plugin needs a guard for the level change first:
  stop the flight (it writes the free camera's transform about 250 times a second, and a freed
  camera would take those writes into the heap), take its table probes off objects the level
  owns, end the actor leases, and find everything again once the new level is up. The post itself
  needs the server idle and a block of its own (copy, set, post, free).
- **From a cold start:** the game's own `-forceCrossLaunch <DSub path>` writes a launch context
  and starts the game again (route 2). On this install it is expected to start `SP\SP\bf6.exe`,
  which should not exist, and a failed start is a deliberate crash: not to be run. What is left is
  a normal start, then the plugin's load.
- **Skipping screens:** "press any key" has a test switch the plugin can set once attached
  (`BFUI.AutoTestSkipPressStart`); `-nosplash` drops the splash window; no switch was found for
  intro movies or shader compilation (route 3).
- **What a loader must respect:** the install runs as administrator, and a start without it stops
  on the logo (twice now, with and without the plugin) [live]. `bf6 start` starts it with those
  rights through a scheduled task, without a prompt, and `bf6 attach` attaches after the level is
  up (the attach is verified; the start has not yet run through to a level).
- Not loading what the director does not need is out of reach for now: a mission's data loads as
  a whole. What can be cut is the front end and the AI.

## 5. Record mode

- **The engine's recorders do not help** [static]. The sequence recorder's level-logic entity is
  built with an empty recorder and ignores every event; Koreo's input playback is a developer tool
  that writes into a source-tree folder; the "record" tracks only play curves a designer keyed; the
  network demo recorder is compiled out ([record-mode](record-mode.md), 2.1).
- **Everything a take needs is already in the plugin's reach** [live, earlier sessions]: a point the
  game passes 30 times a second at simulation rate (GameView slot 28), the present hook, and the
  camera the game hands to Streamline for every frame (position, axes, field of view), which the
  plugin's tap reads.
- **Route A, recommended first:** record = what `freecam off` already does (raw input back, the
  game's polls answered for real, the editor hidden, real time, the person's soldier shown, the
  game's camera), with the film kept. Each frame the rendered camera, each tick the player's camera
  and soldier, stamped with the tick and the performance counter. F8 or F2 stops, and the take goes
  into the film at the playhead where recording began; playback places the free camera from it as
  camera paths do now. Reads only. The first experiment needs no first person: record a three-key
  film while it plays in the free camera and compare the take with the path (to about 1 mm).
- **Route B, later:** the engine drives every AI soldier by pointing a per-entry input override at
  an input state (setter `0x140E0A580`, vector at ServerControllableEntity +0x2D0) [static]. The
  plugin could feed the player's recorded input back the same way, so the player's soldier performs
  the take again. It writes into the simulation, and the world around it will not repeat, so it
  drifts.
- **For the user to decide:** the record key (F8 already means the free camera); whether the
  director's look and a hidden game interface stay on during a take; whether first person comes
  back only for takes; whether the camera is enough for now or the soldier should perform the take
  too.

## Also found

- **Look page:** Portal's screen effects name VisualEnvironment values the plugin's global
  settings cannot reach: physical depth of field (aperture, sensor width, focus distance), white
  balance, colour correction, motion blur, height fog and exposure. Their modules are in the
  executable ([web-portal-sdk](web-portal-sdk.md), route 3). The user called the Look page done for
  now; this is for later.
- **Frame-by-frame renders:** the engine has a render-frames time regulator used by its own
  movie tracks ([web-frostbite-modding](web-frostbite-modding.md)).
- **Names for the engine's data classes** [static]: every type record's GUID is
  `MD5(MD5(lower(module)) + lower(name))`, so a guessed name is proven or rejected by one MD5.
  `tools/research/name_types.py` names 7,199 of the 20,370 static types this way, among them the
  whole NPC data chain, blueprints, levels, animation assets, MotionMachine data and timeline
  tracks, each with its ClassInfo address (which `seek` finds live objects by), and 23,048 of the
  75,589 fields and enum members. The 32-bit name hash itself is still unknown; more than 30
  functions are ruled out ([type-hash](type-hash.md)).
- **Portal's runtime is no shortcut** [static]: BFModBuilder is compiled in but does nothing
  without a server-entity singleton the campaign is expected not to have. The native functions
  under it can be called directly, and the useful one for now is the AI focus point, a look-at for
  NPCs. Portal's movement, stance, teleport and equipment calls have no native function in this
  build ([modbuilder](modbuilder.md)).

## Checked against decompiled code (2026-12-07)

A second pass decompiled the functions the four static notes and the live notes rest on (IDA,
on a private copy of the research database, without a full auto-analysis), and two agents per
note checked each claim, the second one trying to refute the first's verdict. Of 173 claims, 94
held, 68 held with a correction, 10 were wrong and 1 could not be checked. The second agents also
raised 35 points the first had missed, 10 of which show a note wrong. Each note's last section,
"Checked against decompiled code", lists them with the right values; the live checks in section 4
of each note are to be read with those corrections. The ones that change a route:

- **Actors, route 2 ([actors-spawn](actors-spawn.md)):** the pass and spawn job the note gave to
  the DiceAI spawner are the wave spawner's; the DiceAI spawner's own job is a state machine on
  +0xC0 that goes through a manager not yet read. Choosing the model by the cursor at +0x8C works
  on a wave spawner: its restart event (`0xD0372EA4`), then the cursor, before its tick spawns.
  Route 1 (a character spawner with the director's transform) stands, with one more field to read
  first (+0x2BE beside +0x240) and `InitialSpawnDelay`, not `SpawnDelay`, before the first
  soldier. `Unspawn` takes away every soldier of the spawner, never one.
- **Animation ([actors-animation](actors-animation.md)):** ClipController +0x1C and +0x6C are the
  absolute tick and its start, not a rate (+0x68 is the clip's length in ticks); the clip of a
  timeline block is its entry +0x00, not the 0x18-byte items; a clip swapped at +0x40 shows at
  once on MotionMachine clip nodes but not on ANT clip controllers built before the swap.
- **Paths ([actor-paths](actor-paths.md)):** a path follower's +0x10 is the AI slot itself, not
  an agent id to look up; the follower reports only statuses 3, 4 and 5, and a cancelled walk
  reads 0, not 6. `requestMove` takes no lock, so it must run on the AI's own update.
- **Loader ([levels-and-loader](levels-and-loader.md)):** the running setup stays set after the
  first level (front end included), and since `KeepResourcesOverTransitions` is off every load
  from the plugin is a full reload. The post needs a block of its own (copy, set, post, free),
  never the running setup written in place, and the server idle (its +0xD9 and +0xF1 clear, +0xF8
  zero): a post made during a load is kept aside or dropped. The cold start (route 2) is expected
  to crash this install: the relaunch builds `<install>\SP\SP\bf6.exe`, and a failed
  CreateProcessA is a deliberate crash. Generic `-Group.Field value` arguments are off in this
  build.
- **External states ([live-2026-12-06](live-2026-12-06.md)):** player slot 28 is a query, not the
  per-tick update that takes a request; on the client, a request whose fourth argument is 0 is
  thrown away, which explains why the client request showed nothing.

## Conflicts between the notes

A critic read every note at about 08:00 on 2026-12-07; its [critique](critique.md) lists each
contradiction with its evidence, what is still unknown, and an order of work. This README had
four of them itself (the client request, the administrator prompt, who gives a DiceAI soldier its
kit, how sure scrubbing is); they are fixed above.

**In the live checks: fix them before the next session.**

- `q` asks Windows about a page (VirtualQuery); it reads nothing. The checks that use it to read
  a pointer (actors-animation 1 to 4, 9, 11, 12; record-mode 3, 4, 6, 7, 10, 11; modbuilder 4;
  web-frostbite 6 and 7) need `r <address> 8`.
- The plugin takes an address as a number or `<module>+<offset>`; `0x...+0x148` names a module and
  fails. Every address written as a sum is computed by the session's script.
- No pointer is typed as bytes (actors-spawn checks 6, 8, 9, 10; actor-paths 7, 9, 12): the
  structs go into `mem alloc` blocks, filled with `wptr`, `wd`, `wf` by one script.
- `vcall` runs before the slot's own function, on whichever thread calls that slot next; a fault
  is caught, but a lock held at the fault stays held. Calls into the server go only from points
  the server owns: the server player's slot 28, the spawner pass, the AI update (slot 17). The
  hashes `0x98BE5555` and `0xBF0F9789` are the server and client realms.
- Wrong expectations: actors-spawn check 4 (the live player is a ServerLicenseePlayer, table
  `0x1485CE7B8`, not `0x14884DAB0`); actor-paths check 5 (its search bytes encode the wrong
  address: `seek 0x14873E2A0`), check 9 (R+0x58 all ff), check 13 (a cancelled walk reads 0, not
  6); actors-animation check 11 (state+0x78 is the motion-machine asset, not a component).

**Between the notes.**

| Point | One side | The other | Now |
|---|---|---|---|
| What poses a soldier | actors-animation 2.1 and the web notes: animation runs on the client only | live section 8: the server's MotionMachine plays the states | The server's. A pose set on the client (route R1) may be overruled; the intro cinematic's tracks will show which wins |
| Who picks a soldier's kit | actors-spawn 2.7: a cursor on the DiceAI spawner | live: one kit per DiceAI spawner, at data+0x20 | The cursor is the wave spawner's (code check) |
| An event's size | web-portal-sdk: `{table, id}` | code: 16 bytes, `{table, id, 0}`; a handler that wants a player event takes 0x28 bytes, the player's handle at +0x20 | The code. Which DiceAI events want the longer form is not listed yet |
| TimelineEntity in a level | about 178 (an earlier census) | 9 (live section 4) | Counted different ways; open |
| DiceAI spawners in the campaign | web-portal-sdk check 1: none | live: 31 | Live |
| Missions | the web: 9 | live: 8, the invasion and 9 transitions | Live |
| An empty map is a mission without DSN | live section 1: very likely | the census: no DSN sub-level loaded, the soldiers live anyway | Down to "may"; read who owns the soldiers first |
| `-Group.Field value` arguments | the web notes: they work | levels-and-loader 2.7: off | Off (code check) |
| `Game.Level` | levels-and-loader: at +0x20 | web-frostbite: no such field | It exists, inherited (code check) |
| The cold start | web-frostbite: low risk; levels-and-loader: medium | | Expected to crash this install (code check) |
| The engine's recorders and time settings | the web notes: they record; ForceDeltaTime and MaxSimFps are levers | record-mode: the recorders are inert and nothing reads those settings | record-mode is the more specific; neither was code-checked |

**Said without evidence so far.** Starts, turns and stops from motion matching; `Unspawn` without
a ragdoll; one film frame per simulation tick; "high" for a first-person take, which rests on
measurements made in the free camera.

## The next live session, in order

The player starts the game, or `bf6 start` does when it has closed; `bf6 attach` attaches without
an administrator prompt (two scheduled tasks, set up with one prompt on 2026-12-07; see
[WORKFLOW](../WORKFLOW.md)). Then reads first, writes after, and each write or engine call is told
to the player before it changes their screen. The check numbers are those of section 4 ("Live
checks for the lead") in each note. Where the code check corrected an address or offset, the
note's last section, "Checked against decompiled code", has the right value. Plugin 0.14.2 and
later have what the checks need: `seek` to find objects, `mem alloc` for the structs passed to the
game, `wptr` for pointers. Before the session, the checks are rewritten as one script per step
with no hand-typed address (see "In the live checks" above), and the plugin gets its guard for a
level change before anything loads a level.

**Reads only. Nothing on screen changes.**

1. Static equals live: [web-portal-sdk](web-portal-sdk.md) check 3. It confirms that the
   addresses everything else uses hold in the running game.
2. One `seek` for the objects every route starts from: the two spawner kinds (`0x148643230`,
   `0x14862CCA8`), the AI update object (`0x14873E2A0`), the timeline's animation track and proxy
   (`0x1489DBCB0`, `0x14856E948`), the external-state entities and players (`0x1488B2298`,
   `0x1488B3AC0`), waypoint followers and waypoints (`0x1487421D0`, `0x148742A28`), action-state
   requests (`0x1488745D8`), brain and AI control components (`0x1488759E0`, `0x14873E730`),
   sequence characters and containers (`0x148726188`, `0x148725F68`), customization components
   (`0x1485FD998`) and the server soldier (`0x1489A7080`). One pass answers the first check of
   four notes.
3. The loader's facts: [levels-and-loader](levels-and-loader.md) checks 1 to 7. The running setup
   and mission, the mission table, the `Game` strings, the arguments that reached the game, the
   switches.
4. Actors, spawning: [actors-spawn](actors-spawn.md) checks 1, 3, 4, 11 and 12. The spawner pass
   as a call point, one spawner read whole, server and client soldiers paired, the look and kit
   levers.
5. Paths: [actor-paths](actor-paths.md) checks 1 to 5. The navigation mesh, the AI's path
   followers matched to soldiers, the AI update call point.
6. Animation: [actors-animation](actors-animation.md) checks 1, 4, 5, 9 and 11. Which animatable is
   which, whether a soldier has the timeline proxy variable, threads and rates, clip lengths, what
   an external state names.
7. Record mode, reads: [record-mode](record-mode.md) checks 3, 4, 6, 7, 10 and 11. The tick info
   (rate and counter), the player's camera, the player's input state, the input override vectors,
   the engine's recorders absent or inert, the simulation time through the engine's cache.

**Small writes, each undone at once.**

8. Freeze: does a frozen world stop spawning ([actors-spawn](actors-spawn.md) check 5) and
   animation ([actors-animation](actors-animation.md) check 7)? This decides whether the director
   can spawn and scrub with the world frozen.
9. The first event to a server entity: collision off and on for a far soldier
   ([actors-spawn](actors-spawn.md) check 6). Every spawn route uses this event path.
10. The first calls into the path follower: a status read, then two projections onto the
    navigation mesh ([actor-paths](actor-paths.md) checks 6 to 8).
11. Record mode: first person and back with the film kept, and the rendered camera in first
    person ([record-mode](record-mode.md) checks 1 and 2); which field of view follows aiming
    (check 5, with the player aiming).

**The gates, one per question.**

12. Actors: teleport a soldier, `Unspawn` and `Spawn` one spawner, then spawn at a chosen spot
    ([actors-spawn](actors-spawn.md) checks 7 to 10). Then play a state on the new soldier
    through the mailbox, the route proven on 2026-12-06.
13. Paths: an idle NPC walks to a picked point with its own walk
    ([actor-paths](actor-paths.md) check 9). Then whether its brain takes over, speeds, the
    queue, cancel and repeatable paths (checks 10 to 14).
14. Loader: restart the running mission from the plugin, then load another one
    ([levels-and-loader](levels-and-loader.md) check 11). The Prologue's intro cinematic plays at
    its start: read its animation tracks and scrub a character while it plays
    ([actors-animation](actors-animation.md) checks 2, 3 and 6).
15. Empty map: AI off, then the same load ([levels-and-loader](levels-and-loader.md) check 12).
16. Record mode: a take of a three-key film played in the free camera, compared with the film's
    own path ([record-mode](record-mode.md), route A's first experiment).

**Not to run.**

17. `-forceCrossLaunch` ([levels-and-loader](levels-and-loader.md) check 9) is expected to crash
    this install, and check 10 (`-Group.Field value` arguments) only confirms what the code
    already shows: they are off.

**One question for the player.** The white backdrop behind an actor needs the depth of the
picture. The plugin reads depth from what the game hands to Streamline, which only happens while
DLSS runs. Anti-aliasing set to DLAA, with frame generation off, would turn it on.

## The notes

| Note | Question |
|---|---|
| [live-2026-12-06](live-2026-12-06.md) | What the running game showed tonight |
| [actors-spawn](actors-spawn.md) | Putting a soldier into the scene, its model and weapon |
| [actors-animation](actors-animation.md) | Making a soldier play any animation, scrubbable |
| [actor-paths](actor-paths.md) | Walking actors on queued paths |
| [levels-and-loader](levels-and-loader.md) | Empty maps and a loader |
| [web-frostbite-modding](web-frostbite-modding.md) | What Frostbite modding (older games) teaches |
| [web-cinematics-campaign](web-cinematics-campaign.md) | Cinematics, the campaign's structure, start-up, replay history |
| [web-portal-sdk](web-portal-sdk.md) | Portal's API as a map of the engine |
| [record-mode](record-mode.md) | First person in real time, kept as a take on the timeline |
| [modbuilder](modbuilder.md) | Whether Portal's runtime can serve the campaign as an API for actors and scenes |
| [type-hash](type-hash.md) | Naming the engine's data classes, whose names were stripped |
| [critique](critique.md) | What the notes contradict, what is missing, and an order of work |
