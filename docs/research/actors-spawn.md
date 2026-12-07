# Actors, part 1: putting a soldier into the scene

Research note for BF6 Director. Topic: `actors-spawn`. Date: 2026-12-06.
Target: the campaign executable `SP\bf6.exe`, version 1.0.387.51411.

This note is a static reading of the executable. Nothing here was read from, or tried in, the
running game for this note. No file in the install was changed. The tables it builds on come
from the scripts in `tools\research` (`re\typemap.json`, `re\settings_dump.txt`); the rest was
read with small capstone scripts that are not part of the repo.

The question: how can the director put a soldier of its choosing into the scene, at the spot it
wants, with the model and the weapon it picks, and take that soldier away again?

Neighbouring notes: `actors-animation` (playing clips on a soldier), `modbuilder` (the Portal
runtime), `actor-paths` (moving actors), and `web-cinematics-campaign.md` (the campaign as one
level with mission sublevels, and a loader). Leads for them are in section 2.13.

## Evidence tags

| Tag | Meaning |
|---|---|
| [static] | Read from the executable, or from files made from it (`re\typemap.json`, `re\settings_dump.txt`). Addresses are virtual addresses. The image has no ASLR, so they are also the run-time addresses. |
| [earlier-live] | Seen in the running game in an earlier session and kept in the project's notes. Not re-checked for this note. |
| [inferred] | My reading of the above. Not tested. |
| [unknown] | Looked for and not found. |

No web source was used for this note.

Names and hashes. Event and property names are 32-bit hashes of the exact, case-sensitive name:
`h = 5381; h = (h * 33) ^ c`. Every name printed next to a hash in this note was checked by
computing it. A hash without a name has not been matched yet.

"Table" means an object's virtual function table. "Slot n" is the function at table `+n*8`.

## 1. Question and short answer

**Question.** Six parts:

1. How does the campaign spawn its AI soldiers: which classes, functions, events and data?
2. How does the engine create entities at run time, and what would a plugin need to call that?
3. Can the director pick a soldier's character model, and change it on a live soldier?
4. Can it pick the weapon, or swap it later?
5. Can it use content from other maps?
6. How does a client soldier map to its server soldier? Can a soldier be teleported, and removed
   without a death or a ragdoll?

**Short answer.**

| Topic | Answer | Confidence |
|---|---|---|
| Spawning at all | Very likely yes, by driving spawners the level already has. Spawning is event-driven. A `Spawn` event queues a spawner; a server pass then makes one soldier from the spawner's template, once a frame, through one core routine, `0x14216D360` [static]. A plugin can send that event with a `vcall` on the spawner pass itself, so the spawn runs on the engine's own thread at the engine's own point [inferred]. | Medium. Every step is readable. Nothing has been tried live. |
| At the spot the director wants | Yes, very likely. Each spawner carries an optional "spawn info" at `+0x1C0`: a transform plus spawn options, switched on by the byte at `+0x230`. The campaign's own player-spawn code fills it [static]. One byte in it (`+0x69`) tells the engine to use the transform as given [static]. A soldier can also be moved after it exists: slot 128 of the server soldier table is `0x14502C0D0(soldier, &transform, flag)`, a teleport that fires `OnTeleported` [static]. | Medium. |
| Taking it away | `Unspawn` (`0xCE486545`) sent to the spawner removes the soldiers it made through the entity's owner, not through the soldier's `Kill` [static path]. So no death animation and no ragdoll are expected [inferred]. | Medium. |
| Which model | At first, only the soldier types the level already holds. A spawner's template comes from its data (`+0x70`) or from a linked `DynamicBlueprint` property [static]. The campaign's AI spawners (DiceAI) also choose a kit and a look for each spawn, round-robin from a list, and set them on the soldier's AI player before the soldier is made [static] (corrected below, section 'Checked against decompiled code'). A live soldier's look can be re-applied: `ApplyCustomization` on its `ServerBFCustomizationComponent` leads to `0x1411966F0(player, soldier, id, previous id)` [static]. Which ids exist, and what each looks like, is [unknown]. | Low. |
| Which weapon | Weapons come with the spawn, through the kit and the spawn context at spawn-info `+0x48` [static path; content inferred]. No call that hands a live soldier a different weapon was found [unknown]. | Low. |
| Any map | Content arrives in bundles. Bundle entities placed in the level stream them in and out by event (`StreamIn`, `StreamOut`) [static]. Nothing found lets a plugin load another mission's soldiers on demand. That would go through the mission-sublevel system, which is not mapped [unknown]. | Low. |
| Client and server soldier | The server soldier keeps its transform at `+0x1150` (position at `+0x1180`) and flags it for replication when it changes [static]. The client soldier's position is at `+0x1420` [earlier-live]. Pairing them by position is the simple way [inferred]. | Medium. |

**Most promising route: Route 1, borrow a spawner of the level.** Find a live
`ServerSPAICharacterSpawnEntity` (or another character spawner). Write a spawn info with the
director's transform into its `+0x1C0` block and set `+0x230`. Send it `Spawn` from the spawner
pass. Take the soldier away with `Unspawn`. The first five live checks in section 4 only read
memory.

## 2. What the engine has

### 2.1 How the engine talks to an entity

| Fact | Address | Basis |
|---|---|---|
| Slot 5 (`+0x28`) of every entity table is `onEvent(entity, event)`. | base Entity table `0x147BF8100`, 26 slots | [static] |
| An event is an object. Its slot 0 returns its class. Its id (a name hash) is the u32 at `+0x08`. | | [static] |
| The plain event is `EntityEvent`. 16 bytes are enough: `{0x148588E40, id}`. | table `0x148588E40`, class `0x149592BC0` | [static] |
| `ServerPlayerEvent` carries a handle to a `ServerPlayer` at `+0x20`. Handlers test for it with a cast. | class `0x1495DB240`, table `0x14884E0A0`, cast `0x14051EDC0` | [static] |
| A handler compares the id with its own events and passes the rest to its parent class. | | [static] |
| Entities fire their own outputs with `0x1433B23B0(bus, data, hash)`. | | [static] |
| Properties are read by hash through `0x144F5FF30` and `0x144F5FDC0`. | | [static] |
| "Is-a" tests compare a u16 class-id range at ClassInfo `+0x38`. Example: the cast to `ServerControllableSpawnEntity`. | `0x140E1FF60` | [static] |

### 2.2 The spawner classes

The first five rows form one chain: each inherits from the row above, and the first from
`SpawnEntity` and `SpatialEntity`. The team-proximity spawner inherits from
ServerCharacterSpawnEntity.

| Class | ClassInfo | Table | Slots | onEvent (slot 5) | Notes |
|---|---|---|---|---|---|
| ServerControllableSpawnEntity | `0x14999BBA0` | `0x1487193E0` | 44 | `0x14216CB50` | `Spawn`, `Unspawn`, `CancelAutoSpawn`. The spawn logic lives here. |
| ServerGameControllableSpawnEntity | `0x149953B90` | `0x1485D1090` | 50 | `0x140E181B0` | Adds `FireStart`, `FireStop`, `FireShot`, `FireCountermeasure`, `TakeControl`, `ReturnControl`. |
| ServerCharacterSpawnEntity | `0x149953A70` | `0x1485D12B0` | 51 | inherited | Instance is 0x420 bytes; constructor `0x140E15770`. Template slot 33 is `0x140E16B50`. |
| ServerSoldierSpawnEntity | `0x149AE30C0` | `0x1489A6460` | 51 | inherited | Only slot 0 differs. |
| ServerSPAICharacterSpawnEntity | `0x149974420` | `0x148643230` | 51 | inherited | Only slot 0 differs. Creator `0x1414FF7B0` (allocates 0x420 bytes). |
| ServerTeamProximityBiasedCharacterSpawnEntity | `0x14995EED0` | `0x1485FD128` | | inherited | Own slot 32 (where to spawn): `0x141155B50`. |

All [static]. The slot functions that matter for a spawn. "Character spawners" means the four
classes from ServerCharacterSpawnEntity down; their tables were each checked, and only the
team-proximity spawner differs (its own slot 32, above):

| Slot | Offset | Base function | Character spawners | Role |
|---|---|---|---|---|
| 5 | `+0x28` | `0x14216CB50` | `0x140E181B0` | onEvent |
| 30 | `+0xF0` | `0x14216DBC0` | `0x140E15D60` | unspawn bookkeeping |
| 31 | `+0xF8` | `0x14216E310` | same | try to spawn now |
| 32 | `+0x100` | `0x14216D340` | `0x140E18CA0` | where to spawn |
| 33 | `+0x108` | `0x14216F7C0` | `0x140E16B50` | which template |
| 42 | `+0x150` | `0x14216E500` | `0x140E1B010` | per-frame update while queued |

Other spawn-like entities, for reference [static]:

| Class | Table | onEvent | Events |
|---|---|---|---|
| ServerDiceAISpawnerEntity (ClassInfo `0x14996F2C0`) | `0x14862CCA8` | `0x141423760` | `Spawn`, `Unspawn`, `0x3EF4AA0B`. See 2.7. |
| ServerDiceAIWaveSpawnerEntity | `0x14862CBA0` | `0x141425230` | `0xD0372EA4`, `0x6E9A8D48` |
| ServerDiceAISpawnManagerEntity | `0x148740F50` | `0x1423E9E60` | `UnspawnAll` (`0xC0CF0B24`), `0xD09B4F32`, `0x7A81498C` |
| ServerDiceAIPlayerSpawnerEntity | `0x148742C00` | `0x142407130` | `Spawn`, `Unspawn` |
| ServerBaseCharacterEntitySpawner (ClassInfo `0x149999950`) | `0x148706AC0` | `0x14209EF30` | `Spawn`, `UnSpawn` (`0xCC276525`) |
| ServerBlueprintSpawnEntity | `0x1485D55F0` | `0x140E43240` | `Spawn`, `Unspawn`, `CancelAutoSpawn` |
| BlueprintSpawnEntity | | `0x140DCE9D0` | adds `0xECE9C1EA` |
| DSBlueprintSpawnEntityBase | `0x1487A28E0` | `0x1429BB240` | `Spawn`, `Unspawn`, `CancelAutoSpawn` |
| DynamicContentSpawnEntity | `0x1487A2578` | `0x1429C0DE0` | `Spawn`, `Unspawn`, `Preload`, `Destroy`, `Respawn`, `CancelAutoSpawn`, `0x12F89370` |
| ServerSinglePlayerPlayerSpawnEntity | `0x14860F958` | `0x141275480` | `Spawn`, `Unspawn` |
| ServerSpawnRequestEntity | | `0x1415A3FD0` | `OnSpawnRequest` (`0x5FB5216E`); passes a `ServerPlayerEvent` on |
| ServerVolumeDespawnEntity | `0x14861C6E0` | `0x14135D8E0` | `Despawn`. It collects `ServerLootItemEntity` (`0x14996E830`) only, so it is not for soldiers. |
| ServerScriptableSpawnEntity | | stub | none |

### 2.3 One spawn, step by step

All steps [static] unless marked.

