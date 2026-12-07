# BFModBuilder (Portal's runtime) in the campaign executable

Research note, Phase 2, 2026-12-07. Campaign executable 1.0.387.51411.

- Method: static analysis of the research copy in `re\` with capstone and small Python
  scripts. No IDA. The live game was not touched in this pass.
- Addresses are virtual addresses. The executable has no ASLR, so they are also the run-time
  addresses.
- Evidence tags:
  - [static]: read from the executable at the address given.
  - [web]: from the web, with a URL.
  - [inferred]: my reasoning.
  - [unknown]: not known.
- Other notes in this folder are cited by file name. The Portal SDK function names come from
  `web-portal-sdk.md`, which read the SDK types [web S3:
  https://cdn.jsdelivr.net/npm/bf6-portal-mod-types@5.2.0/].

## 1. Question and short answer

**Question.** Can Portal's runtime (BFModBuilder) serve as a high-level API for actors and
scenes in the campaign? For example: spawn an AI, send it somewhere, make it look at a point,
give it a weapon.

**Short answer.**

- **Not as a runtime.** ModBuilder is compiled in, not stubbed, but it carries no gameplay
  names of its own.
  - The names, enums and overloads of every Portal call live in a data asset (ModBuilderData)
    that Portal ships [inferred].
  - Only two places construct a ModBuilder, both in entity setup code [static].
  - Every BFModBuilder function checks a server-entity singleton (0x149855940) and does
    nothing when it is null [static]. In the campaign it is expected to be null [inferred].
- **What is usable is the layer under Portal.** A Portal call ends in a reflected native
  function: a type record with an invoker and an implementation [static]. Those functions can
  be called directly, without ModBuilder.
- **For a director that layer is thin.**
  - Present: the AI focus point, target and gadget calls (DiceAI), a generic entity
    transform setter, a blueprint spawn, and blackboard and behaviour-tree switches.
  - Absent: Portal's movement and pose calls (AIMoveToBehavior, AISetStance,
    AISetMoveSpeed), SpawnAIFromAISpawner, Teleport and AddEquipment. No native function
    with their parameter lists exists [static].
- **Most promising route.** Call the native functions directly, starting with the AI focus
  point (a look-at for NPCs). Combine it with the path follower (`actor-paths.md`) and the
  spawner events (`actors-spawn.md`).
- **Confidence.**
  - High for the structure (all [static]).
  - Medium for which Portal call each native function serves: the names are inferred from
    parameter names.
  - Low for the run-time behaviour: nothing in this note has been tried on the game.

## 2. What the engine has

### 2.1 Types (question 1)

The size is the type record's size. The ClassInfo, type getter and vtable are [static], read
through the class map built from `re\typemap.json`.

**Plugins.** All derive from ModBuilderPlugin (40 bytes).

| Class | Size | ClassInfo | getType | vtable | Constructor |
|---|---|---|---|---|---|
| BFModBuilderLoadoutPlugin | 288 | 0x14933A940 | 0x141DEDF70 | 0x1486AE2F8 | 0x141DEDF8C |
| BFModBuilderLuaPlugin | 40 | 0x14933A9D0 | 0x141DEEF80 | 0x1486AE288 | 0x141DEEEE0 |
| BFModBuilderSocketPlugin | 40 | 0x14933AA60 | 0x141DEF030 | 0x1486AE218 | 0x141DEEF90 |
| BFModBuilderSpatialPlugin | 40 | 0x14933AAF0 | 0x141DEF280 | 0x1486AE1A8 | 0x141DEF1E0 |
| BFModBuilderSpawnPlugin | 296 | 0x14933AB80 | 0x141DEFD30 | 0x1486AE130 | 0x141DEFD40 |
| BFModBuilderDataStorePlugin | 40 | 0x14933BA40 | 0x141DFF8F0 | 0x1486AED00 | 0x141DFF850 |
| BFModBuilderJsonPlugin (parent ModBuilderJsonPlugin) | 352 | 0x14933BAD0 | 0x141E09F40 | 0x1486B0418 | 0x141E09EA0 |
| BFModBuilderMessagePlugin | 152 | 0x14933BBE0 | 0x141E0C7E0 | 0x1486B0258 | 0x141E0C6C0 |
| BFModBuilderUIPlugin | 512 | 0x14933BEB0 | 0x141E0DDA0 | 0x1486B0160 | 0x141E0E200 |
| BFModBuilderAutoPlayersPlugin | 40 | 0x14933C060 | 0x141E1D920 | 0x1486B00B0 | 0x141E1D880 |
| BFModBuilderJsPlugin | 728 | 0x14933C0F0 | 0x141E1DF50 | 0x1486AFF90 | 0x141E1F3D0 |
| ModBuilderArrayPlugin | 56 | 0x1496265B0 | 0x143B0E550 | 0x1488A46D8 | 0x143B0E460 |
| ModBuilderChasePlugin | 120 | 0x149626650 | 0x143B121D0 | 0x1488A45E0 | 0x143B120F0 |
| ModBuilderCorePlugin | 40 | 0x1496266E0 | 0x143B13EB0 | 0x1488A4650 | 0x143B13E10 |
| ModBuilderJsonPlugin | 304 | 0x149626790 | 0x143B155A0 | 0x1488A44D0 | 0x143B155B0 |
| ModBuilderPlugin (base) | 40 | 0x149626800 | 0x143B1D060 | 0x1486AE368 | |

**Entities.** Parent ClassInfo 0x149A9B0C0, or 0x149A9BA80 (SpatialEntity) for the trackers.

| Class | Size | ClassInfo | getType | vtable |
|---|---|---|---|---|
| BFServerModBuilderEntity | 408 | 0x149985F10 | 0x141DF3650 | 0x1486ADCE8 |
| BFServerModBuilderInputRestrictionEntity | 80 | 0x149986030 | 0x141DF4A40 | 0x1486ADC18 |
| BFServerModBuilderTrackerEntity | 176 | 0x149985DF0 | 0x141DF0750 | 0x1486ADFE0 |
| BFServerModBuilderTriggerPlayerEventEntity | 96 | 0x149986270 | 0x141DF4D20 | 0x1486ADEC0 |
| ServerNetworkedModBuilderScoreboardEntity | 696 | 0x149986390 | 0x141DF5140 | 0x1486ADDF0 |
| ClientBFModBuilderCameraEntity | 160 | 0x1499864C0 | 0x141DF9EF0 | 0x1486AF288 |
| BFClientModBuilderEntity | 744 | 0x149986700 | 0x141DFD880 | 0x1486AEEA0 |
| BFClientModBuilderTrackerEntity | 272 | 0x1499865E0 | 0x141DFCBB0 | 0x1486AEFE0 |
| BFClientModBuilderTriggerPlayerEventEntity | 96 | 0x149986820 | 0x141DFE150 | 0x1486AEDD0 |
| ClientNetworkedModBuilderScoreboardEntity | 312 | 0x149986940 | 0x141DFE330 | 0x1486AF0D8 |
| BFModBuilderPlayerEventToPlayerEntity | 88 | 0x149986AB0 | 0x141E0A600 | 0x1486B04B0 |
| BFUIModBuilderBindingEntity (BattlefieldUI) | 96 | 0x1497D1680 | 0x1460063E0 | 0x147B93910 |
| BFUIModBuilderCustomUIPackagerEntity (BattlefieldUI) | 168 | 0x1497DF3D0 | 0x1461603A0 | 0x147BA4F08 |
| ModBuilderEntity (core) | 1232 | 0x149AC8AF0 | 0x143B08CA0 | 0x1488A3EA8 |

The BFServerModBuilderEntity constructor is 0x141DF3660. It stores the new entity in the global
0x149855940 (at 0x141DF37DA), and the destructor clears it (at 0x141DF3BF8) [static].

**Other classes.**

| Class | Size | ClassInfo | getType | vtable |
|---|---|---|---|---|
| ModBuilder | 1104 | 0x149626400 | 0x143B04F20 | 0x1488A3FA8 |
| ModBuilderValueStore | 72 | 0x149626380 | 0x143B094E0 | 0x1488A3DF8 |
| ModBuilderErrorReportBroadcaster | 168 | 0x149626490 | 0x143B0DB90 | 0x1488A3F78 |
| ModBuilderThrottleManager | 168 | 0x149626520 | 0x143B0DEF0 | 0x1488A4850 |
| BFServerModBuilderDataAccessor | 160 | 0x14933AC60 | 0x141DF3270 | 0x1486ADF90 |
| BFClientModBuilderDataAccessor | 160 | 0x14933B830 | 0x141DFD870 | 0x1486AEF90 |
| BFModBuilderDataStoreManager | 72 | 0x14933B9B0 | 0x141DFF1F0 | 0x1486AED70 |
| UI widgets: ButtonWidget 120, ContainerWidget 128, ImageWidget 104, TextWidget 184, WeaponImageWidget 168, BaseWidget 96 | | 0x14933BD00, 0x14933BD90, 0x14933BE20, 0x14933BF40, 0x14933BFD0, 0x14933BC70 | | 0x1486B0238, 0x1486B0218, 0x1486B01F8, 0x1486B0140, 0x1486B0120, none found |

Interfaces [static]:

- In ModBuilderShared: ModBuilderApiInterface, ModBuilderDataAccessorInterface and
  ModBuilderThrottleManagerInterface. The same module has the enums ModBuilderErrorCode and
  ModBuilderErrorSenderId.
- In BFModBuilderShared: the DataStoreManager, MessageManager and DataAccessor interfaces.

LuaRunner is a separate module [static]:

- CompiledLuaResource: 88 bytes, ClassInfo 0x149621430, vtable 0x14889F110.
- LuaRunnerScriptEntity: 19,832 bytes, ClassInfo 0x149AC7B60, vtable 0x14889F160.
- LuaRunnerSharedVarsEntity: 224 bytes, ClassInfo 0x149AC7C80, vtable 0x14889EFC8.

The BFModBuilderLuaPlugin is empty (see 2.2), so this Lua is not Portal's.

Type registration [static]:

- The BF classes are registered by name in static initialisers at 0x1401FD620 to 0x140203909.
- The core classes are registered at 0x1403C6400 to 0x1403C8E40.

### 2.2 Plugins and how they are attached

- **Creation.** Each plugin's type initialiser stores a factory for the type [static]. For
  example, 0x1401FE280 stores 0x141DEFCE0, which jumps to the Spawn plugin's constructor. The
  UI factory is 0x141E0DD50 (stored at 0x140202314), the JS factory 0x141E1DF00, and the core
  Json factory 0x143B15550. No code calls the constructors directly, so plugins are made
  through the type system [inferred]. Which list of plugin types a ModBuilder instantiates is
  [unknown]: probably the ModBuilderData or the entity data [inferred].
- **Vtable slots** (14 slots) [static]:
  - slot 0 is getType;
  - slot 1 is the destructor;
  - slot 2 attaches the plugin to a ModBuilder and binds its names.
- **Slot 2 of each plugin** [static]:
  - Core 0x143B13EC0, Array 0x143B0E5B0, Chase 0x143B12280, Json 0x143B157C0;
  - BFJson 0x141E09FB0, Spawn 0x141DF0070, UI 0x141E0EA10, Message 0x141E0CBF0, Js 0x141E20330.
- **Empty plugins in this build** [static]. Loadout, Lua, Socket and AutoPlayers override only
  getType and the destructor.
  - The Loadout constructor still sets the global 0x149855958 (at 0x141DEE0ED). The package
    functions in 2.5 test that global.
- **Spatial** overrides only slot 5, 0x141DEF310 [static]:
  - It gets the ModBuilder settings through 0x141DF8800, which is its only caller.
  - It joins ModFilePath, "/" and a name, opens the result and passes it to GemsRuntime code
    (0x14374F710, 0x14374FBC0).
  - So it reads a spatial (map layout) file from disk [inferred].
- **Spawn** binds no names [static]:
  - Slot 2 registers plugin+0x28 with the manager at [0x149851ED0] (through 0x140E0C370).
  - Slot 3 (0x141DF00A0) unregisters it.
  - Slot 8 (0x141DF0150) drains a queue at +0xD0 to +0xF0.
  - It is probably a spawn-event listener [inferred].
- **Name binding** [static]:
  - `bindAction(plugin, name, fn, extra)` is 0x143B1D070.
    - It looks the name up in the ModBuilderData action table, [[ModBuilder+0x18]+0x40]. An
      entry has the name at +0x20 and the index at +0x28.
    - It writes a 0x38-byte record at [ModBuilder+0x260] + index × 0x38: {object, fn,
      this-adjust, ...}.
    - If the name is missing, it reports "Built-in Action %s could not be found in
      ModBuilderData" (0x1488A3CF8).
  - `bindValue` is 0x143B1D170. It does the same with the value table (+0x48) and the table at
    ModBuilder+0x240.
- **All 71 bind calls** [static]. None is a gameplay name.
  - Core: GlobalVariable, ObjectVariable, GetVariable, SetVariable.
  - Array: ValueInArray, SetVariableAtIndex.
  - Json: CallSubroutine, GetArgument.
  - Message: ShowBigMessage and one value.
  - UI: 64 UI getters and setters, plus EnableUIButtonEvent, AddUIIcon and RemoveUIIcon.
  - JS: JsAction and JsValue.

### 2.3 How a Portal call reaches native code (question 2)

Neither a bytecode VM nor code keyed by name. ModBuilder walks a tree of actions and values
taken from data [inferred]. Each action or value is resolved through one of two kinds of
entries [static]:

```
Portal block, or mod.X(...) in the JS script
  -> ModBuilderData action or value (name, overloads)            [data, not in the exe]
     (a) native binding: the 0x38-byte record bound by name in 2.2
         -> callAction 0x143B064E0 / callValue 0x143B06260
         -> fn(object + adjust, args, index)
     (b) data-defined: overload+0x28 -> FunctionInfo node (.data)
         -> node+0 = function type record (typeinfo section)
         -> call [record+0x30] (the invoker) at 0x143B1DE83
         -> implementation
