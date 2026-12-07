# Frostbite cinematics, the BF6 campaign, start-up and replay history

Research note for BF6 Director. Topic: `web-cinematics-campaign`. Date: 2026-12-06.
Target: the campaign executable `SP\bf6.exe`, version 1.0.387.51411.

This note covers web research in four parts. Each part is checked against the names in the
executable. Nothing here was read from the running game for this note. No file in the install
was changed; the install was only listed by name.

Why it was asked: the user wants to discuss how to build five things.

- Empty stand-alone maps for directing: no NPCs, no missions.
- A loader that starts the game straight into what the director needs.
- A record mode: move in first person with the editor hidden, so the timeline and camera paths
  get real time instead of frozen time.
- Pathfinding for placed actors: give them a walk, queue their path like an RTS game, with
  smooth transitions.
- Actors, the most important part: any NPC model playing any of the game's animations, on any
  map, with any weapon.

## Evidence tags

| Tag | Meaning |
|---|---|
| [static] | Read from the campaign executable, or from files made from it: `re\type_names.txt`, `re\typemap.json`, `re\settings_dump.txt`. Addresses are virtual addresses (VA). The image has no ASLR, so a VA is also the run-time address. |
| [earlier-live] | Seen in the running game in an earlier session: the project notes, or the plugin's settings dump `build\live\settings-level-full.txt`. Not re-checked for this note. |
| [web] | A public source. The URL is in section 6. |
| [inferred] | My reading of the above. Not tested. |
| [unknown] | Looked for and not found. |

Scope marks: **BF6** = about Battlefield 6 itself. **older** = an older Frostbite game.
**EA** = tech shared across EA studios.

## 1. Question and short answer

**Question.** What do public sources and the executable say about:

1. the animation and cinematic tech BF6 runs on;
2. the campaign's missions, places and code names, and how a mission is picked;
3. launch options, config files, intro videos and shader compilation;
4. replay, theater, photo and spectator modes in Frostbite games?

And what does each part mean for actors, a loader and a record mode?

**Short answer.**

| Topic | Answer | Confidence |
|---|---|---|
| Actors | The classes the campaign's cutscenes and scripted moments use to make a character play a mocap clip are in the executable: ANT, MotionMachine with "external state" playback, clip-asset entities, and Criterion's sequence characters on Frostbite's timeline [static]. No public document describes any of it [unknown]. Most promising: learn the cutscene path by watching a real cutscene with table probes, then reuse its "play" door on a soldier (Route 3). | Medium that the machinery is there and reachable. Low on effort and safety. |
| Loader | The campaign is one level, `GLA_SP_Campaign`, entered through a small `SP_BootLevel`. Missions are dynamic sublevels ("DSub") [static, inferred]. The executable has a developer cross-launch: `-forceCrossLaunch [<DSub path>]` fills a launch context (Level = SP_BootLevel, DSubLevel = the path or `DSUB_SP_Infiltration`, GameMode = `SinglePlayer0`) and starts the executable again [static; flow inferred]. It also handles the argument `-Game.DefaultLayerInclusion` [static], so the Frostbite `-Group.Field value` argument form is most likely alive in this build [inferred]. | Medium. Untested. A test needs a launch, and only the user approves launches. |
| Record mode | No Frostbite game shipped a gameplay recorder for players. BF3's "Battlerecorder" was cut [web]. BF4, BF1 and BF6 (Season 4, multiplayer only) have live spectator cameras, not recorders [web]. The executable holds several recorders: Koreo input record and playback, Criterion's sequence recorder, record tracks on the timeline, an engine replay store that is switched off [static, earlier-live]. None is documented. Most promising: the plugin records the camera and the player's soldier on the wall clock itself (Route 1). | High for the plugin route. Low for the engine recorders. |
| Empty maps | There are no separate campaign maps to extract. The campaign data I listed is one level plus the boot level, and its tables of contents are obfuscated [static]. "Empty" has to come from leaving gameplay layers out at boot (layer inclusion, sublevel choice) or from hiding things at run time, as the blank canvas does now (Route 5). | Low. Needs the live layer strings first. |
| Pathfinding | The engine has a full AI movement stack: Drake nav mesh, DiceAI soldier path follower, move and waypoint modules, waypoint entities [static]. BF6 Portal scripts use the same ideas in multiplayer: move to, waypoint paths, walk speed, stance [web]. Those script names are not in the campaign executable [static]. Near term: plugin-side paths that steer an actor while it plays a walk clip, which needs actors first (Route 6). | Low. |

What each part means, in one line each:

- Part 1 (tech): actors should go through the engine's own scripted-animation door, not around
  it; faces are a separate system.
- Part 2 (campaign): a loader picks a DSub sublevel of one big level; the DSub names must be
  read live first.
- Part 3 (start-up): the executable's own cross-launch plus `-Group.Field value` flags is the
  loader route that changes no install files; no way to skip shader compilation was found.
- Part 4 (replay history): no shipped recorder to copy; record mode should be the plugin's own
  take; the engine recorders are a research lead for actors, not for record mode.

## 2. What the engine has

### 2.1 Part 1: animation and cinematic tech

#### Public sources

| # | Finding | Scope | Evidence |
|---|---|---|---|
| 1 | ANT, EA Sports' animation system (from FIFA), was brought into Frostbite 2 for BF3 (2011). | older, EA | [web] Game Informer 2011; GameWatcher 2011 |
| 2 | A DICE GDC 2012 rigging talk says BF3 "combined it with the powerful ANT animation system (used in FIFA)". A second GDC 2012 talk covers BF3's animation method. | older | [web] GDC Vault 1015346, 1015831 |
| 3 | In BF3 data, ANT content came as AntPackageAsset, AntProjectAsset and AntAnimationSetAsset. Cutscenes used SequenceEntityData. | older | [web] Venice Unleashed reference |
| 4 | EA uses motion matching across studios ("Motion Matching at EA: Five Years Later", GDC 2023). EA Sports' N-Teract picks an interaction's start clip from position, direction and nearby players (GDC 2017, 2021). | EA | [web] GDC Vault 1028821, 1024015, 1027465 |
| 5 | Madden NFL 25 "BOOM Tech" (2024): Driven Ragdoll moves the body by physics; N-Teract picks the opening clip; PTM picks follow-up clips (fall, stumble, recovery) and can reselect several times in one interaction. | EA | [web] ea.com BOOM Tech article |
| 6 | Frostbite's cinematic tools are built centrally (Frostbite Vancouver) for all EA games: Dragon Age, FIFA, Battlefield. The tool is Matinee-like. | EA | [web] GDC 2019 talk by Ludovic Chabant; his blog, 2016 |
| 7 | The same author built Frostbite's camera system around 2017; most EA Frostbite games use it. His Unreal "Gameplay Cameras" is a second take on that design, so it is a public picture of how the Frostbite one is organised. | EA | [web] Chabant blog, 2025-03-04; [inferred] for the last clause |
| 8 | Schematics is Frostbite's data-driven visual scripting. | EA | [web] EA job post |
| 9 | BF6's campaign was made by Motive and Criterion. DICE led multiplayer; Ripple Effect the battle royale. | BF6 | [web] Wikipedia |
| 10 | BF6's cinematics used performance capture. An EA GDC 2026 talk, "Performance Capture in the Trenches: Battlefield 6 Cinematics", covers stage setup, actor workflows and real-time feedback. | BF6 | [web] EA SEED GDC 2026 page |
| 11 | Voice2Face (EA SEED, SCA 2022) turns speech into face-rig controller curves; it is used in production at BioWare, DICE, EA Sports and Maxis. A secondary report says BF6 used it to block out all cutscenes and for about 30% of the final speech animation. | EA; BF6 (secondary) | [web] SEED pages; Insider Gaming, citing Fast Company |
| 12 | DICE trailers: mocap, camera animation, lighting and effects done in the engine. | older | [web] DICE blog |
| 13 | Code names: Glacier = BF6, Granite = REDSEC (battle royale), Kingston = BF2042. | BF6, older | [web] TweakTown, PC Gamer, ComicBook |
| 14 | ACL is an open-source animation compression library. | general | [web] GitHub nfrechette/acl |