1. **The event.** `Spawn` (`0x0DC320DE`) reaches `0x14216CB50`, directly or through
   `0x140E181B0` for character spawners. It needs the spawner enabled (`+0x2BC`) and the limit
   check `0x14216E0A0` to pass, unless a flag in the spawner's data (`+0x141`) waives that check.
   It sets "spawn pending" (`+0x2BF` = 1). If the event is a `ServerPlayerEvent`, its player is
   kept at `+0x170`. Then it calls `0x14216E450(spawner, 1, 1)`.
2. **The queue.** `0x14216E450` sets bits in `+0x2B8`. When they go from zero to non-zero, it adds
   the spawner to the list at `+0x60` of the spawner pass, the object at `[0x149856640]`. No lock
   was seen around that list, so a plugin should send the event from the pass's own thread
   [inferred].
3. **The pass.** The spawner pass (table `0x1487193B0`, registered as an update pass through
   `0x1433BB910`) runs slot 2, `0x14216B770`, and calls slot 42 of every queued spawner.
4. **Per-frame update** (`0x14216E500`, or `0x140E1B010` for character spawners):
   - It reads a time scale for the spawner from the float table at `0x149AE1A00` and does
     nothing while it is below 1e-6 (constant at `0x148A57B84`). So a frozen world probably
     stalls spawning [inferred].
   - It picks the spawn info. When the byte at `+0x230` is set, it uses the spawner's own block
     at `+0x1C0`. Otherwise it uses a default on the stack (identity transform, no player, no
     spawn context), which a locator at `+0x240` may fill (locator slots 26 and 27).
   - It calls slot 31, `0x14216E310(spawner, dt, &info)`.
5. **Last checks.** `0x14216E310` checks the pending flag, the limits, a delay timer at
   `+0x168` and slot 43. Then it calls the core routine `0x14216D360(spawner, &info)`.
6. **The core routine** `0x14216D360`:
   - Template: info `+0x50`; else slot 33 (for character spawners `0x140E16B50`, which reads the
     linked property `DynamicBlueprint`, `0x84B9DE3F`); else the spawner data's `+0x70`.
   - Transform: used as given when info `+0x69` is 1; otherwise slot 32 works it out.
   - Team: property `0x4CF06E40` (name not matched).
   - Hooks: slot 35 (delay) and slot 39 (before the spawn).
   - Makes the soldier: `0x1421649D0` instantiates the template with
     `{sub-level, owner bus, data, template, context entity, &transform}`.
   - Spawn context: every handler in the list at `[0x1498575A8]+0x40` is called as
     `handler->slot0(handler, soldier+0x1D0, &info+0x48)`. Then `0x1421672D0` may change the
     transform.
   - Finishes the soldier: `0x142164C50` initialises it; it joins the spawner's list at `+0x250`;
     `+0x16C` counts it when info `+0x64` is -1; `0x142164ED0` puts it into the world with its
     team.
   - Outputs: `OnSpawned` (`0xC2311CDE`), and `OnAllSpawned` (`0xB6239C3F`) when the limit is
     reached. `AutoSpawn` (`0x2F3C2AB1`) decides whether the spawner re-arms.
   - Hooks after: slot 40 (character spawners: `0x140E15D10`, then `0x1421AC3C0`), slot 36,
     and `0x14119D1F0`. It returns the soldier.
7. **Removal.** `Unspawn` (`0xCE486545`) walks the list at `+0x250`. For each entity `e` without
   bit 10 of `[e+0x28]`, it calls slot 3 (`+0x18`) of the object at `[[e+0x38]+8]` with `e`. That
   object is the entity's owner, and the call is its remove call, not the soldier's `Kill`
   [inferred]. Slot 30 does the bookkeeping and fires `OnUnSpawned` (`0x59E904A5`) and
   `OnAllUnSpawned` (`0xB6D9FDC4`).

The engine also protects the spawn point. The strings
"ServerSoldierEntity::findSpawnPos_CharacterCollision" (`0x145031980`, root `0x141154160`),
"CharacterSpawnEntity isSpawnPosVisibleByHumans" (root `0x140E16540`, reached from slot 48,
`0x140E16490`) and "ServerTeleportEntity_checkSpawningBelowGround" (root `0x140E15320`) sit in
that code [static]. With `+0x69` = 1 the place-picking slot is skipped, so those checks are
probably skipped too [inferred].

### 2.4 The spawn info

Size 0x6B, padded to 0x70. Copy constructor `0x1412690A0` [static]. The defaults come from the
spawner's own update (`0x14216E500`) and from the DiceAI path (`0x141425D90`) [static] (corrected below, section 'Checked against decompiled code').

| Offset | Size | Meaning | Spawner's own default | DiceAI path |
|---|---|---|---|---|
| `+0x00` | 0x40 | Transform: three rotation rows, then the position, 16 bytes each | identity | identity |
| `+0x40` | 8 | Handle to the context entity, a `ServerPlayer`. Entity = `*handle - 8`. Reference count at `[handle+8]`. | 0 | the AI player |
| `+0x48` | 8 | Pointer to the spawn context (it holds the `CustomizationSpawnContext`) | 0 | built by `0x14118F650`, filled by `0x141199340` |
| `+0x50` | 8 | Template override | 0 | 0 |
| `+0x58` | 8 | Sub-level override | 0 | 0 |
| `+0x60` | 4 | int | -1 | -1 |
| `+0x64` | 4 | int. -1 = check the limits and count the soldier. | -1 | -1 |
| `+0x68` | 1 | Flag passed to slot 32 | 1 | 1 |
| `+0x69` | 1 | 1 = use the transform as given | 0 | 0 |
| `+0x6A` | 1 | Flag | 1 | 1 |

### 2.5 Spawner fields

| Offset | Meaning | Basis |
|---|---|---|
| `+0x00` | Table | [static] |
| `+0x38` | Entity bus | [static] |
| `+0x40` | Data (the spawner's asset) | [static] |
| `+0x168` | Delay timer | [static] |
| `+0x16C` | u32: soldiers spawned and counted | [static] |
| `+0x170` | Player from a `ServerPlayerEvent` `Spawn` | [static] |
| `+0x1C0` | Stored spawn info, 0x70 bytes | [static] |
| `+0x200` | Its context handle (`+0x1C0` + `0x40`), released when the block is cleared | [static] |
| `+0x230` | Byte: the stored spawn info is in use | [static] |
| `+0x240` | Locator handle | [static] |
| `+0x248` | Team | [static] |
| `+0x250` | List of the entities it spawned (begin pointer; end at `+0x258`) | [static]; end [inferred] |
| `+0x2B8` | Bits: wants the spawner pass | [static] |
| `+0x2BC` | Enabled | [static] |
| `+0x2BF` | Spawn pending | [static] |
| data `+0x70` | Default template | [static] |

Who uses the stored spawn info. The campaign's player-spawn code (root `0x141277B30`, chunk
`0x141277D81`) casts an entity to `ServerControllableSpawnEntity` (`0x140E1FF60`). It then either
copies a spawn info into `+0x1C0` (`0x140E4B3D0`, or `0x1412690A0` the first time) and sets
`+0x230` = 1, or releases the handle at `+0x200` and sets `+0x230` = 0 [static]. The function
`0x14216B820`, which the derived classes call while they are built (from `0x140E17790` and
`0x1421718C0`), clears `+0x230` and `+0x240` at `0x14216B9EF` [static; "constructor" inferred].
So this block is the engine's own "spawn here, this way" input [inferred].

### 2.6 Who calls the core routine, and who instantiates

| Caller of `0x14216D360` | What it is | Basis |
|---|---|---|
| `0x14216E310` (call at `0x14216E3AD`) | the spawner's own update | [static] |
| `0x140E4B1F0` | reached from `0x141264921`, `0x14127345D`, `0x141276A42`, in the player-spawn code | [static]; role [inferred] |
| `0x141276610`, `0x141277090` | functions in the table at `0x14860F5B8`, player spawning | [static] |
| `0x1412A3870` | not identified | [unknown] |
| `0x141425D90` | the DiceAI spawn job (2.7) (corrected below, section 'Checked against decompiled code') | [static] |

Callers of the instantiate routine `0x1421649D0` [static]: `0x141264BB0`, `0x14126EF80`,
`0x141273B50` (uses the strings "SpawnPoint", "Team", "OnSpawn"), `0x1412822B0`, `0x1415CC774`,
`0x1415CCE6A`, `0x141E3CA20`, `0x141E3D244`, and the core routine.

### 2.7 The campaign's AI path: DiceAI spawners

`ServerDiceAISpawnerEntity` (ClassInfo `0x14996F2C0`, table `0x14862CCA8`, 29 slots) derives from
`ServerControllableSpawnContextProviderEntity` (`0x14999BA80`) [static]. It does not make soldiers
itself. It takes an AI player, chooses a kit and a look for it, and asks a character spawner to
make the soldier [static path; reading inferred] (corrected below, section 'Checked against decompiled code'). Where the AI player comes from is [unknown]:
it arrives as an argument, and when a spawn fails the callback below puts it into a list at
`[0x14A02BF08]+0x438`, perhaps a pool [static; reading inferred].

- **Events** (`0x141423760`): `Spawn` sets `+0xC0` = 1 and queues the entity with
  `0x14142C3D0(this+0x48)`. `Unspawn` sets `+0xC0` = 2. `0x3EF4AA0B` removes a `ServerPlayer`
  from its list at `+0x220` [static].
- **Ticking**: a pass at `0x141429DA0` keeps entries of 0x18 bytes (object, interval, counter,
  summed time) and calls `0x141425270` every few frames. That reaches `0x141425D90(spawner,
  aiPlayer)` (corrected below, section 'Checked against decompiled code'). A deferred callback, `0x14142EA00`, also calls it, and fires `OnUnspawned`
  (`0x4AFB2385`) when it fails [static].
- **The spawn job** `0x141425D90` [static]:
  1. Takes an entry from the array at `[this+0x70]+0x18` (count at `-4`), round-robin with the
     counter at `+0x8C`. Entries are reference-counted data objects: the kit or character
     entries [inferred].
  2. Takes a character spawner from the handle list at `+0x50`/`+0x58`, round-robin with the
     counter at `+0x88` (corrected below, section 'Checked against decompiled code').
  3. Calls `0x141154400` with the entry and the player. Two ids are used after it (from the
     same stack block it was given), so it probably resolves the entry into those ids
     [static call; reading inferred].
  4. Builds the spawn context: `0x14118F650`, then `0x14118FD90`, then `0x1411A3130`, which
     builds the `CustomizationSpawnContext`. Fills it with
     `0x141199340(context, player, [player+0x68], id1, id2, ...)`. A non-zero result aborts.
  5. Sets the ids on the player. `0x141181D70` stores the first at `+0x380` of a part of the
     player and flags it for replication. `0x141181F40` uses the hash of "Customization" and
     applies the second [static; meaning inferred].
  6. Fills the spawn info (`+0x40` = the player's handle from `0x140C7EC50`, `+0x48` = the
     context, `+0x69` = 0) and calls `0x14216D360(characterSpawner, &info)`.

