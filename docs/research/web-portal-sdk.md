# Battlefield Portal SDK as a map of the engine

Research note `web-portal-sdk`, 2026-12-06. Campaign build 1.0.387.51411.

How this was done:

- Web sources: the SDK's TypeScript API in two versions, EA articles, community books and tools.
- Static reads of the campaign executable (the research copy in `re\`) with small capstone scripts.
- The project's own dumps: `re\type_names.txt`, `re\settings_dump.txt`, and
  `build\live\settings-level-full.txt` (recorded by the lead in a live session earlier today).
- A names-only listing of `<install>`.

The game was not touched for this note.

Evidence tags:

| Tag | Meaning |
|---|---|
| [static] | Read from the executable or a dump file on disk. The address is given. Values quoted from `build\live\settings-level-full.txt` were recorded live earlier by the lead; I read the file, not the game. |
| [web Sn] | From source Sn in section 6. |
| [inferred] | My reading. Not checked. |
| [unknown] | Not known. |

Everything below is about Battlefield 6 unless it says "older Frostbite". Facts marked that way
come from earlier Frostbite games and were not checked here.

## 1. Question and short answer

**Question.** Portal is DICE's official modding kit for Battlefield 6. What does its API say the
engine can do for a director: actors, animation, paths, objects, environment, cameras? Which of
those engine parts are in the campaign executable, and can the plugin reach them?

**Short answer.**

- Portal maps the engine's AI **orders**, not its animation. It can:
  - spawn AI soldiers with a class, one of 6 skins, a team and a name;
  - send them along a path to a point, to a point snapped to the navmesh, or to a point with
    line of sight;
  - have them patrol an editor-placed waypoint path, defend an area, idle or parachute;
  - set stance (3 values), gait (7 speeds) and a look-at point;
  - switch firing and targeting on or off, force fire, use gadgets, and press up to 3 timed
    buttons.

  [web S3]
- It has **nothing** for animation, emotes, poses, time scale or time of day. Map edits only add
  things; nothing can be removed. [web S1, S3]
- The engine parts behind those orders are in the **campaign executable** [static]:
  - the DiceAI agent modules (Move, Pathfollowing, WaypointFollowing, Focus, Weapon, Gadget,
    Targeting and 17 more);
  - the DiceAI waypoint, follower, spawner and action-station entities;
  - the Goap brain and action-state entities;
  - BTree.
- New in this pass, about engine entity events [static]:
  - An entity's event handler is **vtable slot 5**.
  - The event id at `event+8` is the djb2-xor hash of the event's name.
  - The DiceAI waypoint follower takes **Start, Stop, Pause, Resume**.
  - The DiceAI spawner takes **Spawn, Unspawn**.
  - The Goap `RequestActionStateEntity` takes **Request, End**.
  - The cutscene `ServerSequenceCharacterEntity` takes **Spawn, Despawn**.
  - The soldier takes **Enable, Disable, Kill, Revive, ManDown**.
- The Portal runtime itself is compiled into the campaign executable: the ModBuilder plugins and
  a QuickJS script host. [static] Its settings groups are registered in a campaign level. The
  script, map and strings file settings are empty and `LoadModFromDisk` is false; `ModFilePath`
  holds a string that has not been read. [static]
- **Most promising route:** drive the engine's own AI and sequence entities directly, without
  Portal scripts:
  1. Run one read-only census to see which of these entities live in a campaign level.
  2. Send entity events to the ones that exist.
  3. Then reach the DiceAI move orders.
- **For the Look page:** Portal's 14 screen effects and 121 parameters name the VisualEnvironment
  values that the plugin's global settings cannot reach: physical depth of field (aperture,
  sensor width, focus distance), white balance, colour correction, motion blur, height fog and
  exposure. The matching `Ve*` modules are in the executable. [web S3] [static]
- **For empty maps and a loader:**
  - Portal cannot remove anything.
  - Community readers of the MP level data report that game-mode logic sits in separate
    `_layers_gameplay/<mode>` subworlds. The world itself sits in `_layers_world` and
    `_layers_content`. [web S10]
  - The campaign executable has `-Level ` and `-Game.DefaultLayerInclusion` launch switches and
    layer-inclusion settings. [static]
  - The install holds the data of three MP levels: mp_abbasid, mp_badlands and mp_eastwood.
    [static] Whether the campaign executable can mount them is [unknown].
- **Confidence:**
  - High on what the API offers: two SDK versions were read.
  - Medium on the pairing of SDK names with engine classes. The classes and vtables are facts;
    the pairing is inferred.
  - Low on reusing the Portal runtime in the campaign.

**The user's research items against what Portal shows:**

| Item | What Portal shows | Where to go |
|---|---|---|
| Empty standalone maps | Edits are additive only [web S1]. Mode logic lives in its own subworlds [web S10]. | Route 4 |
| A loader straight into a level | Not in Portal. The campaign executable has `-Level`, `-Game.DefaultLayerInclusion`, a boot level and DSub levels [static]. | Route 4, checks 4-5 |
| Record mode | Camera types first person, third person (3 offsets), free and fixed; input locks [web S3]. | 2.3 Cameras |
| Path finding for placed actors | Move-to on the navmesh, validated move, line-of-sight move, waypoint patrol, 7 gaits, success and failure events [web S3]. | Routes 1-2 |
| Actors: any model, any animation, any weapon | 4 classes, 6 skins, 2 factions, 65 weapons, 391 attachments; no animation at all [web S3]. | Route 1 (action states, sequence characters) |

## 2. What the engine has

### 2.1 How Portal runs

| Fact | Evidence |
|---|---|
| The SDK is a Windows kit built on Godot 4.6.3. Maps are edited in Godot and exported as `<level>.spatial.json`, which is uploaded to the web Builder. | [web S1, S9, S10] |
| Map edits are additive. Terrain and key buildings cannot be removed. Non-uniform scale is not supported. | [web S1] |
| Logic is one TypeScript file (`Script.ts`) plus `Strings.json`, or blocks in the Rules Editor. EA recommends TypeScript for complex AI. | [web S1, S5] |
| Test games run with "Host Locally". The log is `PortalLog.txt` in a `Battlefield™ 6` folder under the Windows temp folder. | [web S3, S5] |
| The script host is QuickJS. The executable holds `QuickJS: ` (0x1486AF7A0) and `import * as main from 'main'; globalThis.mainModule = main;` (0x1486AFD58). | [static] |
| The executable also holds `import * as modlib from 'modlib'; globalThis.libModule = modlib;` (0x1486AFE80), the script paths `/native_data/Scripts/Portal;/data/Scripts/Portal` (0x1486AF6D0) and `/temp/PortalLog.txt` (0x147C583E8). | [static] |
| Rule blocks are JSON with the keys `/Actions`, `/Conditions`, `/Params`, `/Value`, `/GUID` (0x1488A4400 to 0x1488A4470). | [static] |
| SDK versions seen: 1.1.1.0 [web S4], 1.3.2.0 and 1.4.1.0 [web S5], 2.1.2.0 (current) [web S3]. | [web] |

Spawns are asynchronous. AI soldiers are Players that join and then deploy. Bots switched on in the
experience's rules cannot be scripted; only bots from `AI_Spawner` objects can. [web S7]

### 2.2 The Portal runtime inside the campaign executable

Classes, from `re\type_names.txt`, with ClassInfo and vtable found by the class getter
(`lea rax,[rip+ClassInfo]; ret` in slot 0) [static]:

| Class (module) | ClassInfo | vtable |
|---|---|---|
| ModBuilderEntity (ModBuilder) | 0x149AC8AF0 | 0x1488A3EA8 |
| BFServerModBuilderEntity (BFModBuilder) | 0x149985F10 | 0x1486ADCE8 |
| BFServerModBuilderInputRestrictionEntity | 0x149986030 | 0x1486ADC18 |
| ClientBFModBuilderCameraEntity | 0x1499864C0 | 0x1486AF288 |
| BFClientModBuilderEntity | 0x149986700 | 0x1486AEEA0 |
| BFServerModBuilderTrackerEntity | 0x149985DF0 | not looked up |
| BFServerModBuilderTriggerPlayerEventEntity | 0x149986270 | not looked up |
| ServerNetworkedModBuilderScoreboardEntity | 0x149986390 | not looked up |
| BFModBuilderPlayerEventToPlayerEntity | 0x149986AB0 | not looked up |
| BFUIModBuilderBindingEntity | 0x1497D1680 | not looked up |
| BFUIModBuilderCustomUIPackagerEntity | 0x1497DF3D0 | not looked up |

Plugins and other ModBuilder types, by name only [static]:

- **Core:** ModBuilderCorePlugin, ModBuilderArrayPlugin, ModBuilderChasePlugin,
  ModBuilderJsonPlugin, ModBuilderValueStore, ModBuilderThrottleManager.
- **Battlefield plugins:** BFModBuilderJsPlugin, BFModBuilderJsonPlugin, BFModBuilderSpawnPlugin,
  BFModBuilderSpatialPlugin, BFModBuilderLoadoutPlugin, BFModBuilderUIPlugin,
  BFModBuilderMessagePlugin, BFModBuilderDataStorePlugin, BFModBuilderAutoPlayersPlugin,
  BFModBuilderSocketPlugin, BFModBuilderLuaPlugin.
- **UI widgets:** BaseWidget, ButtonWidget, ContainerWidget, ImageWidget, TextWidget,
  WeaponImageWidget.

The public SDK says nothing about Lua; the Lua plugin is probably internal. [inferred]

Settings: the offsets come from `re\settings_dump.txt`; the values are from a campaign level
[static].

| Group (registered name) | Field | Offset | Value |
|---|---|---|---|
| ModBuilder | ModFile | +0x20 | empty (points at the shared empty string 0x149840FA4) |
| ModBuilder | ModFilePath | +0x28 | a heap string, not read |
| ModBuilder | LoadModFromDisk | +0x30 | false |
| BFModBuilder | SpatialFile, JsFile, TweakablesFile, StringsFile | +0x20, +0x28, +0x30, +0x38 | all empty |
| BFModBuilder | JsEnableDebugger | +0x40 | false |
| BFClient | LaunchExperiencesUsingCurrentExe | +0x47 | true |

Strings [static]:

- 127 of the 609 names in the SDK's `mod` namespace occur as exact strings in the executable.
- All of them are rules-engine or UI names:
  - the UI widget calls `AddUIText` through `SetUIWidgetVisible`, 0x1486AF378 to 0x1486AFCC0;
  - the variable, array and chase blocks, 0x1488A40E8 to 0x1488A4470 (for example
    `SetVariable` 0x1488A43A0 and `ChaseVariableOverTime` 0x1488A42A8);
  - `Wait` 0x1486AFE5C, `JsAction` 0x1486AFDF8 and `OngoingGlobal` 0x1486AFF10;
  - enum type names: `Maps` 0x147B9305C, `Cameras` 0x1486F56B0, `Factions` 0x147BC4260 and
    `VehicleList` 0x147BB8A00.
- `ID_GAMEMODE_MODBUILDER` (0x147BA9A10) sits beside the other game-mode ids.
- None of the gameplay calls appears as a string, nor as a djb2-xor, FNV-1 or FNV-1a hash
  (with or without lower case). The calls checked: the `AI*` family, `SpawnAIFromAISpawner`,
  `SpawnObject`, `SetCameraTypeFor*`, `AddEquipment`, `SetObjectTransform` and
  `EnableScreenEffect`. [static]
- So the gameplay calls are bound some other way, probably by GUID in data (the `/GUID` key is at
  0x1488A443C). [inferred]

### 2.3 The API by director need

All signatures are from SDK 2.1.2.0 [web S3] unless marked. "Engine side" is [static].

#### Actors: who and where

| SDK call | Parameters and values | Engine side |
|---|---|---|
| `SpawnAIFromAISpawner` | (spawner, [SoldierClass], [AIVariation], [name: Message], [team]); 15 overloads. SoldierClass: Assault, Engineer, Recon, Support. AIVariation: MarkedSoldier, Random, Skin1 to Skin6. | ServerDiceAISpawnerEntity 0x14996F2C0, vtable 0x14862CCA8, slot 5 0x141423760: events Spawn 0x0DC320DE, Unspawn 0xCE486545, and an unnamed 0x3EF4AA0B. Also ServerDiceAIPlayerSpawnerEntity (0x148742C00), ServerDiceAIWaveSpawnerEntity (0x14862CBA0), ServerFreeForAllAIPlayerSpawnerEntity (0x14862CF40), ServerDiceAISpawnManagerEntity (0x148740F50). |
| `AISetUnspawnOnDead`, `SetUnspawnDelayInSeconds`, `UnspawnAllAIsFromAISpawner`, `UnspawnObject` | spawner or object | as above |
| `Teleport` | (player or vehicle, destination: Vector, orientation in radians), "to a provided valid position" | ServerTeleportEntity 0x149953930, vtable 0x1485D1460, slot 5 0x140E141F0 compares `[event+8]` with 0x94BA5A24 = djb2x("Teleport") at 0x140E1430E. ServerTeleportAreaEntity 0x1499722E0, vtable 0x1486391B0, slot 5 0x141490BD0 does the same compare. ServerSoldierEntity slot 128 (at 0x1489A7480) = 0x14502C0D0, the teleport lead in the project notes, untested. The ECS strings `Teleport`, `NewTransform`, `TeleportTypeEnum` sit at 0x1487FC628 to 0x1487FC648. |
| `SetObjectTransform` | its object union includes Player in 2.1.2.0; 1.4.1.0 excluded Player and Vehicle [web S6] | Whether it moves a soldier: [unknown] |
| `DealDamage`, `Heal`, `Kill`, `ForceRevive`, `ForceManDown`, `SkipManDown` | player | ServerSoldierEntity 0x149AE2780, vtable 0x1489A7080, slot 5 0x14502C4C0: events Enable 0x8BA423E4, Disable 0xF90216B1, Kill 0x7C858647, Revive 0xC44DF8BE, ManDown 0x4DE2DA55, and unnamed 0x8308605A and 0x767E79EF. |
| `SetPlayerMaxHealth`, `SetPlayerIncomingDamageFactor`, `SetPlayerMovementSpeedMultiplier` | 1 to 500; 0 to 200 % in 5 % steps; a factor | ServerSoldierSettings, ServerGame settings (for example `SoldierDefaultMoveSpeedMultiplier` +0x5C) |
| `SetSoldierEffect` | 10 effects, including FreezeStatusEffect and ShadowSilhouette | [unknown] |
| `EnableAllInputRestrictions`, `EnableInputRestriction` | (player, bool); (player, RestrictedInputs: 20 values, bool). The npm copy says the second "currently does not seem to work". | BFServerModBuilderInputRestrictionEntity, vtable 0x1486ADC18 |
| `AddEquipment` | (player, Weapons (65) or Gadgets (64) or ArmorTypes, [WeaponPackage], [InventorySlots (9)]) | BFModBuilderLoadoutPlugin (name only) |
| `CreateNewWeaponPackage`, `AddAttachmentToWeaponPackage` | (WeaponAttachments: 391 values, package) | as above |
| `RemoveEquipment`, `ForceSwitchInventory`, `SetInventoryAmmo`, `SetInventoryMagazineAmmo`, `Resupply` | player, slot, amounts | as above |
| `GetSoldierState` | (player, SoldierStateNumber or SoldierStateBool (23) or SoldierStateVector (4: EyePosition, GetFacingDirection, GetLinearVelocity, GetPosition)) | |

Character choice in Portal stops at 4 classes, 6 skins and 2 factions (NATO, PaxArmata). There is
no way to pick a model. [web S3]

#### Animation and emotes

- **The SDK has no call or enum for animation, emotes, poses or gestures.** This holds in both
  versions read. [web S3, S4]
- link1345's `bf6-animation` library animates UI widgets and props only. [web S6]
- The nearest levers are below. Each gives the soldier's normal movement animation, nothing
  authored. [inferred]
  - `SetAiInput(player, AiInput, duration)` has 13 inputs: Crouch, FireWeapon, Interact, Jump,
    Prone, Reload, SelectCharacterGadget, SelectOpenGadget, SelectPrimary, SelectSecondary,
    SelectThrowable, Sprint, Strafe. The SDK comment says "Up to 3 simultaneous inputs
    (3 channels)". [web S3]
  - `AISetStance` takes Stand, Crouch or Prone. [web S3]
  - `AISetMoveSpeed` takes one of 7 gaits. [web S3]
- Engine side, related names [static]:

| Name | Address or note |
|---|---|
| ClientSoldierEmoteComponent (Battlefield, size 408) | ClassInfo 0x1492B6570, vtable 0x14861EBD0 |
| `SoldierEmote_*` values: GoGoGo, NeedARide, Ok, Spot, MoveToPosition, AttackCapturePoint, DefendCapturePoint, No, Sorry, NeedAmmo, FollowMe, NeedMedic, Thanks, NeedBackup | 0x14866D810 to 0x14866D9E8. These are squad callouts, not body animations [inferred from the names]. |
| `Emotes`, `Sprays`, `CommoRos…` | 0x147BB3F10, 0x147BB3F18, 0x147BB3F38: a customization and commo-rose group |
| ServerBFActionStateComponent (size 1464) | ClassInfo 0x1492D62F0, vtable 0x148648CA0 |
| ClientBFActionStateComponent (size 1552) | ClassInfo 0x1492D6230, vtable 0x148648FB0 |
| RequestActionStateEntity (Goap) | ClassInfo 0x149AC1130, vtable 0x1488745D8, slot 5 0x143798EC0: events Request 0x4D94CF94, End 0x0B87A32A |
| ServerActionStateBankEntity (Goap) | ClassInfo 0x149AC16F0, vtable 0x148875BF8 |
| ServerBrainComponent (Goap, size 464) | ClassInfo 0x1495FDEA0, vtable 0x1488759E0 |
| ServerSequenceCharacterEntity (cutscene characters) | ClassInfo 0x149A56FB0, vtable 0x148726188, slot 5 0x1421F1EB0: events Spawn 0x0DC320DE, Despawn 0xEFA4283F |
| ClientSequenceCharacterEntity | ClassInfo 0x149A56560, vtable 0x148724BA0 |
| ServerSequenceContainerSpawnEntity | ClassInfo 0x149A571F0, vtable 0x148725F68 |
| AnimationPoseTrack, ClientAnimationPoseTrack, ServerAnimationPoseTrack (GameplayTimeline) | type names only |

Reading: even Portal modders get only gaits, stances and button presses. So "any animation on any
actor" has no Portal precedent. The engine paths to study are the Goap action states and the
cutscene sequence characters. [inferred]

#### Paths and movement

| SDK call | What it does (SDK text) |
|---|---|
| `AIMoveToBehavior(player, position)` | "Sets a player a destination to move to." |
| `AIValidatedMoveToBehavior(player, position)` | "move to a valid position on navmesh near a location" |
| `AILOSMoveToBehavior(player, position)` | "move to a location with a line of sight to a specific position" |
| `AIWaypointIdleBehavior(player, waypointPath)` | "patrol a waypoint" path placed in Godot (`AI_WaypointPath`) |
| `AIDefendPositionBehavior(player, defendPosition, minDistance, maxDistance)` | defend an area |
| `AIIdleBehavior(player)` | current position becomes the idle point |
| `AIBattlefieldBehavior(player)` | act on its own: objectives, firing |
| `AIParachuteBehavior(player)` | use the parachute |
| `AISetMoveSpeed(player, MoveSpeed)` | InvestigateRun, InvestigateSlowWalk, InvestigateWalk, Patrol, Run, Sprint, Walk |
| `AISetStance(player, Stance)` | Crouch, Prone, Stand |
| `AISetFocusPoint(player, point, isTarget)` | look at a point |
| `GetWaypointPath(objId)`, `GetAllWaypointPaths()` | read the paths placed in the editor |
| Events | OnAIMoveToRunning, OnAIMoveToSucceeded, OnAIMoveToFailed; OnAIWaypointIdleRunning, Succeeded, Failed; OnAIParachuteRunning, Succeeded |

All behaviour calls "only work for AI players". [web S3]

- **Queued paths (the RTS idea):** start the next move in `OnAIMoveToSucceeded`. [inferred]
  EA's "Follow" sample re-issues `AIMoveToBehavior` in a loop. [web S1]
- One tutorial author "was not able however to make an ai follow a waypoint path". [web S7]
- **Navigation rules**, measured on live bots by the Toolbox author (BF6 multiplayer) [web S8]:
  - doorways need about 0.9 m; steps up to 0.4 m; slopes under about 50°;
  - placed objects get no jump, drop or vault links; placed ladders are climbed;
  - navigation ends at the combat area;
  - a bot that cannot reach its target stops at the nearest reachable patch;
  - a bot that starts off the navmesh walks straight and jumps once;
  - navigation under placed objects is rebuilt in 16 m squares at the start.

Engine side [static]:

| Kind | Names and addresses |
|---|---|
| Gaits | `DesiredMoveSpeed_Sprint` 0x14874A0A0, `_Investigate_Run` 0x14874A0B8, `_Investigate_SlowWalk` 0x14874A188, `_Patrol` 0x14874A1D0, `_Investigate_Walk` 0x14874A1E8, `_Run` 0x14874A210, `_Walk` 0x14874A228. These are the same 7 values as Portal's MoveSpeed. |
| Results | `ManeuverModuleState_Failed` 0x14874A148, `_Completed` 0x14874A168, and reasons such as `Failed_TargetVision` 0x14874A0F0 and `Failed_HumanPlayerDistance` 0x14874A080 |
| DiceAI modules | ActionStationModule, AgentModule, AwarenessModule, CommunicationModule, EnvironmentalPOIModule, EvasionModule, FocusModule, GadgetModule, HearingModule, InteractionModule, LocomotionModule, ManeuverModule, MoveModule, ObjectiveModule, PathfollowingModule, PositioningModule, ReinforcementsModule, TargetingModule, TokenModule, VehicleModule, VisionModule, WaypointFollowingModule, WeaponModule |
| Movement helpers | IMoveToPosExtent, FlyingMoveToPosExtent, HoverMoveToPosExtent, SteeringBehaviorBase, DiceAIUnstuckActionTeleport, DiceAIUnstuckActionInputAction, SimpleBurstFiringBehavior, AimSweepBehavior |
| ServerDiceAIWaypointEntity | ClassInfo 0x149A5AE50, vtable 0x148742A28, slot 5 0x14240B6C0: events Teleport 0x94BA5A24, Continue 0x13E59F84, and an unnamed 0x60D6391D |
| ServerDiceAIWaypointFollowerEntity | ClassInfo 0x149A5AF70, vtable 0x1487421D0, slot 5 0x14240CC10: events **Start 0x0DC0EFA5, Stop 0x7C89BB7D, Pause 0x0DD8DDF7, Resume 0xC44B5C3C** |
| Other DiceAI entities | WaypointAbort 0x149A5AD30 / 0x148742938; AddFocusPOI 0x149A5B510 / 0x1487423C0; ScriptedPOI 0x149A5B630 / 0x1487424B0; ActionStationAssign 0x149A5B750 / 0x148743938 (slot 5 0x142424E70, unnamed event 0x3EA93F4E); ActionStation 0x149A5B870 / 0x148743850; ScriptedTargetingScope 0x149A5A0D0 / 0x148741748; ScriptedFiringScope 0x149A5B1B0 / 0x1487420E0; SetTargetOverride 0x149A5A790 / 0x148742F68; GoldenPath 0x149A5A310 / 0x148743058; DiceAIState 0x149A5C830 / 0x148746220; ProjectPositionToNavMesh 0x149A5C5F0 / 0x148745DB8 (ClassInfo / vtable) |
| DiceAI components | ServerAIControlComponent 0x149507EF0 / 0x14873E730 (size 120, parent ServerDiceAITargetComponent); ServerDiceAIWeaponsComponent 0x149507DC0 / 0x14873E368 (size 208) |
| Other AI | ServerNavmeshGeneratorEntity 0x149A653E0 / 0x148764850; BehaviorTreeEntity 0x149996270 / 0x1486F2BA0; BehaviorInjectionEntity 0x149996150 / 0x1486F2D50; ServerDiceAISquadOrdersEntity, ServerDiceAIObjectiveEntity (names only) |

Path-finding settings, with values from a campaign level [static]:

| Group | Field | Offset | Value |
|---|---|---|---|
| DicePathfinding | MaxSlicedPathUpdateTime | +0x28 | 0.1 |
| DicePathfinding | MaxPartialPathEndDistance | +0x2C | 50.0 |
| DicePathfinding | RunPathfindingOnJobs | +0x30 | true |
| DicePathfinding | SmoothPatchedPaths | +0x32 | true |
| DicePathfinding | NavPowerFixedHeapSizeKb | +0x24 | 0 |
| DrakeSystem | PauseNavMeshGeneration, EnableDrake | +0x92, +0x93 | false, true |
| DrakeSystem | EnableBakedNavmesh, EnableNavMeshGeneration | +0xA1, +0xA8 | true, true |
| DrakeDebug | EnableNavMesh, Enable | +0xF2, +0xF8 | false, false |
| Pathfinding | DrawNavMesh | +0x34 | 0 |
| DiceAISpawnSettings | GamemodeAutoSpawn | +0x20 | false |
| Server | IsAiEnabled | +0x157 | true |

DrakeDebug has fields named `EnableRecastBuildLog` and `ChfDraw`. DicePathfinding has
`NavPowerFixedHeapSizeKb`. These suggest Recast-style and NavPower-style navigation code side by
side. [inferred]

#### Objects: props and prefabs

- `SpawnObject(prefab, position, rotation, scale)` returns the object, or undefined if the type
  has no object. [web S3]
- `prefab` is a value of `RuntimeSpawn_Common` or of one of 29 per-map lists (two overloads).
  [web S3]
- **Common (1,500 entries)** holds 970 `SFX_`, 311 `FX_` and the gameplay objects: `AI_Spawner`,
  `AI_WaypointPath`, `AreaTrigger`, `CapturePoint`, `DeployCam`, `VehicleSpawner`, `WorldIcon`.
  It also holds `MannequinRotation_01`, `FiringRange_MannequinRotation_01/02` (firing-range
  dummies, by their names) and `PlayerCustomization_Backpacks_*` and `_Headgear_*` props. There
  is no soldier-in-a-pose prefab. [web S3] [inferred]

Per-map prefab lists [web S3]:

| List | Entries | List | Entries | List | Entries |
|---|---|---|---|---|---|
| abbasid | 1,346 | eastwood | 944 | granite-underground | 1,487 |
| aftermath | 1,496 | fire-storm | 746 | isolated | 876 |
| atoll | 712 | golmud-railway | 1,189 | limestone | 927 |
| badlands | 891 | granite-carrier | 714 | ocean | 2,142 |
| battery | 1,232 | granite-downtown | 1,456 | outskirts | 842 |
| capstone | 610 | granite-marina | 1,417 | paradise | 1,005 |
| contaminated | 1,346 | granite-military-rnd | 1,064 | plaza | 1,376 |
| dry-lake | 769 | granite-military-storage | 1,128 | sand | 1,403 |
| dumbo | 1,499 | granite-residential-north | 909 | subsurface | 980 |
|  |  | granite-tech-center | 834 | tungsten | 877 |

Moving objects [web S3]:

- `MoveObject(obj, posDelta, [rotDelta])` and `RotateObject`.
- `MoveObjectOverTime(obj, posDelta, rotDelta, time, loop, reverse)`.
- `OrbitObjectOverTime(obj, transform, time, radius, loop, reverse, clockwise, [axis])`.
- `SetObjectTransform(obj, transform)` and
  `SetObjectTransformOverTime(obj, transform, time, loop, reverse)`.
- `StopActiveMovementForObject`.
- The object types these accept: Bomb, EmplacementSpawner, FixedCamera, InteractPoint,
  LootSpawner, MCOM, SFX, SpatialObject, Spawner, VehicleSpawner, VL7Cloud, VO, WorldIcon,
  BlockingSphere, Player.

Engine side:

- By name, the spawn and spatial plugins (`BFModBuilderSpawnPlugin`,
  `BFModBuilderSpatialPlugin`) and the ECS spawn names `EcsSpawn` and
  `EcsSpawnVariantChooserRandom/RoundRobin` (0x1487FC608 to 0x1487FC698). [static]
- How a RuntimeSpawn value maps to an asset is [unknown].
- The High Poly author found that mode partitions hold `SpatialPrefabReferenceObjectData` and
  `EcsRuntimePrefabAsset`. [web S10]
- The catalog tool renders every prefab to a picture. Its Granite list-to-map pairing is a guess.
  [web S9]

#### Environment and look

- `EnableScreenEffect(player, ScreenEffects, enable)` [web S3]. The 14 ScreenEffects are
  ColorCorrection, DepthOfField, FilmGrain, FilmicEffects, Fog, MotionBlur, Night, Saturated,
  Stealth, ToneMap, UnitologyGlyphs, Vignette, VL7 and WhiteBalance.
- `SetScreenEffectParameter(parameter, value)` has 77 float, 27 bool and 17 vector parameters.
  The SDK comment says "Parameter values are shared to all players". [web S3]

Parameters a director would want, grouped [web S3]:

| Group | Parameters |
|---|---|
| Depth of field | `DOF_Aperture`, `DOF_SensorWidth`, `DOF_FocusDistance`, `DOF_BlurFactor`, `DOF_BlurAdd`, `DOF_Anisotropy`, `DOF_OpticalVignetting`; bools `DOF_EnableChromaticAberration`, `DOF_EnableCompositeNearBlur`, `DOF_EnableOverBlurringUpsample` |
| White balance | `WhiteBalance_Temperature`, `WhiteBalance_Tint` |
| Colour | `ColorCorrection_Saturation`; vectors `ColorCorrection_Highs`, `_Mids`, `_Shadows`, `_Offset` |
| Motion blur | `MotionBlur_Scale`, `MotionBlur_Offset` |
| Fog | `Fog_HeightFog_Altitude`, `_Depth`, `_StartDistance`, `_EndDistance`, `_VisibilityRange`, `_FollowCamera`; `Fog_ForwardLightScattering_*` (6); bools `Fog_HeightFog_Enable`, `Fog_ParticipatingMedia_*` (7) |
| Exposure and bloom | `ToneMap_Exposure_Value`, `_Compensation`, `_LightAdaptationTime`, `_DarkAdaptationTime`; `ToneMap_LocalExposure_*` (8); `ToneMap_Bloom_GaussianSharpness`; vector `ToneMap_Bloom_Scale` |
| Lens | `FilmicEffects_LensDistortion_Gain`, `_CubicGain`, `_Stretch`, `_Center*`; `FilmicEffects_ChromaticAberration_*` (5); `FilmicEffects_Vignetting_*`; `Vignette_Opacity`, `Vignette_Exponent`; vectors `Vignette_Scale`, `Vignette_Offset`; lens-dirt vectors |
| Grain | `FilmGrain_*` (7 floats); vectors `FilmGrain_ColorScale`, `FilmGrain_TextureScale` |

Other environment calls [web S3]:

- VFX: `EnableVFX`, `MoveVFX`, `SetVFXColor`, `SetVFXScale`, `SetVFXSpeed`.
- Water: `SetWaterLevel`, `SetWaterBeaufortScale`, `SetWaterWaveAmplitude`.
- Other: `SetVL7CloudEffects`; the sound calls `PlaySound`, `PlayVO`, `LoadMusic`, `PlayMusic`,
  `SetMusicParam`.
- There is no time of day, sun angle, weather or time scale.

Engine side: the VisualEnvironment module names [static].

| Module | Address | Module | Address |
|---|---|---|---|
| VeColorCorrection | 0x148A0A900 | VeFog | 0x148A0A71C |
| VeDof | 0x148A0A8DC | VeSky | 0x148A0A730 |
| VeWhiteBalance | 0x148A0A8B0 | VeOutdoorLight | 0x148A0A740 |
| VeTonemap | 0x148A0A8E8 | VeWind | 0x148A0A714 |
| VeMotionBlur | 0x148A0AB50 | VeOcean | 0x148A0A728 |
| VeFilmicEffects | 0x148A0A860 | VeSunFlare | 0x148A0A6B0 |
| VeFilmGrain | 0x148A0A880 | VeLensFlares | 0x148A0A6D0 |
| VeVignette | 0x148A0A8D0 | VeDynamicEnvmap | 0x148A0A6E0 |
| VeRadialBlur | 0x148A0A890 | VePlanarReflection | 0x148A0A6F0 |
| VeLensScope | 0x148A0A8A0 | VeDebug | 0x148A0A838 |

More engine names [static]:

- `ScreenEffectComponent` (WorldSim) is at 0x148A0AF20.
- Blend places: `ScreenEffectBlendLocation_BeforeFinalPost` 0x148A0A478 and `_AfterFinalPost`
  0x148A0A448. Frame types: `ScreenEffectFrameType_*`, 0x148A0A390 to 0x148A0A4D8.
- Each Portal screen effect pairs with a `Ve*` module of the same name. The pairing is by name
  only. [inferred]
- The project notes already have the VE manager global (0x1491F89C0) and its module map (+0x4748,
  count +0x4750).

#### Cameras and input (record mode)

- `SetCameraTypeForAll(Cameras, [cameraIndex])` and
  `SetCameraTypeForPlayer(player, Cameras, [cameraIndex])`. The camera types are FirstPerson,
  ThirdPerson, Free and Fixed. [web S3]
- `SetThirdPersonCameraPositionForAll/ForPlayer(followDistance, followHeight, shoulderOffset)`,
  "(Default 2.5, 0.2, 0.6)". [web S3]
- `SetFreeCameraCollisionForAll/ForPlayer(enabled)`, "(Default true)". [web S3]
- `GetFixedCamera(objId)` returns a FixedCamera placed in Godot. `SetSpectatingFilters*` also
  exists. [web S3]
- SDK 1.1.1.0 has neither `SetThirdPersonCameraPosition*`, `SetFreeCameraCollision*`,
  `SetAiInput` nor `SetScreenEffectParameter`. [web S4]
- Engine side: ClientBFModBuilderCameraEntity, vtable 0x1486AF288, client side. Also the
  `Cameras` settings group (`RenderModeSwitchBlendTime` +0x44 = 0.2) and the type name
  `WaypointCameraBlend`. [static]
- Reading: the engine has a third-person follow camera with three offsets. That camera on an
  actor would suit record mode. Whether a campaign level has an instance is [unknown].

### 2.4 Maps

Sources: the 29 `Maps` values are from [web S3]. Level IDs and public names are from the book
[web S5], which documents SDK 1.4.1.0, and from the catalog [web S9]. Only three MP levels have
data in `<install>` [static].

| Maps value | Level ID | Public name | Data in `<install>` |
|---|---|---|---|
| Abbasid | MP_Abbasid | Siege of Cairo | yes |
| Aftermath | MP_Aftermath (also MP_Aftermath_Portal) | Empire State | no |
| Atoll | MP_Atoll | Atoll | no |
| Badlands | MP_Badlands | Blackwell Fields | yes |
| Battery | MP_Battery | Iberian Offensive | no |
| Capstone | MP_Capstone | Liberation Peak | no |
| Contaminated | MP_Contaminated | Contaminated | no |
| DryLake | not found | not found | no |
| Dumbo | MP_Dumbo | Manhattan Bridge | no |
| Eastwood | MP_Eastwood | Eastwood | yes |
| Firestorm | MP_FireStorm | Operation Firestorm | no |
| GolmudRailway | MP_GolmudRailway | Railway to Golmud | no |
| Granite_Carrier | not found | not found | no |
| Granite_ClubHouse | MP_Granite_ClubHouse_Portal | Golf Course | no |
| Granite_MainStreet | MP_Granite_MainStreet_Portal | Downtown | no |
| Granite_Marina | MP_Granite_Marina_Portal | Marina | no |
| Granite_MilitaryRnD | MP_Granite_MilitaryRnD_Portal | Area 22B | no |
| Granite_MilitaryStorage | MP_Granite_MilitaryStorage_Portal | Redline Storage | no |
| Granite_TechCampus | MP_Granite_TechCampus_Portal | Defense Nexus | no |
| Granite_Underground | MP_Granite_Underground_Portal | Complex 3 | no |
| Isolated | MP_Isolated | Tsuru Reef | no |
| Limestone | MP_Limestone | Saints Quarter | no |
| Ocean | MP_Portal_Ocean | Portal Ocean | no |
| Outskirts | MP_Outskirts | New Sobek City | no |
| Paradise | not found | not found | no |
| Plaza | MP_Plaza | Cairo Bazaar | no |
| Sand | MP_Portal_Sand | Portal Sandbox | no |
| Subsurface | MP_Subsurface | Hagental Base [S5]; Subsurface [S9] | no |
| Tungsten | MP_Tungsten | Mirak Valley | no |

`IsCurrentMap(Maps)` exists, but the SDK comment says it "currently does not work at all".
[web S3] The High Poly survey also lists `mp_granite`, `mp_propaganda` and `mp_portal_lobby`.
[web S10]

### 2.5 SDK names checked against `re\type_names.txt`

`re\type_names.txt` lists the 4,747 named runtime classes of the campaign executable. Data
classes (`...EntityData`) are mostly not in it. So "absent" below means absent from the runtime
class list, not absent from the game. [inferred]

| SDK object or concept | Engine runtime types found (module) [static] |
|---|---|
| AI_Spawner, Spawner | ServerDiceAISpawnerEntity (Battlefield), ServerDiceAISpawnManagerEntity (DiceAI) |
| AI_WaypointPath, WaypointPath | ServerDiceAIWaypointEntity, ServerDiceAIWaypointFollowerEntity, ServerDiceAIWaypointAbortEntity, WaypointFollowingModule (DiceAI); WaypointCameraBlend (Cameras); WaypointParameterEvent (ExampleGameplayCommon) |
| AreaTrigger | ServerAreaTriggerEntity (ExampleGameplayServer), ServerSPAreaTriggerEntity (vtable 0x14862E9C0), ObjectAreaTriggerEntity (Entity), ServerCombatAreaTriggerEntity, ServerDeathAreaTriggerEntity |
| CapturePoint | ServerCapturePointEntity, ClientCapturePointEntity, CapturePointsManager (Battlefield) |
| CombatArea | CombatAreaEntity (ExampleGameplayCommon), BFUICombatAreaEntity |
| InteractPoint | ServerInteractPointEntity, ServerInteractPointComponent, door and ladder variants (Battlefield) |
| LootSpawner | ServerLootSpawnerEntity, ServerLootSpawnerComponent, ServerLootSpawnPointComponent |
| SpawnPoint | SpawnPointComponent (ExampleGameplayCommon), SpawnPointAssignmentEntity |
| WorldIcon | DiceUIWorldIconMarkerEntity, DiceUIWorldIconWidgetEntity and others (DiceUI) |
| ScreenEffects | ScreenEffectComponent (WorldSim) |
| Teleport | ServerTeleportEntity (ExampleGameplayServer), ServerTeleportAreaEntity, DetectTeleportEntity, TeleportTransformEntity and the TeleportFloat/Vec2/Vec3/Vec4 and Threshold families (Entity), TeleportTypeEnum (EcsIntegration), DiceAIUnstuckActionTeleport (DiceAI) |
| Emotes | ClientSoldierEmoteComponent only |
| Portal UI | BaseWidget, ButtonWidget, ContainerWidget, ImageWidget, TextWidget, WeaponImageWidget (BFModBuilder) |
| Absent from the list | Mannequin, EmplacementSpawner, MCOM, RingOfFire, VehicleSpawner, BlockingSphere, FixedCamera, PolygonVolume, OBBVolume, AlternateSpawn, SpatialPrefab, RuntimePrefab, DeployCam, PlayerCustomization |

None of the checked prefab names occurs as a string in the executable (for example `AI_Spawner`
and `AI_WaypointPath`). Prefab names are data. [static]

### 2.6 Level data and loading: empty maps and a loader

Install, names and sizes only [static]:

- `<install>\Data\Win32\game\glaciermp\levels\` holds `mp_abbasid.toc` (4,517,990 bytes),
  `mp_badlands.toc` (4,356,116) and `mp_eastwood.toc` (5,197,873).
- `<install>\Data\Win32\game\glacierflow\flow_mainmenu`, plus the top-level `characters`,
  `globals`, `ui`, `vehicles` and `weapons` TOC files.
- The campaign's own data is under `<install>\Data\Win32\SP` and
  `<install>\Update\BF6_SAN1_DLC\Data\Win32\SP`. The latter has
  `game\glaciersp\levels\gla_sp_campaign\gla_sp_campaign.toc` (16,529,686 bytes) and
  `sp_bootlevel.toc` (8,134).

Level and launch strings in the campaign executable [static]:

| String | Address |
|---|---|
| `Game/GlacierSP/Levels/SP_BootLevel/SP_BootLevel` | 0x1485F5C38 |
| `Game/GlacierSP/Levels/DSUB_SP_Infiltration/DSUB_SP_Infiltration` | 0x1485F6140 |
| `DSubLevel`, `ContinueFromCheckpoint` | 0x1485F6180, 0x1485F6120 |
| `-Level ` | 0x1485F5C90 |
| `-Game.DefaultLayerInclusion` | 0x1485F5D78 |
| `-launchExperience`, `-forceCrossLaunch`, `-dataPath` | 0x1485F5E10, 0x1485F5DF8, 0x1485F5E28 |
| `launchcontext.dbo`, `LAUNCHCONTEXT 1.0.0` | 0x1485F5D60, 0x1485F5FA8 |
| `MP_Abbasid`, next to `ID_GAMEMODE_CONQUEST`, `_BREAKTHROUGH`, `_RUSH`, `_MODBUILDER` and server tags | 0x147BA99A0 |

No `Levels/MP_` path string is in the executable. So the `MP_Abbasid` string looks like
server-browser data, not a level path. [static] [inferred]

Settings, with values from a campaign level [static]:

| Group | Field | Offset | Value |
|---|---|---|---|
| Game | InitialDSubLevel | +0x38 | a heap string, not read |
| Game | InstallationLevel | +0x60 | a heap string, not read |
| Game | DefaultLayerInclusion | +0x70 | a heap string, not read |
| Game | StartPoint, ActiveGameModeViewDefinition | +0x90, +0x88 | empty |
| Game | EnableDefaultLayerInclusion | +0xD2 | true |
| Entity | LayerInclusionTable | +0x20 | an object |
| Entity | DSubLevelSuperBundle | +0x28 | empty |
| Entity | SublevelInclusionOverride | +0x30 | a small value |
| Entity | SpawnSubLevelsFromLogic | +0x54 | false |
| ServerGame | SavePoint, Playlist | +0x28, +0x30 | heap strings, not read |
| ServerGame | IsSoldierAnimationEnabled, DisableCutscenes, LoadSavePoint | +0x94, +0x9B, +0x9C | true, false, false |
| SinglePlayerLevels | Levels | +0x20 | an array |

How the MP level data is built, read by community tools from the shipped data [web S10]:

- A level root links its subworlds with `SubWorldReferenceObjectData`, each with an AutoLoad
  flag.
- These auto-load: `_Layers_World/World`, `_Layers_Content/Content` and
  `_Layers_Gameplay/Gameplay`.
- These do not: `Marketing`, `_Layers_Tools`, `_Layers_Autotests` and `Lighting_*`.
- Game-mode logic sits in `_layers_gameplay/<mode>` subworlds. A walk from the root reached
  38,226 placements and no gameplay entity; a walk from a mode subworld reached 2,701.
- Granite levels have no `_layers_world`. Their world is in named subworlds: WORLD,
  CONTENT_NonStreaming, ROADS, Vista_LG/Med, BLOCKOUT, GAMEPLAY, PATHFINDING.
- `mp_portal_sand` has only Content and GAMEPLAY.
- The tool mounts an install in about 16 s, indexes it in about 19 s and walks a level in about
  50 s (1.4 s when cached).

Reading:

- An "empty map" would be a level's root, World and Content without its Gameplay subworlds.
  [inferred]
- In older Frostbite games, `-Game.DefaultLayerInclusion` picked a level's gameplay layers by key,
  for example a game mode. Whether BF6 uses the same form is [unknown]. [inferred, older
  Frostbite]
- Whether the campaign executable can mount the MP level data in `<install>\Data\Win32` is
  [unknown].

## 3. Routes ranked

| Rank | Route | How it works in the plugin | Known | Unknown | Risk | First experiment |
|---|---|---|---|---|---|---|
| 1 | Entity events to engine entities already in a campaign level | Find instances with `census` (its samples give addresses). Call the entity's slot-5 handler on a game thread with an event whose id is at +8. Candidates: waypoint follower Start/Stop/Pause/Resume, DiceAI spawner Spawn/Unspawn, RequestActionStateEntity Request/End, sequence character Spawn/Despawn. | Slot 5 is the handler. Ids are djb2-xor of names. The id sets above. [static] | Which of these entities exist in a campaign level. The rest of the event struct (the project notes give `{vtable 0x148588E40, u32 id}` for the Goap brain). What an entity does without its level logic. | Medium: a call into game code; a wrong struct can crash. | Live check 1 (read-only census). Then, with the user's go-ahead, one Pause and Resume on a waypoint follower, if one exists. |
| 2 | DiceAI orders on campaign soldiers: move to, waypoint follow, focus, stance, gait (the engine side of `mod.AI*`) | If NPCs carry DiceAI components, find an agent's MoveModule or PathfollowingModule and the call that sets a destination. Set gait with the `DesiredMoveSpeed` values. | Modules, entities and vtables [static]. Portal shows these orders work in MP [web S3]. | The function behind each order (bound by GUID, not by name [inferred]). Whether campaign NPCs run DiceAI, Goap or both. | High: new reverse engineering; calls into AI code. | Live check 1. Then offline, with the game closed: follow the code of vtables 0x1487421D0 (follower) and 0x148742A28 (waypoint) to the module calls. |
| 3 | VisualEnvironment parameters for the Look page | Walk the VE manager's module map (global 0x1491F89C0, map +0x4748, count +0x4750). Find VeDof, VeWhiteBalance, VeColorCorrection, VeMotionBlur, VeFog and VeTonemap. Write the fields that Portal names. | Module names [static]. Parameter names [web S3]. The global grading settings do nothing (project notes). | Field offsets inside each module's state. Whether the level's VE entities rewrite them every frame. | Low to medium: data writes, and they change the picture. | Read-only walk of the module map. Then one A/B write with `frame save`, after telling the user. |
| 4 | Empty maps from level layers (offline first) | Read the subworld lists of the three MP level TOCs offline, with the method of [web S10]. Read the live layer settings (check 4). | MP level layout [web S10]. Switches and settings in the campaign executable [static]. | Whether the campaign can load an MP level at all. The inclusion key form in BF6. | Low offline. Any launch with switches is the user's call. | Live check 4, then a header read of `mp_eastwood.toc`. |
| 5 | Host the Portal runtime in the campaign | Set `ModBuilder.LoadModFromDisk` and `BFModBuilder.JsFile`/`SpatialFile`, and get a ModBuilderEntity created. | Runtime and settings are compiled in and registered [static]. | Nearly everything. No ModBuilderEntity is expected in a campaign level, and MP-only data (spawners, prefabs) is missing. | Very high. Not recommended now. | Only the ModBuilder rows of check 1 (expected 0). |

## 4. Live checks for the lead

Checks 1 to 6 are read-only and change nothing on screen. Check 7 changes the picture: tell the
user first. Hex below is little-endian as `r` prints it.

1. **One wide census of the entity vtables:**
   `census 0x1485D1000 0x1489A8000 0x140001000 0x146A9F5A0 20000 2`
   - Look up the rows below in `entries`.
   - If `distinct` exceeds 20000, raise `max`. If the reply is too long, use the ranges in
     check 2.
   - `complete: false` makes the counts lower bounds.
   - A count is the number of aligned pointers to that vtable, which is nearly always one per
     object.
   - Expected values are [inferred]:

   | vtable | Class | Expected |
   |---|---|---|
   | 0x148644288 | ClientSPAICharacterEntity | about the NPC count (31 on 2026-12-06; compare `actor soldiers`). This row calibrates the rest. |
   | 0x148643910 | ServerSPAICharacterEntity | about the same, if the server runs in the process |
   | 0x1489A7080 | ServerSoldierEntity | 1 (the player) or 0 |
   | 0x148648CA0, 0x148648FB0 | Server/ClientBFActionStateComponent | about the soldier count |
   | 0x14861EBD0 | ClientSoldierEmoteComponent | the soldier count, or 0 |
   | 0x14873E730, 0x14873E368 | ServerAIControlComponent, ServerDiceAIWeaponsComponent | about the NPC count if NPCs are DiceAI agents |
   | 0x1488759E0 | ServerBrainComponent (Goap) | about the NPC count if NPCs are Goap agents |
   | 0x1487421D0, 0x148742A28, 0x148742938 | waypoint follower, waypoint, waypoint abort | 0 or more; any non-zero count means the level uses waypoints |
   | 0x148743938, 0x148743850 | action-station assign, action station | 0 or more |
   | 0x1487423C0, 0x1487424B0, 0x148741748, 0x1487420E0, 0x148742F68, 0x148743058, 0x148746220 | focus POI, scripted POI, targeting scope, firing scope, target override, golden path, AI state | 0 or more |
   | 0x14862CCA8, 0x14862CF40, 0x14862CBA0, 0x148742C00, 0x148740F50 | the DiceAI spawners and spawn manager | 0 (MP types); any non-zero count is news |
   | 0x148643230, 0x1486436D8 | Server/ClientSPAICharacterSpawnEntity | 1 or more |
   | 0x1488745D8, 0x148875BF8 | RequestActionStateEntity, ServerActionStateBankEntity | 0 or more |
   | 0x148726188, 0x148724BA0, 0x148725F68 | sequence characters, container spawn | 0 or more; non-zero means cutscene characters are loaded |
   | 0x1486F2D50, 0x1486F2BA0 | BehaviorInjectionEntity, BehaviorTreeEntity | 0 or more |
   | 0x1485D1460, 0x1486391B0, 0x14862E9C0 | ServerTeleportEntity, ServerTeleportAreaEntity, ServerSPAreaTriggerEntity | 0 or more |
   | 0x1486ADCE8, 0x1486ADC18, 0x1486AF288, 0x1486AEEA0, 0x1488A3EA8 | ModBuilder entities | 0 |
   | 0x148745DB8, 0x148764850 | ProjectPositionToNavMesh, NavmeshGenerator | 0 or more |

2. **Narrow fallbacks.** Use the same code range, `max 1024`, `samples 2`:
   - `0x14861E000 0x14864A000` (soldiers, spawn, action state, emote)
   - `0x14873E000 0x148746300` (DiceAI)
   - `0x148874000 0x148876000` (Goap)
   - `0x148724000 0x148726200` (sequences)
   - `0x1486F2000 0x1486F3000` (BTree)
   - `0x1486AD000 0x1486AF300` and `0x1488A3E00 0x1488A3F00` (ModBuilder)
   - `0x1485D1400 0x1485D1500` (teleport)
   - `0x1489A7000 0x1489A7100` (server soldier)

3. **Static equals live, a sanity check** (no ASLR):
   - `r 0x1489A7480 8` gives `d0c0024501000000` (= 0x14502C0D0, ServerSoldierEntity slot 128).
   - `r 0x1487421F8 8` gives `10cc404201000000` (= 0x14240CC10, waypoint follower slot 5).
   - `r 0x1485D1488 8` gives `f041e14001000000` (= 0x140E141F0, ServerTeleportEntity slot 5).
   - `str 0x1486AFD58` gives `import * as main from 'main'; globalThis.mainModule = main;`.
   - `str 0x1485F5D78` gives `-Game.DefaultLayerInclusion`.

4. **Level and launch strings** (read-only). Get each group's instance with
   `py -3.12 tools/live/bf6live.py settings`. Add the field offset to the instance address by
   hand, run `r <that address> 8` to get the pointer (little-endian), and `str <pointer> 512` to
   read it:
   - `Game` +0x70 `DefaultLayerInclusion`: expected a key list; the form is [unknown].
   - `Game` +0x38 `InitialDSubLevel`: expected a `Game/GlacierSP/Levels/DSUB_SP_*` path
     [inferred from 0x1485F6140].
   - `Game` +0x60 `InstallationLevel`.
   - `ServerGame` +0x30 `Playlist` and +0x28 `SavePoint`.
   - `ModBuilder` +0x28 `ModFilePath`.
   - `Entity` +0x20 `LayerInclusionTable`: an object, so use `r <pointer> 0x80`.
   - `SinglePlayerLevels` +0x20 `Levels`: an array; read 0x40 bytes before and after the
     pointer.

5. **Settings confirmations** (read-only `setting get`):
   - `setting get ModBuilder 0x30 bool` gives false.
   - `setting get BFModBuilder 0x40 bool` gives false.
   - `setting get Server 0x157 bool` gives true.
   - `setting get DiceAISpawnSettings 0x20 bool` gives false.
   - `setting get DrakeSystem 0x93 bool` gives true.
   - `setting get BFClient 0x47 bool` gives true.

6. **Watch one entity per kind**, only if check 1 found instances. Pick a waypoint follower, a
   RequestActionStateEntity or a sequence character:
   - `vprobe add <sample>`, wait about 30 s, `vprobe list`, then `vprobe remove <sample>`.
   - Expected: slot 5 is called only when level logic sends an event. The per-frame slots show
     which of these entities tick.
   - Then `r <sample> 0x100`. Look for a pointer to a soldier from `actor soldiers`. That shows
     which soldier the entity drives.

7. **Changes the picture; tell the user first.** Navmesh debug drawing:
   - Run `setting set DrakeDebug 0xF8 bool 1`, then `setting set DrakeDebug 0xF2 bool 1`, then
     `frame save navmesh-1`, then `setting restore all`.
   - Expected: probably no change, because debug drawing is likely stripped from retail.
     [inferred]

## 5. Open questions

1. How are the `mod.*` gameplay calls bound to native code? Neither their names nor their name
   hashes are in the executable. GUID-keyed data is a guess.
2. Do campaign NPCs run DiceAI agents, Goap brains, or both? (Check 1.)
3. Does a campaign level place DiceAI waypoints, followers, action stations, or cutscene sequence
   characters? (Check 1.)
4. What are the unnamed event ids 0x60D6391D, 0x3EA93F4E, 0x3EF4AA0B, 0x8308605A and 0x767E79EF?
   Two-word guesses and every identifier string in the executable did not match.
5. What else does an engine event struct hold besides the id at +8? Is it safe to call slot 5
   from a table-probe point?
6. Can the campaign executable mount the MP level data in `<install>\Data\Win32`? What do `-Level`
   and `-Game.DefaultLayerInclusion` accept in BF6?
7. What do `Game.DefaultLayerInclusion` and `Game.InitialDSubLevel` hold in a campaign level?
   (Check 4.)
8. Does `SetObjectTransform` work on a Player, as the 2.1.2.0 typing allows? Does `Teleport` need
   a navmesh-valid position?
9. Which level IDs and public names belong to DryLake, Paradise and Granite_Carrier? The pairing
   of the Granite prefab lists (downtown, residential-north, tech-center) with `Maps` values is a
   guess in [web S9].
10. Are the JSDoc notes in the 2.1.2.0 copy EA's or the packager's? Examples: "does not seem to
    work" and "Up to 3 simultaneous inputs". The 1.1.1.0 copy has no JSDoc.
11. Does a VE module keep a written value, or do the level's VE entities overwrite it every frame?
12. Do campaign soldiers carry `ClientSoldierEmoteComponent`? Does it play anything besides
    callouts?
13. Is navmesh debug drawing compiled into retail?
14. What is `BFModBuilderLuaPlugin` for?
15. The SDK archive itself was not downloaded. Its files were read through mirrors [web S3, S4,
    S9, S10].

## 6. Sources

Web:

| Key | Source | Notes |
|---|---|---|
| S1 | EA, "Portal 101: Advanced Creations": https://www.ea.com/games/battlefield/battlefield-6/news/portal-101-advanced-creations | Primary. BF6. |
| S2 | EA Help, "How to use Battlefield Portal": https://help.ea.com/en/articles/battlefield/battlefield-6/how-to-use-battlefield-portal | Primary. Background only. |
| S3 | SDK types 2.1.2.0, npm `bf6-portal-mod-types` 5.2.0: https://cdn.jsdelivr.net/npm/bf6-portal-mod-types@5.2.0/ (repo https://github.com/deluca-mike/bf6-portal-mod-types) | A community mirror of the SDK's own `index.d.ts`. The JSDoc notes may be the packager's. |
| S4 | SDK types 1.1.1.0 mirror: https://github.com/The-Sir-Community/ts-bf6-portal | Community mirror. No JSDoc. |
| S5 | link1345, BF Portal book: https://github.com/link1345/bf-portal-book (site https://bf6-book.orizika.com/) | Documents SDK 1.3.2.0 and 1.4.1.0. |
| S6 | link1345, bf6-animation: https://github.com/link1345/bf6-animation | UI and prop animation library. |
| S7 | florentpoujol, Portal tutorials: https://github.com/florentpoujol/battlefield6_portal_tutorials | |
| S8 | TabbedScamper, BF6 Portal Toolbox: https://github.com/TabbedScamper/BF6_Portal_Toolbox | `tools/bot-navigation.md` (measured on live bots), `tools/player-controller.md`. |
| S9 | BoaMike, bf6-portal-catalog: https://github.com/BoaMike/bf6-portal-catalog | Names the SDK's bundled `Godot_v4.6.3-stable_win64.exe`. |
| S10 | High Poly Godot plugin: https://github.com/TabbedScamper/BF6_High_Poly_Godot_Plugin, read through the fork https://github.com/Zack88604/BF6_High_Poly_Godot_Plugin | `docs/GAMEMODE-MINER.md`, `docs/RESEARCH-LEVELROOT.md`, `docs/READING-FROM-THE-INSTALL.md`. Its dump is from 2026-08; the game version may differ from this campaign build. |
| S11 | Synthetic-Virus, bf6-portal-sdk-docs: https://github.com/Synthetic-Virus/bf6-portal-sdk-docs | **Not used for any claim.** It invents functions (`CreateWaypointPatrolPath`, `SetAIBehavior`, `SetAIWaypointPath`) and gives Godot 4.4.1. |

Static:

- The campaign executable 1.0.387.51411 (research copy in `re\`).
- `re\type_names.txt`, `re\settings_dump.txt` and `re\typemap.json`.
- `build\live\settings-level-full.txt`: values recorded by the lead in a live session on
  2026-12-06, read from disk here.
- A names-only listing of `<install>`.
- One-off capstone and numpy scripts written for this note (not in the repo). They found the
  class getters and vtables, the type-record writers, the slot-5 handlers and their event
  compares (following chained unwind data), and the string and hash checks.

See 'Checked against decompiled code' in live-2026-12-06.md for corrections to this note's entity-event claims.