#### What the executable has (names checked in `re\type_names.txt`)

| Public term | In the executable? | Names found | Evidence |
|---|---|---|---|
| ANT | Yes | Ant: Animatable, SceneOpMatrix, SharedAnimationManager. GameplayAnimation: Client/ServerAntAnimatableEntity, Read/WriteAntGameStateEntity, FbProxyController, ProxyBank, DofReaderEntity. GameplayTimeline: ANTBoneAnimationTrack, ANTControlTrack, ANTSignalTrack. "AntPackage"/"AntProject": not found. | [static] |
| Motion matching | Yes, as PTM | PTMDatabaseAsset `0x148539130`, PTMDataMinerAsset `0x1485391D0`, PTMMatchController `0x148536EE8`, PTMLocomotionController `0x148536E08`, PTMPlaybackController `0x148536F50`, PTMPoseFeatures `0x148536DF8` (position, velocity, heading), PTMPath `0x148536DC0`, ScenarioPTMOptions_UseKNNIntersect `0x14852E140`, MotionMachinePTMMatchControllerAsset `0x148533A78`, GeneratePathMotionMachinePTMMatch `0x148533CD8`. "MotionMatch": not found. | [static] strings |
| MotionMachine | Yes (48 classes); no public source | PlayMotionMachineExternalStateEntity, Client/ServerMotionMachineComponent, MotionMachineRecordingTrack, RootMotionTrack. Strings: AnimationMotionMachine `0x148533198`, MotionMachineExternalStateSlotAsset `0x148533BC8`, MotionMachineExternalStateControllerAsset `0x148533BF0`, PlayMotionMachineExternalStateEntity `0x1488B13F0`, "MotionMachine Animatable not found." `0x148647A70`. | [static] |
| Motion synthesis | Yes | AnimationMotionSynthesis `0x148536448`, AnimationMotionSynthesisTimeline `0x148545748`, PTMInputTrack, MotionSynthDebugUIGameModule. | [static] |
| Driven Ragdoll | Yes | AnimationDrivenRagdoll: Client/ServerDrivenRagdollComponent. Battlefield: ClientBFDrivenRagdollComponent. | [static] |
| N-Teract | Not by that name | - | [unknown] |
| Clip playback | Yes | NativeAnimation: FbClipAssetEntity, FbClipAssetClientEntity, FbClipAssetServerEntity, FbClipAssetTrack, FbClipAssetLayer. Clip data: FbAclCompressedClipData `0x1488C3288`, FbRawCompressedClipData, FbCompressedClipData. ClipControllerAsset `0x14854BEF8`, FBWarpClipController `0x148533310`. | [static] |
| ACL library | Unclear | ACL's tags (`0xAC10AC10`, `0xAC11AC11`, `0xAC11DBDB`) and "acl::" are not in the executable, so "Acl" in FbAclCompressedClipData may or may not be that library. | [static] negative; [unknown] |
| Timeline, sequencer | Yes | Timeline (59 classes: TimelineEntity, EntityTrack, ProxyEntityTrack, KeyedTransformLayer, NoiseTransformLayer, SchematicEventTrack, ExternalTimeTrack). GameplayTimeline (55: AnimationPoseTrack, ClientCameraTrack, ShotDirectorTrack, ClientRenderFramesTrack, LookAtLayerTrack, VisibilitySetTrack, VisualEnvironmentTrack). CriterionSequencesCommon/Client/Server: SequencePlaybackTrack, Client/Common/ServerSequenceCharacterEntity, SequenceContainerSpawnEntity. SequenceEntity. | [static]. 178 TimelineEntity and live SequencePlaybackTrack objects in a level [earlier-live] |
| Cameras | Yes | Cameras module, 223 classes. | [static] |
| Faces | Yes | ClientFaceposerEntity (string `0x1485C3530`). Rigging: ClientRigamateExpressionComponent. RigamateBindPoseAsset `0x148578590`, RigamateAnimatable `0x148975E40`, "EA.Rigamate.DataTypes" `0x149696436`. PoseSpaceDeformer modules, DiceBlendShapes, DiceVoiceOverRuntime (ClientVoiceOverAnimationComponent). `Client.LipSyncEnabled` (+0x157) = True. | [static]; value [earlier-live] |
| Voice2Face, FaceFX | No | - | [unknown] |
| Run-time ML | Yes | MachineLearningExtShared: CompiledOnnx. What it runs is unknown. | [static] |
| Portal AI script API | No | AIMoveToBehavior, AISetMoveSpeed, SpawnAIFromAISpawner and the rest are not in the executable as text. The BFModBuilder module (Portal's runtime, 31 classes, with Js, Lua, Spawn, AutoPlayers and Loadout plugins) is present. | [static] |

Two settings groups matter here [earlier-live]:

- `GameAnimation`: ClientEnable (+0x28) = True, ServerEnable (+0x29) = False. So animation is
  evaluated on the client in this mode [inferred].
- `Ant`: DisableModelAnimationCulling (+0x83) = False, ForceLodDistance (+0x24) = -1.

#### What it means for actors

- BF6 keeps ANT from BF3-era Frostbite and adds EA's motion matching (PTM) and the
  MotionMachine layer [static, web]. A soldier's movement is then most likely picked from a clip
  database by motion matching, not by a fixed state graph [inferred]. "Play any clip" means going
  around locomotion the way cutscenes and scripted moments do.
- The door the game itself uses for scripted moments is most likely MotionMachine's "external
  state": an entity called PlayMotionMachineExternalStateEntity, plus slot and controller assets
  for external states [static names; purpose inferred]. The project's earlier lead "GOAP
  PlayExternalState" (`0x141519770`) points the same way [earlier-live notes].
- Cutscenes run through Criterion's sequence layer on Frostbite's timeline: sequence characters,
  a SequencePlaybackTrack, clip-asset tracks, ANT tracks, camera and shot tracks [static]. It is
  alive in a level [earlier-live].
- A sequence character is small (ClientSequenceCharacterEntity is 480 bytes; a soldier is 6,224)
  [static]. So it is most likely a wrapper that points at a real character [inferred].
- Clips from BF2042 ("Kingston") sit beside BF6's ("Glacier") in the clip list
  (`Animations/Kingston/Assets/Cinematic/RTC/...`) [earlier-live]. The engine plays clips across
  projects, which suggests one shared skeleton family [inferred].
- Faces are a separate system: Rigamate rig, pose-space deformers, blend shapes, lip sync
  [static]. A body clip will not move a face [inferred].
- Animation is evaluated on the client in this mode [earlier-live, inferred], so the plugin can
  work on client entities.

### 2.2 Part 2: the campaign

#### Missions in order

| # | Mission | Place | Lead character | Notes |
|---|---|---|---|---|
| 1 | Always Faithful | Mukhrovani NATO base, Georgia (September 2027) | Dylan Murphy | Opens with the base under attack: leave a portable building, follow the squad, push to a warehouse, take a vehicle. Later a data centre and a server room. |
| 2 | The Rock | Gibraltar | Gecko | Tunnels, gatehouses, a gun battery, a WW2 museum. Destroy anti-air and radar. |
| 3 | Operation Gladius | Gibraltar | Murphy | Beach landing, then streets up to the city hall. |
| 4 | Night Raid | Cairo, at night | not checked | Sewers, a palace, the souk. |
| 5 | No Sleep | Brooklyn, New York | Haz Carter | Pax Armata headquarters, subway, bridge. |
| 6 | Moving Mountains | Brooklyn | not checked | Prospect Park, fire department, waterfront, a forward base. |
| 7 | Nile Guard | Cairo | Ibrahim Al-Khatib | Tank column, highways, bazaar. The shortest mission. |
| 8 | Operation Ember Strike | Tajikistan | Gecko | Open area: SAM sites, a fort, a power station, a dam. |
| 9 | Always Forward | Tajikistan | Murphy | Pax camp, missile sites, a bunker. Epilogue in McLean, Virginia. |

All [web]: Bloxodes, Shacknews, AllThings.How, Insider Gaming, Wikipedia. Names datamined before
release differ ("Prologue", "Insertion Gibraltar", "Night Raid Cairo") [web, The Game Post].

Mission select [web]: a mission list exists and completed missions can be replayed, with a
difficulty choice (Recruit, Normal, Veteran, Hardcore). Campaign challenges sit under
Challenges, Campaign Assignments.

#### How the campaign is built

- One campaign level: "GLA_SP_Campaign" (`0x1485E4E80`), next to "SP_BootLevel"
  (`0x1485E4DD0`) in a telemetry block [static]. In the install, the SP level folders I listed
  hold one campaign level (`gla_sp_campaign.toc`, 16.5 MB) and the boot level
  (`sp_bootlevel.toc`, 8 KB), under `<install>\Update\BF6_SAN1_DLC\Data\Win32\SP\game\glaciersp\levels\`
  [static listing]. The table-of-contents files are obfuscated (header `00 D1 CE 01`), so no
  names were read from them [static].
- Boot level path: "Game/GlacierSP/Levels/SP_BootLevel/SP_BootLevel" (`0x1485F5C38`) [static].
- Missions are dynamic sublevels. The only one named in the executable is
  "Game/GlacierSP/Levels/DSUB_SP_Infiltration/DSUB_SP_Infiltration" (`0x1485F6140`), the
  cross-launch default [static]. Which mission that is: [unknown]. That every mission is a DSub
  of the one level: [inferred].
- Game mode: "SinglePlayer0" (`0x1485E4DE0`) [static].
- Settings tied to this (offsets [static]; values [earlier-live]):
  - `Game.InitialDSubLevel` +0x38, a string. The earlier dump shows its own string pointer, not
    the shared empty string at `0x149840FA4`. The text was not read.
  - `Game.DefaultLayerInclusion` +0x70, a string (own pointer). `Game.EnableDefaultLayerInclusion`
    +0xD2 = True. `Game.StartPoint` +0x90 = empty. `Game.InstallationLevel` +0x60 (own pointer).
  - `Entity.LayerInclusionTable` +0x20, `Entity.DSubLevelSuperBundle` +0x28 (empty),
    `Entity.SublevelInclusionOverride` +0x30, `Entity.SpawnSubLevelsFromLogic` +0x54 = False.
  - `SinglePlayerLevels.Levels` +0x20, an array (own pointer). Probably the mission list
    [inferred].
- Mission select in code: MissionEntrySelectorEntity (`0x1486077F0`),
  MissionRefToMissionEntryEntity, BFSaveGameManager, ServerBFCheckpointEntity (Battlefield
  module) [static]. The launch context carries "ContinueFromCheckpoint" (`0x1485F6120`) [static].
- The front end uses a "santiago" namespace: "santiago.common.menu.types.PlayExperienceType"
  (`0x147BEB988`), "ExperienceType_Singleplayer" (`0x1486798E8`), "launchExperienceLocally"
  (`0x148697E60`) [static].

#### Code names

| Name | Means | Evidence |
|---|---|---|
| Glacier | BF6 | [web] TweakTown. [static] "GlacierSP", "GlacierMP", "GLA_SP_Campaign", GameMode_GlacierMPConquest (`0x147BF18E0` area). |
| Granite | REDSEC battle royale | [web] PC Gamer. [static] "MP_Granite" (`0x147BAACD0`), GraniteGameplay module (mission selection, spectator, shrinking play area). |
| Kingston | BF2042 | [web] ComicBook. [static] "Kingston server" (`0x148666968`), "CollectionEra_Kingston" (`0x14869FF10`). Clip paths `Animations/Kingston/...` [earlier-live]. |
| Santiago | The BF6 front end or product line | [static] `santiago.*` menu types; install packages named SAN1 and SAN1_SAN2 [static listing]. That SAN means Santiago: [inferred]. |

#### What it means for a loader and empty maps

- A loader's job is to pick a DSub and skip the front end. The executable already knows how: the
  cross-launch fills "DSubLevel" (section 2.3) [static].
- The mapping from mission number to DSub name is not known yet. Read the live strings first
  (live checks 1 to 4).
- An empty map is the campaign level with fewer layers or a different sublevel, not a file to
  extract. The base data also names three multiplayer level folders (mp_abbasid, mp_badlands,
  mp_eastwood) [static listing]. Whether the campaign executable can load them, and whether
  their data is complete in this install: [unknown].

### 2.3 Part 3: launch options, config, intro videos, shaders

#### Public sources

| Topic | Finding | Scope | Evidence |
|---|---|---|---|
| Console | BF6 has a command console that takes `Group.Field` commands. | BF6 | [web] EA forum thread on user.cfg; a community command list (low confidence) |
| user.cfg | A `user.cfg` in the game's install folder is read at start-up (examples: Thread.ProcessorCount, WorldRender.MotionBlurEnable, PostProcess.DynamicAOEnable). One BF6 report says console commands do not take effect through it. It is a file in the install, so it is out unless the user asks for it. | BF6 | [web] Mein-MMO; EA forum |
| Command line | Frostbite takes settings as `-Group.Field value`, a dash before each (BF1, BFV, BF2042). | older | [web] EA forum, BF2042 user.cfg thread |
| -dataPath | Frosty mod tools start Frostbite games with `-dataPath` to load mod data. Frosty does not list BF6. | older | [web] FrostyFix; Frosty docs |
| Profile | Graphics settings live in `Documents\Battlefield 6\settings\<platform>\PROFSAVE_profile` (GstRender.*, including shader bundle versions). | BF6 | [web] Mein-MMO |
| Intro videos | No official skip. Space skips the intro cinematic. EA's known-issues list: "shader stutter may occur in the intro video on the PC splash screen". | BF6 | [web] EA forums |
| Shaders | Compiled at the first screen, with a percentage. Again after driver or game updates. Cache in `LOCALAPPDATA\Battlefield 6\cache`. | BF6 | [web] EA forum |

#### The executable's own cross-launch

| Step | Address | What it does | Evidence |
|---|---|---|---|
| Boot reads the flag | `0x1404EB5E9` to `0x1404EB607`, in the boot function at `0x1404EB270` | Calls `0x140C59240` on the command-line object `0x14A05AF40` with "forceCrossLaunch" (`0x147C161A8`) and default 0. If it finds the flag, it calls `0x1410F3BE0` with its value. | [static] |
| Launch parameters | `0x1410F3BE0` | Level = "Game/GlacierSP/Levels/SP_BootLevel/SP_BootLevel". DSubLevel = the value, or DSUB_SP_Infiltration when the value is "-forceCrossLaunch" itself (case-insensitive compare with table `0x147C99340`). GameMode = "SinglePlayer0". ContinueFromCheckpoint. DeeplinkUrl = "home?interactableId=..." (`0x1485F60D8`). Then calls `0x1410F34B0` (at `0x1410F3F01`). | [static] |
| Launch context | `0x1410F34B0` | Fills ExperienceType, LooseFileOrDigitalOrISOBuild, LaunchContext, ContentSetup, SessionInfo. Calls `0x1410F1C80` and `0x1410F2B80`. | [static] |
| Arguments | `0x1410F2B80` | Uses "-Level " (`0x1485F5C90`), "-forceCrossLaunch" (`0x1485F5DF8`), "-Game.DefaultLayerInclusion" (`0x1485F5D78`). | [static] |
| Command line | `0x1410F2D14` | Uses "-launchExperience" (`0x1485F5E10`), "-dataPath" (`0x1485F5E28`), quoting, "bf_content004", "16426154". | [static] |
| Context file | `0x1410F1220` | Writes "launchcontext.dbo" (`0x1485F5D60`) in a temp folder (GetTempPath, GetLongPathName, CreateDirectory error keys). | [static] |
| New process | `0x1410F2950` | Starts the executable again; error key "LaunchCurrentExeCreateProcessLastError" (`0x1485F5C98`). | [static]; process start [inferred] from the key |
| Start | `0x1410F0BC0` | "StartGame" (`0x1485F5E38`). | [static] |
| Next boot | `0x1404EAB60` calls `0x1410F4310` at `0x1404EADDB` | "Querying LaunchContext for boot information" (`0x1485F5FD0`). Reads the "LAUNCHCONTEXT 1.0.0" file (`0x1485F5FA8`). | [static]; the read [inferred] |

Whether this is the hand-over the project saw at start-up (the first process exits with
0x1337) is unknown. The value 0x1337 does not appear as a constant in the executable's code: the
only byte matches in `.text` are jump and call offsets [static].

#### Settings that look like loader switches

Group names are as the game's settings map has them (the names `setting get` takes).

| Group | Field | Offset | Earlier dump | Reading |
|---|---|---|---|---|
| BFUI | LoadingMoviesEnabled | +0x6C | True | Loading movies on or off [inferred] |
| BFUI | AutoTestSkipPressStart | +0x6E | False | Skips the press-start screen for automated tests [inferred] |
| DiceUISettings | SkipTakeovers | +0x21 | False | Skips full-screen "takeover" messages [inferred] |
| LicenseeGame | FastStartupEnable | +0x59 | True | Unknown |
| Client | SkipFastLevelLoad | +0x177 | False | Unknown |
| Client | LoadMenu | +0x179 | False | Unknown |
| Client | PauseGameOnStartUp | +0x15D | False | Unknown |
| Game | InitialDSubLevel | +0x38 | own string | The mission sublevel to load first [inferred] |
| Game | DefaultLayerInclusion | +0x70 | own string | Which layers load [inferred] |
| Entity | SpawnSubLevelsFromLogic | +0x54 | False | Unknown |
| ServerDebugSettings | SuspendLevelLoading | +0x20 | False | Unknown |

The executable itself handles `-Game.DefaultLayerInclusion`, and "Game" is the map name of the
GameSettings group. So command-line flags most likely use the map names, such as
`-BFUI.LoadingMoviesEnabled false` [inferred].

#### What it means for a loader

- Two layers, both on the command line, no install files changed: the game's own cross-launch to
  pick the mission, and `-Group.Field value` flags to skip movies and screens [inferred].
- `user.cfg` is out: it is a file in the install folder.
- No way to skip shader compilation was found [unknown]. It is cached after the first run and
  repeats after driver or game updates [web]. A loader must not touch the cache.

### 2.4 Part 4: replay, theater, photo and spectator modes

#### History

| Game (year) | Feature | What it did | Scope | Evidence |
|---|---|---|---|---|
| BF3 (2011) | Battlerecorder | Announced, then not shipped. | older | [web] GameWatcher |
| BF4 (2013) | Spectator mode | Free camera, first and third person, up to 4 spectators per server. Live only, no recording. | older | [web] PC Gamer; Battlelog |
| BF1 (2016) | Spectator "cinematic tools" | Depth of field (blur, focus distance), filters (sepia, noir, a BF3 look), view modes. | older | [web] Xbox Wire |
| BF3, BF4, Hardline, Dragon Age: Inquisition | Community "Cinematic Tools" | Free camera, time stop, UI toggle, field of view, animated camera paths, green screen, depth map. | older | [web] FRAMED guide; MP1st interview |
| BF3 (Venice Unleashed) | Community VEXT-CinematicTools | The same idea as a VU mod. | older | [web] GitHub |
| Star Wars Battlefront II (2017) | Community OpenGameCamera | Free camera, time freeze, UI toggle. | older | [web] GitHub |
| Dragon Age: The Veilguard (2024) | Photo mode | Free camera, tilt, focal length, lens distortion, depth of field, hide the player, party or NPCs. | EA Frostbite | [web] The FPS Review; TechRadar |
| EA Sports FC 25 (2024) | Highlighter replays; photo mode | Replay timeline, camera angles, playback speed. Single-player only. | EA Frostbite | [web] ea.com; FIFA UTeam |
| EA patent US 12,257,499 B2 (2025) | Replay editor | A replay editing system. Not tied to BF6. | EA | [web] USPTO gazette |
| BF6 (Season 4, 2026) | Spectator in Custom Lobbies | Free camera, first and third person, follow players. Conquest and BR Quads. Multiplayer only. | BF6 | [web] ea.com guide |
| BF6 | Photo mode | None found. | BF6 | [unknown] |

#### Recorders in the BF6 executable

| Name | Module | What the names say | Evidence |
|---|---|---|---|
| KoreoEntity, ClientInputPlayback, ServerInputPlayback | BFScenarioCreator | Records player input and plays it back on players. "Koreo" reads as choreography [inferred]. | [static] records `0x14ACA8A30`, `0x14ACA8AE0`, `0x14ACA8980`; strings "KoreoEntity" `0x1486B2198`, "KoreoSettings" `0x1486B1ED8` |
| KoreoSettings | settings | RecordingFolderDataPath +0x20 (own string in the earlier dump; text unknown), DefaultPlayerNamePrefix +0x28 (empty), RecordingRealm +0x30, CorrectionEnabled +0x34, AutoStartPlayback +0x35, DebugEnabled +0x36 (all False). | [static], [earlier-live] |
| SequenceRecorderInterfaceEntity, SequenceRecordingSession, SequenceRecordingPlayback, ClientSequenceRecorderGhost, MotionMachineSequenceRecorderTrack, MotionMachineControllableChildTrack | CriterionSequenceRecorder | Criterion's tool to record a performance into a sequence and play it back with "ghosts" [inferred]. | [static] strings `0x148722F00`, `0x148722F78`, `0x148723048`, `0x148723090`, `0x148723138`; records `0x14AC7E190`, `0x14AC7E240`, `0x14AC7E500` |
| MotionMachineRecordingTrack, ClientMotionMachineRecordingTrack | MotionMachine | Records MotionMachine output on a timeline track [inferred]. | [static] record `0x14ABA22F0` |
| RecordTrackBase, ServerRecordEntryInputTrack, ServerRecordVehicleTrack, DiceAnimationRecordingTrack | ExampleGameplay | Timeline tracks that record a player's input, a vehicle's motion, an animation [inferred]. | [static] records `0x14AD30600` (5,872 bytes), `0x14AD3AA50` |
| Replay group | engine | A clip-based replay store: BufferSizeInMB 800, FramesPerClip 20, ClipMaxSizeInKB 24,576, Enable (+0x72) = False. | [static], [earlier-live] |
| ReplayTypes_* | - | Element type names. | [static] `0x148545918` onwards |
| MovieEntity, MovieEncoding, MovieSettings (H264, VP9) | - | Video playback and encoding. | [static] |
| ClientRenderFramesTrack, RenderFramesTrack | GameplayTimeline | A timeline track that renders frames, maybe for offline capture [inferred]. | [static] records `0x14AB4AEA0`, `0x14AB4ADF0` |
| ScreenshotCaptureEntity | WorldSim | Screenshot capture from level logic. | [static] |
| SlowMotionEntity | ExampleGameplayCommon | Slow motion from level logic. | [static] |
| Client.IsSpectator (+0x15B); Granite spectator classes | - | Spectator support for the battle royale. | [static]; False [earlier-live] |

#### What it means for record mode

- Frostbite's history is live spectating plus community tools. There is no shipped recorder to
  copy [web]. The community tools' feature set (free camera, time stop, UI toggle, camera paths,
  depth) is what BF6 Director already has or is building [web, inferred].
- The plugin route is simple and safe: stamp the camera and the soldier with the wall clock on
  every frame (Route 1).
- The engine recorders are the bigger prize, but for actors more than for record mode: recording
  a performance (input, or MotionMachine output) and playing it back on another soldier would
  give actors real locomotion and transitions (Route 4). Nothing public describes them, and they
  may be stubs in retail [unknown].
- The Replay store is off and sized for 800 MB [earlier-live]. Turning it on is probably a
  start-up choice, not a run-time switch [inferred], and memory on this machine is tight.

### 2.5 Addresses for live work

New for this note [static]. Method: the ClassInfo is the pointer held by each class's 8-byte
reference record in `re\typemap.json`. Checked on four classes whose ClassInfo the project
already knew (ClientSoldierEntity `0x149AE3B00`, ClientBFSoldierEntity `0x149964310`,
ClientSPAICharacterEntity `0x149974080`, ClientVehicleEntity `0x14994C830`): all four match.
The getter is the one `lea rax,[rip+ClassInfo]; ret` in `.text` that loads it. The vtable is the
one `.rdata` slot that holds the getter. For ClientSoldierEntity this gives `0x1489AF7C8`, the
vtable the project already uses. The ClassInfos sit in the zero-filled tail of `.data`, so the
game fills them at start-up.

The needle is the vtable as 8 little-endian bytes, for `find <needle> <max> 8 private`.

| Class | Module | Size | ClassInfo | Getter | Vtable | Needle |
|---|---|---|---|---|---|---|
| ClientSoldierEntity (check) | Soldier | 6,224 | `0x149AE3B00` | `0x1450893A0` | `0x1489AF7C8` | `c8f79a4801000000` |
| TimelineEntity | Timeline | 1,320 | `0x149AED2F0` | `0x1453FF850` | `0x1489E1260` | `60129e4801000000` |
| ClientSequenceCharacterEntity | CriterionSequencesClient | 480 | `0x149A56560` | `0x1421EB240` | `0x148724BA0` | `a04b724801000000` |
| ServerSequenceCharacterEntity | CriterionSequencesServer | 464 | `0x149A56FB0` | `0x1421F7650` | `0x148726188` | `8861724801000000` |
| CommonSequenceCharacterEntity | CriterionSequencesCommon | 280 | `0x149A568E0` | `0x1421F1A40` | `0x148725750` | `5057724801000000` |
| ClientSequenceContainerSpawnEntity | CriterionSequencesClient | 344 | `0x149A567A0` | `0x1421ED690` | `0x1487244F0` | `f044724801000000` |
| FbClipAssetClientEntity | NativeAnimation | 160 | `0x149ACE990` | `0x143DC8C10` | `0x1488C38C8` | `c8388c4801000000` |
| PlayMotionMachineExternalStateEntity | MotionMachine | 528 | `0x149ACB0D0` | `0x143BED490` | `0x1488B2298` | `98228b4801000000` |
| ClientActorEntity | ExampleGameplayClient | 816 | `0x14994F7A0` | `0x140D76150` | `0x1485C50E8` | `e8505c4801000000` |
| ClientFaceposerEntity | ExampleGameplayClient | 64 | `0x14994EBA0` | `0x140D67A30` | `0x1485C30E8` | `e8305c4801000000` |
| KoreoEntity | BFScenarioCreator | 504 | `0x1499879B0` | `0x141E39DD0` | `0x1486B25A0` | `a0256b4801000000` |
| SlowMotionEntity | ExampleGameplayCommon | 96 | `0x149950CB0` | `0x140DACBF0` | `0x1485C93B0` | `b0935c4801000000` |
| MissionEntrySelectorEntity | Battlefield | 72 | `0x149962F20` | `0x14120F8D0` | `0x148607DD0` | `d07d604801000000` |
| ScreenshotCaptureEntity | WorldSim | 104 | `0x149AF9780` | `0x145C9A780` | `0x148A463A0` | `a063a44801000000` |
| ServerDiceAIWaypointEntity | DiceAI | 248 | `0x149A5AE50` | `0x14240AD60` | `0x148742A28` | `282a744801000000` |
| ServerDiceAIWaypointFollowerEntity | DiceAI | 176 | `0x149A5AF70` | `0x14240C920` | `0x1487421D0` | `d021744801000000` |
| ServerDiceAIGoldenPathEntity | DiceAI | 104 | `0x149A5A310` | `0x142404AA0` | `0x148743058` | `5830744801000000` |
| ServerDicePathfindingStreamEntity | DicePathfinding | 120 | `0x149A65860` | `0x14260DDB0` | `0x148764DF0` | `f04d764801000000` |

FbClipAssetEntity (ClassInfo `0x149ACEAB0`) has no such getter [static]; it is probably an
abstract base [inferred].
Other movement names for later [static]: DiceAISoldierPathfollower, DiceAISoldierLocomotion,
MoveModule, PathfollowingModule, WaypointFollowingModule, ServerDiceAIScriptedPOIEntity,
DrakeNavMeshComponent, NavAreaEntity, DicePathlinkEntity.

## 3. Routes, ranked

Ranked by how strong the evidence is and how little the first steps risk the user's game, not
by how much the user wants each thing. Actors matter most to the user. Route 3 is the research
path toward them, and Route 4 could feed them later.

### Route 1: record mode in the plugin (a wall-clock "take")

- **How.** While recording, the editor hides and the free camera is off, so the game camera
  follows the person playing. On every presented frame the plugin stores the time
  (QueryPerformanceCounter), the game camera's world transform (EvaluatedCamera +0x50, position
  +0x80), its field of view, and the player soldier's transform (+0x13F0, position +0x1420). The
  take becomes a track on the timeline. Camera keys and paths use its clock. Playback flies the
  free camera along the take.
- **Known.** Both transforms read cleanly; the present hook gives a per-frame point
  [earlier-live].
- **Unknown.** The user put first person aside ("we will discuss first person later on").
  Record mode needs the game's own camera while recording, so it reopens that talk. Whether the
  game camera updates every frame or 30 times a second (sim rate) is unknown; a take at sim
  rate needs smoothing. The world is not recorded: replaying a take does not replay soldiers
  or explosions.
- **Risk.** Low. Reads only, no engine calls.
- **First experiment.** A take that writes one line per present (time, camera position, yaw,
  pitch, soldier position) to `build\live`. The person walks 20 s in first person. Check that
  the frame times are even, and that the positions match `frame save` pictures at start and
  end.

### Route 2: a loader built on the game's own cross-launch

- **How.** The loader starts `<install>\SP\bf6.exe -forceCrossLaunch <DSub path>` with flags
  such as `-BFUI.LoadingMoviesEnabled false -DiceUISettings.SkipTakeovers true
  -BFUI.AutoTestSkipPressStart true`, then attaches the plugin as now. Nothing in the install
  changes.
- **Known.** The code path and the keys it fills; the executable handles
  `-Game.DefaultLayerInclusion` itself [static].
- **Unknown.** Whether retail honours the flag. Whether it needs the store client's context.
  Whether extra flags survive the relaunch (the relaunch builds its own command line, so they
  may have to go into the launch context instead). The DSub names. Whether the BFUI and
  DiceUISettings groups read command-line values. The shader screen still comes first after
  updates [web].
- **Risk.** Low for the install (nothing written there). Medium for the session (the game may
  stop at an error). Needs a launch, so only with the user's go-ahead.
- **First experiment.** Passive first: live checks 1 to 4 and 10. Then, when the user says so:
  start `SP\bf6.exe -forceCrossLaunch` with no path and see whether it skips the menu into the
  Infiltration sublevel.

### Route 3: actors through the engine's cutscene path

- **How.** (1) At a cutscene, find the objects that play it: sequence characters (client,
  common, server), sequence containers, clip-asset entities, PlayMotionMachineExternalStateEntity,
  ClientActorEntity, ClientFaceposerEntity (needles in 2.5). (2) Watch one with a table probe
  while the cutscene plays: which slots run every frame, which run once at the start, and with
  what (the character, the clip). (3) Later, not overnight: re-run the one-off "start" on a
  director soldier with a clip from the animation browser, or point an existing sequence
  character at the director's soldier.
- **Known.** Names, sizes, vtables, ClassInfos [static]. Clips with paths are in memory; the
  timeline machinery is alive in a level [earlier-live]. Animation is evaluated on the client
  [earlier-live, inferred].
- **Unknown.** All call shapes. Whether sequence characters exist outside cutscene moments (a
  "SequenceContainerSpawnEntity" suggests they are spawned per sequence) [inferred]. Whether
  external-state play works on a soldier whose AI keeps running. Faces need their own path.
- **Risk.** Watching: medium. A table probe on an object the game frees can crash at removal,
  so remove it while the object is alive. Calling: high. The user said this is not an overnight
  experiment.
- **First experiment.** Live checks 6 and 8.

### Route 4: performances by input playback (Koreo and the record tracks)

- **How.** Record the person's own input while they move their soldier, then play it back on a
  director soldier through the engine's input playback. The engine's own locomotion and motion
  matching then animate it: the actor walks the path with real transitions.
- **Known.** The classes and settings exist: KoreoEntity, Client/ServerInputPlayback,
  KoreoSettings with its own folder string, record tracks on the timeline [static,
  earlier-live].
- **Unknown.** Whether any of it works in retail. How it starts: KoreoEntity is level data, and
  none is expected in a campaign mission [inferred]. Where it writes.
- **Risk.** Medium to high: engine calls, and files written by the game to a folder not yet
  known.
- **First experiment.** Live check 5 (read KoreoSettings) and the KoreoEntity needle in live
  check 6 (expect none).

### Route 5: empty maps through layer inclusion and sublevel choice

- **How.** At boot (Route 2), pass a DSub and a layer-inclusion string that leaves gameplay
  layers out. At run time, keep using the blank-canvas switches and soldier hiding.
- **Known.** The settings and their offsets. The executable passes
  `-Game.DefaultLayerInclusion` itself [static].
- **Unknown.** The string's format. Which layers exist. Whether a sublevel loads without its
  logic. Changes after load probably do nothing [inferred].
- **Risk.** Medium. A bad string may stop loading. Nothing persists.
- **First experiment.** Live checks 1 to 4.

### Route 6: pathfinding with the engine's AI

- **How.** Either give an actor's AI a move-to target or a waypoint path (waypoint entities,
  the soldier path follower, the move and waypoint modules), the way Portal does in
  multiplayer. Or, simpler, the plugin steers an actor along its own path while a walk clip
  plays (needs Route 3).
- **Known.** Portal's API shows the engine supports scripted moves, walk speed, stance and
  waypoint paths in BF6 [web]. The classes exist in the campaign executable [static]. A
  Pathfinding settings group with debug draws is registered [earlier-live].
- **Unknown.** How to reach move-to from outside. The Portal script names are not in this
  executable [static]. Whether campaign AI accepts outside orders.
- **Risk.** High: server-side AI calls.
- **First experiment.** Live check 9. Optional live check 11 (changes the picture).

## 4. Live checks for the lead

In priority order. All are reads except 11; 12 needs a launch. How to read a string field:
`setting get <group> <offset> uint` returns `address` (the field's address); `r <address> 8`
gives the pointer, little-endian; `str <pointer> 200` prints the text.

1. **The mission sublevel now loaded.** `setting get Game 0x38 uint`, then `r <address> 8`,
   then `str <pointer> 200`. Expected: a DSub path such as
   `Game/GlacierSP/Levels/DSUB_SP_<Name>/DSUB_SP_<Name>` [inferred], or an empty string. The
   earlier dump shows the field's own string here, not the shared empty one at `0x149840FA4`.
2. **Every DSub name in memory.** `find 4c6576656c732f445355425f53505f 64 1 any` (the text
   "Levels/DSUB_SP_"), then `str <hit> 120` for each hit. Expected: one hit in the executable
   at `0x1485F614F` (Infiltration) and more in the heap from the level's data. If the 20 s
   budget cuts it short (`complete` false), run it again with `private`.
3. **Layer inclusion and installation level.** As check 1 for `Game 0x70` and `Game 0x60`.
   Expected: a layer list at +0x70, maybe of the `GameMode=SinglePlayer0` kind (format
   [inferred] from older Frostbite); a level path at +0x60.
4. **The mission list.** `setting get SinglePlayerLevels 0x20 uint`, `r <address> 8` for the
   array pointer P, then `r <P - 0x10> 0x100`. Expected: a small count in the 4 bytes just
   before P (older Frostbite keeps array counts there [inferred]), then one entry per mission or
   level. Follow pointers with `str` or `r`.
5. **Recorder and animation switches.** `setting get KoreoSettings 0x20 uint`, `r`, `str` (the
   recording folder). Then `setting get KoreoSettings 0x35 bool`, `setting get Replay 0x72
   bool`, `setting get GameAnimation 0x28 bool`, `setting get GameAnimation 0x29 bool`,
   `setting get Ant 0x83 bool`. Expected: a folder path or empty; then False, False, True,
   False, False, as in the earlier dump.
6. **Is the cutscene machinery alive?** First validate the method:
   `find 60129e4801000000 256 8 private` (TimelineEntity). Expected: about 178 in a level like
   the one counted earlier. Then the same with max 32 for: `a04b724801000000`
   (ClientSequenceCharacterEntity), `8861724801000000` (ServerSequenceCharacterEntity),
   `f044724801000000` (ClientSequenceContainerSpawnEntity), `c8388c4801000000`
   (FbClipAssetClientEntity), `98228b4801000000` (PlayMotionMachineExternalStateEntity),
   `e8505c4801000000` (ClientActorEntity), `e8305c4801000000` (ClientFaceposerEntity),
   `a0256b4801000000` (KoreoEntity). Check each hit with `r <hit> 8` (reads the vtable back).
   Expected: sequence and clip objects only where a mission has cutscenes [unknown]; no
   KoreoEntity [inferred]. Run it at a mission start and again during a cutscene.
7. **Which project the clips come from.** `anim scan`, then `anim list 20 Kingston` and
   `anim list 20 Glacier Cinematics`. Expected: both projects; campaign cinematics in
   per-mission folders (`m01`, ...) [inferred from the earlier sample path].
8. **Watch a cutscene** (only while one plays; the probe passes calls through).
   `vprobe add <a sequence character or clip entity from check 6>`, `vprobe list` after 2 to 3 s,
   then `vprobe remove <object>` while the cutscene still runs. Expected: a few slots every frame
   (update) and some once at the start. Risk: if the game frees the object while it is probed,
   removal can crash, so remove early.
9. **AI movement objects.** `find 282a744801000000 128 8 private`
   (ServerDiceAIWaypointEntity), `find d021744801000000 64 8 private`
   (ServerDiceAIWaypointFollowerEntity), `find 5830744801000000 16 8 private`
   (ServerDiceAIGoldenPathEntity), `find f04d764801000000 8 8 private`
   (ServerDicePathfindingStreamEntity). Expected: waypoints in missions with scripted AI moves
   [unknown]. The counts show whether campaign AI walks scripted paths.
10. **The game's own command line.** In the plugin: `r 0x14A05AF40 0x80`, then `str` on any
    pointers in it (the object the boot code searches for "forceCrossLaunch"; layout
    [unknown]). Outside the plugin, only with the user's OK because the game is elevated and
    the query needs an elevated prompt: `Get-CimInstance Win32_Process -Filter
    "Name='bf6.exe'" | Select-Object ProcessId, ParentProcessId, CommandLine`. Expected: the
    arguments of the running game; if it relaunched itself, the form its relaunch uses. Keep
    the output out of the repo: launch lines can carry sign-in tokens.
11. **Nav mesh debug draw** (changes the picture: tell the user first).
    `setting set Pathfinding 0x34 uint 1`, `frame save navmesh-on`,
    `setting restore Pathfinding 0x34`. Expected: most likely nothing, since debug drawing is
    usually stripped from retail builds [inferred].
12. **The cross-launch itself** (not on the running game; needs the user to launch, or their
    go-ahead). `<install>\SP\bf6.exe -forceCrossLaunch`. Expected: the game builds a launch
    context and restarts into the Infiltration sublevel without the menu, or it ignores the
    flag.

## 5. Open questions

1. Which mission is DSUB_SP_Infiltration, and what are the other DSub names?
2. Does retail honour `-forceCrossLaunch`? Do extra `-Group.Field` flags survive the relaunch?
3. Is the start-up hand-over (exit code 0x1337) this cross-launch? The constant is not an
   immediate anywhere in the executable.
4. How does a scripted moment make a soldier play a clip: MotionMachine external state, a
   clip-asset track, or ANT graphs? With what arguments, on which thread?
5. Do sequence characters wrap ordinary soldiers (ClientSoldierEntity) or separate character
   entities?
6. Is FbAclCompressedClipData the open-source ACL format?
7. Are Koreo, the Criterion sequence recorder, the record tracks and the Replay store working
   code in retail, or stubs? What folder does KoreoSettings.RecordingFolderDataPath name?
8. Can the BFModBuilder runtime (Portal) start in the campaign? Does it carry the AI orders
   under other (hashed) names?
9. Are face clips separate assets driven through Rigamate and the pose-space deformers? Can one
   play on an NPC?
10. Can the campaign executable load the multiplayer levels whose folders are in the base data?
11. Record mode needs the game's own camera while recording. Is first person back on the table
    for that? (The user put first person aside for now.)
12. Does the game camera update every frame or at the 30-a-second sim rate?
13. Which character models and weapons can be put on a soldier at run time? Portal's loadout
    and weapon-package functions show the engine supports it in multiplayer [web]; the
    campaign executable has the Loadout plugin class [static]; the path is [unknown].

## 6. Sources

### Web, part 1: animation and cinematic tech

- Game Informer, "The Technology Behind Battlefield 3" (2011):
  https://gameinformer.com/b/features/archive/2011/03/01/the-technology-behind-battlefield-3.aspx
- GameWatcher, "Battlefield 3 uses EA's FIFA tech" (2011):
  https://www.gamewatcher.com/2011-02-03-battlefield-3-uses-ea-s-fifa-tech
- GDC 2012, "Modular Rigging in Battlefield 3" (Johan Ramstrom): https://gdcvault.com/play/1015346
- GDC 2012, "Animation methodology for Battlefield 3" (Tobias Dahl, Mikael Hogstrom):
  https://gdcvault.com/play/1015831/Animation-methodology-for-Battlefield
- Venice Unleashed reference, AntPackageAsset (and the AntProjectAsset, AntAnimationSetAsset and
  SequenceEntityData pages of the same reference):
  https://docs.veniceunleashed.net/vext/ref/fb/antpackageasset
- GDC 2023, "Motion Matching at EA: Five Years Later": https://gdcvault.com/play/1028821
- GDC 2021, "Environmental and Motion Matched Interactions; Madden, FIFA and Beyond!":
  https://www.gdcvault.com/play/1027465
- GDC 2017, N-teract: https://gdcvault.com/play/1024015
- EA, "BOOM Tech, EA Sports Madden NFL 25" (2024-08-21; the page refuses automated reads, so
  its content was taken from the search index):
  https://www.ea.com/technology/news/boom-tech-ea-sports-madden-nfl-25
- GDC 2019, "9 Things Learned While Building Frostbite's Cinematics Tools" (Ludovic Chabant):
  https://gdcvault.com/play/1025811
- Ludovic Chabant, blog, April 2016: https://ludovic.chabant.com/blog/2016/04/
- Ludovic Chabant, "UE Gameplay Cameras: a modernization of camera systems" (2025):
  https://ludovic.chabant.com/blog/2025/03/04/ue-gameplay-cameras-a-modernization-of-camera-systems/
- EA job post, Frostbite Schematics:
  https://hitmarker.net/jobs/electronic-arts-software-engineer-frostbite-schematics-869288
- EA SEED, GDC 2026 sessions: https://www.ea.com/seed/news/ea-gdc-2026 (the GDC schedule entry,
  https://schedule.gdconf.com/session/performance-capture-in-the-trenches-battlefield-6-cinematics/916913,
  refuses automated reads)
- EA SEED, Voice2Face: https://www.ea.com/seed/news/sca22-voice2face-audio-driven-facial-animation ;
  paper: https://media.contentapi.ea.com/content/dam/ea/seed/presentations/seed-sca2022-voice2face-paper.pdf ;
  production use: https://www.ea.com/seed/news/seed-voice2face-fastcompany-award
- Insider Gaming, AI tools in BF6 development (secondary):
  https://insider-gaming.com/battlefield-6-devs-used-multiple-ai-tools-during-development/
- DICE blog, trailer cinematics: https://www.dice.se/in-the-dice-news-blog/lets-push-epic-cinematic-moments
- Wikipedia, Battlefield 6: https://en.wikipedia.org/wiki/Battlefield_6
- Code names: https://www.tweaktown.com/news/108301/battlefield-6-could-be-getting-six-new-game-modes/index.html ;
  https://www.pcgamer.com/games/fps/battlefield-6-dataminers-claim-mysterious-granite-files-related-to-this-weeks-patch-could-be-a-shadowdrop-for-its-battle-royale-mode ;
  https://comicbook.com/gaming/news/battlefield-2042-bf2042-leak-specialists
- ACL: https://github.com/nfrechette/acl

### Web, part 2: the campaign

- https://bloxodes.com/wiki/battlefield-6/campaign-missions
- https://www.shacknews.com/article/146245/battlefield-6-campaign-walkthrough
- https://allthings.how/battlefield-6-campaign-missions-the-full-list-collectibles-and-time-to-beat
- https://insider-gaming.com/battlefield-6-campaign-features-9-missions-across-3-continents/
- Pre-release names: https://thegamepost.com/battlefield-6-campaign-leaked-all-missions-locations-list/
- Mission select and replay: https://forums.ea.com/discussions/battlefield-6-general-discussion-en/some-feedback-on-the-bf6-campaign-module/12754783
- Campaign Assignments: https://www.gfinityesports.com/article/all-battlefield-6-campaign-assignments-challenges

### Web, part 3: launch options and config

- user.cfg and the profile: https://mein-mmo.de/en/battlefield-6-changing-user-cfg-what-is-it-and-where-can-i-find-it,1531767
- Console commands and user.cfg in BF6: https://forums.ea.com/discussions/battlefield-6-technical-issues-en/valid-game-console-commands-do-not-apply-through-user-cfg/13668511
- Community console command list (low confidence): https://www.magicgameworld.com/battlefield-6-console-commands-every-command-and-how-to-use-them/
- `-Group.Field value` on the command line (BF2042 era): https://forums.ea.com/discussions/battlefield-2042-technical-issues-en/user-cfg-in-bf2042/6900615
- `-dataPath`: https://github.com/Dyvinia/FrostyFix ; Frosty's supported games:
  https://www.mintlify.com/CadeEvs/FrostyToolsuite/games/battlefield
- Known issues (intro video stutter): https://forums.ea.com/blog/battlefield-game-info-hub-en/info-battlefield-6---known-issues-1-0-1-0/12728456
- Shader compilation: https://forums.ea.com/discussions/battlefield-6-technical-issues-en/pc-crashing-out-when-compiling-shaders-in-bf6/13141764

### Web, part 4: replay, spectator and photo modes

- BF3 Battlerecorder cut: https://www.gamewatcher.com/news/2011-12-10-no-battlerecorder-in-battlefield-3
- BF4 spectator: https://www.pcgamer.com/battlefield-4-spectator-mode-explained-in-dice-e3-video ;
  https://battlelog.battlefield.com/bf4/news/view/bf4-spectator-mode-blog/
- BF1 cinematic tools: https://news.xbox.com/2016/10/06/create-cinematic-battlefield-1-content/
- BF6 spectator in Custom Lobbies: https://www.ea.com/games/battlefield/battlefield-6/news/custom-lobbies-and-spectator-mode-guide
- Dragon Age: The Veilguard photo mode: https://www.thefpsreview.com/2024/09/10/dragon-age-the-veilguards-newest-feature-was-inspired-by-mass-effect-legendary-edition-bioware-says/ ;
  https://techradar.com/gaming/consoles-pc/bioware-confirms-dragon-age-the-veilguard-will-have-photo-mode-at-launch
- EA Sports FC 25 Highlighter: https://www.ea.com/games/ea-sports-fc/fc-25/news/fc-25-highlighter ;
  https://fifauteam.com/fc-25-replays-match-highlights/
- EA patent US 12,257,499 B2: https://patentsgazette.uspto.gov/week12/OG/html/1532-4/US12257499-20250325.html
- Cinematic Tools: http://framedsc.com/GameGuides/bf3.htm ;
  https://mp1st.com/features/inside-battlefield-community-pt-2-hattiwatti-guy-cinematic-tools
- OpenGameCamera: https://github.com/Cacaonut/OpenGameCamera
- VEXT-CinematicTools: https://github.com/Powback/VEXT-CinematicTools
- Portal AI and API: https://www.ea.com/en/games/battlefield/battlefield-6/news/portal-101-advanced-creations ;
  https://bofx01.github.io/bf6-docs/api/mod/functions/ ;
  https://bofx01.github.io/bf6-docs/api/mod/functions/SpawnAIFromAISpawner/

### Static references

- Strings, functions and records: the VAs in the tables above.
- Repo files: `re\type_names.txt` (4,747 module and class names), `re\typemap.json` (type
  records, sizes, reference records), `re\settings_dump.txt` (settings classes and fields),
  `build\live\settings-level-full.txt` (earlier live dump of one level's settings values).
- Scripts: `tools\research\common.py`, `xref_scan.py` and `disasm_func.py`; plus small
  read-only scan scripts kept outside the repo (string, byte-pattern and caller scans; class
  record, getter and vtable lookups). The install was listed by name only; table-of-contents
  headers were read, not their contents.