So a campaign NPC's look and kit are chosen before the soldier exists, on its AI player, from
the DiceAI spawner's own list [inferred]. That list, and its counter at `+0x8C`, are the natural
lever for "which soldier" [inferred] (corrected below, section 'Checked against decompiled code').

### 2.8 Server soldiers

| Class | ClassInfo | Table | Notes |
|---|---|---|---|
| ServerSoldierEntity | `0x149AE2780` | `0x1489A7080` | constructor `0x14502A200` |
| ServerBFSoldierEntity | `0x149967BA0` | `0x148613740` | constructor `0x1412B7A00` |
| ServerSPAICharacterEntity | `0x1499742E0` | `0x148643910` | 0x17B0 bytes. Factory table `0x148643888`: create `0x1409F4920`, placement constructor `0x1414FED90`. |
| ServerPlayer | `0x1495DB1D0` | `0x14884DAB0` | |
| ServerPlayerManager | `0x1495DB0D0` | `0x14884D508` | |

All [static].

**Events of a server soldier.** All three soldier tables share onEvent `0x14502C4C0` [static]:

| Event | Hash | What happens |
|---|---|---|
| `Enable` | `0x8BA423E4` | Not passed on to the base handler. Nothing else. |
| `Disable` | `0xF90216B1` | Same. |
| `DisableCollision` | `0x767E79EF` | `0x140DF4980(soldier, 0, 4, 2)` adds an entry (source 4) to the collision-override list at `+0x11F8`. |
| `EnableCollision` | `0x8308605A` | `0x140DF4B70(soldier, 4)` removes it. The count at `+0x1238` drops. |
| `Revive` | `0xC44DF8BE` | Health component (`+0x100`), slot 100 (`+0x320`). |
| `ManDown` | `0x4DE2DA55` | `0x1450308F0`. |
| `Kill` | `0x7C858647` | Slot 116 (`+0x3A0`, `0x145030C00`). |
| anything else | | The base handler `0x143682380`. |

When the top of the collision list changes, slot 132 (`0x14502C020`) applies it [static]. Whether
"collision" here includes the ground is [unknown].

**Teleport** [static]:

- Slot 128 (`+0x400`) of all three soldier tables is `0x14502C0D0(soldier, &transform, flag)`.
- If the soldier sits in a vehicle (player `+0xF8`, then `+0xD0`, then `0x140E05210`), it moves
  the vehicle through the vehicle's physics at `+0x208`.
- On foot it calls the soldier's physics (`[soldier+0x208]`, slot 12) and then
  `0x140DF4EB0(soldier, &transform, flag)`.
- `0x140DF4EB0` calls slots 129 and 45 with the transform, updates components flagged 0x800,
  calls slot 130, fires `OnTeleported` (`0x47EF0844`), marks the replication bits (`+0x1140`,
  `+0x1144`, the bit table at `0x149880478`), and stores the transform at `+0x1150` (position at
  `+0x1180`).

**Client side** [earlier-live]: the client soldier keeps its transform at `+0x13F0` (position at
`+0x1420`) and its player at `+0xF8`. The client copy follows the server through replication
[inferred from the dirty bits above].

### 2.9 Look: customization

| Class | ClassInfo | Table | Notes |
|---|---|---|---|
| ServerBFCustomizationComponent | `0x1492AA9E0` | `0x1485FD998` | 160 bytes, made with the soldier (factory `0x1485FD950`, create `0x14119C1F0`). onEvent `0x1411903D0`: `ApplyCustomization`. |
| CustomizationSpawnContext | `0x1492AABB0` | `0x1485FD3E8` | Built inside the spawn context by `0x1411A3130`. |
| ServerCustomizationRuntimeLookup | `0x1492AAB30` | `0x1485FDC48` | |
| ServerAICustomizationManagerEntity | `0x14995F470` | `0x1485FE038` | No event handler of its own. |
| CustomizationAssetToCharacterIdEntity | `0x149976CA0` | `0x14864EAB0` | No event handler of its own. |
| ClientAppearanceComponent | `0x149236FA0` | `0x1485881A0` | Constructor `0x1409BE260`. |
| AppearanceEntity (client) | `0x149942A50` | `0x14858B7A8` | Event `0xAF0B8A5D`. |
| AppearanceRecipeAssetEntity | | | Event `Refresh`. |

All [static]. The data types behind a look are in the type map: `AppearanceRecipe`
(`RecipeItems`, `GenericRecipeItems`), `AppearanceRecipeItem` (`Resources`, `Parts`, `Materials`,
`DcInstances`, `Name`, `Slot`), `AppearanceRecipePart`, `MorphAppearanceRecipePart`,
`StrandHairAppearanceRecipePart` [static]. `CustomizationSettings` (0x98 bytes) holds, among
others, `SoldierMeshDefinitionTagId` (`+0x8C`), `PrimaryWeaponTagGuid` (`+0x68`) and
`AllowQuickCustomization` (`+0x90`) [static].

**Changing the look of a live soldier.** The `ApplyCustomization` (`0xB7F5856C`) path [static]:

1. `0x1411903D0`: if the component's `+0x48` is not 0, call `0x141190020`.
2. `0x141190020` needs `CustomizationSettings.AllowQuickCustomization` (`+0x90`). It gets that
   settings instance through the settings manager (`0x1410DE780`) and caches it at `0x149FDED68`.
   It finds the soldier and its player and calls `0x1411900D0(component, player)`.
3. `0x1411900D0` needs `+0x44` = 0. For a `ServerSoldierEntity` it asks the object at
   `[0x149852A68]` for the player's entry (`0x14112B8F0`, indexed by the result of the player's
   slot 3) and takes an id from that entry's slot 5. Then it calls
   `0x1411966F0(player, soldier, new id, old id = component+0x48)`.
4. `0x1411966F0` (about 1,000 instructions) applies the look. It builds the same spawn-context
   type as the spawn path (`0x14118FD90`).

So the engine has a "change the look without respawning" path, a quick customization [inferred].
Pointed at an AI soldier with a chosen id, it may change a live NPC's look [inferred]. The ids, the
meaning of the per-player entry, and whether the client re-dresses the model are [unknown].

### 2.10 Weapons

| Class | ClassInfo | Table | Notes |
|---|---|---|---|
| ServerSoldierWeaponsComponent | `0x1496BF290` | `0x1489A99F0` | 59 slots. No event handler of its own. |
| ServerSoldierWeapon | `0x149AE2640` | `0x1489A7650` | |
| ServerWeaponComponent | `0x14929A8C0` | | |
| ServerSoldierWeaponSpawnInfo | `0x1496BE670` | `0x1486011E8` | 120 bytes. Factory `0x1486011C8`, create `0x1411B39A0`. |
| ServerAddSoldierWeaponUnlocksEntity | `0x149AE2A00` | `0x1489A5CD0` | No event handler of its own; works through properties (slots 3 and 17). |
| ServerWeaponUnlockAffector | `0x1492DC1A0` | `0x1486627E0` | onEvent `0x1415CB720`, no named event. |

All [static]. Weapons come with the spawn: the kit entry and the spawn context at info `+0x48`
[inferred]. `ServerSoldierWeaponSpawnInfo` looks like the per-weapon record the weapons component
is built from [inferred]. A call that gives a live soldier another weapon was not found
[unknown]. On the client, the weapons component sits at soldier `+0x1700` [earlier-live].

### 2.11 Bundles and "any map"

| Fact | Basis |
|---|---|
| `ServerBlueprintBundleEntity` (ClassInfo `0x149ABB100`, table `0x14885E568`, onEvent `0x1436A9860`): `StreamIn` (`0xD27BC17E`) calls slot 26, `0x1436A92A0`; `StreamOut` (`0x21F3F677`) calls slot 27, `0x1436A94D0`. | [static] |
| `StreamIn` looks the bundle up through the object at `[0x149FC8050]` (slot 10, `+0x50`) with the entity's data `+0x40`. It fires `0x2650FF7A` when the bundle is not found. Otherwise it builds a load request (`0x1433BE5C0`: a bundle name string at `+0x40`, heap type `BundleHeapType_Parent`) and passes it on through `0x1433BF6F0` and `0x1433C5D40`. | [static] |
| `BlueprintBundleCollectionEntityBase` (onEvent `0x1436A8710`): `StreamIn`, `StreamOut` and an `ActiveIndex` property, so one bundle of a set at a time. | [static] |
| `DynamicContentBundleCollectionEntity` has no handler of its own. `DynamicContentSpawnEntity` and `DSBlueprintSpawnEntityBase` are in 2.2. | [static] |
| The campaign is one level whose missions are dynamic sublevels (see `web-cinematics-campaign.md`). The "DS" and "DynamicContent" classes are the run-time side of that. | [inferred] |
| Bundles load by name through a bundle manager. A plugin could in principle make such a request. But another mission's soldiers come with that mission's sublevel; loading them alone, and whether their dependencies resolve inside another mission, is not known. | [inferred]; [unknown] |

### 2.12 Making an entity without a spawner

- **Per-class factories.** Static objects, linked in a list at `0x149861F20`. Slot 4
  (`0x1433ACBF0`) registers `ClassInfo[+0x68 + realm*8] = factory`; slot 8 lists the classes it
  serves. The generic create is `0x1433AA3B0(factory, info)`: data at info `+0x120`, realm
  context at info `+0x10` [static]. That info struct is built by the engine's blueprint code; a
  plugin cannot easily build one [inferred].
- **Instantiate.** `0x1421649D0` makes a template with
  `{sub-level, owner bus, data, template, context entity, &transform}` [static]. Called alone it
  skips the spawner's initialisation, its list and the world entry. The core routine does all of
  that [inferred].
- **Creator kinds.** The strings `EntityCreatorType_Level`, `_Spawner`, `_Owner` and `_Ghost`
  exist [static]. "Ghost" is probably the client copy of a server entity [inferred].
- **Conclusion.** Use a live spawner. It holds a loaded template, an owner bus and the
  bookkeeping [inferred].

### 2.13 Leads for the other topics

For **actors-animation** [static]:

- `CommonSequenceCharacterEntity` (ClassInfo `0x149A568E0`, table `0x148725750`, onEvent
  `0x1421F1EB0`): `Spawn` sets `+0x110` = 1, `Despawn` (`0xEFA4283F`) sets 0, then slot 26.
- `ServerSequenceCharacterEntity` (ClassInfo `0x149A56FB0`, table `0x148726188`): slot 26 is
  `0x1421F79E0`, which queues `0x1421FC8D0`.
- `ServerSequenceContainerSpawnEntity` (onEvent `0x1421FA5C0`): `RequestPlay` (`0xA3F45890`),
  `RequestStop` (`0xA3F7312C`), `Despawn`, `Spawn`.
- Sequence tracks check for soldiers at `0x1421F9230` and `0x1421F1FD0`.
- These sequence characters may be the engine's own cinematic actors [inferred].

For **actor-paths** [static]:

- `FireStart`, `FireStop`, `FireShot` and `FireCountermeasure` on a game-controllable spawner
  write AI input actions at `[spawner+0x2D0]+0x1020` (`EIAFire`, `0x3CAF8530`). `TakeControl`
  (`0x2E52F119`) calls slot 44 and `ReturnControl` (`0xDC67A888`) calls slot 45.
