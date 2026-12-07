# Type hash: naming the engine's data classes

Research note, 2026-12-07. Topic: the engine's data classes (blueprints, entity data, assets) carry a
32-bit name hash instead of a name. Can they be named, and what is the hash? Target: the
Battlefield 6 campaign executable, build 1.0.387.51411. Static work only: nothing here touched the
running game. Section 4 lists the live checks that would settle the open points.

Evidence tags:

| Tag | Meaning |
|---|---|
| [static] | Read from the campaign executable (a copy in `re\`). Addresses are virtual addresses; image base 0x140000000, no ASLR. |
| [lead] | Found live by the lead on 2026-12-06 and kept in the project notes. Not re-checked here. |
| [web] | From the page named in section 6. |
| [inferred] | My reasoning, not observed. |
| [unknown] | Not known. |

Notation: "record" is a type record in the `typeinfo` section. "ClassInfo" is the one `.data`
object per type whose first 8 bytes point at the record. djb2x-lower is
`h = 5381; for each byte c: if 'A' <= c <= 'Z' then c |= 0x20; h = (h * 33) ^ c` (32-bit).

## 1. Question and short answer

**Question.** Data classes in this build keep a 32-bit name hash and no name. Which hash function
is it, and can the data classes and their fields be named anyway?

**Short answer.**

- The 32-bit name hash is still unknown. The game does not seem to compute it anywhere: records carry
  precomputed values, and the engine turns names into hashes through a lookup table, so the function
  probably lives in the build tools [inferred]. More than 30 hash functions, in several hundred
  variants (seeds, input forms, output bits), are ruled out (section 2.5), so nobody needs to test
  them again.
- Types do not need it. Every static type record also carries a GUID, and the GUID is
  `MD5( MD5(lower(module)) + lower(name) )` [static]. One MD5 proves or rejects a guessed name with
  128 bits, so a match is a proof.
- `name_types.py` (section 2.7) guesses names from the executable's strings, the runtime class
  names, enum member names and Frostbite naming patterns, and proves each with the GUID. It names
  **7,199 of the 20,370 static types**: 4,571 of 10,127 classes, 2,071 of 2,502 enums, 523 of
  5,137 structs. The names include the whole NPC chain (`SPAICharacterEntityData` down to
  `DataContainer`), the blueprints, levels, animation assets, MotionMachine data and the timeline
  tracks, each with its record and ClassInfo address (section 2.6).
- Fields use the same hash function as type names (73 of 73 shared names agree) [static]. So every
  known (name, hash) pair names that field in every class. Known pairs name 23,048 of 75,589 field
  and enum member entries: 94% of enum members, 20% of class fields, 8% of struct fields. The offset
  and type of every field, and the value of every enum member, are known whether named or not.
- Most promising next steps: find live data objects by their ClassInfo address with `seek`
  (live check 2), and dump the engine's own name-to-hash table, which could name many more fields
  (live check 5).

## 2. What the engine has

### 2.1 Type records

| Offset | Content | Evidence |
|---|---|---|
| +0x00 | u32 name hash | [static] |
| +0x04 | u16 flags. Kind = (flags >> 5) & 31, the same numbering as Frosty's EbxFieldType: 2 struct, 3 class, 4 array, 8 enum, 24 function, 27 interface, 28 delegate, others primitives | [static] |
| +0x06 | u16 size of an instance | [static] |
| +0x08 | GUID, 16 bytes. Zero in the file for all 16,906 arrays and for the runtime classes; set for all 20,370 other records | [static] |
| +0x18 | module object in `.data`; its first 8 bytes point at the module name | [static] |
| +0x20 | ClassInfo of this type's array type | [static]: `SoldierEntityData` +0x20 = 0x1496C3868, whose record 0x14A8DC7F0 is an array of 0x1496C4B50 |
| +0x28 | u16 alignment, u16 field count | [static] |
| +0x2C | u32. Murmur3_x86_32(GUID, seed 0) for the 21 primitives, 112 of 113 interfaces, 312 of 5,137 structs and 1 class. Every array copies its element's value (16,906 of 16,906). Something else for most classes, enums and structs | [static]; what the rest is [unknown] |
| +0x30 | class: parent ClassInfo. enum: member array. array: element ClassInfo | [static] |
| +0x38 | class: field array in `fieldinf` | [static] |
| +0x40 | enum: function that returns a member's name | [static] |
| +0x60 | struct: field array in `fieldinf` | [static] |

- Field entry, 0x18 bytes: u32 name hash, u32 flags, u64 offset, u64 type (a ClassInfo in `.data`).
  Enum member entry: u32 name hash, u32 flags, u64, u64 value. [static]
- ClassInfo: exactly one `.data` object per type has the record as its first 8 bytes. Its +0x08 reads
  0xFFFFFFFF0060FFFF in the file [static]; a class id probably goes there at start-up [inferred].
- Data objects keep their ClassInfo at +0x08, and slot 0 of their function table is 0x140506DE0
  (`mov rax,[rcx+8]; ret`) [static] [lead]. The clip table the lead scans for, 0x14854C688, has
  0x140506DE0 in slot 0, and so does the DCT animation data table 0x14854EBE0 [static].
- Sections: `typeinfo` at 0x14A83F000 (0x551410 bytes), `fieldinf` at 0x14AD91000 (0x225A10)
  [static].

### 2.2 Counts

| Kind | Records | Named by this work |
|---|---|---|
| Class | 10,127 | 4,571 |
| Struct | 5,137 | 523 |
| Enum | 2,502 | 2,071 |
| Function | 2,378 | 0 |
| Interface | 113 | 7 |
| Delegate | 92 | 6 |
| Primitive | 21 | 21 |
| **Static types with a GUID** | **20,370** | **7,199** |
| Array (no GUID in the file) | 16,906 | shown as `<element>[]` |
| Runtime classes (filled in at start-up) | 9,593 records, 4,747 names | named by `typemap.py` from their name strings |

All [static]. The static types belong to 312 modules [static].

### 2.3 How a name is proven

- GUID = `MD5( MD5(lower(module)) + lower(name) )`, the raw 16 digest bytes at record +0x08
  [static]. Proven 7,199 times by this work, and never contradicted. The check is case-insensitive.
- Array GUID = element GUID with the last byte plus one; the runtime array builder 0x14487B3A0
  makes it that way [static].
- The module of every record is in the file (+0x18), so a guess costs one MD5 per module, or a
  single MD5 when the module is known.

### 2.4 The hash at run time

| Item | Where | Evidence |
|---|---|---|
| Type manager | `[0x14923BE68]` | [static] |
| GUID map | manager +0x90 / +0x98 | [static] |
| Name-to-type map | buckets at manager +0xC0, u32 bucket count at +0xC8. Key = djb2x-lower of the name; bucket = key % count; node {u32 key, u64 value at +8, next at +0x10}; the slot after the last bucket is an end marker. Lookup 0x144857AE0: whole name first, then the text after a `.` | [static] |
| Name-to-hash map | buckets at manager +0xF0, u32 bucket count at +0xF8. Key = djb2x-lower of a field or type name; node {u32 key, u32 name hash at +4, next at +8}; same end marker. Lookup 0x144857C30 writes the hash, or 0, to its output | [static] |
| Users of the name-to-hash lookup | reflection path parsers 0x144864590, 0x144864090, 0x1448844B0, and 0x1439643DA | [static] |
| Find a field by name hash | 0x144863870, 31 call sites in 26 functions | [static] |
| Runtime array types | 0x14487B3A0 copies the new record's hash from `[source+0x3C]` (0x14487B89B) and registers the record with 0x144874FD0 | [static] |
| Stores to that +0x3C in the reflection code | 0x144877645 and 0x14487915E, both store zero | [static] |
| Runtime classes | 9,488 of 9,593 records listed by `typemap.py` already have a hash in the file. Each class has a class record and an array record with different hashes (`ClientSoldierEntity`: 0x14AB69400 hash 0xBAB70EFA; array 0x14A8DE050 hash 0xA4A357B7) | [static] |

So the game reads name hashes but never seems to make one: runtime classes, arrays and static
types all arrive with their hash, and a name becomes a hash only through the +0xF0 map [inferred
from the code above]. What fills that map is [unknown]: no static table and no filling code was
found.

### 2.5 Ruled out for the 32-bit name hash

Tested on known pairs: 5,144 settings field names, 12,999 enum member names, and type names. The
hash ignores case and does not depend on the owning class or the field type [static]. Across 7,023
pairs of known names that differ in one letter, the hashes differ in 16.0 of 32 bits on average
(5 to 27) [static], so the function ends with a strong mixing step [inferred].

| Family | Variants | Result |
|---|---|---|
| djb2 (xor and add), sdbm, ELF, BKDR, Jenkins one-at-a-time, SuperFastHash, lookup3 | lowercase, uppercase, as is | no match |
| Multiply-xor, multiply-add, xor-multiply | 12 multipliers (31, 33, 37, 101, 129, 131, 257, 263, 1313, 13131, 65599, 0x01000193) x 7 seeds (0, 1, 7, 17, 5381, 0x811C9DC5, 0xFFFFFFFF) | no match |
| FNV-1 and FNV-1a, 32-bit | standard; a seed-free structure test with 6 primes, with and without a Murmur3 finalizer | no match |
| FNV-1, FNV-1a 64-bit; MurmurHash64A; xxHash64 | low, high and folded 32 bits | no match |
| Murmur3 x86_32, Murmur2, xxHash32 | 10 seeds; seed-free structure tests: Murmur3 tail and block, xxHash32 tail, Murmur2 tail (294 pairs) | no match for any seed |
| Murmur3 x86_128 and x64_128 | every 32-bit word, low/high/fold, 6 seeds | no match |
| CityHash64 v1.1; MetroHash64 (current and legacy versions) | low/high/fold; 8 seeds for MetroHash (the implementation reproduces the reference test values) | no match |
| CRC32, CRC32C, Adler-32, and any CRC or other affine hash | XOR-quadruple test, 106 tests | ruled out as a class |
| MD5, SHA-1, SHA-256 | truncations; `MD5(MD5(X) + name)` like the GUID, for 371 prefixes X including all 312 module names | no match |
| Input forms | lowercase, uppercase, as is, with NUL, UTF-16LE, prefixes `fb::`, module + `.`, module + `::` | no match |
| Relations | hash as a function of the GUID; class hash vs array hash (19 suffixes) | no match |

Code evidence [static]: the Murmur3 block constant 0xE6546B64 (or 0x19AB949C as a subtraction)
appears nowhere in `.text` or `ctr`; XXH3's secret, SipHash's key string and wyhash's primes are not
in the file. CityHash/FarmHash constants sit in 0x142573CD0, 0x142574000, 0x145D457B0 and
0x145D4599B, and a MetroHash64 stream update at 0x145D8B020; their callers were not traced. Frosty's
tools hash names with a class called `Fnv1`, lowercasing on request [web]; FNV-1 is ruled out above.

### 2.6 Named types for the director

Own fields = fields declared by that class, not its parents. Full layouts with parents come from
`name_types.py --show <name>`.

| Name | Record | ClassInfo | Module | Size | Own fields |
|---|---|---|---|---|---|
| **Characters and spawning** | | | | | |
| `SPAICharacterEntityData` | `0x14ACD2A90` | `0x149308150` | BattlefieldShared | 0x190 | 0 |
| `SPAICharacterBlueprint` | `0x14ACD2BF0` | `0x149307C30` | BattlefieldShared | 0x70 | 0 |
| `BFSoldierEntityData` | `0x14ACDBDB0` | `0x1492F95C0` | BattlefieldShared | 0x190 | 0 |
| `SoldierEntityData` | `0x14AB66F90` | `0x1496C4B50` | SoldierShared | 0x190 | 39 |
| `SoldierBlueprint` | `0x14AB68380` | `0x1496C28E0` | SoldierShared | 0x70 | 0 |
| `CharacterEntityData` | `0x14AD2C560` | `0x14928C660` | ExampleGameplayShared | 0xE0 | 4 |
| `CharacterBlueprint` | `0x14AD2A250` | `0x14928DB90` | ExampleGameplayShared | 0x70 | 1 |
| `ControllableEntityData` | `0x14AC80EF0` | `0x14937EF70` | Controllable | 0xC0 | 11 |
| `ControllableSpawnReferenceObjectData` | `0x14AC80B80` | `0x14937ED00` | Controllable | 0x150 | 26 |
| `CharacterSpawnReferenceObjectData` | `0x14AD27C80` | `0x149292110` | ExampleGameplayShared | 0x1F0 | 2 |
| `SoldierSpawnReferenceObjectData` | `0x14AB63470` | `0x1496CA4A0` | SoldierShared | 0x1F0 | 0 |
| `BlueprintSpawnReferenceObjectData` | `0x14AD253F0` | `0x149294250` | ExampleGameplayShared | 0xE0 | 13 |
| `AlternateSpawnEntityData` | `0x14AD27D30` | `0x149291930` | ExampleGameplayShared | 0x80 | 9 |
| `DiceAISpawnerEntityData` | `0x14ACDD5C0` | `0x1492F7640` | BattlefieldShared | 0x60 | 14 |
| `BaseCharacterEntitySpawnerData` | `0x14AC8B970` | `0x149364C80` | CharactersShared | 0x80 | 5 |
| `ObjectBlueprint` | `0x14ABF8350` | `0x149598CF0` | Entity | 0x70 | 1 |
| `PrefabBlueprint` | `0x14ABF82A0` | `0x149598350` | Entity | 0x70 | 1 |
| `Blueprint` | `0x14ABF8400` | `0x149598C80` | Entity | 0x68 | 4 |
| `ReferenceObjectData` | `0x14ABF7DD0` | `0x1495987B0` | Entity | 0xC0 | 15 |
| **Levels** | | | | | |
| `LevelData` | `0x14ABD7350` | `0x1495E5330` | GameplaySim | 0x100 | 0 |
| `SubWorldData` | `0x14ABF5960` | `0x14959B4A0` | Entity | 0x98 | 4 |
| `SubWorldReferenceObjectData` | `0x14ABF4F10` | `0x14959B430` | Entity | 0x100 | 9 |
| `LayerReferenceObjectData` | `0x14ABF4E60` | `0x14959B890` | Entity | 0xD0 | 1 |
| `WorldPartData` | `0x14ABF51D0` | `0x149599FF0` | Entity | 0x88 | 0 |
| `LevelDescriptionAsset` | `0x14ABF40A0` | `0x14959ADB0` | Entity | 0x68 | 8 |
| `DSubLevelManagerEntityData` | `0x14ABD7B90` | `0x1495E5290` | GameplaySim | 0x28 | 1 |
| `DSubLevelControlEntityData` | `0x14ABD7CF0` | `0x1495E5220` | GameplaySim | 0x40 | 5 |
| `SubLevelControlBeatData` | `0x14AC84330` | `0x14937A770` | ContentBeatsShared | 0x78 | 3 |
| **Animation** | | | | | |
| `ClipControllerAsset` | `0x14AD79770` | `0x149217080` | AnimationCommon | 0x68 | 13 |
| `AnimationAsset` | `0x14AD6CCA0` | `0x149225C90` | AnimationCore | 0x60 | 9 |
| `DctAnimationAsset` | `0x14AD780C0` | `0x149218990` | AnimationCommon | 0x70 | 6 |
| `RigAsset` | `0x14AB6C160` | `0x1496BD5A0` | Skeleton | 0x80 | 9 |
| `AntSkeletonAsset` | `0x14AB6C210` | `0x1496BD4C0` | Skeleton | 0x48 | 6 |
| `AntAnimationSetAsset` | `0x14AD5E700` | `0x149235550` | Ant | 0x68 | 8 |
| `AntProjectAsset` | `0x14AD5E7B0` | `0x149235430` | Ant | 0x38 | 3 |
| `MotionMachineConfigurationData` | `0x14ABA0980` | `0x1496426E0` | MotionMachineShared | 0x190 | 25 |
| `MotionMachineExternalStateData` | `0x14ABA08D0` | `0x149642750` | MotionMachineShared | 0xA8 | 7 |
| `PlayMotionMachineExternalStateEntityData` | `0x14AB9EB40` | `0x149645C80` | MotionMachineShared | 0xB8 | 6 |
| `MotionMachineComponentData` | `0x14ABA0CF0` | `0x149642B40` | MotionMachineShared | 0x160 | 3 |
| **Appearance** | | | | | |
| `AppearanceAsset` | `0x14AD5AD40` | `0x14923AE60` | AppearanceShared | 0x28 | 1 |
| `AppearanceComponentData` | `0x14AD5ABE0` | `0x14923DC30` | AppearanceShared | 0xA0 | 14 |
| `VeniceSoldierCustomizationAsset` | `0x14ACD5950` | `0x149307010` | BattlefieldShared | 0x80 | 13 |
| `MeshAsset` | `0x14AB829A0` | `0x149688B80` | Render | 0xC0 | 40 |
| `SkinnedMeshAsset` | `0x14AB826E0` | `0x149688AA0` | Render | 0xF0 | 4 |
| `ObjectVariation` | `0x14ABF7FE0` | `0x149598C10` | Entity | 0x28 | 1 |
| **Weapons** | | | | | |
| `SoldierWeaponData` | `0x14AB65150` | `0x1496CA6B0` | SoldierShared | 0x370 | 62 |
| `SoldierWeaponsComponentData` | `0x14AB635D0` | `0x1496CA200` | SoldierShared | 0x5B0 | 26 |
| `SoldierWeaponBlueprint` | `0x14AB682D0` | `0x1496C2490` | SoldierShared | 0x70 | 0 |
| `WeaponFiringData` | `0x14AD1DBA0` | `0x1492A3200` | BattlefieldWeaponShared | 0xC8 | 41 |
| `FiringFunctionData` | `0x14AD206F0` | `0x14929C810` | BattlefieldWeaponShared | 0x4B0 | 16 |
| `ProjectileEntityData` | `0x14AD20BC0` | `0x1492A3270` | BattlefieldWeaponShared | 0x100 | 23 |
| `UnlockAsset` | `0x14AD25EF0` | `0x149291A80` | ExampleGameplayShared | 0x38 | 4 |
| **Navigation** | | | | | |
| `NavmeshLayerAsset` | `0x14AC156D0` | `0x1495623D0` | DrakeShared | 0xA8 | 6 |
| `BakedNavmeshAsset` | `0x14AC16540` | `0x14955FD30` | DrakeShared | 0xC0 | 5 |
| `DrakeNavMeshComponentData` | `0x14AC15FC0` | `0x149560600` | DrakeShared | 0x80 | 3 |
| `PathfindingBlobAsset` | `0x14AB8ECE0` | `0x149667B30` | PathfindingShared | 0x48 | 2 |
| `WaypointsShapeData` | `0x14AB8E340` | `0x1496687C0` | PathfindingShared | 0x40 | 1 |
| **Timelines and cameras** | | | | | |
| `TimelineData` | `0x14AB497F0` | `0x1496F0B80` | Timeline | 0x40 | 1 |
| `TimelineEntityData` | `0x14AB49740` | `0x1496F0C60` | Timeline | 0x78 | 24 |
| `TimelineTrackData` | `0x14AB491C0` | `0x1496F0D40` | Timeline | 0x38 | 9 |
| `EntityTrackData` | `0x14AB472D0` | `0x1496F2EF0` | Timeline | 0x68 | 2 |
| `CameraTrackData` | `0x14AB4CEF0` | `0x1496E82A0` | GameplayTimeline | 0x68 | 1 |
| `PhysicalCameraTrackData` | `0x14AB4B420` | `0x1496EE950` | GameplayTimeline | 0x60 | 5 |
| `ShotDirectorTrackData` | `0x14AB4BFD0` | `0x1496E95C0` | GameplayTimeline | 0x78 | 13 |
| `AnimationPoseTrackData` | `0x14AB4F6D0` | `0x1496E6800` | GameplayTimeline | 0xA0 | 3 |
| `MotionMachineRootMotionTrackData` | `0x14AB9CF10` | `0x149647BE0` | MotionMachineShared | 0x58 | 8 |
| `SequencePlaybackTrackData` | `0x14AC7C8D0` | `0x1494E9E80` | CriterionSequencesShared | 0x40 | 1 |
| `CameraEntityData` | `0x14ABD1EC0` | `0x1495EEF20` | GameplaySim | 0xE0 | 0 |
| `SoldierCameraComponentData` | `0x14AB67300` | `0x1496C42C0` | SoldierShared | 0x160 | 13 |

All rows [static]. The full lists by topic (spawning 335 types, levels 414, animation 531,
appearance 260, weapons 213, navigation 105, timelines 535) are in the tool's `topics.txt`.

Not in this build under the asked names, in any module [static]: `SpawnReferenceObjectData`,
`AntPackageAsset`, `WeaponUnlockAsset`, `SoldierWeaponUnlockAsset`. Nearest named relatives:
`ControllableSpawnReferenceObjectData`, `AntProjectAsset`, `AntAnimationSetAsset`, `UnlockAsset`.

The NPC data chain, each link proven by GUID [static]: `SPAICharacterEntityData` ->
`BFSoldierEntityData` -> `SoldierEntityData` -> `CharacterEntityData` -> `ControllableEntityData` ->
`GamePhysicsEntityData` -> `GameComponentEntityData` -> `ComponentEntityData` -> `SpatialEntityData`
(+0x20 a `LinearTransform`) -> `EntityData` -> `GameObjectData` -> `DataBusPeer` ->
`GameDataContainer` -> `DataContainer`. `SPAICharacterEntityData` has no subclasses [static].

The clip chain: `ClipControllerAsset` -> `ControllerAsset` -> `AntAsset` -> `Asset` (+0x18 `Name`)
-> `DataContainer` [static]. `AnimationAsset` has seven named subclasses, one per kind of clip data
[static]: `CurveAnimationAsset` (ClassInfo 0x149220DA0), `DctAnimationAsset` (0x149218990),
`EclipseAnimationAsset` (0x149218200), `FrameAnimationAsset` (0x14921E110), `RawAnimationAsset`
(0x149219840), `StreamAnimationAsset` (0x149214D70), `VbrAnimationAsset` (0x149219940).

Agreement with the lead's live notes:

| Static layout [static] | Live note [lead] |
|---|---|
| `PlayMotionMachineExternalStateEntityData` +0xA8 has type `MotionMachineExternalStateData` | data +0xA8 is the external state |
| `MotionMachineExternalStateData` +0x78 is a `MotionMachineConfigurationData` (no subclasses), +0x80 an array | +0x78 the soldier's motion machine, +0x80 the parts |
| `ClipControllerAsset` inherits `Asset` +0x18 `Name` (CString); +0x40 and +0x48 are `AnimationAsset`; +0x50 is `TimeScale` (Float32); +0x54 a Float32 | char* path at +0x18; animation data at +0x40; frame rate at +0x54 |
| `AnimationAsset` +0x34 is a Float32 field of the base class, so every kind of clip data has it | DCT data has its frame count as a float at +0x34; other codecs: length unknown |
| Table 0x14854C688 slot 0 = 0x140506DE0; the tables at +0x20 and +0x28 hold thunks of interfaces | clip objects carry tables at +0x00, +0x20, +0x28 |

### 2.7 The tool: `name_types.py`

Kept at `tools/research/name_types.py`. Read-only on the executable copy, one Python
process, about 150 MB of memory. A full run takes 4.5 minutes; `--resume` 45 seconds; `--check` and
`--show` about a second.

```
py -3.12 -I name_types.py re\bf6_sp_1.0.387.51411.exe tools\research <out> --typemap re\typemap.json
py -3.12 -I name_types.py re\bf6_sp_1.0.387.51411.exe tools\research <out> --typemap re\typemap.json --resume
py -3.12 -I name_types.py re\bf6_sp_1.0.387.51411.exe tools\research <out> --check SoldierEntityData,LevelData
py -3.12 -I name_types.py re\bf6_sp_1.0.387.51411.exe tools\research <out> --show SPAICharacterEntityData
py -3.12 -I name_types.py re\bf6_sp_1.0.387.51411.exe tools\research <out> --typemap re\typemap.json --resume --extra more_names.txt
```

| Output | Content |
|---|---|
| `type_names.tsv` | every static type: record, kind, module, size, field count, hash, name, how it was found, ClassInfo |
| `types.jsonl` | every class, struct and enum with parent, fields (name if known, hash, offset, flags, type) and enum values |
| `field_names.tsv` | the field-hash dictionary: hash, name, source |
| `topics.txt` | the asked-for names, then named types for spawning, levels, animation, appearance, weapons, navigation and timelines |

Where the 7,199 names came from: 2,668 from runtime class names turned into data names
(`ClientXEntity` -> `XEntityData`), 2,030 from enum member prefixes (`SubRealm_All` -> `SubRealm`),
1,573 from the executable's identifier strings, 473 from words used in the same module, 228 from a
built-in list of Frostbite names, 153 from suffix swaps, 42 as the parent of a named class, 31 from
the name of a field that uses the type, 1 from a field name. Field names come from the settings name
tables (5,144), the enum name functions (12,999, read with a small x86 interpreter) and the named
types themselves.

## 3. Routes ranked

| # | Route | How | Known | Unknown | Risk | First experiment |
|---|---|---|---|---|---|---|
| 1 | Use the names now | `type_names.tsv` and `--show` give names, sizes, offsets and field types. Live, `seek` a ClassInfo address to find every data object of that class | 7,199 proven names; one ClassInfo per type; data objects hold it at +0x08 | which entity field points at its data | none for the static part; reads only live | Live checks 2 and 3 |
| 2 | More field names from the engine's own table | Walk the manager's +0xF0 map (djb2x-lower key -> name hash). Hash the executable's 82,325 identifier strings with djb2x-lower and match the keys; each match is a (name, hash) pair | lookup code and node layout | what fills the map, and whether it holds more than settings names | low: reads only | Live check 5 |
| 3 | More type names from the name-to-type map | Walk manager +0xC0. If it holds data classes, each key is djb2x-lower of an unknown name: search names for it, then prove them by GUID | the map, its key and node layout | whether data classes are in it | low: reads only | Live check 6 |
| 4 | Longer candidate lists | `--extra` with names from other Frostbite titles, asset paths and UI strings seen live; larger per-module word lists | every proven name is final | how many remain reachable | none | rerun with `--resume --extra` |
| 5 | Find the hash function | It is probably in the build tools, not the game. Test the families left: XXH3, CityHash32, FarmHash32, SipHash, HighwayHash, t1ha, komihash, wyhash | more than 30 functions ruled out (2.5) | the function | time only | XXH3-64 with the default secret on 400 known pairs (the secret is not in the game, so take it from the xxHash source) |

## 4. Live checks for the lead

All reads; nothing here writes to the game. `r <address> <length>` prints the bytes in memory order,
so a pointer such as 0x14AB66F90 prints as `906fb64a01000000`. `<D+0xA8>` means: add by hand and
type the number. `q` only says what kind of memory an address is in. `seek` needs plugin 0.14.1 or
later.

1. ClassInfo link. `r 0x1496C4B50 16`. Expect `906fb64a01000000` (the `SoldierEntityData` record
   0x14AB66F90), then 8 bytes that are no longer the file's `ffff6000ffffffff` [inferred: a class
   id set at start-up].
2. Find live data objects by class. `seek 0x149217080 0x149308150 0x1492F95C0 0x149645C80
   0x149642750 0x1496426E0 0x1496F0C60 0x14937A770 0x1492F7640 0x1495E5330`, then `seek state`
   until `done`, then `seek hits <value> 64` for each value. For a hit at X the object is at X-8:
   `r <X-8> 8` gives its table V, `q <V>` shows type `image`, and `r <V> 8` gives
   `e06d504001000000` (0x140506DE0). Hits that fail this test are other pointers to the ClassInfo.
   Expected [inferred]: `ClipControllerAsset` (0x149217080) about as many as the animation browser
   found (587 to 756 [lead]), and its objects carry the table 0x14854C688; `SPAICharacterEntityData`
   (0x149308150) a few, one per kind of NPC; `PlayMotionMachineExternalStateEntityData` (0x149645C80)
   up to a few dozen (the lead counted 22 server and 22 client entities [lead]); `LevelData`
   (0x1495E5330) one or a few. The others: `BFSoldierEntityData`, `MotionMachineExternalStateData`,
   `MotionMachineConfigurationData`, `TimelineEntityData`, `SubLevelControlBeatData`,
   `DiceAISpawnerEntityData`.
3. Layouts on live objects. For a `PlayMotionMachineExternalStateEntityData` object D from check 2:
   `r <D+0xA8> 8` gives E, and `r <E+8> 8` should print `5027644901000000` (0x149642750). Then
   `r <E+0x78> 8` gives F, and `r <F+8> 8` should print `e026644901000000` (0x1496426E0). For a
   `ClipControllerAsset` object C: `r <C+0x18> 8` gives P, and `str <P>` prints an animation path.
   `r <C+0x40> 8` gives A, and `r <A+8> 8` gives one of the seven `AnimationAsset` subclass ClassInfos
   in 2.6; for DCT data (table 0x14854EBE0) expect `9089214901000000` (0x149218990). `r <C+0x50> 4`
   is `TimeScale`, probably `0000803f` (1.0) [inferred]; `r <C+0x54> 4` should be `00007042` (60) or
   `0000f041` (30) [lead]. `r <A+0x34> 4` on a clip that is not DCT tests whether the frame count
   sits there for every kind of clip data.
4. Entity to data. Take an NPC soldier S from `actor soldiers`. `r <S> 0x200` and look for an
   8-byte value equal to one of the `SPAICharacterEntityData` objects from check 2. Expect the same
   offset in every NPC [inferred]; the player's own soldier may point at another class of the chain.
   That offset gives the director each actor's data.
5. The name-to-hash map. `r 0x14923BE68 8` gives M. `r <M+0xF0> 8` gives the bucket array B,
   `r <M+0xF8> 4` the bucket count N. The key of `TimeScale` is 0x97E16A68: read
   `r <B + 8*(0x97E16A68 % N)> 8`, then read each node with `r <node> 16` and follow its next
   pointer (+8) until the first 4 bytes are `686ae197`. If the map holds that name, the next 4 bytes
   are `80911d69` (0x691D9180, the field hash of `TimeScale`). Then count all nodes with a small
   walker like the settings walker in `tools\live\bf6live.py`. Near 5,000 means settings only. Tens of
   thousands means it holds most field names: dump every (key, hash) pair for route 2.
6. The name-to-type map. `r <M+0xC0> 8` gives B2, `r <M+0xC8> 4` gives N2. Read nodes with
   `r <node> 24`: key at +0, value at +8, next at +0x10; the bucket is key % N2. Start with a runtime class, which this map
   should hold [inferred]: `ClientSoldierEntity`, key 0x20CF5BCD (`cd5bcf20`); expect a value that
   leads to its record 0x14AB69400. Then try `SoldierEntityData`, key 0x6666EBE4 (`e4eb6666`); a
   value of 0x14AB66F90 or 0x1496C4B50 would mean the static data classes are in the map, and route 3
   applies.
7. Runtime GUIDs follow the same formula. `r 0x14AB69408 16` (the `ClientSoldierEntity` record,
   module `Soldier`; zero in the file). Expect `eedaa6eedd0a4a704ec3f1405336bc75`. Second case:
   `r 0x14ACFC6D8 16` (`ClientSPAICharacterEntity`, module `Battlefield`), expect
   `7fa0167620d41f9d14fae7e4ac9b0677`.

## 5. Open questions

1. Which function computes the 32-bit name hash? It does not seem to be in the game's code [inferred].
2. What fills the manager's +0xF0 map (djb2x-lower to name hash), and does it hold names other than
   the settings fields? [unknown]
3. Does the +0xC0 name-to-type map hold the static data classes, or only runtime classes? [unknown]
4. What is record +0x2C for most classes, enums and structs? It is not Murmur3 of the GUID for those
   [static], and arrays copy it from their element [static]. A layout signature is a guess [inferred].
5. How are the 2,378 function records named? None matched the executable's strings [static].
6. Which entity field points at the entity's data object? [unknown]
7. 5,556 classes and 4,614 structs are still unnamed. Most are small helpers; how many matter to the
   director is [unknown].

## 6. Sources

- [static] The campaign executable, build 1.0.387.51411 (`re\bf6_sp_1.0.387.51411.exe`), sections
  `typeinfo`, `fieldinf`, `.data`, `.rdata`, `.text`, `ctr`, read with `tools\research\common.py`
  and capstone. Runtime class names from `re\typemap.json` (`tools\research\typemap.py`), settings
  names as in `tools\research\settings_dump.py`.
- [lead] The project's live notes of 2026-12-06 (MotionMachine external states, ClipControllerAsset
  fields, data objects keep their ClassInfo at +0x08, the animation browser's counts).
- [web] FrostyToolsuite 1.0.7, `FrostySdk/Utils.cs`: `HashString` lowercases on request and calls
  `Fnv1.HashString`.
  https://raw.githubusercontent.com/CadeEvs/FrostyToolsuite/1.0.7/FrostySdk/Utils.cs
- [web] FBTools, a Frostbite type-info tool. Its README names no hash function.
  https://github.com/txt231/FBTools
- MetroHash reference implementation, the source of the test values used to check the MetroHash64
  code. https://github.com/jandrewrogers/MetroHash
