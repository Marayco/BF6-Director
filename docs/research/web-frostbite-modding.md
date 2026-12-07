# Frostbite modding: what carries over to BF6 Director

Research note, 2026-12-06. Topic: what the Frostbite modding community has learned about spawning
characters and objects, loading levels with chosen layers, emptying levels, playing animations,
cinematic tools, free cameras and recording, and what of it applies to the Battlefield 6 campaign
executable (build 1.0.387.51411). Nothing here was tried on the running game. Section 4 lists the
live checks that would settle the open points.

Evidence tags:

| Tag | Meaning |
|---|---|
| [static] | Read from the campaign executable (a copy in `re\`). Addresses are virtual addresses; image base 0x140000000, no ASLR. |
| [dump] | A value from the settings dump the lead saved from the running game on 2026-12-06, in a campaign level. Heap pointers in it change every run. |
| [lead] | Found live by the lead on 2026-12-06 and kept in the project notes. Not re-checked here. |
| [web] | From the page named. URLs are in section 6. |
| [inferred] | My reasoning, not observed. |
| [unknown] | Not known. |

"BF6" below means this campaign executable. "Older Frostbite" means Battlefield 3 with Venice
Unleashed (VU), Star Wars Battlefront II with Kyber, and the other games named. Battlefield 6 came out
in October 2025; almost all public modding knowledge is about the older games.

## 1. Question and short answer

**Can it be done?** Most of what the user asked for has been done before in older Frostbite games,
by projects with deep engine access. Arbitrary animation playback on characters has not.

| User topic | Done before? | Most promising route for BF6 | Confidence |
|---|---|---|---|
| Loader, skip the menu | Kyber loads any level and mode directly; mod managers pass `-dataPath` [web] | The campaign exe's own `-forceCrossLaunch <DSubLevel path>` switch [static] | Medium |
| Faster start, settings at launch | `-Group.Field value` arguments, a startup config script, `maxSimFps` during loading [web] | Same convention; the exe also reads a `commandline.txt` by relative path, so from its working directory [static; location inferred] | Medium |
| Empty maps | VU and Kyber choose game-mode layers; MapEditor clears sequences and start points [web] | `Server.IsAiEnabled` (+0x157) first, then layer inclusion before a mission loads [static][dump] | Medium-low |
| Record mode | fun-bots records walk paths by sampling the player [web] | Record in the plugin; the engine's recorders are a long shot [inferred] | High (plugin) |
| Frame-by-frame render | Not public | Engine `RenderFramesTrack` with `Render.TimeRegulator = "renderframes"` [static] | Low-medium |
| Actor paths, AI orders | fun-bots drives bots by input along traces; BF6 Portal has move-to, waypoints, stance, speed [web] | Find the campaign AI's move-to; or drive the soldier's input along a path [inferred] | Low-medium |
| Actors: spawn | VU and Kyber spawn soldiers and blueprints at run time [web] | The level's own spawners, or the entity factory the Kyber way [inferred] | Low |
| Actors: looks, weapons | VU `CustomizeSoldierData` + `ApplyCustomization`; Portal `AddEquipment` [web] | Unknown in the campaign; `CustomizationSettings` holds the tables [dump] | Low |
| Actors: any animation | No public tool found [web] | Cutscene path (sequence characters, clip tracks), MotionMachine external state, emote component [static] | Low |

What carries over: concepts, not code. Blueprints and entity buses, client and server realms, layer
inclusion by game mode, dynamic sub-levels (DSubLevel), settings groups looked up by name, and the
`-Group.Field value` command line all exist in BF6 [static]. No addresses, Lua APIs or tools carry
over. Frosty has no BF2042 or BF6 profile [web]. BF6's Portal API is a multiplayer, server-side
scripting layer; its function names are not in the campaign exe [web][static].

Two finds tonight matter most:

1. `-forceCrossLaunch <DSubLevel path>` makes the campaign exe write its own launch context with that
   DSubLevel (a mission) and restart itself into it [static, 0x1404EB5FA, 0x1410F3BE0]. A loader could
   start any mission this way without touching the install. Whether it skips the menu is not tested.
2. The engine's timeline has a `RenderFramesTrack` that switches `Render.TimeRegulator` to
   `"renderframes"` and renders at a set frame rate, with command-line switches to start it
   [static, 0x1453F47A0, 0x1453F5900]. That is the engine's own offline-render mode. Whether it works
   in a retail build is unknown.

## 2. What the engine has

### 2.1 Settings by name and the command line

**Older Frostbite [web].**

- Settings live in named groups. On the command line a setting is `-Group.Field value`. Players of
  several Frostbite games pass frame caps this way, for example `-GameTime.MaxVariableFps` and
  `-GameTime.MaxSimFps` (EA forum threads on SWBF2, NFS, BF2042 and Dragon Age; section 6).
- The group name is the name the group is registered under, not the class name. Kyber's settings code
  maps `WSGameSettings` to "Whiteshark", `GameRenderSettings` to "Render", `BaseDisplaySettings` to
  "RenderDevice" and `GlobalPostProcessSettings` to "PostProcess".
- Mod managers point the game at changed data with `-dataPath <folder>` (Frosty Mod Manager) or the
  `GAME_DATA_DIR` environment variable (FrostyFix). A BF6 forum thread reports the game failing to start
  until a leftover `GAME_DATA_DIR` was removed, so BF6 reads that variable.
- BF6 multiplayer players use a `user.cfg` next to the game; forum threads say some console commands do
  not apply from it.

**BF6 [static] unless tagged.**

Registered names come from the lead's dump [dump]; classes, ClassInfos and offsets from the executable.

| Registered name | Class (ClassInfo) | Fields that matter here (offset, value in a level) |
|---|---|---|
| `Game` | GameSettings (0x1495E5D40) | InitialDSubLevel +0x38 (set), InstallationLevel +0x60 (set), DefaultLayerInclusion +0x70 (set), InstallationStartPoint +0x80 (empty), StartPoint +0x90 (empty), EnableDefaultLayerInclusion +0xD2 (True), KeepResourcesOverTransitions +0xD4 (False). No `Level` field. |
| `Entity` | EntitySettings (0x14959F4B0) | LayerInclusionTable +0x20 (set), DSubLevelSuperBundle +0x28 (empty), SublevelInclusionOverride +0x30, SpawnSubLevelsFromLogic +0x54 (False) |
| `SinglePlayerLevels` | SinglePlayerLevelSettings (0x1492EFA00) | Levels +0x20 (an array, set) |
| `Server` | ServerSettings (0x1495DE600) | IsAiEnabled +0x157 (True), IsDestructionEnabled +0x158, VegetationEnabled +0x164, AllowInterruptLevelLoading +0x166 |
| `LicenseeGame` | LicenseeGameSettings (0x149289330) | ScriptedPlaythrough +0x4D (False), DisablePreRound +0x51 (False), ScriptedFlythrough +0x54 (False), FastStartupEnable +0x59 (True) |
| `GameMode` | (not resolved) | DisablePreRound +0x28 (True) |
| `BFUI` | BFUISettings | LoadingMoviesEnabled +0x6C (True) |
| `SimulationTime` | SimulationTimeSettings | MaxSimFps +0x24 (30), ForceSimRate +0x34 (30), ForceDeltaTime +0x38 (-1) |
| `AutoPlayers` | AutoPlayerSettings (0x149267DA0), 74 fields | RunScript +0x20 (empty), SPEnabled +0xE6 (False), ControlConnectionlessPlayers +0xEC (False), ClientOwnsPathfinding +0xEE, PreferFPSCamera +0xF3, EnableMimicTelemetry +0xE7, MimicTelemetryFile +0x30 |
| `DiceAISpawnSettings` | DiceAISpawnSettings (0x149512B00) | GamemodeAutoSpawn +0x20 (False) |
| `Demo` | DemoSettings (0x1495E3DC0) | RecordDemoFileName +0x20, PlaybackDemoFileName +0x30, TimeDemo +0x38 (all empty), TakeScreenshotOnFrame +0x44, PauseOnStartup +0x56 |
| `KoreoSettings` | KoreoSettings (0x149344A80) | RecordingFolderDataPath +0x20 (set), RecordingRealm +0x30, AutoStartPlayback +0x35 (False) |
| `Replay` | ReplaySettings (0x1496CBA60) | Enable +0x72 (False), BufferSizeInMB +0x48 (800), FramesPerClip +0x68 (20) |
| `ModBuilder` | ModBuilderSettings (0x14962B350) | ModFile +0x20, ModFilePath +0x28, LoadModFromDisk +0x30 (False) |
| `GameAnimation` | GameAnimationSettings (0x1495E53A0) | ClientEnable +0x28 (True), ServerEnable +0x29 (False) |
| `CustomizationSettings` | CustomizationSettings (0x149303380) | ClassesAndPatches +0x30, SelectableFactions +0x40, FactionsAndPatches +0x48, PrimaryWeaponTagGuid +0x68, SoldierMeshDefinitionTagId +0x8C |

Note the mixed naming [dump]: most groups drop the `Settings` suffix (`Game`, `Server`), but
`KoreoSettings`, `DiceAISpawnSettings` and `CustomizationSettings` keep it. A command-line argument has
to use the registered name exactly [inferred].

The command line itself:

- The arguments live in a store at 0x14A05AF40. 0x140C645D0 fills it once from the process command line
  and from a file `commandline.txt` (string 0x1485A7280).
- The file is opened with `CreateFileA("commandline.txt", GENERIC_READ, FILE_SHARE_READ, NULL,
  OPEN_EXISTING, ...)` at 0x140C6462C, a relative path. So it is looked up in the process's working
  directory, not next to the exe [static; the working-directory reading is inferred from the relative path].
- Lookups: 0x140C59240(store, name, default) returns the value; 0x140C59170 returns whether an
  argument is present (its callers test `al`).
- The arguments the exe reads by name itself:

| Argument | Read at | Note |
|---|---|---|
| `forceCrossLaunch` | 0x1404EB5FA | Starts the launch-context path (2.2) |
| `startpoint` | 0x1404EE47F | Same function then looks up `SimulationTime` (0x1404EE786) |
| `mainWindow`, `noBorder`, `noResize`, `noTaskbar`, `alwaysOnTop` | 0x1409B0F85, 0x1409B1827, 0x1409B1868, 0x1409B18AF, 0x1409B18E9 | Window style |
| `instanceName`, `name`, `platform`, `serverInstancePath`, `playtestId`, `production` | 0x1409B2589, 0x1404EC373, 0x1404F3F3E, 0x1404F3FB7, 0x1404EBF90, 0x140F0F741 | |
| `Core.LiveEditingEnable` (default "false") | 0x140C59AB1 | The engine's link to its editor; what it does in retail is unknown |
| `Timeline.RenderFrames`, `RenderFramesTrack.AutoStartRenderFramesTrackGuid` | 0x1453F5987, 0x1421B1A47 | Offline render (2.6) |
| `skipcfg`, `loadPlatformGameCfg` | 0x1454E0670 | Skip, or add, the startup script `Scripts/` + `Game.cfg` |
| `dataPath`, then env `GAME_DATA_DIR` | chunk at 0x1454D9751 | Falls back to the exe's own path |
| `stomp`, `nocoredump`, `CrashDumpPerSessionId`, `Core.EnableDebugMemoryAllocation` | various | Debug |

- No `user.cfg` string exists in the campaign exe, ASCII or UTF-16 [static]. The multiplayer `user.cfg`
  reports do not carry over as such.
- I did not find the generic code that applies `-Group.Field value` arguments to settings groups
  [unknown]. Evidence that it exists: the launcher code takes care to strip `-Game.DefaultLayerInclusion`
  before a restart (2.2), which only makes sense if the engine would apply it [inferred]; and the exe
  reads dotted names such as `Core.LiveEditingEnable` and `Timeline.RenderFrames` from the same store
  [static].
- Settings by text inside the engine: 0x1421AFC70 sets `Render.TimeRegulator` from a string under the
  settings manager's lock (+0x70). Its only callers are in the RenderFramesTrack code (0x1453F4885,
  0x1453F4957). The registration function is 0x1421AF530 and the lookup by name is 0x1421AF850 (called
  with "SimulationTime" at 0x1404EE786) [static].

### 2.2 How the campaign exe starts a level: the launch context (BF6 only)

Flow, all [static]:

1. The start-up function 0x1404EB270 fills the argument store (0x140C645D0), then asks for
   `forceCrossLaunch` (0x1404EB5FA). If it is present, it calls 0x1410F3BE0 with its value.
2. 0x1410F3BE0 builds a `ContentSetup`:
   - `Level` = `Game/GlacierSP/Levels/SP_BootLevel/SP_BootLevel` (0x1485F5C38);
   - `DSubLevel` = the argument's value, or `Game/GlacierSP/Levels/DSUB_SP_Infiltration/DSUB_SP_Infiltration`
     (0x1485F6140) when the value is the text `-forceCrossLaunch` (case-insensitive compare at 0x1410F3D26);
   - `GameMode` = `SinglePlayer0` (0x1485E4DE0); `ContinueFromCheckpoint`; `DeeplinkUrl` = a fixed
     `home?interactableId=...` link (0x1485F60D8).
3. 0x1410F34B0 wraps it as `{ExperienceType, LooseFileOrDigitalOrISOBuild, LaunchContext{ContentSetup},
   SessionInfo}` and saves it as `launchcontext.dbo` in the temp folder (0x1410F1C80, 0x1410F1220:
   GetTempPathW, GetLongPathNameW, CreateDirectoryW; name at 0x1485F5D60).
4. 0x1410F2B80 takes the command line (GetCommandLineA) and removes `-Level `, `-forceCrossLaunch` and
   `-Game.DefaultLayerInclusion` with 0x1410F1D80, which cuts from the match to the next `-`. It appends
   `-launchExperience` and `-dataPath "..."` (0x1410F2D14) and starts the same exe again with
   CreateProcessA (0x1410F2A6E, in 0x1410F2950). The call passes no environment block and no working
   directory, so the new process inherits both (arguments at 0x1410F2A57-0x1410F2A6A).
5. The restarted process finds `-launchExperience` (0x1410F1570, called at 0x1404EAB8A in 0x1404EAB60,
   which the start-up function calls at 0x1404EB410), reads the context and its `ContentSetup`, and
   later its `DSubLevel` and `ContinueFromCheckpoint` keys (0x1411B8BA0, at 0x1411B8C67 and 0x1411B8CE8).

Other facts:

- A second writer, 0x1410F3870, saves a context without `ContentSetup` and restarts the same way
  (callers 0x141A8F480 and 0x1460CD75A) [static]. Which writer a normal start uses is [unknown]. The
  lead saw the first process exit with code 0x1337 and hand over to a second one [lead].
- In a level, `Game.InitialDSubLevel`, `Game.InstallationLevel` and `Game.DefaultLayerInclusion` are set
  and `Game.StartPoint` is empty [dump]. Their texts have not been read (live check 1).
- `SinglePlayerLevels.Levels` holds an array [dump]; by its name, the campaign's level list
  [inferred]. Only the Infiltration DSubLevel appears as a literal in the exe [static].
- `-Level ` is in the strip list, so the engine knows a `-Level <path>` argument [inferred]. But the
  restart strips it, and BF6's GameSettings has no `Level` field [static]. To reach the second process,
  such arguments would have to come from `commandline.txt`, which both processes read from the shared
  working directory [inferred from steps 4 and 2.1].

**What transfers from older Frostbite.** Kyber (SWBF2) loads a campaign level by filling a `LevelSetup`
with `Name`, an inclusion option `GameMode=<mode>`, `InitialDSubLevel` and `InitialStartPoint`, and
posting a load-level message; it also writes `Game.Level` and `Game.DefaultLayerInclusion` [web]. BF6
keeps `InitialDSubLevel`, `StartPoint` and `DefaultLayerInclusion` in `Game` [static], so the DSubLevel
model is the same family [inferred]. The strings `LevelSetup`, `InclusionOptions`, `GameMode=` and
`Levels/FrontEnd/FrontEnd` are absent from the BF6 exe [static]: the BF6 front end and level start go
through the launch context instead.

### 2.3 Levels, sub-worlds and layers

**Older Frostbite [web].**

- VU documents the data model: a level loads its main bundle first, then the game-mode bundle. The
  level's `LevelData` references sub-worlds with `SubWorldReferenceObjectData`. Each carries
  `SubWorldInclusionSettings`: a criterion (for example `GameMode`) and the enabled options.
  `ReferenceObjectData` has an `excluded` flag. `GameSettings` has `level`, `defaultLayerInclusion` and
  `layerInclusionTable`.
- VU mods add or replace content with the `ResourceManager:LoadBundles` hook (edit the bundle list, then
  pass it on) and mount extra superbundles on the `Level:LoadResources` event.
- MapEditor (VU) patches levels in memory as their data loads: `LevelPatcher` marks a level as
  multiplayer, adds a `GameMode` inclusion category with all modes and clears the start points;
  `SequencePatcher` clears a sequence's property tracks and custom tracks; `FastLoad` sets
  `GameTimeSettings.maxSimFps` to 10000 during loading and puts it back afterwards.
- Kyber merges mods into bundles and resources in memory at load time, and can reload a blueprint while
  the game runs (`LiveEditManager`).

**BF6 [static].** Classes for sub-levels: `SubLevelEntity`, `ClientDSubLevelManagerEntity`,
`ServerDSubLevelManagerEntity`, `ServerDSubLevelControlEntity` (GameplayClientServer),
`BeatSubLevelManager` and `SubLevelControlBeat` (ContentBeatsRuntime), `InclusionSettingEntity` and
`SubLevelPreloadEntity` (ExampleGameplayCommon), and 14 ZoneStreamer classes. With `Game.InitialDSubLevel`
and the launch context, this points to a campaign built as one boot level plus a dynamic sub-level per
mission, loaded by mission logic [inferred].

How BF6 campaign levels split environment and mission logic into layers is [unknown]. In the older games,
the gameplay of each mode sits in its own layers, so a level loaded with a different inclusion keeps the
terrain and buildings and drops that gameplay [web, VU data guide; inferred for BF6].

### 2.4 Actors: spawning, looks, weapons

**Older Frostbite [web].**

| Project | How it spawns | Looks and weapons | Notes |
|---|---|---|---|
| VU entity API | `EntityManager:CreateEntity(data, transform)` or `CreateEntitiesFromBlueprint(blueprint, params)` (returns a bus), then `entity:Init(Realm_ClientAndServer, true)` on each; `Destroy()` | n/a | `FireEvent("Name")` and `PropertyChanged("Transform", v)` drive entities. A bad `variationNameHash` can crash. |
| fun-bots (VU) | `PlayerManager:CreatePlayer(name, team, squad)`, an `EntryInput` with `AuthoritativeAiming`, `player:CreateSoldier(blueprint, transform)` (about 3 ms), `player:SpawnSoldierAt(soldier, transform, pose)` (about 17 ms) | `player:SelectUnlockAssets(kit, {appearance}, unlocks)`; `CustomizeSoldierData` with `UnlockWeaponAndSlot` entries (weapon, slot, attachments), `activeSlot`, `removeAllExistingWeapons`, applied with `soldier:ApplyCustomization(data)` | A code comment notes `CreatePlayer` crashes a team-deathmatch server with no real player. |
| Kyber (SWBF2) | Native: `EntityCreationInfo` constructor, `DataContext` on a bus, `EntityFactory::internalCreateEntity`, then `Init`, on the root sub-level's entity bus (`m_rootLevel->m_rootEntityBus`). Its Lua "Create" spawns a data container at the camera. | Properties written with a property writer keyed by field-name hash | Fixed addresses for one SWBF2 build; they do not transfer. |
| MapEditor (VU) | `CreateEntitiesFromBlueprint` with `EntityCreationParams`, `Init`, enable, destroy; saves projects that LevelLoaderGen turns into bundles | n/a | Has its own free camera. |
| BF6 Portal (multiplayer) | `SpawnAIFromAISpawner(spawner, class, name, team)`; `SpawnObject(RuntimeSpawn_*, pos, rot, scale)` from about 1,470 prefabs including AI spawners, waypoint paths and firing-range props; `Teleport(player, pos, facing)` | `AddEquipment(player, weapon, package)` | Server-side TypeScript. None of these names are in the campaign exe [static]. |

**BF6 [static].**

- Characters: `ClientBaseCharacterEntity` (1152 bytes), `ServerBaseCharacterEntity` and their spawners,
  `ClientBaseCharacterMeshComponent` (CharactersRuntime); `ClientActorEntity` (816 bytes) and
  `ServerActorEntity` (ExampleGameplay).
- Spawning: `DynamicContentSpawnEntity`, `DynamicContentSpawnManager`, `DSBlueprintSpawnEntityBase`,
  `ServerDSBlueprintSpawnEntity`, `DSBundleManager` (DynamicSpawning); `BlueprintSpawnEntity`
  (ExampleGameplayCommon).
- Cinematic control: `ServerCinematicControllable` (ClassInfo 0x1492DBD40) [static]. By its name, the
  piece that lets a cutscene take over a soldier [inferred]. The lead found the visibility byte a
  cutscene broker writes at entity +0x13C [lead].
- Portal's runtime is present: 31 BFModBuilder classes (`BFModBuilderAutoPlayersPlugin`,
  `BFModBuilderSpawnPlugin`, `BFModBuilderSpatialPlugin`, JS and Lua plugins,
  `ClientBFModBuilderCameraEntity`), 10 ModBuilder classes and `ModBuilderSettings` [static]. Whether any
  of it runs in the campaign is [unknown]; `ModBuilder.LoadModFromDisk` is False [dump].
- AutoPlayers, the engine's bot framework, is present with 74 settings, among them `SPEnabled`
  (False), `RunScript`, `ControlConnectionlessPlayers` and a "mimic telemetry" mode that makes bots
  follow recorded player telemetry [static][dump]. Kyber's SDK lists the same framework in SWBF2 with
  Move, Follow, Defend, Attack, Interact and Action objectives [web].
- Looks: `CustomizationSettings` holds class, faction and patch tables and `SoldierMeshDefinitionTagId`
  [dump]. How campaign NPCs get their model and weapons is [unknown].

### 2.5 Animation

**Older Frostbite [web].** I found no public tool that plays a chosen animation on a Frostbite
character. VU documents the ANT types (for example `AntAnimationSetAsset`) but no mod uses them for
playback. EA's talks cover Frostbite's cinematic tools (GDC 2019), motion-matched interactions
(GDC 2021) and motion matching at EA (GDC Animation Summit); I read only their abstracts.

**BF6 [static].**

| Path | Classes | Note |
|---|---|---|
| Cutscene characters | `CommonSequenceCharacterEntity`, `ClientSequenceCharacterEntity` (480 bytes), `ServerSequenceCharacterEntity`, `CommonSequenceCharacterMMChannelWriter`, `SequencePlaybackTrack` (CriterionSequences) | Likely how cutscenes animate characters [inferred] |
| Timeline tracks | `AnimationPoseTrack`, `ANTBoneAnimationTrack`, `ProxyAnimatableEntityTrack` (GameplayTimeline); strings for `PhysicalCameraTrack`, `LookAtLayerTrack`, `LightTrack`, `LinkedMasterTimelineTrack` near 0x1489E10F0 | The lead found the timeline running in a level (178 TimelineEntity) [lead] |
| Clip entities | `FbClipAssetEntity`, `FbClipAssetClientEntity`, `FbClipAssetServerEntity`, `FbClipAssetLayer`, `FbClipAssetTrack` (NativeAnimation); `FbAclCompressedClipData` | Plays a clip asset; layer and track forms [inferred from names] |
| MotionMachine | 48 classes, including `PlayMotionMachineExternalStateEntity`, `MotionMachineRecordingTrack`, `MotionMachineRootMotionTrack` | The lead's GOAP `PlayExternalState` lead (0x141519770) fits here [lead] |
| ANT state | `Client/ServerAntAnimatableEntity`, `Client/ServerWriteAntGameStateEntity`, `ReadAntGameStateEntity`, `ClientAntEventEntity` | Writing ANT game state steers a character's existing state machine [inferred] |
| Emotes | `ClientSoldierEmoteComponent` (408 bytes, ClassInfo 0x1492B6570) | A ready-made "play this animation on this soldier" component, if active in the campaign [inferred] |

`GameAnimation.ServerEnable` is False and `ClientEnable` True in a level [dump]. So animation is
evaluated on the client in the campaign, and any playback work should act on client-side animatables
[inferred].

### 2.6 Recording, replay and frame rendering

**Older Frostbite [web].** fun-bots records bot paths by having a person walk them: the editor adds a
node every set time and distance, takes the speed from the input and pose (normal, sprint, crouch,
prone), flags jumps, and adds wait time while the secondary weapon is held. Free-camera and cinematic
tools exist for BF3 and BF4 (HattiWatti) and SWBF2 (OpenGameCamera: free camera, time freeze, depth of
field, hide UI). No public tool does a fixed-step offline render in Frostbite.

**BF6 [static].**

Render frames, the engine's own offline render:

- Classes `RenderFramesTrack` (ClassInfo 0x1496EEE10), `ClientRenderFramesTrack` (0x1496EEC30) and
  `ServerRenderFramesTrack` (GameplayTimeline).
- The constructor 0x1453F5900 (table 0x1489E0808) reads `-Timeline.RenderFrames`. If it is `1` and the
  track's GUID equals `-RenderFramesTrack.AutoStartRenderFramesTrackGuid` (parsed in 0x1421B19F0), the
  track starts by itself.
- The event handler 0x1453F47A0, on the track's start event, sets `Render.TimeRegulator` to
  `"renderframes"` (0x1489E1188) through 0x1421AFC70 and changes a mode on the object at
  [0x149245C58] (old value kept at 0x149909548). On its stop events it restores both, and if the owner
  asks, sends "Shutdown" and quits the game.
- 0x1453F52B0 reads `RenderFramesTrack.DesiredFps` and builds a file path; 0x1453F5780 names a render
  pass `ScreenshotRenderPass_`. So frames are written as images at a set rate [inferred].
- Also present: `ScreenshotCaptureEntity` (WorldSim), the MovieEncoding module and a `Movie` settings
  group, `Demo.TakeScreenshotOnFrame`.

Recorders:

| System | Evidence | What it is, as far as known |
|---|---|---|
| Sequence recorder | `SequenceRecordingSession` (ClassInfo 0x1494E7D40), `SequenceRecordingPlayback`, `SequenceRecorderInterfaceEntity`, `SequenceRecorderDataProvider`, `MotionMachineSequenceRecorderTrack`, `Client/ServerSequenceRecorderGhost`, `RecordingStreamResource` [static] | Records characters into a sequence and plays it back [inferred] |
| Koreo | `KoreoEntity`, `ClientInputPlayback`, `ServerInputPlayback` (BFScenarioCreator); `KoreoSettings.RecordingFolderDataPath` set in a level [static][dump] | Input recording and playback for scripted scenarios [inferred] |
| Input and vehicle tracks | `ServerRecordEntryInputTrack`, `ServerRecordVehicleTrack`, `DiceAnimationRecordingTrack`, `MotionMachineRecordingTrack` [static] | Timeline tracks that record [inferred] |
| Demo | `Demo` group: record and playback file names, time demo, looping [static][dump] | Frostbite's network demo recorder; unknown in the campaign |
| Replay | `Replay` group with `Enable` False and an 800 MB buffer [dump] | A clip-based replay recorder; purpose unknown |
| Scripted runs | `LicenseeGame.ScriptedPlaythrough` +0x4D, `ScriptedFlythrough` +0x54 [static] | Automated playthrough and camera fly-through for testing [inferred] |

### 2.7 Paths and AI orders

**Older Frostbite [web].**

- fun-bots moves bots by setting input levels each tick: `EIAThrottle`, `EIAStrafe`, `EIASprint`,
  `EIAJump`, `EIAFire`, plus `soldier:SetPose(...)`. The soldier's own locomotion then plays the right
  walk, run and transition animations. Paths are the recorded traces of 2.6.
- SWBF2 (Kyber's SDK): NavPower pathfinding (`ServerNavPowerSystemEntity`, `GotoPosSpec`, `PathSpec`),
  `MoverFollowWaypointsEntityData`, `WaypointsShapeData`, `FollowWaypointsEntityBaseData`.
- BF6 Portal shows what the BF6 engine branch can do for AI:

| Portal function | Meaning |
|---|---|
| `AIMoveToBehavior(player, pos)`, `AIValidatedMoveToBehavior` ("valid position on navmesh"), `AILOSMoveToBehavior` | Walk to a point |
| `AIWaypointIdleBehavior(player, WaypointPath)`, `GetWaypointPath(id)`, events `OnAIWaypointIdleSucceeded/Failed` | Follow a placed waypoint path |
| `AIDefendPositionBehavior(player, pos, min, max)`, `AIIdleBehavior`, `AIBattlefieldBehavior` | Hold, idle, normal combat |
| `AISetMoveSpeed(player, MoveSpeed)` with `Walk`, `Run`, `Sprint`, `Patrol`, `InvestigateWalk`, `InvestigateSlowWalk`, `InvestigateRun` | Gait |
| `AISetStance(player, Stand/Crouch/Prone)`, `AISetFocusPoint(player, pos, isTarget)`, `AISetTarget` | Pose and look |
| `SetAiInput(player, AiInput, duration)` with Crouch, Jump, Prone, Reload, Sprint, Strafe, weapon selects | Direct input |
| `AIEnableShooting`, `AIEnableTargeting`, `AIForceFire` | Combat switches |

**BF6 [static].** DiceAI (203 classes), Goap (16, including `BrainComponent`), AICommander (36),
DicePathfinding (`ServerNavmeshGeneratorEntity`, `DicePathlinkEntity`, `DiceObstacleEntity`), Pathfinding
(`PathSpec`), AutoPlayers (`AutoPlayerObjectiveType`). `PathfindingDebugSettings.ReplayMode` (+0x30)
exists. The lead noted, untried, a brain event path: a Pause event (hash 0x0DD8DDF7) sent to 0x1437AA230
[lead]. The
Portal behaviours most likely wrap these same DiceAI and AutoPlayers pieces [inferred]; their campaign
entry points are not found yet [unknown].

### 2.8 Free cameras and cinematic tools (prior art)

The plugin already has a working free camera on the engine's own `FreeCamera` [lead]. Prior art adds
little: OpenGameCamera (SWBF2) and HattiWatti's tools (BF3, BF4) give free camera, time freeze, depth of
field and UI hiding, which the plugin already does or has leads for [web]. BF6 also has
`ClientBFModBuilderCameraEntity` and `LicenseeGame.ScriptedFlythrough` [static]. The first probably backs
Portal's camera modes (first person, third person, fixed, free) [web][inferred].

## 3. Routes, ranked

| Rank | Topic | Route | Crash risk | Effort | First experiment |
|---|---|---|---|---|---|
| 1 | Loader | `-forceCrossLaunch <DSubLevel path>` | Low | Low | The user starts the exe with the Infiltration path (live check 4) |
| 2 | Loader | Settings at launch: `-Group.Field value`, and `commandline.txt` in a chosen working directory | Low | Low | `-BFUI.LoadingMoviesEnabled false`, then read it back (live check 3) |
| 3 | Empty maps | `Server.IsAiEnabled` off, at run time and before a mission loads; hide what is left | Low | Low | Live checks 5 and 8 |
| 4 | Record mode | Record in the plugin while the user plays in first person | Low | Medium | Ten seconds at 60 Hz, played back as a camera path |
| 5 | Empty maps | Change layer inclusion before a mission loads | Medium | Medium | Read the current values (live check 1), then change them at the menu |
| 6 | Render | Engine `RenderFramesTrack` and `Render.TimeRegulator` | Medium | Medium | Static: list the regulator modes; live check 6 |
| 7 | Paths | Order borrowed soldiers through the campaign AI (move-to, waypoints) | Medium | High | Static: find the move-to behaviour in DiceAI/AutoPlayers |
| 8 | Paths | Drive a soldier's input along a plugin path (fun-bots style) | Medium | Medium-high | Find an AI player's per-tick input block live |
| 9 | Actors | AutoPlayers in the campaign (`SPEnabled`) as spawned, steerable soldiers | Unknown | High | Static: what `SPEnabled` and `RunScript` gate |
| 10 | Animation | Cutscene path, MotionMachine external state or emote component | High | High | Census during a cutscene (live check 7) |
| 11 | Actors | Spawn through the level's spawners or the entity factory (VU/Kyber pattern) | High | High | Census of spawners (live check 7), then find their spawn code |
| 12 | Loader | Switch missions in game through the DSubLevel manager | High | High | Static: the events `ServerDSubLevelControlEntity` takes |

### Route 1. Mission loader with `-forceCrossLaunch`

- **How.** A small launcher starts `<install>\SP\bf6.exe -forceCrossLaunch <DSubLevel path>`. The exe
  writes a launch context (boot level, that DSubLevel, game mode `SinglePlayer0`) and restarts itself
  into it. The plugin attaches afterwards as today. No file in the install changes. A mission list for
  the launcher can come from `SinglePlayerLevels.Levels` (live check 2).
- **Known.** The whole write-and-restart path [static, 2.2].
- **Unknown.** Whether the restarted game skips the menu and checkpoint screens; how a bare
  `-forceCrossLaunch` (no value) is read; the other missions' DSubLevel names; whether a direct start
  of the exe behaves like the user's usual start.
- **Risk.** Low: it only starts the game. The user starts the game; this is for when they agree.
- **First experiment.** Live check 4.

### Route 2. Settings at launch

- **How.** Pass `-Group.Field value` on the command line for start-up settings: loading movies off
  (`-BFUI.LoadingMoviesEnabled false`), and later anything that must be set before a level loads.
  Arguments that the restart strips (`-Game.DefaultLayerInclusion`, `-Level`) can only reach the
  restarted process through a `commandline.txt` in the working directory, which the launcher chooses and
  the child inherits [static 2.1, 2.2; inferred].
- **Caution.** Do not put `-forceCrossLaunch` in `commandline.txt`: the restarted process would read it
  again and might restart again [inferred].
- **Known.** The argument store and the file read [static]. **Unknown.** The generic applier, the value
  syntax for booleans (`false` or `0`).
- **First experiment.** Live check 3.
- Also free: `-noBorder`, `-noResize`, `-noTaskbar`, `-alwaysOnTop` [static]. The plugin already makes
  the window borderless itself, so these matter only if they are cleaner [inferred].
- MapEditor's load trick (raise `maxSimFps` while loading) is cheap to try: `SimulationTime.MaxSimFps` is
  30 in a level [dump; web for the trick]. Whether loading in BF6 is tick-bound is [unknown].

### Route 3. Empty maps through the AI switch

- **How.** Turn `Server.IsAiEnabled` (+0x157) off, ideally at the main menu before a mission loads, then
  hide any soldiers that still spawn (the plugin already can) and freeze or stop what remains.
- **Known.** The field exists and is True in a level [static][dump]. **Unknown.** Whether it is read at
  run time, at load, or only by multiplayer code; whether mission scripts stall or break without AI.
- **Risk.** Low for the write; medium for the mission state that follows.
- **First experiment.** Live checks 5 and 8.

### Route 4. Record mode in the plugin

- **How.** The user plays in first person with the director's interface hidden. Each frame the plugin
  stores the time, the player soldier's transform (+0x13F0 rows, position +0x1420) and the view
  (`EvaluatedCamera` +0x50, position +0x80) [lead]. The recording becomes camera keys and an actor path on
  the timeline. This is the fun-bots trace method, done in the plugin [web; inferred].
- **Known.** Every value needed is already read live [lead]. **Unknown.** The user has said first person
  is for a later discussion; record mode needs it back.
- **Risk.** Low. **First experiment.** Ten seconds at 60 Hz saved to a file and played back as a camera
  path.
- Engine recorders (sequence recorder, Koreo, demo, replay) could also record animation, but each is a
  developer tool of unknown state in a retail build [static; inferred]. Keep them as research.

### Route 5. Empty maps through layer inclusion

- **How.** Before a mission's DSubLevel loads, change `Game.DefaultLayerInclusion` (+0x70) or
  `Entity.SublevelInclusionOverride` (+0x30) so the mission's gameplay layers are not included. This is
  how VU and Kyber pick a mode's layers [web].
- **Known.** The fields [static] and that they are set in a level [dump]. **Unknown.** Their text and
  format; how campaign layers are split; whether the plugin can write a string field safely.
- **Risk.** Medium: a level may fail to load. **First experiment.** Live check 1 for the current values,
  then one change at the menu with the user's go-ahead.

### Route 6. Engine frame rendering

- **How.** Make the engine run its fixed-step `renderframes` regulator while the director's film plays,
  and either let the engine's screenshot pass write the frames or keep the plugin's own frame capture.
  This is the engine's version of MGSV Director's frame-by-frame render. The simpler lever, not yet
  tried, is `SimulationTime.ForceDeltaTime` (+0x38, -1 in a level) [lead][dump].
- **Known.** The switch path in 2.6 [static]. **Unknown.** What `Render.TimeRegulator` holds, which
  modes exist, whether calling 0x1421AFC70 from the plugin is safe, where frames would go.
- **Risk.** Medium (a call into the engine). **First experiment.** Static: follow 0x1421AFC70 into the
  regulator table to list its modes; live check 6.

### Routes 7 and 8. Actor paths and AI orders

- **Route 7.** Use the game's own AI: give a borrowed soldier (later a spawned one) a move-to or
  waypoint order, with speed (walk, run, sprint) and stance. Portal's list (2.7) is the map of what to
  look for. Result: navmesh-aware movement with the game's own animations. Unknown: the campaign entry
  points; whether a mission's brain overrides an outside order. Risk medium, effort high.
- **Route 8.** Drive the soldier's input like fun-bots: each tick, write throttle, strafe, sprint and
  stance toward the next point of a plugin path (an RTS-style queue of points, smoothed with the
  plugin's spline code). The soldier's own locomotion plays the walk and transition animations. Each AI
  soldier has its own player object [lead], so there should be an input block to override after the AI
  writes it [inferred]. Risk medium, effort medium-high. First experiment: diff an AI player's memory
  across ticks while it walks, to find that block.
- The fallback, setting the transform each frame along the path, works but slides the feet [inferred].

### Route 9. AutoPlayers in the campaign

- **How.** The engine's bot framework spawns full soldiers that log in as players and can be given
  objectives; its mimic-telemetry mode makes them follow recorded tracks [static][dump][web for SWBF2].
  If `SPEnabled` lets it run in the campaign, it would give spawned, steerable actors with real looks
  and weapons.
- **Unknown.** Everything about its campaign behaviour; what `RunScript` expects. **Risk.** Unknown.
  **First experiment.** Static: find the code that reads `SPEnabled` (+0xE6) and `RunScript` (+0x20).

### Route 10. Animation on actors

- **How, three candidates.** (a) The cutscene path: a sequence character driven by clip or pose tracks.
  (b) MotionMachine external state (`PlayMotionMachineExternalStateEntity`; the lead's GOAP
  `PlayExternalState` at 0x141519770). (c) The emote component on soldiers.
- **Known.** The classes [static]; client-side animation in the campaign [dump]; about 750 clip assets
  found in memory with their paths [lead]. **Unknown.** Which path cutscenes use; how to hand any of them
  a clip of our choice. No public prior art [web].
- **Risk.** High. **First experiment.** Live check 7 during a cutscene, to see which entities animate
  the characters.

### Route 11. Spawning actors

- **How.** Either fire the level's own spawners (`ServerDSBlueprintSpawnEntity`, `BlueprintSpawnEntity`,
  `DynamicContentSpawnEntity`, AI spawners) with a soldier blueprint, or create the blueprint the Kyber
  way: creation info, data context, factory create, init on the root bus [web for the pattern].
- **Known.** The classes [static]; the Kyber call order [web]. **Unknown.** Every BF6 address; the
  soldier blueprints; what a spawned soldier needs (player, controller, AI brain) to stand and animate.
- **Risk.** High (crashes are likely while learning). **First experiment.** Live check 7 for which
  spawners exist in a mission, then a static look at the spawn event handler of the one found.

### Route 12. Switching missions in the game

- **How.** Ask the DSubLevel manager to unload the current mission and load another, as mission logic
  does. **Unknown.** Everything. **Risk.** High. Route 1 covers the need with a restart.

## 4. Live checks for the lead

In priority order. All are reads unless marked. Group names are the registered names from the dump;
confirm with `setting list` if one fails. Heap values from the dump are from another run and will differ.

1. **Level strings.** `setting get Game InitialDSubLevel`, `setting get Game DefaultLayerInclusion`,
   `setting get Game InstallationLevel`, `setting get Game StartPoint`. If a pointer comes back, read it
   with `str <pointer>`.
   Expect: `InitialDSubLevel` = `Game/GlacierSP/Levels/DSUB_SP_<mission>/DSUB_SP_<mission>` for the mission
   being played; `DefaultLayerInclusion` in a `GameMode=...` form naming `SinglePlayer0`;
   `InstallationLevel` = the boot level path; `StartPoint` empty.
   Confirms the boot-level-plus-DSubLevel model and gives the inclusion syntax. Refuted if
   `InitialDSubLevel` is empty or not a DSUB path.
2. **Campaign level list.** `setting get SinglePlayerLevels Levels` gives an array pointer A. Read the
   count with `r <A-4> 4` (Frostbite arrays keep a u32 count just before the data [inferred]) and the
   first entries with `r <A> 0x80`; `str` each pointer, or `q` then `str` if entries are objects.
   Expect: one entry per mission, naming level or DSubLevel paths. That is the loader's mission list.
3. **Do `-Group.Field value` arguments work?** (Needs a game start; the user starts it.) Start
   `<install>\SP\bf6.exe -BFUI.LoadingMoviesEnabled false`, attach, `setting get BFUI LoadingMoviesEnabled`.
   Expect False (it is True by default [dump]). If True, try the value `0`. Still True means the
   convention does not reach this group, or the restart lost the argument.
4. **Mission launch.** (Needs a game start; the user starts it.) Start
   `<install>\SP\bf6.exe -forceCrossLaunch Game/GlacierSP/Levels/DSUB_SP_Infiltration/DSUB_SP_Infiltration`.
   Expect: a second process starts and goes straight into that mission, and `setting get Game
   InitialDSubLevel` reads the Infiltration path. Refuted if the main menu comes up as usual. Then repeat
   with another path from check 2. Note: this overwrites `launchcontext.dbo` in the temp folder.
5. **AI switch at run time.** `setting get Server IsAiEnabled` (expect True). Then, with the user's OK
   because it changes the game: world running, `actor soldiers` twice five seconds apart, `setting set
   Server IsAiEnabled 0`, `actor soldiers` twice again, then `setting restore`.
   Expect, if it works: NPCs stop moving and firing, or despawn. No change means the flag is read only at
   load: go to check 8.
6. **Render-frames state.** `q 0x1496EECD0` and `q 0x1496EECD8`. If non-zero, `str <value with the low
   two bits cleared>`. The render-frames stop path compares these two (0x1453F4936) before restoring the
   regulator [static]; what they hold is a guess [inferred]. Expect a regulator name or an empty string.
   A readable name tells us the regulator's text form.
7. **Census, in play and during a cutscene.** ClassInfos found in the file: `ClientSoldierEmoteComponent`
   0x1492B6570, `ServerCinematicControllable` 0x1492DBD40, `SequenceRecordingSession` 0x1494E7D40,
   `ClientRenderFramesTrack` 0x1496EEC30, `RenderFramesTrack` 0x1496EEE10. For the others, find the
   ClassInfo whose first qword is the type record: `find <hex> 8 8` with
   `ClientSequenceCharacterEntity` `60dbc74a01000000`, `ServerSequenceCharacterEntity` `20d3c74a01000000`,
   `FbClipAssetClientEntity` `1098b94a01000000`, `PlayMotionMachineExternalStateEntity`
   `b03bba4a01000000`, `ServerDSBlueprintSpawnEntity` `202ac14a01000000`, `BlueprintSpawnEntity`
   `7035d34a01000000`, `DynamicContentSpawnEntity` `1028c14a01000000`, `KoreoEntity` `308aca4a01000000`,
   `ServerDSubLevelManagerEntity` `40b3bd4a01000000`, `SubLevelEntity` `f0cebf4a01000000`,
   `ClientBaseCharacterEntity` `90bdc84a01000000`, `ClientActorEntity` `8063d34a01000000`. Then
   `q <ClassInfo>+0x78` for the instance list, or `census`.
   Expect: sequence characters and clip entities during cutscenes only; a DSubLevel manager in every
   level; some spawner entities in missions; no Koreo entities or recording sessions. The cutscene result
   picks the animation route.
8. **AI switch before a mission loads.** (Changes the game; user's OK.) With the plugin attached at the
   main menu: `setting set Server IsAiEnabled 0`, start a mission, `actor soldiers`, then `setting
   restore`. Expect, if it gates spawning: no AI soldiers in the mission. Refuted if the usual count
   appears.
9. **Koreo path.** `setting get KoreoSettings RecordingFolderDataPath`, then `str`. Expect a data path.
   It shows Koreo is configured in the retail build.
10. **Fast load (MapEditor trick).** (Changes the game; user's OK.) Right before a mission load, `setting
    set SimulationTime MaxSimFps 10000`; time the load; then `setting set SimulationTime MaxSimFps 30`.
    Compare with a normal load. Expect a shorter load only if loading is tick-bound.

## 5. Open questions

1. Does the restarted process honour `ContentSetup.DSubLevel` and skip the menu? How is a bare
   `-forceCrossLaunch` read?
2. Where is the generic `-Group.Field value` applier, and does it run in the restarted process?
3. Does a `commandline.txt` in the working directory reach both processes, and does it override the
   launch context?
4. What are the campaign's DSubLevel names? Only Infiltration is a literal in the exe.
5. Is `Server.IsAiEnabled` read at run time, at load, or not at all in the campaign?
6. How are campaign levels split into layers, and which inclusion criteria exist besides the game mode?
7. Does `RenderFramesTrack` work in retail, which `Render.TimeRegulator` modes exist, and where do frames
   go?
8. Do AutoPlayers (`SPEnabled`, `RunScript`, mimic telemetry) or the BFModBuilder runtime work in the
   campaign exe?
9. Which entity spawns campaign NPCs, and with which blueprint?
10. Which path animates characters in cutscenes, and can it be handed a chosen clip?
11. Is `ClientSoldierEmoteComponent` live on campaign soldiers?
12. What does `Core.LiveEditingEnable` do in a retail build?
13. Clip paths include `Animations/Kingston/...` [lead]. Kingston is reported as BF2042's codename, but I
    did not keep a primary source [unknown]. Is the content shared with another game?

## 6. Sources

### Web

Venice Unleashed (Battlefield 3):

- Entities guide: https://docs.veniceunleashed.net/vext/guides/entities
- Data guide (bundles, sub-worlds): https://docs.veniceunleashed.net/vext/guides/data/
- Custom content guide (LoadBundles, superbundles): https://docs.veniceunleashed.net/vext/guides/custom-content
- Types: https://docs.veniceunleashed.net/vext/ref/fb/gamesettings,
  https://docs.veniceunleashed.net/vext/ref/fb/subworldinclusionsetting,
  https://docs.veniceunleashed.net/vext/ref/fb/subworldinclusioncriterion,
  https://docs.veniceunleashed.net/vext/ref/fb/referenceobjectdata,
  https://docs.veniceunleashed.net/vext/ref/fb/gametimesettings,
  https://docs.veniceunleashed.net/vext/ref/fb/antanimationsetasset
- Server API: https://docs.veniceunleashed.net/vext/ref/server/library/playermanager,
  https://docs.veniceunleashed.net/vext/ref/server/type/player,
  https://docs.veniceunleashed.net/vext/ref/server/hook/entityfactory_createfromblueprint
- Events and hooks: https://docs.veniceunleashed.net/vext/ref/shared/event,
  https://docs.veniceunleashed.net/vext/ref/shared/hook
- fun-bots: https://github.com/Joe91/fun-bots (BotManager.lua, BotSpawner.lua, BotMovement.lua,
  NodeEditor.lua) and https://github.com/Joe91/fun-bots/wiki/Traces
- MapEditor: https://github.com/BF3RM/MapEditor (LevelPatcher.lua, SequencePatcher.lua, FastLoad.lua,
  GameObjectManager.lua, Freecam.lua); LevelLoaderGen: https://github.com/BF3RM/LevelLoaderGen

Kyber (Star Wars Battlefront II):

- https://github.com/ArmchairDevelopers/Kyber (Server.cpp, Client.cpp, Settings.cpp,
  NativeEntityManager.cpp, LuaEntityManager.cpp, LiveEditManager.cpp, SDK headers)
- Open-sourced in January 2026:
  https://www.gamingonlinux.com/2026/01/star-wars-battlefront-ii-private-server-and-mod-launcher-kyber-goes-open-source

Frosty and data paths:

- https://github.com/CadeEvs/FrostyToolsuite (game profiles; the mod executor's `-dataPath`)
- https://github.com/Dyvinia/FrostyFix
- BF6 failing to start with a leftover data path:
  https://forums.ea.com/discussions/battlefield-6-technical-issues-en/bf6-potential-launch-fix-frostyfix-disable-mods/12806927

Command line and config files:

- https://forums.ea.com/discussions/star-wars-battlefront-2-en/frame-limiter-command-doesnt-work-for-me/10675230
- https://forums.ea.com/discussions/need-for-speed-franchise-discussion-en/command-line-augment-gametime-maxsimfps-33/9343960
- https://forums.ea.com/discussions/dragon-age-franchise-discussion-en/default-values-for-launch-parameters/7558809
- https://forums.ea.com/discussions/battlefield-2042-general-discussion-en/this-game-needs-an-fps-limiter/7131253
- BF6 `user.cfg`:
  https://forums.ea.com/discussions/battlefield-6-technical-issues-en/valid-game-console-commands-do-not-apply-through-user-cfg/13668511
  and https://forums.ea.com/discussions/battlefield-6-technical-issues-en/battlefield-6-%e2%80%93-raw-core-user-cfg-v2-6-fixes-fps-drops--stutter/12914570

Battlefield 6 Portal:

- https://www.ea.com/games/battlefield/battlefield-6/news/portal-101-advanced-creations
- Type definitions, bf6-portal-mod-types 4.3.0 (index.d.ts, enums.d.ts, types.d.ts):
  https://cdn.jsdelivr.net/npm/bf6-portal-mod-types@4.3.0/

Cameras and cinematics:

- https://github.com/coltonon/OpenGameCamera
- https://mp1st.com/features/inside-battlefield-community-pt-2-hattiwatti-guy-cinematic-tools
- GDC 2019, Frostbite's cinematics tools: https://gdcvault.com/play/1025811/Tools-Tutorial-Day-9-Things
- GDC 2021, motion-matched interactions: https://www.gdcvault.com/play/1027465/Animation-Summit-Environmental-and-Motion
- GDC Animation Summit, motion matching at EA: https://gdcvault.com/play/1028821/Animation-Summit-Motion-Matching-at

### Static references (campaign exe 1.0.387.51411)

| Address | What |
|---|---|
| 0x1404EB270 | Start-up function; `forceCrossLaunch` lookup at 0x1404EB5FA, call at 0x1404EB607 |
| 0x1410F3BE0 | Builds `ContentSetup` (Level, DSubLevel, GameMode, ContinueFromCheckpoint, DeeplinkUrl) |
| 0x1410F34B0, 0x1410F3870 | Launch-context writers (with and without `ContentSetup`) |
| 0x1410F1C80, 0x1410F1220 | Save `launchcontext.dbo` to the temp folder |
| 0x1410F2B80, 0x1410F1D80 | Strip `-Level `, `-forceCrossLaunch`, `-Game.DefaultLayerInclusion` |
| 0x1410F2D14, 0x1410F2950 | Append `-launchExperience`, `-dataPath`; CreateProcessA at 0x1410F2A6E |
| 0x1404EAB60, 0x1410F1570 | Read the context in the restarted process |
| 0x1411B8BA0 | Reads `DSubLevel` and `ContinueFromCheckpoint` from the context |
| 0x140C645D0 | Fills the argument store; opens `commandline.txt` (relative path) at 0x140C6462C |
| 0x14A05AF40 | Argument store |
| 0x140C59240, 0x140C59170 | Argument lookups |
| 0x1404EE47F | `startpoint` lookup |
| 0x1454E0670 | `skipcfg`, `loadPlatformGameCfg`, `Scripts/Game.cfg` |
| 0x1454D9751 | `dataPath`, `GAME_DATA_DIR` |
| 0x1421AF530, 0x1421AF850 | Settings registration and lookup by name |
| 0x1421AFC70 | Sets `Render.TimeRegulator` from text |
| 0x1453F5900, 0x1453F47A0, 0x1453F52B0, 0x1453F5780 | RenderFramesTrack: auto-start, start/stop, frame rate and path, screenshot pass |
| 0x1485F5C38, 0x1485F6140, 0x1485E4DE0 | Boot level, Infiltration DSubLevel, `SinglePlayer0` |
| 0x1489E1188, 0x1489E11B0 | `renderframes`, `Render.TimeRegulator` |
| 0x1492B6570, 0x1492DBD40, 0x1494E7D40, 0x1496EEC30, 0x1496EEE10 | ClassInfos: emote component, cinematic controllable, sequence recording session, client and base render-frames tracks |

Class names are from the exe's runtime type list (`re\type_names.txt`, `re\typemap.json`). Settings
offsets are from `re\settings_dump.txt`; live values are from the lead's settings dump of 2026-12-06.