- The teleport (slot 128) and `DisableCollision` in 2.8.

For **modbuilder** [static]: the strings `BFModBuilderSpawnPlugin`, `PlayerSpawnType_Actor`,
`PlayerSpawnType_BrainAI`, `PlayerSpawnType_AiPlayer`, `PlayerSpawnType_HumanPlayer`,
`PlayerSpawnType_BattleAIPlayer`, `BFSpawnPlayerResponse_CustomizationFailed`,
`MeshDefinitionSpawnContext`, `SpawnSubLevelsFromLogic` and `AutoUnspawnDynamicObjects`.

## 3. Routes, ranked

### Route 1. Borrow a character spawner of the level (best)

- **How.**
  1. Find a live character spawner (`ServerSPAICharacterSpawnEntity` or a relative).
  2. Write a 0x70-byte spawn info at `+0x1C0` with the chosen transform and `+0x69` = 1. Set
     `+0x230` = 1.
  3. Send `Spawn` to its slot-5 function from the spawner pass: a `vcall` on slot 2 of the
     object at `[0x149856640]`.
  4. Read the new soldier from the list at `+0x250`.
  5. Later, send `Unspawn`, and set `+0x230` back to 0.
- **Known** [static]: every function and field on that path (2.3 to 2.5), and that the engine's
  own player-spawn code uses the same `+0x1C0` block.
- **Unknown**: which spawners are live in the level, and in what state; whether they sit at their
  limits; whether a soldier made with no player (`+0x40` = 0) gets an AI brain, a player and a
  look; whether its AI walks off; what the client shows.
- **Risk: medium.** A call on the wrong thread could corrupt the pass's list [inferred]. Writing
  `+0x1C0` while `+0x230` is set and `+0x200` holds a reference would leak that reference
  [inferred]. A fault inside the engine during a spawn can leave a half-made soldier.
- **First experiment.** Live checks 1 to 3 (reads only). Then `Unspawn` and `Spawn` on one
  spawner far from the player (checks 8 and 9), then the placed spawn (check 10).
- **What the director gets.** The spawner's soldier type, at the chosen spot, removable with
  `Unspawn`.

### Route 2. Drive a DiceAI spawner (the campaign's full NPC path)

- **How.** Send `Spawn` to a `ServerDiceAISpawnerEntity`. Its job takes an AI player, gives it a
  kit and a look, then spawns through one of its character spawners at a point that spawner
  picks (corrected below, section 'Checked against decompiled code'). Move the soldier afterwards with slot 128.
- **Known** [static]: the event, the job's steps (2.7), the round-robin counters.
- **Unknown**: the thread rules of its queue (`0x14142C3D0`); how many AI it allows; whether a
  spawner whose part of the mission has ended still answers.
- **Risk: medium.**
- **First experiment.** Live check 12 (read its list and counters), then `Spawn` on one DiceAI
  spawner.
- **What the director gets.** A complete campaign NPC with a kit and a look. Model choice by
  setting the counter at `+0x8C` before the event [inferred] (corrected below, section 'Checked against decompiled code').

### Route 3. Place and manage the soldiers that already exist

- **How.** Pair client and server soldiers (live check 4). Move them with slot 128. Turn
  collision off for close groups. Remove them with `Unspawn` on the spawner that owns them.
- **Known** [static]: the calls.
- **Unknown**: whether the AI walks back after a teleport; physics glitches.
- **Risk: low to medium.**
- **First experiment.** Live checks 4, 6 and 7.
- **What the director gets.** Placement for today's stand-in actors right away. No new soldiers.

### Route 4. Call the core routine directly, with any template of the level

- **How.** `vcall <pass> 2 0x14216D360 <spawner> <info>`, with info `+0x50` = another spawner's
  template (its data `+0x70`), `+0x64` = 0 (no limit check, no count) and `+0x69` = 1.
- **What the director gets.** Any soldier type the level has loaded, anywhere, as many as wanted.
- **Unknown**: whether a template works with another spawner's data; the spawn-context handlers
  with no context; the bookkeeping, since the count is not raised.
- **Risk: medium to high.** It skips the engine's own checks.
- **First experiment.** Once Route 1 works, repeat with `+0x50` = the same spawner's own
  template, then a different one.

### Route 5. Change the look of a live soldier (quick customization)

- **How.** Make sure `AllowQuickCustomization` is on. Send `ApplyCustomization` to the soldier's
  customization component, or call `0x1411966F0(player, soldier, id, old id)` with an id read
  from another soldier.
- **Unknown**: the ids; whether the client re-dresses the model; whether AI players are allowed.
- **Risk: medium.** A long routine with replication behind it.
- **First experiment.** Live check 12 (read the ids on several soldiers).

### Route 6. Choose the weapon

- **How.** Through the kit (Route 2's list entry), or a call into the weapons component that is
  not mapped yet.
- **Risk: unknown.**
- **First experiment.** Read a soldier's weapons components and the
  `ServerSoldierWeaponSpawnInfo` objects (find their tables, `0x1489A99F0` and `0x1486011E8`).

### Route 7. Content from other missions

- **How.** Bundle requests by name, or start the game in another mission (the loader topic in
  `web-cinematics-campaign.md`).
- **Risk: high.** Defer. The loader is the safer way to "another map".
- **First experiment.** Read the object at `[0x149FC8050]` (check 13).

### Route 8. Raw factory creation

Not practical: it needs a creation-info struct only the engine's blueprint code builds
[inferred].

## 4. Live checks for the lead

**Conventions.**

- The commands are the plugin's: `r <address> <length>` reads; `w <address> <hex>` writes;
  `find <hex> [max] [align] [rw|private|image|any]`; `vprobe add <object>` and `vprobe list`;
  `vcall <object> <slot> <function> [a] [b] [c] [d]` runs the function, with up to four
  arguments, on the thread that next calls that slot, and returns its value; `actor soldiers`;
  `time freeze` and `time resume`; `frame save`.
- Pointers are little-endian. `r X 8` gives the pointer stored at X.
- Checks 1 to 5 only read memory (and add one table probe). Checks 6 and later change the game.
  Tell the user before each of them.
- Checks 6 and later need a little memory the plugin owns: 16 bytes for an event, 64 for a
  transform, 0x70 for a spawn info. The plugin has no command for that yet. Suggested: a small
  `mem alloc <size>` that returns a fresh read-write page, freed on unload. Below, that page is
  `E` (event) and `X` (transform).
- Run every engine call with `vcall` on the spawner pass (check 1): `U` below.

**Event bytes** (`{0x148588E40, id}`, 16 bytes, for `w E <hex>`):

| Event | Id | Bytes |
|---|---|---|
| `Spawn` | `0x0DC320DE` | `408e584801000000de20c30d00000000` |
| `Unspawn` | `0xCE486545` | `408e584801000000456548ce00000000` |
| `DisableCollision` | `0x767E79EF` | `408e584801000000ef797e7600000000` |
| `EnableCollision` | `0x8308605A` | `408e5848010000005a60088300000000` |
| `ApplyCustomization` | `0xB7F5856C` | `408e5848010000006c85f5b700000000` |

**The checks, in priority order.**

1. **The spawner pass, a call point on the server's thread.**
   `r 0x149856640 8` gives `U`. `r U 8` should give `b093714801000000` (table `0x1487193B0`).
   Then `vprobe add U`, wait two seconds, `vprobe list`.
   *Expected:* slot 2 (`0x14216B770`) called about 30 times a second. Note its thread and compare
   it with GameView slot 28's. *Refuted if* `U` is 0 or slot 2 is never called.

2. **Find the spawners.**
   Fast way, the instance lists: `r 0x149974498 8` (SP-AI spawner, ClassInfo `0x149974420` +
   `0x78`), `r 0x149953AE8 8` (character spawner), `r 0x149AE3138 8` (soldier spawner),
   `r 0x14995EF48 8` (team-proximity spawner), `r 0x14996F338 8` (DiceAI spawner). A non-zero value
   is a link inside the first instance. For client entities the link sits at `+0x98`
   [earlier-live]: check that `r <link - 0x98> 8` gives the class's table (corrected below, section 'Checked against decompiled code').
   Fallback: `find 3032644801000000 64 8 private` (SP-AI spawner table `0x148643230`),
   `find b0125d4801000000 64 8 private` (`0x1485D12B0`), `find 60649a4801000000 64 8 private`
   (`0x1489A6460`), `find 28d15f4801000000 64 8 private` (`0x1485FD128`),
   `find a8cc624801000000 64 8 private` (DiceAI, `0x14862CCA8`). `find` stops after 20 s, so a
   miss is not proof.
   *Expected:* a handful to a few dozen spawners.

3. **Read one spawner `S`.**
   `r S 0x2C0`. Note `+0x40` (data), `+0x16C`, `+0x1C0` to `+0x22F`, `+0x230`, `+0x240`, `+0x248`,
   `+0x250` and `+0x258`, `+0x2B8`, `+0x2BC`, `+0x2BF`. Then `r <data>+0x70 8` for the template.
   *Expected:* `+0x2BC` = 1 on active spawners. SP-AI spawners hold one or more entries in their
   list, each a server soldier whose `r P 8` gives `1039644801000000` (table `0x148643910`).
   `+0x230` = 0 on AI spawners. Spawners of one soldier type share a template.

4. **Pair server and client soldiers.**
   For each `P` in a spawner's list: `r P+0x1180 12` (x, y, z as floats) and `r P+0xF8 8` (its
   player; `r <player> 8` should give `b0da844801000000`, table `0x14884DAB0`). Compare with
   `actor soldiers`.
   *Expected:* each server position matches one client soldier within a few centimetres. If
   nothing matches, look for the other soldier tables: `find 1039644801000000 64 8 private`,
   `find 80709a4801000000 64 8 private`, `find 4037614801000000 64 8 private`.

5. **Does a frozen world stop spawning?**
   `r 0x149AE1A00 0x100` with the world running; `time freeze`; read again; `time resume`.
   *Expected:* at least one float reads 1.0 while running and 0 while frozen. If so, spawn with
   the world running and freeze afterwards.

6. **First engine call: collision off, then on.**
   Choose a server soldier `P` far from the player that the director does not need.
   `r P+0x1238 4` gives the override count `n`.
   `w E 408e584801000000ef797e7600000000`, then `vcall U 2 0x14502C4C0 P E`. `r P+0x1238 4`
   should give `n + 1`.
   `w E 408e5848010000005a60088300000000`, then `vcall U 2 0x14502C4C0 P E`. Back to `n`.
   *Proves:* an event reaches a server entity from the spawner pass without trouble. If the
   soldier sinks into the ground, send `EnableCollision` at once.

7. **Teleport.**
   `r P+0x1150 0x40` gives the transform. Write it to `X` with the position (`+0x30` to `+0x3B`)
   moved 2 m. `vcall U 2 0x14502C0D0 P X 0`.
   *Expected:* `r P+0x1180 12` shows the new position; the paired client soldier follows within a
   frame (`actor soldiers`, `frame save`). The AI may walk back.