```

Evidence for (b) [static]:

- 0x143B06570 jumps to 0x143B1DCD0 when overload+0x30 is set.
- 0x143B1DCD0 takes F = [[overload+0x28]]. It reads F+0x2A (u16 parameter count) and
  F+0x58 (the parameter array).
- It then calls [F+0x30] with a context taken from [F+0x38].
- These offsets are exactly the layout of the kind-24 (function) type records in 2.4.
- 0x143B063D0 is the same path for values: it calls 0x143B1DF00 when overload+0x38 is set.

The names are absent from the executable for three reasons:

- A function record carries only a u32 hash (algorithm [unknown]) and a GUID [static].
- The SDK names are not strings in the executable (`web-portal-sdk.md`) [static].
- The JSON form of the data has a `/GUID` key (0x1488A443C) [static].

So the ModBuilderData asset holds the names and points at the records, probably by GUID
[inferred]. As a check, I tested the scheme the engine uses for class GUIDs (MD5 of the
module's MD5 and the lower-case name, from 0x14487E810) with likely names
(AISetFocusPoint, SetCameraTypeForPlayer, SetTransform). None matched [static]. The names in
2.5 therefore stay [inferred].

The JS host builds the `mod` object from the same data [static]:

- 0x141E21490 makes `console.log` (0x141E1E420), `mod`, two C functions (0x141E1E7B0,
  0x141E1E920) and `Wait` (0x141E1E7A0).
- 0x141E21C50 builds the enum objects from ModBuilderData+0x38 and its strings.
- QuickJS helpers:

| Helper | Address |
|---|---|
| find atom | 0x143B2FF50 |
| new atom | 0x143B31F50 |
| new C function | 0x143B34150 |
| define property | 0x143B3AB20, 0x143B3B7B0 |
| get property | 0x143B37290 |
| new object | 0x143B33BA0 |

ModBuilderData fields used by the code [static]:

| Offset | Content |
|---|---|
| +0x28 | types |
| +0x30 | pairs |
| +0x38 | enums |
| +0x40 | actions |
| +0x48 | values |
| +0x68 | events |

### 2.4 Reflected function records

**Count.** The typeinfo section has 2,686 function records (type kind 24) that name a module
[static]. Another 528 entries carry the kind bits but no module; they are not records.

Records by module (selection) [static]:

| Module | Records |
|---|---|
| Battlefield | 434 |
| BattlefieldUI | 276 |
| AudioCore | 264 |
| MotionMachine | 142 |
| Input | 92 |
| DiceShooter | 83 |
| GameplayClientServer | 73 |
| Core | 41 |
| SchematicsEcs | 39 |
| MovieEntity | 33 |
| Physics | 32 |
| BFModBuilder | 32 |
| Entity | 25 |
| EcsIntegration | 23 |
| BFModBuilderShared | 18 |
| DiceAI | 17 |
| AnimationEcs | 12 |
| Blackboard | 12 |
| ModBuilderShared | 11 |
| BTree | 10 |
| Pathfinding | 10 |
| Soldier | 10 |
| AICommander | 7 |
| Cameras | 4 |

**Record layout** (0x70 bytes, fully static on disk, unlike class records) [static]:

| Offset | Content |
|---|---|
| +0x00 | u32 name hash, u16 flags (0x030D), u16 size (8) |
| +0x08 | GUID |
| +0x18 | module record (its first field is the module name) |
| +0x28 | u16 alignment, u16 parameter count, u32 signature hash |
| +0x30 | invoker |
| +0x38 | context |
| +0x40 | implementation |
| +0x48 | adapter |
| +0x58 | parameter array, 0x20 bytes each: {char* name, type, u32 kind, 0} |

- The parameter kind is 0 for an input, 1 for an output, 2 for a reference and 3 for an
  out-reference [static, from the parameter lists].
- The type is a ClassInfo-like pointer. Many types are 0 on disk and filled in at start-up.
  For example, 0x146F89ED0 sets "Player" to [0x1491F2AE0] = ClassInfo 0x1495E9900 (class
  Player, 280 bytes) [static].

**FunctionInfo node.** Each record has one node in `.data`, placed right after its parameter
array: {record, 0xFFFFFFFF0000FFFF, prev, next}. A start-up initialiser links the node into
the list at 0x149880C30 [static]. Examples:

| Node | Record | Linked by |
|---|---|---|
| 0x149506E20 | DiceAI focus, 0x14A88AD20 | 0x147128F1C |
| 0x14933C680 | camera, 0x14A8942C0 | 0x146F89F0C |
| 0x14959BBA0 | entity transform, 0x14A884260 | |
| 0x14959BD00 | blueprint spawn, 0x14A884110 | |

**Calling convention** [static]:

- `invoker(void** context, void** outputs, void** inputs)`.
- `inputs[i]` points at the value of input i.
- `outputs[j]` points at the slot for output j.
- Examples:
  - 0x146F89EA0 reads only `inputs`.
  - 0x146FC4DF0 passes `outputs[0]` as the fifth argument.
  - 0x1473A0F70 writes the new entity to `*outputs[0]`.
- Each invoker unpacks the values and jumps to the implementation. A plugin can skip the
  invoker and call the implementation with its native arguments.
- A reference to a game object (Player, Entity) is a weak reference. The value is a pointer
  to a token, and the token holds object+8: `object = [[arg]] - 8` [static, in every
  implementation read].
- The stub 0x146AA0160 is a single `ret`. Records that use it as both invoker and
  implementation are declarations only [static]. These include the debug draws and 7 of the
  10 Pathfinding records.

### 2.5 Portal calls: native function present or absent

**Present.** The match is made on parameter names [inferred]. The addresses are [static].

| SDK call [web S3, via `web-portal-sdk.md`] | Record | Parameters | Implementation |
|---|---|---|---|
| `AISetFocusPoint(player, point, isTarget)` | DiceAI 0x14A88AD20 | Player, FocusWorldPos, IsTarget | 0x14237EEB0 |
| `AISetTarget(player, target)` | DiceAI 0x14A88AFC0 | Player, Target | 0x14237E940 |
| `AISetTarget(player)` (clear) | DiceAI 0x14A88AF50 | Player | 0x14237EB80 |
| `AIGadgetSettings` (name from the parameters) | DiceAI 0x14A88AE00 | Player, ApplyUsageCriteria, ApplyCoolDownAfterUse, ApplyInaccuracy | 0x14237ED60 |
| `AIStartUsingGadget` | DiceAI 0x14A88AEE0 | Player, GadgetAbilityId, TargetPlayer, TargetWorldPos | 0x14237EC10 |
| `AIStopUsingGadget` (weak match) | DiceAI 0x14A88AE70 | Player | 0x14237ECC0 |
| `SetCameraTypeForPlayer(player, Cameras, index)` | BFModBuilder 0x14A8942C0 | Player&, CameraType, CameraIndex | 0x141DFEA70 |
| `SetCameraTypeForAll(Cameras, index)` | BFModBuilder 0x14A894170 | CameraType, CameraIndex | 0x141DFEBC0 |
| `SetObjectTransform(obj, transform)` | BFModBuilder 0x14A893680 | Object, Transform | 0x141E01E40 |
| `SetObjectTransformOverTime(obj, transform, time, loop, reverse)` | BFModBuilder 0x14A893610 | Object, Transform, TimeInSeconds, ShouldLoop, ShouldReverse | 0x141E01F40 |
| `OrbitObjectOverTime(...)` | BFModBuilder 0x14A8935A0 | Object, OrbitTransform, OrbitAxis, TimeInSeconds, Radius, ShouldLoop, ShouldReverse, Clockwise | 0x141E02050 |
| `GetObjectTransform(obj)` | BFModBuilder 0x14A8936F0 | Object → ReturnValue | 0x141E01D90 |
| `StopActiveMovementForObject` or `UnspawnObject` | BFModBuilder 0x14A893530 | Object | 0x141E02170 |
| `SpawnObject` (the engine half) | BFModBuilder 0x14A893A70; GemsRuntime 0x14A87FF00 | GemType, Transform → AddGemModification, ObjId; GameModeLauncherWrt, GemType, Transform → ReturnValue, SpawnedGemGuid | 0x146F8B5A0 (jumps to 0x141DF2980); 0x14374BDE0 |
| `AddAttachmentToWeaponPackage` and a sibling | BFModBuilder 0x14A893F40, 0x14A893ED0 | AttachmentEnumValue, PackageId | 0x141E010F0, 0x141E01210 |
| `CreateNewWeaponPackage` (likely) | BFModBuilder 0x14A893FB0 | → ReturnValue | 0x141E010D0 |
| Equipment unlocks of a package | BFModBuilder 0x14A893E60 | EquipmentEnumValue, PackageId → Unlocks | 0x141E01230 |

Notes on these [static]:

- **The DiceAI calls resolve the agent like this:**
  - player = [[arg]] − 8.
  - [player+0xD8] must be non-null, with a non-zero first qword.
  - The soldier is [player+0xE0]. Failing that, the code falls back to 0x1425C7C90(player)
    and uses its +0x28.
  - 0x1412C6610(soldier) finds the ServerAIControlComponent (`actor-paths.md`). Its u32 at
    +0x50 is used directly as the agent slot, checked ≤ 0x7F.
- **Per-agent data they touch.** S = [0x14A02BF10], the agent system in `actor-paths.md`:

| Data | Address |
|---|---|
| Focus module | [S+0xC95A0] + slot × 0x160 |
| A module used by the gadget calls | [S+0xC9480] + slot × 0x1B0 |
| Target triple | [0x149FE1CC8] + 0xEC80 + slot × 0x18 (three qwords) |

- **The focus call works as follows.** 0x14237EEB0 calls `0x142431C70(focusModule,
  &Vec4, isTarget)`.
  - That function keeps a vector of 0x20-byte entries {u32 id, pad, Vec4 position} at
    module+0x90 (start) and +0x98 (end).
  - id = 0xF + isTarget.
  - It adds an entry only if none with that id exists. It returns 1 when it adds, and 0
    otherwise, leaving the old position in place.
  - It reads the position with `movaps`, so the Vec4 must be 16-byte aligned.
- **The target calls.** 0x14237EB80 zeroes the target triple. 0x14237E940 zeroes it, then
  resolves Target the same way and stores it.
- **Every BFModBuilder call is guarded** by the server ModBuilder entity [0x149855940].
  - Camera calls need [0x149855940]+0x148.
  - Object calls need +0x150 and the ModBuilder global [0x14987A6E8]. The object is looked
    up through ModBuilder vtable +0x48.
  - The package calls need the loadout global [0x149855958]. Otherwise 0x141E010D0 returns
    −1.
  - When the globals are null, each call returns at once.
- **"Object" is ModBuilder's own handle**, a 24-byte value of ModBuilderShared (record
  0x14AA7FB50). It is not an engine entity.

**Absent.** I searched the parameter lists of all 2,686 records. None fits these calls
[static]:

- the movement and behaviour calls: AIMoveToBehavior, AIValidatedMoveToBehavior,
  AILOSMoveToBehavior, AIIdleBehavior, AIBattlefieldBehavior, AIWaypointIdleBehavior,
  AIDefendPositionBehavior and AIParachuteBehavior;
- the AI switches: AISetMoveSpeed, AISetStance, AIForceFire, AIEnableShooting,
  AIEnableTargeting and SetAiInput;
- the player calls: SpawnAIFromAISpawner, Teleport, AddEquipment, the inventory calls and
  SetPlayerSoldier.

Searched for:

- a Player or Soldier input followed by a position, stance, speed, kit or weapon;
- any parameter named Stance or MoveSpeed (only a vault result named ResultStance exists).

Pathfinding has (Instance, Pos), (Instance, Pos, Radius) and (Instance, Pos, Spec) records, but
their implementation is the empty stub 0x146AA0160 [static]. So these Portal calls are either
built in data that ships with Portal (schematics or behaviour trees over the agent modules), or
their code is not in this build [inferred]. The engine pieces they would drive are present: the
path follower and the waypoint follower (`actor-paths.md`).

### 2.6 Other native functions useful to a director

All [static] unless marked.

| Need | Record | Parameters | Implementation and what it does |
|---|---|---|---|
| Place any spatial entity | Entity 0x14A884260 (node 0x14959BBA0) | Entity& (SpatialEntity), Transform | 0x1433DE360: object = [[arg]] − 8, then jumps to its vtable slot 28 (+0xE0). See 2.7. |
| Read an entity's transform | Entity 0x14A8841F0 | Entity → Transform | 0x1433DE390 |
| Spawn a blueprint at a transform | Entity 0x14A884110 (node 0x14959BD00) | EntityBus& Bus, Blueprint, Transform → Entity | 0x1433DE500. Picks one of two creators at 0x1498629F8 by bit 28 of [Bus+0x44], writes the transform into the creation parameters (+0x40..+0x7F), creates, and returns the new root entity. |
| Spawn from entity data | Entity 0x14A8840A0 | EntityBus& Bus, EntityData, Transform → Entity | 0x1433DE760 |
| Move an ECS entity | EcsIntegration 0x14A8853E0 | TargetEntity (8-byte ECS handle), NewTransform (48 bytes), Teleport | 0x14312B730. It looks the handle up in [0x149F5B820]+0x70 (0x150 per entry, generation check) and calls 0x14310B180. For ECS entities only. |
| AI awareness | DiceAI 0x14A88B110 | Player, GameQueryResult, AwarenessState, MinState, MaxState | 0x14237E150. A setter by its parameters [inferred]. The getter is 0x14A88B180 (0x14237DDF0). |
| Blackboard write | Blackboard 0x14A892A40, 0x14A892AB0, 0x14A892B20, 0x14A892B90; 0x14A8929D0 (Value by reference) | Character (Entity), Key, Value, TimeToLive → Success | 0x141E45D10, 0x141E45B90, 0x141E45C50, 0x141E45AD0, 0x141E45DD0. The character must implement the interface BlackboardEntity (record 0x14A86CE00, via [0x1493463C8]). The write is the blackboard's vtable slot 7 (+0x38). |
| Blackboard read, test, remove | Blackboard 0x14A8927A0 and siblings; 0x14A8926C0; 0x14A892730 | Character, Key | 0x141E460C0 and siblings; 0x141E46290; 0x141E46200 |
| Pause a behaviour tree | BTree 0x14A892570 | BaseAIComponent& Instance, Paused | 0x141F99A60. When [Instance+0x80] ≠ 0, calls `0x141F8B240(0x141F8AC90(), &[Instance+0x48], paused)`. |
| Behaviour-tree tick rate | BTree 0x14A8925E0 | Instance, Frequency | 0x141F999A0 |
| Physics body pose | Physics 0x14A874970, 0x14A874A50, 0x14A874B30, 0x14A874C10 | Entity, Position, Orientation | 0x1447BD590, 0x1447BD380, 0x1447BD220, 0x1447BD110. Which entities they accept is [unknown]. |
| Weapon animation time | DiceShooter 0x14A887590 | Soldiers, AnimationTime, Duration | 0x1471F79C0. For each soldier it calls [[soldier+0x1700]+0xF10] slot 28 (+0xE0). It acts on the weapon, not the body [inferred]. |

### 2.7 Entity transform slots (a generic placement path)

Eight tables hold the same four functions in the same slots [static]:

- ServerSoldierEntity (0x1489A7080), ServerBFSoldierEntity (0x148613740) and
  ServerSPAICharacterEntity (0x148643910);
- ClientSoldierEntity (0x1489AF7C8) and ClientSPAICharacterEntity (0x148644288);
- ServerVehicleEntity (0x1485D32B8);
- ServerStaticModelEntity (0x1488654B8) and ClientStaticModelEntity (0x148866980).

| Slot | Function | What it does |
|---|---|---|
| 27 (+0xD8) | 0x140D27D90 | Get: copies the current 64-byte transform to the buffer passed (`movaps`, so the buffer must be 16-byte aligned). |
| 28 (+0xE0) | 0x143682ED0 | Jumps to slot 45 of the entity's own table. |
| 45 (+0x168) | 0x143682F80 | `0x143681DD0(entity, &T, 1)`: sets the whole transform. |
| 46 (+0x170) | 0x143682F90 | Builds T from the current rotation rows and the 16-byte position passed (`movups`), then calls `0x143681DD0(entity, &T, 0)`. |

What `0x143681DD0(entity, &T, flag)` does [static]:

- It reads T with `movaps`, so T must be 16-byte aligned. T is four rows of 16 bytes: right,
  up, forward, then the position.
- It stores T at S + 0x10 + i × 0x20, where S = [entity+0x68] and
  i = byte [S+9] + 2 × byte [S+0xA]. Slot 27 reads the same place.
- If bit 3 of the byte at entity+0x28 is set, it calls the entity's slot 35 (+0x118) with a
  small notice. Byte +0x10 of the notice is the flag, and byte +0x11 is 1.

Slot 35 differs by class [static]:

| Class | Slot 35 | What it does with the notice |
|---|---|---|
| The three server soldier tables | 0x14502C8F0 | Only when the flag is 1 (slot 45): takes an object from slot +0x60 of the sub-object at soldier+0x1400, and passes the new transform to slot +0x28 of that object's +0x60 sub-object. Then it goes on to 0x14216AE50. |
| ClientStaticModelEntity | 0x143701740 | Derives a value from the transform and [entity+0x38] (through 0x1433AD540). Then it calls slot +0x88 of the global object [0x1491F8968] with the u32 at entity+0x1A4 and that value. That is probably the render side's copy [inferred]. Last, it marks dirty bits in [entity+0x28]. |
| ServerStaticModelEntity | 0x1433A9A40 | Marks dirty bits in [entity+0x28] (0x100000 and 0x400000), then calls 0x1433A9BD0. |
| ClientSoldierEntity, ClientSPAICharacterEntity | 0x145091980 | Not read. |
| ServerVehicleEntity | 0x14216AE50 | Not read. |

So on a server soldier, slot 45 hands the new transform on to a second object, and slot 46
does not [static]. That object is probably the character's physics body [inferred]. On a
soldier, use slot 45.

Slot 128 differs by class [static]:

| Class family | Slot 128 |
|---|---|
| Server soldiers | 0x14502C0D0 (the teleport lead in the project notes) |
| ClientSoldierEntity, ClientSPAICharacterEntity | 0x14125E600 |
| ServerVehicleEntity | 0x140E2D2B0 |
| ServerStaticModelEntity | 0x14370A300 |
| ClientStaticModelEntity | 0x1404E97A0 (the empty stub) |

What 0x14502C0D0 does [static]:

- It goes through [soldier+0xF8], then +0xD0, then 0x140E05210 to an object at +0x208. It
  calls that object's slots +0x38, +0x68, +0x30 (with the transform) and +0x60.
- Otherwise it calls slot +0x60 of [soldier+0x208] and then 0x140DF4EB0(soldier, transform,
  flag).
- So it moves the character body as well as the entity [inferred].
- Whether a soldier moved by slot 45 stays there, or its movement or its AI puts it back, is
  [unknown].

### 2.8 What the runtime needs in the campaign (question 3)

Compiled in [static]:

- the ModBuilder core (about 1,060 functions at 0x143B04000 to 0x143B2FF00);
- the BF module (about 1,500 functions at 0x141DEC000 to 0x141E30000);
- the QuickJS host;
- 32 BFModBuilder, 18 BFModBuilderShared and 11 ModBuilderShared function records.

Empty: the Loadout, Lua, Socket and AutoPlayers plugins (2.2).

What a running ModBuilder needs:

1. **A ModBuilder object.** Its constructor is 0x143B04F30(this, ModBuilderData*, owner,
   flag) [static].
   - It sets the globals 0x14987A6D8 (this+0x438), 0x14987A6E0, 0x14987A6E8 (this+8) and
     0x14987A6F0 (this+0x10).
   - It runs its initialisation (0x143B05A20) only if ModBuilderData+0x28, +0x40, +0x48 and
     +0x50 are set.
   - It has two callers, both entity setup [static]:
     - 0x141DF3E1B, in the BF server setup 0x141DF3C90. This allocates 0x450 bytes and
       stores the ModBuilder at entity+0x88. Start-up is 0x141DF4100.
     - 0x143B0B7A8, in ModBuilderEntity's code (0x143B0B6FA).
2. **A ModBuilderData asset.** This is the Portal catalogue of names, overloads, enums and
   events.
   - It is not in the executable [static].
   - Campaign levels are not expected to load it [inferred]; whether any campaign bundle
     holds one is [unknown].
3. **A rules document or a JS file.** The settings say where these come from:
   - `BFModBuilder` group: SpatialFile, JsFile, TweakablesFile and StringsFile at +0x20 to
     +0x38, all empty (`web-portal-sdk.md`).
   - `ModBuilder` group [static]:
     - a 0x38-byte instance with vtable 0x1488A5850 and ClassInfo 0x14962B350;
     - created and registered by 0x143B09F60;
     - ModFile at +0x20 (empty);
     - ModFilePath at +0x28 ("/native_data/ModBuilder/", 0x1488A5668);
     - LoadModFromDisk at +0x30 (false).
   - The code that reads LoadModFromDisk was not found [unknown].
4. **The plugin objects and the server entity singleton** 0x149855940, which every
   BFModBuilder call tests (2.5).

So the runtime is present but idle. Making it run would mean building a ModBuilderData by
hand and creating a BFServerModBuilderEntity outside its level data. That is the most
expensive and least safe route, and it would still not give movement or pose calls (2.5)
[inferred].

### 2.9 Single-purpose entity events (question 5)

Events use slot 5 of the entity's table. The event id at `event+8` is djb2-xor of the event's
name. Everything in this table comes from other notes, which hold the evidence; it is repeated
here as a map.

| Director action | Entity (table), handler | Event and hash | Source |
|---|---|---|---|
| Teleport | ServerTeleportEntity (0x1485D1460), 0x140E141F0; ServerTeleportAreaEntity (0x1486391B0), 0x141490BD0 | Teleport 0x94BA5A24 | `web-portal-sdk.md` |
| Kill, revive, man down | ServerSoldierEntity (0x1489A7080), 0x14502C4C0 | Kill 0x7C858647, Revive 0xC44DF8BE, ManDown 0x4DE2DA55, Enable 0x8BA423E4, Disable 0xF90216B1; unnamed 0x8308605A and 0x767E79EF | `web-portal-sdk.md` |
| Spawn, unspawn AI | ServerDiceAISpawnerEntity (0x14862CCA8), 0x141423760 | Spawn 0x0DC320DE, Unspawn 0xCE486545; unnamed 0x3EF4AA0B | `actors-spawn.md` |
| Unspawn all | ServerDiceAISpawnManagerEntity (0x148740F50), 0x1423E9E60 | UnspawnAll 0xC0CF0B24 | `actors-spawn.md` |
| Cutscene character | ServerSequenceCharacterEntity (0x148726188), 0x1421F1EB0 | Spawn, Despawn 0xEFA4283F | `web-portal-sdk.md` |
| Play an ambient state | PlayMotionMachineExternalStateEntity (0x1488B2298), 0x143BEE9F0 | Play 0x7C8AA301, Stop 0x7C89BB7D, Interrupt 0xE2C10E42, Abort 0x0C3EFF6F | project notes |
| Action state | RequestActionStateEntity (0x1488745D8), 0x143798EC0 | Request 0x4D94CF94, End 0x0B87A32A | `web-portal-sdk.md` |
| Waypoints | ServerDiceAIWaypointEntity (0x148742A28), 0x14240B6C0 | Teleport, Continue 0x13E59F84; unnamed 0x60D6391D | `web-portal-sdk.md` |
| Action station | ActionStationAssign (0x148743938), 0x142424E70 | unnamed 0x3EA93F4E | `web-portal-sdk.md` |
| Pause an AI brain (lead) | handler 0x1437AA230 | Pause 0x0DD8DDF7 | project notes |

This pass adds a second kind of single-purpose entry point that needs no event: the native
functions in 2.5 and 2.6. Look-at (the focus point), place (slot 45 or 46) and blackboard
writes are the ones events do not cover [inferred].

## 3. Routes, ranked (question 4)

### Route 1: call the native functions directly (recommended)

**How it works in the plugin.** Pick the native function and call either its implementation
with native arguments, or the internal function under it. For an NPC look-at:

- Wrapper form: `0x14237EEB0(&ref, &pos, isTarget)`.
  - `ref` is an 8-byte cell holding the address of a second 8-byte cell. That second cell
    holds `serverPlayer + 8`.
  - `pos` is a 16-byte-aligned Vec4.
- Direct form: `0x142431C70(focusModule, &pos, isTarget)`, with
  `focusModule = [[0x14A02BF10]+0xC95A0] + slot × 0x160`. The slot is the u32 at
  ServerAIControlComponent+0x50, from 0x1412C6610(soldier) or `[soldier+0x1700]+0x50`
  (`actor-paths.md`).
- Run the call on the AI update thread. `actor-paths.md` gives the AI frame update as slot 17
  (+0x88) of the table 0x14873E2A0, so a table probe on the object that carries that table
  and a `vcall` on slot 17 fit [inferred].
- Build every structure with `mem alloc` and `wptr`/`wf`. Never type a pointer by hand.

**Known.** The argument layout, the module address, the stored entry {0xF + isTarget, pos},
and the add-only behaviour [static].

**Unknown.**

- Whether the AI consumes focus entries each tick or keeps them. If it keeps them, a second
  call with a new point does nothing until the old entry is removed, and no remover has been
  found.
- Whether campaign NPCs (GOAP agents) honour a script focus point.
- Which thread is safe.

**Risk.** Medium.

- A wrong pointer crashes the game.
- AISetTarget is riskier than the focus call: it stores a weak reference. A hand-made token
  could be released by the game later, and the game would then write to plugin memory
  [inferred].

**First experiment.** Live checks 9 to 11: read one NPC's focus vector, add one entry, then
measure the head and aim turning.

The same route covers placing props and vehicles through slot 45 (2.7). Try a client static
model first (live check 12). On soldiers, compare slot 45 with slot 128 (0x14502C0D0), and
never use slot 46 there: it does not pass the move on.

### Route 2: spawn a blueprint (Entity 0x1433DE500)

**How it works.** Call `0x1433DE500(&outEntity, &bus, &blueprint, &transform)`:

- `bus` is a loaded sub-level's EntityBus. A ServerDiceAISpawnerEntity keeps one at +0x30
  (`live-2026-12-06.md`).
- `blueprint` is a blueprint the level has loaded.

**Known.** The creator choice (bit 28 of [bus+0x44] selects one of the two pointers at
0x1498629F8), where the transform is written, and the returned root entity [static].

**Unknown.**

- Which blueprint gives a soldier.
- Whether a soldier made this way gets a player and an AI controller. Probably not, so it
  would stand still [inferred].
- Whether creation off the loading path is allowed at all.

**Risk.** High: memory corruption or a crash if the bus or the blueprint is wrong.

**First experiment.** Read-only. From one spawner, read the bus (+0x30), [bus+0x44] and the
blueprint its data points at. Make no call until both are understood.

### Route 3: blackboard and behaviour-tree switches

**How it works.** Write a key with `0x141E45D10` (or a sibling) on the NPC entity, or pause a
tree with `0x141F8B240`.

**Unknown.**

- Whether campaign NPCs implement BlackboardEntity or own a BaseAIComponent tree. The campaign
  AI is GOAP-based (`live-2026-12-06.md`).
- The key assets.

**Risk.** Medium. Low value until a key that changes behaviour is known.

**First experiment.** None until Route 1 has been tried.

### Route 4: run ModBuilder itself (not recommended)

**How it works.** Create a BFServerModBuilderEntity, a ModBuilder and a ModBuilderData built by
hand. Then feed rules, a JS file, or a spatial file through ModFilePath.

**Risk.** Very high, and the effort is very high. Even when it works, it gives no movement or
pose calls (2.5).

**First experiment.** Only the read-only checks 4 to 7, which should confirm the runtime is
absent.

### The three example jobs in question 4

| Job | Native call | Answer |
|---|---|---|
| "Spawn AI at a position with a kit" | None | Use the spawner `Spawn` event (`actors-spawn.md`), then place the soldier (slot 128 lead). The kit comes from the spawner's data. |
| "AI move to a position" | None | Use the path follower's requestMove (0x14243C2F0, `actor-paths.md`). |
| "Give a weapon with attachments" | None | AddEquipment has no native function. The package calls need the loadout plugin global and Portal's enum data objects (BFModBuilderShared, 80 bytes), which the campaign does not have [inferred]. Not reachable through this runtime. |

## 4. Live checks for the lead

Each check is read-only unless it says otherwise. For `find`, the hex string is the 8-byte
little-endian value.

1. **Registration is live.** `r 0x149506E20 0x20`.
   - Expect `20ad884a01000000 ffff0000ffffffff` followed by two non-zero qwords (the list
     links; they are 0 on disk).
   - Then `q 0x149880C30`; expect non-zero (list head).
2. **Parameter types were filled in at start-up.**
   - `q 0x14933C628` is the Player type of the camera function. Expect 0x1495E9900.
   - `q 0x149506DC8` is the Player type of the DiceAI focus function. It is 0 on disk;
     expect non-zero (probably 0x1495E9900).
3. **The records are unchanged.** `r 0x14A88AD20 0x70` and `r 0x14A884260 0x70`.
   - Expect +0x30 / +0x40 = 0x147128EA0 / 0x14237EEB0 and 0x1473A0AD0 / 0x1433DE360, as on
     disk.
4. **No ModBuilder object.** `q 0x14987A6D8`, `q 0x14987A6E0`, `q 0x14987A6E8` and
   `q 0x14987A6F0`.
   - Expect all 0. Non-zero means a ModBuilder exists in the campaign.
5. **No Portal entity singletons.** `q 0x149855940` (server ModBuilder entity) and
   `q 0x149855958` (loadout plugin).
   - Expect 0 for both. Then every BFModBuilder function is a no-op.
6. **No ModBuilder instances.** Search private memory for each table:

   | Command | Table |
   |---|---|
   | `find e8dc6a4801000000 16 8 private` | BFServerModBuilderEntity 0x1486ADCE8 |
   | `find a0ee6a4801000000 16 8 private` | BFClientModBuilderEntity 0x1486AEEA0 |
   | `find a83e8a4801000000 16 8 private` | ModBuilderEntity 0x1488A3EA8 |
   | `find a83f8a4801000000 16 8 private` | ModBuilder 0x1488A3FA8 |

   - Expect no hits. A stray hit that is not at the start of an object is noise; check with
     `r <hit> 0x40`.
7. **Settings defaults.**
   - `setting get ModBuilder LoadModFromDisk` (+0x30): expect false.
   - `setting get ModBuilder ModFilePath` (+0x28): expect "/native_data/ModBuilder/".
   - `setting get BFModBuilder JsFile` (+0x28): expect empty.
8. **Lua scripts in the campaign?** `find 60f1894801000000 16 8 private`
   (LuaRunnerScriptEntity 0x14889F160).
   - The result is [unknown]. A hit means the campaign runs Lua, which would be a separate lead.
9. **Agent system and modules.**
   - `q 0x14A02BF10` gives S; expect non-zero in a level with AI.
   - Then `q S+0xC95A0` (focus modules) and `q S+0xC9480` (gadget-side modules); expect
     non-zero.
   - `q 0x149FE1CC8` gives T; expect non-zero.
10. **One NPC's slot and focus vector.** Take a server soldier (from a PlayMotionMachine
    entity's handle +0x208, or the method in `actor-paths.md`).
    - `q <soldier>+0x1700` gives C. `r C+0x50 4` gives the slot k, which should be 0 to 0x7F.
    - `r [S+0xC95A0] + k×0x160 + 0x90 0x10` reads the start and end of the focus vector. For
      an idle NPC, expect start = end.
    - `r T + 0xEC80 + k×0x18 0x18` reads the target triple. Expect zeros when idle.
11. **Look-at, one call (changes the game; risk medium; tell the user first).**
    1. `mem alloc 32` gives P. Round P up to 16 bytes if needed.
    2. Write a point 5 m to the NPC's side: `wf P x`, `wf P+4 y`, `wf P+8 z`, `wf P+0xC 0`.
    3. Find the object whose table is 0x14873E2A0: `find a0e2734801000000 8 8 private`.
    4. `vprobe add <it> 32`, then
       `vcall <it> 17 0x142431C70 <[S+0xC95A0]+k×0x160> <P> 0`.
    - Expect a return of 1. The vector then gains one 0x20-byte entry: id 0xF, position P.
    - Within a second, the NPC turns its head or aim towards P. Measure it with the
      soldier's rotation rows (ClientSoldierEntity +0x13F0) and the aim entity (+0x1730), or
      with `frame save` before and after.
    - Re-read the vector after 1 s and after 5 s. If the entry has gone, the AI consumes
      requests and the call must repeat every tick.
12. **Placing a prop (changes the game; risk medium; tell the user first).**
    1. `find 8069864801000000 8 8 private` (ClientStaticModelEntity, table 0x148866980)
       gives E. `r E+0x28 1`: bit 3 (0x08) must be set, or the move is not passed on (2.7).
    2. `q E+0x68` gives S. `r S+9 2` gives the bytes b9 and bA, and i = b9 + 2 × bA.
       `r S+0x10+i×0x20 0x40` gives the rows right, up and forward, then the position.
    3. `mem alloc 80` gives P; round it up to 16 bytes. Copy the 64 bytes there (`wq` eight
       times). Then raise the position's y (up) by 1.0 with `wf P+0x34 <y+1>`.
    4. Run slot 45 on the sim-rate slot the project used for the free-camera switch:
       `vcall <GameView> 28 0x143682F80 E P`.
    - Expect the stored position to show y + 1 at once (read +9 and +0xA again first; the row
      may change). A `frame save` should show the prop 1 m higher. If the stored value changes
      but the picture does not, this path does not reach the renderer.
    - Do not try a soldier until a prop has worked. On a soldier, use slot 45, never slot 46
      (2.7).

## 5. Open questions

1. **The name hash and GUID scheme of function records.** The class GUID scheme did not match
   the guessed names. With the scheme known, names could be confirmed without the Portal data.
2. **Where Portal's movement, stance and speed calls live.** In Portal data (schematics or
   behaviour trees), or in code missing from this build?
3. **Does any campaign bundle hold a ModBuilderData or a ModBuilderEntity?** Checks 4 to 6
   answer the run-time half.
4. **What happens to a focus request?** Is it consumed or kept? What removes it? Is 0x14237EE20
   (Player; it calls 0x142432D00 on the 0x1B0 module) a clear call? Does a campaign GOAP agent
   act on it?
5. **On a soldier, does slot 45 hold**, or do its movement and AI put it back? Is the
   object behind soldier+0x1400 the character's physics body? How does slot 45 compare with
   slot 128 (0x14502C0D0)?
6. **Which thread may call the DiceAI functions?** Is the AI update (table 0x14873E2A0,
   slot 17) on one thread?
7. **Do campaign NPCs implement BlackboardEntity** or own a BTree BaseAIComponent? Which keys
   would steer them?
8. **The blueprint spawn (0x1433DE500).** Which blueprint and bus give a soldier? What does
   such a soldier need before it moves (a player, a controller, spawn events)?
9. **Which list of plugin types** a ModBuilder instantiates, and who reads LoadModFromDisk.

## 6. Sources

Static:

- The campaign executable 1.0.387.51411 (research copy in `re\`), with `re\typemap.json`.
- Every address above was read with capstone and small Python scripts using
  `tools\research\common.py`.
- The analysis scripts are not in the repository.

Other notes in this folder:

- `web-portal-sdk.md`: the SDK names and parameters, the event handlers and settings it
  lists, and its sources S1 to S10.
- `actor-paths.md`: the agent system, module arrays, path follower and agent id.
- `actors-spawn.md`: spawner events.
- `live-2026-12-06.md`: spawner bus and data, live counts.

Web, through `web-portal-sdk.md`:

- [web S3] SDK types 2.1.2.0, https://cdn.jsdelivr.net/npm/bf6-portal-mod-types@5.2.0/
- [web S1] https://www.ea.com/games/battlefield/battlefield-6/news/portal-101-advanced-creations