8. **Unspawn.**
   Choose a spawner `S` whose soldiers can go. `r S+0x250 0x10` (begin, end). `r <table of S>+0x28 8`
   gives its onEvent `F` (`0x140E181B0` for character spawners).
   `w E 408e584801000000456548ce00000000`, then `vcall U 2 F S E`.
   *Expected:* begin equals end afterwards. The soldiers vanish without falling: no death
   animation, no ragdoll. `actor soldiers` no longer lists them. Use `frame save` before and after.

9. **Spawn.**
   Same `S`. `w E 408e584801000000de20c30d00000000`, then `vcall U 2 F S E`.
   *Expected:* `+0x2BF` = 1 at once. Within a frame or two (or after the spawner's
   `SpawnDelay`, property `0xCF04CD4B`), a new entry in the list, `+0x16C` one higher, and one
   more soldier in `actor soldiers`, near the spawner (corrected below, section 'Checked against decompiled code').
   *If nothing happens:* `+0x2BC` is 0 (disabled), or the limits are reached (`+0x16C` against
   the spawner's MaxCount) (corrected below, section 'Checked against decompiled code'). Try another spawner.

10. **Spawn at a chosen spot.**
    First make sure `+0x230` and `+0x200` both read 0.
    Write 0x70 bytes at `S+0x1C0` with `w`:
    - three rotation rows `(1,0,0,0)`, `(0,1,0,0)`, `(0,0,1,0)` and the position `(x, y, z, 1)`,
      as floats (take x, y, z from the free camera or from a soldier);
    - 0x20 zero bytes (`+0x40` to `+0x5F`);
    - `ffffffffffffffff` (`+0x60` and `+0x64`);
    - `010101` (`+0x68`, `+0x69`, `+0x6A`);
    - five zero bytes.
    Then `w S+0x230 01` and send `Spawn` as in check 9.
    *Expected:* the new soldier stands exactly at that spot. Afterwards, `w S+0x230 00`.

11. **The spawn-context handlers.**
    `r 0x1498575A8 8` gives `M`. `r M+0x40 0x18` gives begin, end and capacity. `r <handler> 8`
    for each gives its table.
    *Expected:* a short list. Naming the tables (offline, in `.rdata`) tells which systems dress
    and arm a soldier at spawn.

12. **The look and kit levers (reads only).**
    - DiceAI spawner `D` (check 2; that the spawn job works on this object is inferred, so if
      the reads below make no sense, the job is a separate object): `r D+0x70 8` gives `DD`;
      `r DD+0x18 8` gives `A`;
      `r A-4 4` gives the count (ignore the top bit); `r A <count * 8>` lists the entries;
      `r D+0x88 8` gives the two counters (`+0x88` spawner, `+0x8C` entry).
      *Expected:* a few entries per spawner: the kinds of soldier it makes (corrected below,
      section 'Checked against decompiled code').
    - Settings: `r 0x149FDED68 8` gives the cached `CustomizationSettings` instance (once the game
      has used it); `r <it>+0x90 1` is `AllowQuickCustomization`.
    - Components: `find 98d95f4801000000 64 8 private` (customization component table
      `0x1485FD998`). For each `C`, `r C+0x40 0x10`: `+0x44` (busy) and `+0x48` (current id).
      *Expected:* ids that differ between soldiers that look different.

13. **The bundle manager** (low priority). `r 0x149FC8050 8` gives `B`; `r B 8` gives its table.

Plugin features that would help after these checks: `mem alloc`; a `spawner list` that walks
the instance lists and prints each spawner's state; later a `spawn` command that wraps checks 9
and 10.

## 5. Open questions

1. Do the server spawner and soldier classes have instance lists at ClassInfo `+0x78`, as the
   client entities do?
2. Which thread runs the spawner pass, and is a `vcall` there safe for every call above?
3. Does a soldier spawned by a character spawner with no player (`+0x40` = 0) get an AI player, a
   brain and a look, or does that only happen through the DiceAI path?
4. What happens to the AI player of an unspawned soldier: is it freed, or left behind?
5. Does a frozen world stall spawning (check 5)? Does the DiceAI pass stall too?
6. Do the spawners in a mission still answer `Spawn` after their part of the mission is over, and
   what are their limits?
7. What are the customization ids and the DiceAI kit entries? Can a soldier wear another
   faction's look?
8. Does the client re-dress a soldier after `ApplyCustomization`, and is that allowed for AI?
9. How is the weapon chosen inside the spawn context, and can a live soldier's weapon be swapped?
10. Does `DisableCollision` include the ground?
11. Will a spawned soldier's AI leave its spot or attack? How is it held still (for the
    actor-paths and actors-animation topics)?
12. Can another mission's bundles be loaded by name inside the current mission?
13. Names for the hashes `0x4CF06E40` (team property), `0x3EF4AA0B`, `0x2650FF7A`, `0x12F89370`,
    `0xECE9C1EA`, `0xAF0B8A5D`, `0xD0372EA4`, `0x6E9A8D48`, `0xD09B4F32`, `0x7A81498C`.

## 6. Sources

- The campaign executable, version 1.0.387.51411 (`<install>\SP\bf6.exe`), read from the copy in
  `re\` with capstone. Every [static] address in this note comes from it.
- `re\typemap.json` and `re\settings_dump.txt`, made by the scripts in `tools\research`.
- The project's notes from earlier live sessions: the client soldier's transform, player and
  weapons offsets, and the instance lists [earlier-live]. The event struct and the slot 128
  teleport were leads in those notes; both were read again from the executable here [static].
- `docs/research/web-cinematics-campaign.md`, for the campaign's level structure.
- No web sources.

## Checked against decompiled code (2026-12-07)

Two passes checked this note against the executable [static]: Hex-Rays pseudocode and disassembly
of the functions the routes rest on, then an independent reviewer who re-read the code of every
critical, refuted or partly-right claim, spot-checked the rest and tried to overturn each verdict;
it upheld the four refutations, moved C01 and C35 from confirmed to partly right and C31 from
partly right to confirmed. Of the 40 claims checked (C01 to C40), 14 are confirmed, 4 are wrong
and corrected, 22 are partly right and none is left unsettled statically, though which thread runs
the spawner pass can only be read live. The reviewer also found 8 claims the first pass had missed
(M1 to M8): 3 are wrong and corrected and 5 are partly right.

| Claim (short) | Verdict | What the code shows (with addresses) |
|---|---|---|
| C22. The DiceAI spawner takes an AI player, gives it a kit and a look, and asks a character spawner to make the soldier; its pass `0x141429DA0` reaches the spawn job `0x141425D90` (2.7 intro and Ticking; Route 2, How) | Wrong | Class getters: `0x141423530` returns `0x14996F2C0` (DiceAI spawner, table `0x14862CCA8`), `0x141424C90` returns `0x14996F3E0` (`ServerDiceAIWaveSpawnerEntity`, table `0x14862CBA0`). Job creator `0x14142D630` references `0x14996F3E0`, installs job table `0x14862C8D0` and is called only from the wave factory `0x14142D200` (0x14142D2EE); creator `0x14142D720` references `0x14996F2C0` and installs `0x14862C908` (only reference 0x14142C405). `0x141429DA0` calls `0x141425270` (0x141429E1A, its only caller), which calls `0x141425D90` (only callers 0x141425839 and 0x14142EA1A); `0x141429F00` calls `0x141424AF0` (0x141429FF1). **Correction:** the chain to `0x141425D90` is the wave spawner's. The DiceAI spawner's own job is the +0xC0 state machine `0x141424AF0`. State 1 runs `0x141424250`, which fires `OnSpawned` (0x14142481A) or `OnSpawnFailed` (`0x26E2089C`, 0x1414248C0). State 2 returns the +0x58 entries to the pool at `[0x14A02BF08]+0x438`, fires `OnUnspawned` and calls `0x1421AC560(..., 0xF3C93DD3)`. After either, +0xC0 = 0 and a +0x220 list of {player, timer} counts down to `0x1414248E0`. Whether `0x141424250` ends in a character spawner's core is [unknown]. |
| M5. The 2.4 column "DiceAI path", 2.6's "`0x141425D90`, the DiceAI spawn job", and Short answer row 4: DiceAI spawners choose a kit and a look round-robin and set them on the AI player | Wrong | `0x141425D90`, and the info it fills (0x141425F63..0x14142608F), belong to the wave spawner (`0x14996F3E0`). It is reached only from the wave tick (0x141425839) and the deferred callback (0x14142EA1A). The DiceAI spawner (`0x14996F2C0`) spawns through `0x141424250` and the manager at `[0x14A02BF08]` (C22). **Correction:** read "DiceAI path" in 2.4 and 2.6 as the wave spawner's path. The round-robin choice is the wave spawner's (C23); how a DiceAI spawner picks a kit and a look is [unknown]. |
| C23. The spawn job takes an entry from `[this+0x70]+0x18` round-robin with +0x8C, and a character spawner from +0x50/+0x58 round-robin with +0x88 (2.7, spawn job steps 1 and 2) | Wrong | The object is the wave spawner (C22). `0x141425D90` reads and advances +0x8C (0x141425DCD..0x141425E0A) and takes the spawner `[+0x50][+0x88 mod count]`; the division at 0x141425E5F has no zero test. +0x88 belongs to the wave tick `0x141425270`. In its state 2 (0x14142579D..0x1414258B6) the AI player is the first qword of the 0x30-byte entry `+0x98 + 0x30 * [+0x88]`; after each one the tick increments +0x88, and at the end of the list fires `0x6782107B` and sets +0x90 = 0. The tick resets +0x88 and +0x8C itself when it restarts a wave (0x141425990..0x1414259A1), and so does the wave event `0xD0372EA4` (onEvent `0x141425230`). **Correction:** these are the wave spawner's cursors. +0x88 is its AI-entry cursor and also picks the spawner. With a zero count, the division at 0x141425E5F would fault [inferred]. |
| C26. `Spawn` on a DiceAI spawner gives a complete campaign NPC, with the model chosen by setting +0x8C first; check 12 reads these levers on a DiceAI spawner D (Route 2; 2.7 last paragraph; check 12) | Wrong | Follows from C22 and C23. A `Spawn` sent to `ServerDiceAISpawnerEntity` runs `0x141424AF0` and `0x141424250`, not `0x141425D90`. Check 12's head `0x14996F338` (`0x14996F2C0` + 0x78) is the DiceAI spawner's; the wave spawner's is `0x14996F458`. **Correction:** the +0x70, +0x88 and +0x8C reads belong on a wave spawner (ClassInfo `0x14996F3E0`, table `0x14862CBA0`), walked with link - 0x48 (M1). The tick also resets +0x8C when it restarts a wave (C23), so a value written before an event may not last. What a DiceAI spawner's `Spawn` yields is [unknown]. |
| M1. Check 2: confirm a spawner with `r <link - 0x98> 8` (section 4) | Wrong for server classes | The engine's server iterators subtract 0x48: `0x142171780`, which the limit check uses on the ServerControllableSpawnEntity range (`lea rax,[rcx-0x48]` at 0x142171797 and 0x1421717F8); `0x140E13620` (`lea rdx,[rcx-0x48]` at 0x140E13718, then [rdx+0x38], the bus); 0x1411E9E82 (`lea r13,[rdx-0x48]`). Client iterators use -0x98 (for example 0x140DEFC60; about 30 found). The list index is doubled, so the head is `[ClassInfo+0x78+0x10*k]`, with a second list at `ClassInfo+0xC8+0x10*k`, where k is the dword at `[[0x149875B38]+0x40] + dword [0x149382048]` (read in `0x14216E0A0`). **Correction:** for server spawners, test `r <link - 0x48> 8`. If ClassInfo+0x78 reads 0, also read +0x88..+0xB8 and the second list at +0xC8..+0x108. Server classes do keep instance lists (open question 1), but the plugin's client walk (link at +0x98) does not carry over unchanged. |
| M4. Check 9: a soldier within a frame or two, or after `SpawnDelay` (`0xCF04CD4B`); if nothing happens, the limit (+0x16C against MaxCount) is reached (section 4) | Wrong | Slot 35 (`0x14216F540`, the same in the base and character tables) returns `InitialSpawnDelay` (`0x8587F8D5`, default data+0x128) while +0x16C is 0 or less (`cmp dword [rcx+0x16C],0` at 0x14216F565, `jle` at 0x14216F56E, 0x14216F700), and `SpawnDelay` (default data+0x134, 0x14216F5D6) after that. The core re-arms +0x168 from slot 35 at 0x14216D642, before the count rises at 0x14216D9DB. `0x14216E0A0` has three limits, each read through `0x144F5FDC0` (descriptor `0x149675938`) and off when negative: +0x16C against +0x178; the live list, (+0x258 - +0x250)/8, against +0x188; and the live soldiers of every spawner of the family with the same template against +0x1A0. **Correction:** expect `InitialSpawnDelay` before the first two soldiers and `SpawnDelay` from the third on. If nothing happens, read +0x178, +0x188 and +0x1A0 as well; soldiers taken by an `Unspawn` still count until slot 30 has run (M7). |
| C19. Slot 3 of the SP-AI spawner table, `0x140E16330`, handles events (from the task brief; not stated in this note) | Wrong | `0x140E16330` reads its second argument as {u32 hash, &value}: `0x6D4C7A50` goes through a polynomial into +0x414, `0x1AA8C09E` into +0x418. It reads no event id and no event struct. **Correction:** slot 3 is the property-changed handler; events go to slot 5 (C18). |
| C01. The core's template is info +0x50, else slot 33 (`DynamicBlueprint` for character spawners), else data+0x70; the sub-level is info +0x58, else [bus+8] (2.3 step 6; 2.4; Route 4) | Partly right | The template order holds: +0x50 (0x14216D3FD/0x14216D400), then slot 33 (`call [rax+0x108]`(s, info, &out, &bus) at 0x14216D417), then data+0x70 (0x14216D437); with none the core returns 0 (0x14216D443). The sub-level rule (0x14216D3E8..0x14216D3F9) holds only on the +0x50 path. When slot 33 gives the template, its out sub-level replaces it (0x14216D425..0x14216D42E); character slot 33 `0x140E16B50` (`DynamicBlueprint` through `0x1433530E0`) writes one whenever it returns a template (0x140E16BDE..0x140E16C0E). On the data+0x70 fallback, `mov r14,[rax+8]` at 0x14216D43C takes [bus+8] unconditionally. The bus itself can be replaced by slot 34 (0x14216D3BF; character `0x140E0CDC0`, base `0x1404EE910` returns 0) and through slot 33's fourth argument. **Correction:** on character spawners info +0x58 counts only together with +0x50. Otherwise the sub-level is slot 33's, or [bus+8]. |
| M8. "Sub-level override +0x58" (2.3 step 6; 2.4), as Route 4 relies on it | Partly right | As in C01: info +0x58 is used only when the template comes from +0x50; otherwise the core takes slot 33's sub-level, or [bus+8] unconditionally (0x14216D433..0x14216D43C). **Correction:** set +0x58 only together with +0x50. |
| M3. Route 4, "+0x50 = another spawner's template (its data +0x70)", and check 3, "`r <data>+0x70 8` for the template" (sections 3 and 4) | Partly right | On character spawners slot 33 (`0x140E16B50`, `DynamicBlueprint` `0x84B9DE3F`) is asked first (0x14216D417); data+0x70 is read only after slot 33 returns 0 (0x14216D437). **Correction:** data+0x70 can be 0 on a working spawner, and a 0 copied into info +0x50 falls back silently to the borrowed spawner's own type. The template to copy is what slot 33 returns, else data+0x70. |
| C02. Info +0x69 = 1 uses the transform as given; slot 32 and its place checks are skipped (2.3 step 6 and last paragraph; 2.4; Route 1 step 2) | Partly right | `cmp byte [rsi+0x69],0` at 0x14216D47D: with 1, info +0x00..+0x3F is copied (0x14216D483..0x14216D49E); with 0, slot 32 runs at 0x14216D4E8 (s, context entity, &xf, info +0x68). When slot 32 refuses, the core returns 0, first re-arming +0x168 with `SpawnDelay` read directly when data+0x141 is 0 (0x14216D4F6, 0x14216D567, 0x14216D595). Two later steps can still move the soldier. With info +0x48 set, `0x1421672D0` returns the first context entry that is-a `0x14937DD40`, and its byte +0x50 makes the core copy entry +0x10..+0x4F into the transform (0x14216D800..0x14216D884). At world entry (`0x142164ED0`), data+0x13D calls `0x14216B490`, and a non-zero result lowers Y and re-places the soldier through slot 28 (0x142164F2F..0x142165013). Character slot 39 (`0x140E1A200`, called at 0x14216D65D) leaves the transform alone. **Correction:** +0x69 = 1 skips only slot 32 and its retry. The spot holds when the info has no spawn context and the spawner's data+0x13D is clear. |
| C04. The update uses the stored block at +0x1C0 when +0x230 is set, else a default that a locator at +0x240 may fill through locator slots 26 and 27 (2.3 step 4; 2.5; Route 1) | Partly right | A locator's slots 26 and 27 run on the stack info at every update, and a false from slot 27 skips slot 31 (`je 0x140E1B173` in the character update, `je 0x14216E65F` in the base) before the stored-block choice at 0x140E1B14A. With no live locator and byte +0x2BE set, `0x14216EF50` resolves link property `0xC687DC20`, stores the locator at +0x240 (0x14216F2F3) and clears +0x2BE (0x14216F318). After the call the update releases only the stack info's +0x40 handle. **Correction:** a locator can veto a spawn even with +0x230 set. +0x240 = 0 does not mean "no locator" while +0x2BE is set: the next update installs one. |
| C05. `Spawn` needs +0x2BC and the limit check (waived by data+0x141), sets +0x2BF = 1, keeps a `ServerPlayerEvent`'s player at +0x170 and calls `0x14216E450(s, 1, 1)` (2.3 step 1; check 9) | Partly right | Chunk 0x14216CD40 needs byte +0x2BC, runs `0x14216E0A0` unless data+0x141 is set, and writes `mov word [rbx+0x2BF],1` (0x14216CD76). When the timer is below 1e-6 (`0x148A57B84`), 0x14216CD87 sets +0x168 from slot 35. A `ServerPlayerEvent` goes through `0x14051EDC0`, `0x140C7EC50` and `0x140507220`(s+0x170). 0x14216CE19 jumps to `0x14216E450`(s, 1, 1). **Correction:** `Spawn` also arms the delay timer, with `InitialSpawnDelay`, not `SpawnDelay`, until the spawner has counted a soldier (M4). Slot 31 repeats the limit check, and the +0x170 player lasts one spawn attempt (C10). |
| C10. Slot 31 (`0x14216E310`) checks the pending flag, the limits, the delay +0x168 and slot 43, then calls the core (call at 0x14216E3AD); one soldier a frame (2.3 step 5; 2.6; Short answer row 1) | Partly right | The core call is at 0x14216E401, in the chunk 0x14216E3AD..0x14216E43C. There is also a budget: data+0x12C (unless -1) against the pass's +0xB8, which pass slot 2 zeroes each run. Slot 43 is `0x1404E9790` (`mov al,1; ret`). The +0x170 player is copied into info +0x40 when [e+0xD8] = 0, [[e+0xD8]] = 0 or [e+0xE0] = 0, and +0x170 is released after one core attempt whatever its result (0x14216E406..0x14216E42B). **Correction:** the call is at 0x14216E401, and slot 43 always passes. A pending player is used for one attempt only: if that attempt fails (slot 32, the limits or the delay), the next spawn has no player. |
| C38. The limit check `0x14216E0A0` compares the spawner's MaxCount with +0x16C (2.3 step 1; check 9) | Partly right | Read in full. Three limits, each read through `0x144F5FDC0` with descriptor `0x149675938`, a negative value turning it off: +0x178 against +0x16C; +0x188 against the live list, (+0x258 - +0x250)/8; +0x1A0 against the summed live lists of every spawner of the ServerControllableSpawnEntity family (class range `0x14999BBD8`/`0x14999BBDA`) whose template matches, walked with `0x142171780` (link - 0x48). **Correction:** three limits; the third is a level-wide live count per template. |
| C36. Check 10 and Route 1: write a 0x70-byte info at S+0x1C0 (+0x68..+0x6A = 01 01 01, +0x40..+0x5F zero), set +0x230 = 1 and send `Spawn`; the soldier stands exactly there; then set +0x230 = 0 (Route 1; check 10) | Partly right | Built from C04, C05, C10, C15 and `0x14216E0A0`. `Spawn` arms `InitialSpawnDelay` while +0x16C is 0 or less (0x14216F565, 0x14216F700). With no locator but +0x2BE set, the first update installs one (`0x14216EF50`, 0x14216F2F3), and its slot 27 can veto. Limit 2 compares +0x188 with the live list, which `Unspawn` alone does not shrink. A pending +0x170 player is used up by the first attempt. +0x60/+0x64 = -1 keeps the limit check and the count on. **Correction:** before check 10, read +0x2BE as well as +0x240, and +0x178, +0x188 and +0x1A0. Expect `InitialSpawnDelay` (default data+0x128) before the soldier. Soldiers removed by an earlier `Unspawn` count until slot 30 has run. "Exactly there" also needs data+0x13D clear (C02). |
| C37. Route 4: `vcall <pass> 2 0x14216D360 <spawner> <info>`, with +0x50 = another template, +0x64 = 0 and +0x69 = 1, gives any loaded soldier type, anywhere, as many as wanted (Route 4) | Partly right | 0x14216D449..0x14216D461 return 0 when +0x168 is above 0.01 (`0x148A57E14`) and +0x2BF is not 0. `cmp dword [rsi+0x64],-1; jne` at 0x14216D467 skips `0x14216E0A0`. A non-zero +0x50 bypasses slot 33 and data+0x70 (0x14216D3FD/0x14216D400). The instantiate result is not null-checked (0x14216D6AC). The re-arm from slot 35 at 0x14216D642 is unconditional. The +0x1A0 limit sums the live lists of every spawner whose own template (data+0x70, else slot 33) equals the checking spawner's. **Correction:** the soldiers sit in the borrowed spawner's +0x250 and count toward +0x1A0 under that spawner's own template, not the override, so they can stop the level's own spawners of that template. The delay stays `InitialSpawnDelay`, since +0x16C never rises. +0x58 counts only with +0x50 set (C01). The call needs +0x2BC = 1. The pass's budget is checked only in slot 31, so direct calls are not throttled; with `AutoSpawn` off, repeated calls go through. |
| C17. `Unspawn` walks +0x250 and, for each entity without bit 10 of [e+0x28], calls slot 3 of [[e+0x38]+8] (a remove, not `Kill`); slot 30 does the bookkeeping and fires `OnUnSpawned` and `OnAllUnSpawned` (Short answer row 3; 2.3 step 7; Route 1 step 5; check 8) | Partly right | 0x14216CE1E..0x14216CE6D: copies +0x250 (`0x140C964E0`), casts each entry (`0x1405491B0`, ClassInfo `0x149AB9F80`), skips those with bit 10 of [e+0x28], calls slot 3 of [[e+0x38]+8] with e (the bus constructor `0x1434356F0` puts the sub-level at bus+8), then sets +0x2BF = 0 and deregisters. It fires no output and leaves the list alone. Base slot 30 `0x14216DBC0` (called directly from 0x140E15DC8 and 0x140E1A260) calls slot 36(s, e, 0, flag), erases e from +0x250 and +0x140, removes the entity through the same slot 3 only when a flag and bit 25 of the entity's +0x28 are set (otherwise it keeps a handle at +0x298), resets +0x270, and fires `OnUnSpawned`, plus `OnAllUnSpawned` and a call to [s+0x198] when the list is empty. Character slot 30 `0x140E15D60` first takes the soldier's player ([`0x14053FC60`(e)+0xF8]); when [player+0x58] is set it writes [player+0x2C0] = 0, calls player slot 11 (+0x58) and calls `0x1435E8920`([[0x149875B30]+0x90], player). **Correction:** `Unspawn` removes every soldier of the spawner (bar bit-10 ones) and cannot pick one. Only slot 30 shrinks the list and fires the outputs, and on a character spawner it also detaches the soldier's player. When slot 30 runs after an `Unspawn` is [unknown]. |
| M2. Route 1 step 5, "removable with `Unspawn`", and Route 3, "remove them with `Unspawn` on the spawner that owns them" (section 3) | Partly right | `Unspawn` walks a copy of the whole +0x250 list and removes every soldier without bit 10 of [e+0x28], then clears +0x2BF and deregisters the spawner (C17). **Correction:** it cannot target one soldier, so on a borrowed level spawner it also removes that spawner's earlier soldiers. Removing one soldier would need the sub-level's remove call (slot 3 of [[e+0x38]+8]) on that soldier alone, which has not been read [unknown]. |
| M7. Check 8, "begin equals end afterwards", and any `Spawn` soon after an `Unspawn` (section 4) | Partly right | `Unspawn` iterates a copy (`0x140C964E0`) and never touches +0x250; only slot 30 erases entries. The +0x188 limit and the +0x1A0 per-template count both read that list (`0x14216E0A0`). **Correction:** begin equals end only once slot 30 has run for each soldier. Until then a `Spawn` can be refused by the limits. |
| C06. `0x14216E450` sets bits in +0x2B8 and, from zero to non-zero, adds the spawner to the list at +0x60 of the pass `[0x149856640]` (2.3 step 2) | Partly right | `0x14216E450`(s, bits, set) ORs the bits into +0x2B8 or clears them with AND-NOT. From zero to non-zero it skips registration when bit 0 of `[[[s+0x38]+8]+0x48]+0x40` is set, calls `0x1433BBCE0`, then pushes {s, +1} onto the pass's pending list at +0x60 through `0x14053D1B0`. In pass slot 2, `0x1433BBA70` applies +1 as a push and -1 as a swap-remove on the live list at +0x40/+0x48, then clears the pending list. **Correction:** +0x60 is the pending list; the live list is at +0x40/+0x48. |
| C08. The pass `[0x149856640]` (table `0x1487193B0`, registered through `0x1433BB910`) runs slot 2, `0x14216B770`, every frame on the server's thread, so a `vcall` on its slot 2 is the place to send spawner events (Short answer row 1; 2.3 step 3; Route 1 step 3; check 1) | Partly right | Slot 2 zeroes +0xB8, applies the pending list (`0x1433BBA70`), then calls slot 42 (+0x150) of each live spawner with the update info (dt at +8). The pass is allocated at 0x14216BEDB..0x14216BF66, inside the spawner init `0x14216B820`. The init is called from `0x140E17790` (at 0x140E177B2; reached from the character spawner constructor `0x140E15770` and from 0x140E5EB9B) and from 0x14217191C. The pass registers with `0x1433BB910`(obj, [0x14999C340], 2, dword [[0x14999BBA0]], 5), which installs the generic table `0x14881CB88` and pushes it onto [manager+0x58] between the import lock pair `0x147ABD628`/`0x147ABD630`. **Correction:** the pass is made when any spawner is initialised, not at the first registration, so [0x149856640] should be non-zero in any level with spawners. Its thread and rate cannot be read statically; live check 1 decides them. |
| C13. Each spawn-context handler in `[0x1498575A8]+0x40` is called as slot0(handler, soldier+0x1D0, &info+0x48); then `0x1421672D0` may change the transform (2.3 step 6) | Partly right | The handler loop and `0x1421672D0` run only when [info+0x48] is not 0 (from 0x14216D800). Each handler gets slot0(handler, soldier+0x1D0, [info+0x48]). Before that, 0x14216D6B7..0x14216D7FB link one soldier component into +0x130/+0x138/+0x140/+0x160. `0x1421672D0` returns the first context entry that is-a `0x14937DD40` (C02). **Correction:** the third argument is the context pointer itself, and nothing in this block runs without a context. |
| C15. Outputs `OnSpawned`, and `OnAllSpawned` at the limit; `AutoSpawn` (`0x2F3C2AB1`) decides whether the spawner re-arms (2.3 step 6) | Partly right | `OnSpawned` fires at 0x14216DA1E only when data+0x13E is 0. `OnAllSpawned` fires at 0x14216DA36, against the limit cached at +0x178. `AutoSpawn` is read at 0x14216DAD4 (default data+0x144); 0x14216DB00..0x14216DB13 set byte +0x2BF = `AutoSpawn` and call `0x14216E450`(s, 1, `AutoSpawn`). `CancelAutoSpawn` (`0x448B6017`) writes word +0x2BF = 0x100 at 0x14216CC83. **Correction:** a spawner whose data+0x13E is set fires no `OnSpawned`. With `AutoSpawn` off, +0x2BF is cleared after each soldier, so each one needs its own `Spawn` [inferred]. |
| C16. Hooks after the spawn: slot 40 (character spawners `0x140E15D10`, then `0x1421AC3C0`), slot 36 and `0x14119D1F0`; the core returns the soldier (2.3 step 6) | Partly right | Order at 0x14216DB18..0x14216DBA6. Character slot 40 jumps to `0x1421AC3C0`(..., 0x1286CF79, s+0xC0, 0xFF) only when the +0x250 list holds exactly one entry. `0x14119D1F0` runs a list of callbacks under a critical section (`0x140FF80C0`) with (soldier, ctx); the engine itself passes ctx 0 in some calls. **Correction:** `0x1421AC3C0` runs only when the new soldier is the spawner's only live one. |
| C11. The team comes from property `0x4CF06E40`, name not matched (2.3 step 6; open question 13) | Partly right | `mov r9d,0x4CF06E40` at 0x14216D602 is `SetTeamOnSpawn` (descriptor `0x149675A48`, a bool). `cmp byte [rax],0; je` at 0x14216D62E, then `mov eax,[rbx+0x248]` at 0x14216D633. Slot 81 (+0x288) is called at world entry (0x142164EF3) only when the team is not 0. **Correction:** `0x4CF06E40` is the bool `SetTeamOnSpawn`; the team itself is the spawner's +0x248. That names the first hash of open question 13. |
| C20. ServerSoldierSpawnEntity and ServerSPAICharacterSpawnEntity differ from ServerCharacterSpawnEntity only at slot 0; the team-proximity spawner has its own slot 32; the character slots are as in the slot table (2.2) | Partly right | Slot by slot: `0x1489A6460` and `0x148643230` differ from `0x1485D12B0` at slot 0 only. Team-proximity `0x1485FD128` differs at slots 0, 1, 3, 17 and 32 (`0x141155B50`). GameControllable `0x1485D1090` differs from `0x1485D12B0` at slots 0, 1, 3 (`0x140E1A300`), 11, 12, 17, 30 (`0x140E1A250`), 33 (the base `0x14216F7C0`), 34 (`0x1404EE910`), 40 (`0x140E1A1E0`) and 44 to 50. Sizes from the type map: SP-AI, soldier and character spawners 0x420, GameControllable 0x400, Controllable 0x2D0. **Correction:** the team-proximity spawner also has its own slots 1, 3 and 17. ServerGameControllableSpawnEntity has its own slots 30, 33 (no `DynamicBlueprint` lookup), 34, 40 and more, so the slot table's character column does not apply to it. |
| C21. DiceAI spawner onEvent `0x141423760`: `Spawn` sets +0xC0 = 1 and queues the entity with `0x14142C3D0(this+0x48)`; `Unspawn` sets +0xC0 = 2; `0x3EF4AA0B` removes a `ServerPlayer` from +0x220 (2.2; 2.7, Events) | Partly right | No default branch and no parent call. `Spawn` acts only when +0xC0 is 0: it sets 1 and calls `0x14142C3D0`(s+0x48), which calls job slot 6 (+0x30)(job at s+0x50, s+0x48, 1). `Unspawn` sets +0xC0 = 2 whatever the state and queues the job the same way. `0x3EF4AA0B` removes a `ServerPlayer` from +0x220 as stated. **Correction:** a `Spawn` while the spawner is busy is ignored, other events are dropped, and the job object is at s+0x50. |
| M6. 2.7: the AI player "arrives as an argument", and the failure callback puts it into the list at `[0x14A02BF08]+0x438` | Partly right | The wave spawner takes the player from its own 0x30-byte entries at +0x98, indexed by +0x88 (0x14142579D..0x1414258B6). On failure the tick itself, not only `0x14142EA00`, returns the player to the pool and fires `OnUnspawned`, then advances +0x88. **Correction:** the AI players come from the wave spawner's entry list. How that list is filled (tick state 1, job `0x1497365D8`) is [unknown]. |
| C27. Teleport: slot 128 = `0x14502C0D0`(soldier, &transform, flag); in a vehicle it moves the vehicle through [veh+0x208]; on foot, [soldier+0x208] slot 12, then `0x140DF4EB0` (Short answer row 2; 2.8; check 7; Route 3) | Partly right | In all three soldier tables: slot 128 `0x14502C0D0`, 129 `0x1404E97A0`, 45 `0x143682F80`, 116 `0x145030C00`, 130 `0x145030030`, 132 `0x14502C020`. The vehicle branch calls only slots 7 (with a zero vector), 13, 6 and 12 of [veh+0x208]. On foot: slot 12 of [soldier+0x208], then `0x140DF4EB0`(soldier, &xf, flag). **Correction:** in a vehicle only the vehicle moves: no `OnTeleported`, and no write to the soldier's +0x1150. A vehicle with no physics object at +0x208 does not move at all. |
| C29. Server soldier onEvent `0x14502C4C0`: `Enable` and `Disable` are not passed on; the five named events as in the table; the rest to `0x143682380` (2.8; check 6) | Partly right | From 0x14502C4C0, the `Enable` and `Disable` compares return at once. Every other id, the five named events included, goes to `0x143682380` first. **Correction:** `Enable` and `Disable` do nothing on a server soldier. The named events reach the base handler first, then their own code. |
| C34. Callers of the core `0x14216D360` (2.6) | Partly right | Six rel32 callers; slot 31's call is at 0x14216E401. Nine call sites of `0x1421649D0` map to the note's functions, some only through chunk starts: 0x141273E41 lies in a chunk chained to 0x141273BB2, not 0x141273B50. **Correction:** the slot 31 call is at 0x14216E401, and `0x141425D90` is the wave spawner's job (M5). Name the function of a call site from its chunk chain. |
| C35. Section 4 data: the event bytes, the table byte patterns and the ClassInfo+0x78 list addresses (section 4) | Partly right | The bytes, the patterns and the +0x78 sums are right. Check 2's "link - 0x98" is the client layout (M1). **Correction:** check 2 as in M1, and check 12 reads the wrong class (C26). |
| C39. A handler compares the id with its own events and passes the rest to its parent class (2.1) | Partly right | The base spawner handler `0x14216CB50` has no parent call. With data+0x13E set it relays unhandled events to its soldiers' buses ([[cast(e)+0x38]+0x10]) through `0x1433B2430`(bus, 0, ev) (0x14216CB89..0x14216CBC8), which climbs [bus+0x10] while bit 27 of [bus+0x44] is set and hands the event to the handler at [bus+0x60] (slot 2), else to `0x143434DB0`. Without data+0x13E, events go to `0x143BBC710`([s+0x130], ev), and each +0x140 entry gets `0x143BC5E00`([[entry+8]+0x18], ev, &data+0x100). The DiceAI spawner's handler drops unknown events (C21). **Correction:** there is no single parent-call rule; read each handler's default branch. |
| C03, C33. The spawn info: 0x6B bytes, copy constructor `0x1412690A0`, the 2.4 layout, the spawner's defaults 1, 0, 1; who writes the stored block (2.4; 2.5) | Confirmed | `0x1412690A0` copies through +0x6A and takes a reference on the +0x40 handle (`lock inc [h+8]`); the assign `0x140E4B3D0` releases and adds references. Defaults at 0x14216E5DA/0x14216E5E6/0x14216E5F0 (base) and 0x140E1B0EE/0x140E1B0FA/0x140E1B104 (character); the limit check builds the same default. The identity at `0x147CB0980` has a last row of (0,0,0,0). +0x6A acts only when there is a context entity (soldier slot 82 in `0x142164C50`; `0x1435E7410` at 0x142164F19..0x142164F2A). The player-spawn root writes +0x1C0 and +0x230 at 0x141277F12..0x141277F85, after the cast through `0x140E1FF60`. |
| C07, C09. No lock guards the pass's lists; the update's time-scale gate (2.3 steps 2 and 4; Route 1, risk; check 5) | Confirmed | `0x14053D1B0`, `0x14216E450` and `0x1433BBA70` have no lock prefix, critical section or SRW call around the push and the swap-remove. `0x148A57B84` holds 9.99999997e-07; the base update gates on a float from `0x149AE1A00`, and the character update adds a second gate at 0x140E1B1A3. Which thread runs the pass is still for live check 1. |
| C12, C14. The instantiate call; the spawner's soldier list and its count (2.3 step 6; 2.5; Route 1 step 4) | Confirmed | `0x1421649D0` gets {sub-level, owner bus, data, template, context entity, &transform}; the data argument is 0 unless data+0x13E or data+0x143 is set (0x14216D663..0x14216D679). Its result is not tested (`mov r13,rax` at 0x14216D6A9, `mov rcx,[rax+0x38]` at 0x14216D6AC), and the new soldier's bus goes to s+0x270 (0x14216D6B0). The soldier is appended to +0x250/+0x258, grow path included (0x14216D8CA..0x14216D9D4); +0x16C rises only when info +0x64 is -1 (0x14216D9DB/0x14216D9E1). |
| C18, C28, C30, C32. The SP-AI spawner's onEvent; the second half of the teleport; the collision override; the sequence container's events (2.2; 2.8; 2.13) | Confirmed | Slot 5 of `0x148643230` is `0x140E181B0`; its compare chain holds the six ids, and the default tail-calls `0x14216CB50`. `0x140DF4EB0` calls slot 129 (the empty `0x1404E97A0`) and slot 45, updates components flagged 0x800, calls slot 130, fires `0x47EF0844`, sets the bits at +0x1140/+0x1144 and `0x149880478`, and stores the transform at +0x1150. Slot 132 is `0x14502C020` in all three soldier tables, and `DisableCollision`/`EnableCollision` pass source 4 (the list layout at +0x11F8/+0x1238 was not re-read). `0x1421FA5C0` compares `0xA3F45890`, `0xA3F7312C`, `Despawn` and `Spawn`; its `Spawn` path (`0x1421FA690`) starts from the identity transform. |
| C31. `ApplyCustomization` leads through `0x141190020` and `0x1411900D0` to `0x1411966F0(player, soldier, new id, old id)` (2.9; Route 5) | Confirmed | `0x1411903D0` calls `0x141190020` (settings at `0x149FDED68`, +0x90; entity through `0x140DEF7F0`; player [e+0xF8], or `0x140E2B780` in a vehicle), which calls `0x1411900D0` (old id [comp+0x48]; [comp+0x44] must be 0; is-a `0x149AE2780`; new id from slot 5 of `0x14112B8F0`([0x149852A68], player)), which calls `0x1411966F0` at 0x14119014E (0 = success). Its pseudocode has `if (!a3) return 1;`, so id 0 is refused. The event alone re-applies the entry's own id, so it changes nothing unless that entry has changed. |
| C24, C25, C40. The spawn job's steps 3 to 6; the deferred callback `0x14142EA00`; casts and classes (2.1; 2.7; 2.8) | Confirmed (C24 and C25 describe the wave spawner) | The info fill at 0x141425F63..0x14142608F: +0x40 the handle, +0x48 = &ctx, +0x50/+0x58 = 0, qword +0x60 = -1, +0x68 = 1, word +0x69 = 0x100 (so +0x69 = 0 and +0x6A = 1); the abort at 0x141425F57; the player part is player + [0x1491EA4E0] - [0x149875C30]. 0x14142EA1A calls `0x141425D90`; on failure the callback pools the player and fires `0x4AFB2385` (`OnUnspawned`). `0x14051EDC0` references `0x1495DB240` and reads the handle at +0x20; `0x140E1FF60` tests the `0x14999BBA0` range. The 0x17B0 size of ServerSPAICharacterEntity was not re-checked. |

**What this changes for the routes**

- **Short answer row 4 and Route 2.** The round-robin choice of kit and look, the spawn job
  `0x141425D90` and the +0x8C lever belong to the wave spawner (`ServerDiceAIWaveSpawnerEntity`,
  ClassInfo `0x14996F3E0`, table `0x14862CBA0`), not to the DiceAI spawner (C22, C23, C26, M5). A
  `Spawn` on a DiceAI spawner runs its own state machine; whether that reaches a character
  spawner, and where its kit and look come from, waits on a reading of `0x141424250` [unknown].
  The wave event `0xD0372EA4` starts a wave (+0x90 = 1, cursors zeroed) and is the likelier way
  into `0x141425D90` [inferred]. Its job divides with no zero test (0x141425E5F), a crash risk on
  an empty list [inferred].
- **Route 1 and live checks 9 and 10, before a `Spawn`.** Read +0x2BE with +0x240: a locator
  still to come can veto through its slot 27 even with +0x230 set (C04). Read the three limits,
  +0x178, +0x188 and +0x1A0, against +0x16C and the live list (C38). Expect `InitialSpawnDelay`
  (data+0x128), not `SpawnDelay`, before the first two soldiers (C05, M4). A player handed over at
  +0x170 lasts one attempt (C10).
- **Route 1, the spot.** +0x69 = 1 holds the transform when the info carries no spawn context
  (+0x48 = 0) and the spawner's data+0x13D is clear. Otherwise a context entry or the height drop
  at world entry can move the soldier (C02).
- **Removal (Route 1 step 5, Route 3, live check 8).** `Unspawn` takes every soldier of the
  spawner, its earlier ones included, and the list shrinks and the outputs fire only as slot 30
  runs (C17, M2, M7). On a character spawner slot 30 also detaches the soldier's AI player through
  `0x1435E8920`, a lead for open question 4. Removing one soldier alone needs the sub-level's
  remove call, which has not been read.
- **Route 4.** Copy the template slot 33 returns; data+0x70 can be 0 (M3). Set +0x58 only with
  +0x50 (C01, M8). The extra soldiers count in the +0x1A0 limit under the borrowed spawner's own
  template, so they can stop the level's own spawners of that type (C37). The instantiate result
  is not checked (0x14216D6AC), so a template that fails to instantiate would fault the game
  [inferred]. The risk stays medium to high.
- **Live check 1.** The pass is made at the first spawner's init, so [0x149856640] should be
  non-zero in any level with spawners (C08). Its thread and rate are still for this check.
- **Live check 2.** For server spawners, use `r <link - 0x48> 8`, and if ClassInfo+0x78 reads 0,
  read +0x88..+0xB8 and +0xC8..+0x108 too (M1). The plugin's client walk does not carry over to
  server entities unchanged.
- **Live check 12.** Do the kit reads on a wave spawner W instead of D: list head `0x14996F458`,
  table `0x14862CBA0` (`find a0cb624801000000 64 8 private`), then the same +0x70, +0x18 and
  +0x88 reads; its AI entries are the 0x30-byte records at +0x98 (C23, C26). The settings and
  component reads stand (C31).
- **Route 5.** `ApplyCustomization` re-applies the id in the player's own entry (slot 5 of the
  entry `0x14112B8F0` returns), so it changes nothing unless that entry changed. The direct call to
  `0x1411966F0` with another soldier's id stays the lever; id 0 is refused (C31).
- **Route 3, the teleport.** For a soldier in a vehicle, slot 128 moves only the vehicle, with no
  `OnTeleported` and no write to +0x1150, and nothing at all when the vehicle has no physics object
  at +0x208 (C27). `Enable` and `Disable` do nothing on a server soldier (C29).
