# Actor paths: walking actors on queued paths

Research note, 2026-12-06. Topic: how actors placed by the director could walk along paths queued
like in an RTS game (click to send, shift-click to add a stop), with a walk animation and smooth
starts, turns and stops. Target: the Battlefield 6 campaign executable, build 1.0.387.51411.
Nothing here was tried on the running game. Section 4 lists the live checks that would settle the
open points. Clip playback is covered by the actors-animation report, and Portal-style "AI move to"
by the modbuilder report.

Evidence tags:

| Tag | Meaning |
|---|---|
| [static] | Read from the campaign executable (a copy in `re\`). Addresses are virtual addresses; image base 0x140000000, no ASLR. |
| [dump] | A value from the settings dump the lead saved from the running game on 2026-12-06, in a campaign level. |
| [lead] | Found live by the lead on 2026-12-06 and kept in the project notes. Not re-checked here. |
| [web] | From the page named in section 6. |
| [inferred] | My reasoning, not observed. |
| [unknown] | Not known. |

Notation: `[A]` is the 8-byte value stored at address A. `A+0x10` is an offset from A. "Slot n" of a
function table is the entry at table + n × 8. A Vec4 is four floats (x, y, z, w), 16 bytes. Y is up.
djb2x is the event hash `h = 5381; h = (h * 33) ^ c`.

## 1. Question and short answer

**Question.** Can the plugin make an actor walk a path the user lays down with the mouse, with
queued stops and a chosen speed, and look natural doing it?

**Short answer.** Very likely yes, by handing the path to the game's own AI instead of animating
the walk ourselves.

- The campaign AI has the whole chain. There is a Recast/Detour navigation mesh, called "Drake"
  [static][web]. A per-agent path follower takes a list of waypoints, a speed, and "replace or
  append" [static]. It has status and cancel calls [static]. The locomotion looks like motion
  matching, which is what makes starts, turns and stops look natural [static names; inferred].
- **Most promising route (A):** call the path follower's `requestMove` (0x14243c2f0) for the
  actor's AI agent. Make the call from inside the AI's own frame update: slot 17 of the function
  table 0x14873e2a0. A table probe on that object gives the plugin its call point [static; the
  call point is inferred]. A plain click maps to mode 0 (replace). Shift-click maps to mode 1
  (append).
- **Mouse to world:** the engine has a synchronous physics ray cast, 0x142f8ec90, with 165 call
  sites [static]. The engine's own free-camera "walk" mode uses it to find the ground under the
  camera, which is a ready template [static]. Cast from the camera through the mouse point, then
  snap the hit onto the navmesh with the navmesh projection [inferred].
- **Fallback (B):** our own spline, the actor's transform written every tick, and a walk clip
  played at a rate that matches the path speed. Feet will slide in turns and at starts and stops
  unless speed and turn rate are matched to the clips [inferred].
- **Confidence:** high for the addresses and layouts tagged [static]. Medium that a request made by
  the plugin moves a soldier. Low-medium that the soldier's own brain leaves the request alone; it
  may issue its own orders and need pausing [inferred]. The thread the call runs on is the main
  crash risk [inferred].

## 2. What the engine has

### 2.1 Navigation mesh: "Drake" is Recast/Detour

| Finding | Evidence |
|---|---|
| Detour's magic numbers appear as constants in code: 'DNAV' (0x444E4156) at 0x1428edd3f and 0x1428f0959, 'DNMS' (0x444E4D53) at 0x142916d2f and 0x1429173f6, 'DTLR' (0x44544C52) at 0x1428ffcf8, 0x142959aef and 0x142959e95. In Detour these are the navmesh, navmesh-state and tile-cache magics. | [static][web] |
| NavPower appears only as a settings field (`DicePathfinding.NavPowerFixedHeapSizeKb`) and a job-scheduler name ("JobScheduler_NavPower", used at 0x1471f14dd). The navmesh code is Detour. | [static]; conclusion [inferred] |
| Navigation types, by module (type records in the `typeinfo` section): Drake: DrakeNavMeshComponent 0x14ac16cd0, DrakeNavAreaComponent 0x14ac16d80, DrakeNavRepresentationComponent 0x14ac16c20, DrakeEcsNavAreaRuntimeComponent 0x14ac16e30, DrakeNavSeederEntity 0x14ac17510, NavmeshBakeEntity 0x14ac16ee0, NavAreaEntity 0x14ac16800. DicePathfinding: ServerNavmeshGeneratorEntity 0x14ac39010, ServerDicePathfindingStreamEntity 0x14ac38bf0, DicePathlinkEntity 0x14ac38d50, DiceObstacleComponent 0x14ac38eb0 (a DrakeNavAreaComponent). Battlefield: BFNavRepresentationComponent 0x14acfc360. Pathfinding: PathSpec 0x14ab90700. | [static] |
| Entity function tables: ServerNavmeshGeneratorEntity 0x148764850, DicePathlinkEntity 0x148764628, ServerDicePathfindingStreamEntity 0x148764df0, DiceObstacleEntity 0x148764740, DrakeNavSeederEntity 0x148798b58, NavmeshBakeEntity 0x1487997b8, NavAreaEntity 0x14879a458. | [static] |
| In a campaign level the navmesh is baked, loaded, and kept up to date while playing (see 2.10). | [dump]; reading [inferred] |
| `PathfindingTestQueryType_RaycastAgainstNavMesh` (0x148765320) names Detour's ray. That ray walks along the mesh surface; it is not a ray from the camera. | [static][web] |

### 2.2 Navmesh manager and its queries

| What | Address or offset | Evidence |
|---|---|---|
| Manager used by the AI | `[0x149f501b8]`, realm hash 0x98be5555, 78 reads in code | [static] |
| Second manager | `[0x149f501b0]`, realm hash 0xbf0f9789; 4 reads, and 19 places take its address, so the two may form a two-entry array | [static]; the array reading [inferred] |
| Which realm is which | The hashes are not djb2x of "Server" or "Client". The AI one is very likely the server's. | [unknown]; [inferred] |
| Backends | manager +0x10 and +0x18. +0x20 is the active one: +0x18 when that backend's byte +0x3d0 is set, else +0x10. | [static] |
| Projection, synchronous | `bool 0x142607060(mgr, const Vec4* pos, u16 layer, Vec4* out, float a, float b)` | [static] |
| Projection, asynchronous | `0x1426062d0(mgr, &future, query)`. ServerProjectPositionToNavMesh uses it on its "In" event (djb2x 0x00597302), handler 0x14245fd20. | [static] |
| Path request, asynchronous | `0x142605090(mgr, &future, PathQuery*)`. It calls slot 4 (+0x20) of the active backend. | [static] |

The synchronous projection builds a 0x40-byte query on the stack. It then calls slot 15 (+0x78) of
the active backend: `backend->table[15](backend, &query, &result)` (call at 0x1426070fb) [static].
If the active backend (+0x20) is null, it returns false and copies `pos` to `out` [static].

| Query offset | Type | Value |
|---|---|---|
| +0x00 | Vec4 | the point to project |
| +0x10 | Vec4 | 0 here (constant 0x147cb0a30). ServerProjectPositionToNavMesh fills it from a second position when a flag in its data (+0xa0) is set. Meaning [unknown]. |
| +0x20 | u64 | -1 |
| +0x28 | u64 | -1 |
| +0x30 | float | a |
| +0x34 | float | b |
| +0x38 | u16 | navmesh layer |
| +0x3a | u8 | 0 |
| +0x3c | u32 | 0 |

The result is 0x18 bytes: +0x00 the projected point (Vec4), +0x10 a u32 set to 0 before the call
[unknown], +0x14 a success byte [static].

The AI calls the projection when a path starts (0x14243c666). It passes layer = path follower
+0x42c, a = agent definition +0x50 and b = agent definition +0x4c. It does this only when the agent
definition's byte +0x55 is set and +0x50 of the request (or of its queued copy) is 0 [static]. a and
b are probably the horizontal and vertical search distances [inferred].

### 2.3 AI agents (DiceAI)

| What | Address or offset | Evidence |
|---|---|---|
| Agent system | `[0x14a02bf10]` | [static] |
| Per-agent modules | module = `[system + array offset]` + slot × stride, slot 0..0x7F (128 agents). Seen in 0x1424962b0. | [static] |
| PathfollowingModule | array offset +0xc91e0, stride 0x12d0 (its type is 4816 bytes) | [static] |
| WaypointFollowingModule | array offset +0xc9840, stride 0x170 (368 bytes) | [static] |
| LocomotionModule | array offset +0xc9240, stride 0x68 (104 bytes); module +0x60 points to its DiceAILocomotion | [static] |
| Agent id to slot | slot = int32 at 0x14950db70 + 4 × agent id (read at 0x142496302) | [static] |
| Agent id of a path follower | u32 at path follower +0x10 (0x14243c601) (corrected below, section 'Checked against decompiled code') | [static] |
| Agent registry | `[0x14a02bf18]`. `0x1423cc720(registry, &id)` returns a record; record +0x10 is the agent definition (floats +0x4c and +0x50, flag +0x55). | [static] |
| Agent id from a soldier | ServerBFSoldierEntity: `[soldier+0x1700]+0x50`. Other entities: component lookup 0x1412c6610 for ServerAIControlComponent (class info 0x149507ef0), agent id at +0x50. | [static] |
| Module function tables | The PathfollowingModule table (0x1487436a8) has 5 slots: type (0x142439b30), destructor, add reference (0x1404f4e30), release (0x1406364c0), an empty stub. The next class's table starts right after. No slot runs per tick, so a table probe on a module would never fire. | [static] |
| AI frame update | `0x14237aca0(this, info)` is slot 17 (+0x88) of the table 0x14873e2a0. It runs `0x14237cdd0([0x149856f68], dt)` with dt = the float at info +8. The path followers are updated below it: 0x14237cdd0, 0x14239e560, 0x142438220, 0x142438d80, then 0x142438f60, which walks the +0xc91e0 array. | [static] |
| Where that table lives | 0x142383da0 stores it at object +0x40 (instruction 0x142383f57). | [static] |

### 2.4 The path follower's functions

| Function | Signature | Behaviour | Evidence |
|---|---|---|---|
| requestMove | `u32 0x14243c2f0(PathfollowingModule* m, MoveRequest* r)` | Returns the new request id (m+0x2c, incremented). Returns 0 when the module is off (byte m+0x3ba = 0) or the waypoint list is empty. r+0x74 = 0 replaces: it clears the queue and may set the abort flag m+0x3b8 on the active request. r+0x74 = 1 appends. | [static] |
| status | `s8 0x14243c560(m, id)` | See the status table below. | [static] |
| cancel | `void 0x14243c500(m, id)` | Active request: sets m+0x3b8 = 1 (abort). Queued request: removed (0x14243df80). | [static] |
| start (internal) | 0x14243c5c0 | Projects the start onto the navmesh, then asks for a path (0x142605090). The path future goes to m+0x3c0. | [static] |

| Status | Meaning | Evidence |
|---|---|---|
| 0 | id 0 or not known | [static] |
| 1 | queued (found in m+0xe0..m+0xe8) | [static] |
| 2 | active (id = m+0x30) | [static] |
| 3 | success | [static], name from strings 0x148642dd8–0x148642e80 and jump table 0x1414fcf4c |
| 4 | unreachable | same |
| 5 | path follow failed | same |
| 6 | aborted | same |
| 7 | counted as still running by the move-to action | same |

Path follower fields [static]: +0x10 agent id (corrected below, section 'Checked against decompiled code');
+0x2c last request id; +0x30 active request id;
+0xe0/+0xe8 queue (0xa0 bytes per request, id first); +0x380/+0x388 finished requests (8 bytes
each: u32 id, status byte at +4); +0x3b8 abort flag; +0x3ba enabled; +0x3c0 path future; +0x420
pointer to the agent's body (+0x60 position, +0x190 radius); +0x42c navmesh layer (u16).

Callers of requestMove [static]: 0x1414fcaa3 and 0x1414fcd6c (the campaign move-to action),
0x142388955, 0x142389949, 0x14249be5e, and 0x142496677 (waypoint following).

### 2.5 The move request (0x80 bytes)

"Default" is what the game's code writes before filling in a request. "Action data" is where the
campaign move-to action copies the field from (offsets in that action's data).

| Offset | Size | Default | Action data | Meaning | Evidence |
|---|---|---|---|---|---|
| +0x00 | 16 | 0 | | shared pointer to a listener; the game's own code leaves it 0 | [static] |
| +0x10 | 8 | | | waypoints begin (Vec4 each) | [static] |
| +0x18 | 8 | | | waypoints end; begin = end means the request is refused | [static] |
| +0x20 | 8 | | | capacity end | [static] |
| +0x28 | 8 | 0 | | part of the small-vector storage | [inferred] |
| +0x30 | 8 | → +0x40 | | pointer to the inline storage | [static] |
| +0x40 | 16 | | | inline room for one waypoint | [static] |
| +0x50 | 4 | 0 | +0x5c | 0 = snap the start onto the navmesh. The start code checks +0x50 of the request or of its queued copy (0x14243c633). | [static]; that the copy keeps this offset [inferred]; other values [unknown] |
| +0x58 | 8 | low: flags with bit 0 cleared; high: -1 | +0x64 | flags | [static]; meaning [unknown] |
| +0x60 | 4 | -1 | +0x58 | | [unknown] |
| +0x64 | 4 | -1 | +0x60 | | [unknown] |
| +0x68 | 4 | 1.0 | +0x50 (8 bytes, with +0x6c) | a scale | [unknown] |
| +0x6c | 4 | 4 | +0x54 | DesiredMoveSpeed (4 = Run) | [inferred] |
| +0x70 | 4 | | +0x38 | arrival radius | [inferred] |
| +0x74 | 1 | | | 0 replace, 1 append | [static] |
| +0x75 | 1 | | +0x6b | | [unknown] |
| +0x76 | 1 | 1 | +0x6a | | [unknown] |
| +0x77 | 1 | | | | [unknown] |
| +0x78 | 1 | 0 | | | [unknown] |
| +0x79 | 1 | 1 | +0x6c | | [unknown] |

### 2.6 How a scripted mission makes an NPC walk

Two paths in the game lead to `requestMove` [static].

**1. The brain's "move to" action.** Campaign NPCs run Goap brains (ServerBFBrainComponent) [static].
The move-to action is 0x1414fc6d0, slot 1 of the table 0x148639e10 [static]. Phase 1 starts the
move, phase 2 updates it and re-paths, phase 3 aborts [static]. Its data holds the destination
provider (+0x30), the re-path distance (+0x40) and a "stopped short" check (+0x68), plus the fields
it copies into the request (table above) [static].

**2. Waypoint entities.** ServerDiceAIWaypointFollowerEntity (class info 0x149a5af70, table
0x1487421d0) follows a chain of ServerDiceAIWaypointEntity (class info 0x149a5ae50, table
0x148742a28) [static]. The follower's event handler is 0x14240cc10; the event hash is at event +8
[static]:

| Event | djb2x | Handler | Effect | Evidence |
|---|---|---|---|---|
| Start | 0x0dc0efa5 | 0x14241ff60 | starts following | [static] |
| Stop | 0x7c89bb7d | 0x14241fe90 | stops | [static] |
| Pause | 0x0dd8ddf7 | 0x14241ff20 | sets bit 0x200 of the flags at +0xa4 | [static] |
| Resume | 0xc44b5c3c | 0x14241fee0 | clears bit 0x200 | [static] |

- The handlers are deferred through 0x14240a740, so events are not acted on in the sender's thread
  [static; inferred].
- Start (0x14240ca80) registers the follower with the waypoint path registry `[0x14a02c048]`
  (0x14234ce60). The follower keeps its waypoint ids at +0x60/+0x68, the path id at +0x80 and its
  assignment at +0x84; Start and Stop also store a registry result at +0x88 (0x14234d030)
  [static].
- WaypointFollowingModule: +0x38 current path id, +0xa4 flags (bit 0x200 = paused; Start also
  tests bit 0x4) [static]. The event handlers get the agent slot directly and index the module
  array with it (0x14241ff2c, 0x14241ff6a) [static]. Its request builder 0x1424962b0 sends the
  whole path as one multi-point request [static].
- ServerDiceAIWaypointAbortEntity (table 0x148742938) takes "Abort" (0x0c3eff6f), handler
  0x14240a470 [static]. ServerDiceAIGoldenPathEntity (table 0x148743058) exists; its role is
  [unknown].

**What a waypoint carries.** The waypoint's data type is 248 bytes (type record 0x14ac5e160). Its
property handler 0x14240b880 compares one field hash, 0x889a1036 [static]. Field names are stored
as hashes, and the hash function is not identified, so the speed, stance, wait and look-at fields
cannot be named statically [unknown]. Live check 15 reads one.

**Can a plugin trigger this for any soldier?** A waypoint follower is set up in the level for
particular NPCs; making new ones at run time is hard [inferred]. `requestMove` works on any agent
slot [static], as long as it runs on the AI's thread [inferred].

**Brain controls.** ActionFunction_PauseBrain (name used in the function 0x1437a6600),
EnableBrain (0x1437a6500), InterruptPlan (0x1437b1480) and RequestAction (0x143799500) exist
[static]. A
brain pause lead: event "Pause" (0x0dd8ddf7) to 0x1437AA230 with the event struct
{table 0x148588E40, u32 id} [lead]. AICommander (ServerAICommanderOrderEntity and many weight and
filter entities, names from 0x148521410) hands out squad-level orders [static]; it is not a tool
for exact paths [inferred].

### 2.7 Speed, stance and facing

| DesiredMoveSpeed | Name | | AIStanceType | Name |
|---|---|---|---|---|
| 0 | Investigate_SlowWalk | | 0 | Invalid |
| 1 | Investigate_Walk | | 1 | Stand |
| 2 | Patrol | | 2 | Crouch |
| 3 | Walk | | 3 | Prone |
| 4 | Run | | | |
| 5 | Investigate_Run | | | |
| 6 | Sprint | | | |

- The values come from the enums' value-to-name functions: DesiredMoveSpeed 0x147152930 (jump
  table 0x14715298c), AIStanceType 0x1471361a0 [static]. FBCharacterPoseType has Stand, Crouch,
  Prone and Custom1–5 [static].
- The speed in a request is very likely +0x6c [inferred]. Patrol and the Investigate values
  probably change the carry pose as well as the speed, which would give the user a choice of gait
  for free [inferred].
- No stance or end-facing field is known in the request [unknown]. Goap has "Rotate" and
  "Translate" action functions that take a speed or a duration, smooth or linear. Related code is
  at 0x14379f760 (it reports "Not a BeyondCharacter"), 0x14379f8f0 and 0x1437a01b0 [static]. What
  they move, and whether they work on soldiers, was not traced [unknown].
- A global speed setting exists: `SoldierDefaultMoveSpeedMultiplier` (name 0x1485dea00) [static].

### 2.8 Locomotion and animation

| Finding | Evidence |
|---|---|
| Motion matching: PTMLocomotionController (0x148536e08) with its asset and filter params. TrajectoryFeatureSchemaLayout_* features: past, mid and future positions, future and trajectory velocity, mid and future face angle. Poses are picked to match the predicted path. | names [static]; reading [inferred] |
| A second controller, StreetLocomotionController (0x14857f3a8), with asset and tweak. | [static]; role [unknown] |
| Who moves whom: AnimationControlModeEnum_PlaceObjectAtTrajectory, PlaceTrajectoryAtObject and DisconnectTrajectoryAndObject (0x14885cc40–0x14885ccb0). Root motion can drive the character, or the character can drive the animation. | [static]; reading [inferred] |
| Motion warping: WarpTrajectoryDriver (0x148571348) and its asset. It could bend a stop clip so the feet land on a mark. | [static]; use [inferred] |
| Animation-side path following: PathfollowerControllerAsset (0x148533628), PathfollowingControllerMode_AlwaysFromCurrentPosition and _FromStartTranformToTargetTransform (from 0x1488bb930), PathfollowerRootTransformType_WorldTransform and _RootJointTransform (from 0x148749e10), TrajectoryMoverEntity (0x148757298). | [static]; use [unknown] |
| AI side: DiceAISoldierLocomotion (type 0x14ac60520, 88 bytes, table 0x14873f9f8), DiceAISoldierPathfollower (960 bytes), DiceAILookAheadPathfollower, AdvancedTowardsPathSteering (a steering behaviour). | [static] |
| Soldier input concepts: ConceptMoveFB (0x14888b318), ConceptMoveLR, ConceptYaw, ConceptPitch and others; SoldierEntryInputExtent (0x1489b1298); "HandleAIInput" (0x148667a28, referenced from .data at 0x1492e2b80). | [static]; that the AI drives soldiers through these [inferred] |
| Input recorded on timelines: ServerRecordEntryInputTrack (type 0x14ad30600, 5872 bytes, parent RecordTrackBase; name used at 0x14014f2be and 0x14014f3ce) and RecordEntryInputType_* (yaw, pitch, throttle, fire, aiming). | [static]; use [unknown] |
| Foot IK casts rays to the ground ("IKController::sendRaycast", used at 0x143ce8a85). | [static]; reading [inferred] |
| ML motion synthesis: MotionSynthDebugUIGameModule, "MotionSynthesis::RayCastFirstHit" (used at 0x140696057), and onnxruntime is linked. | [static]; role [unknown] |

A moving AI soldier most likely gets its walk, turns and stops from motion matching on the path the
AI steers, not from hand-made transitions [inferred]. That is why route A should look good without
extra work [inferred]. Whether DiceAISoldierLocomotion moves the soldier through its input concepts
or directly is [unknown].

### 2.9 Physics ray casts (mouse to world)

**Presets.** A PhysicsQueryPreset value is the djb2x hash of its full name, such as
"PhysicsQueryPreset_Collision". The hashes appear as constants in code [static]:

| Preset | Hash | Constant seen at |
|---|---|---|
| Collision | 0xb0b9bde0 | 0x140cd5dc8, and the free-camera walk mode at 0x14365258e |
| GameplayCollision | 0xfa17d0aa | 0x140d72cb7 |
| Terrain | 0x169d7449 | 0x140b116bc |
| OnlyStaticAndTerrain | 0xaff4f76e | 0x142444a43 ("DiceAI Airplane LOS") |
| CameraCollision | 0xea0442b9 | 0x140d4acc6 |
| Characters | 0x272c0fd4 | 0x141058b36 |
| Detail | 0xd85e3f4f | 0x140543f80 |
| DrakePathfinding | 0x6c56474f | 0x14247be54 |
| PathfindingCollision | 0x5a328aa8 | 0x1428d9209 |
| AILineOfSight | 0x5b71f390 | 0x14234bcbc |
| AILineOfFire | 0x315fc129 | 0x1423901a6 |

**Hash to preset index.** An EASTL map at 0x149ad4ac0 (anchor; root pointer at 0x149ad4ad0). A node
has +0x00 right, +0x08 left, +0x20 key (the hash), +0x24 index. Callers look the hash up and
insert it when missing (0x140718160) [static].

**Query system.** `0x1447897d0([0x1498806a8], 0x14ad902c0)` returns an object whose +0x40 is the
query system. GameView uses 0x1498806a8; the AI uses 0x1498806b0 the same way [static]. These are
probably the client and server worlds [inferred].

**Synchronous ray cast: 0x142f8ec90** (165 call sites) [static]. The free-camera walk mode inside
GameView update (0x1436521E0; the branch for GameView +0xd0 = 4, code 0x14365247d–0x143652786)
casts from the free camera's position (FreeCamera +0x1b0) to 500 m below it with the Collision
preset. It then puts the camera 1.8 m above the hit [static]. GameView update returns at once while
GameView +0xDB is 0 [lead], so this branch does not run in normal play [inferred]. The server debug
menu (0x140e49b5b) makes the same call [static].

| Argument | Register or stack | Walk mode passes | Meaning | Evidence |
|---|---|---|---|---|
| 1 | rcx | query system | | [static] |
| 2 | rdx | result, at least 0x50 bytes | see below | [static] |
| 3 | r8 | 0 | | [unknown] |
| 4 | r9 | &from (Vec4) | must be finite (checked at 0x142f8ed42) | [static] |
| 5 | [rsp+0x20] | &to (Vec4) | | [static] |
| 6 | [rsp+0x28] | 0.0 | radius; 0 = a thin ray | [inferred] |
| 7 | [rsp+0x30] | preset index | from the map above | [static] |
| 8 | [rsp+0x38] | 1 | 0 means "use the default at query system +0x9c8" | [static]; meaning [unknown] |
| 9 | [rsp+0x40] | 0 | bit index in an enable bitmap at `[[qs+0x28]+0x1238]`; bit clear = no query | [static] |
| 10 | [rsp+0x48] | 1.0 | | [unknown] |
| 11 | [rsp+0x50] | &(0, 0, 0, 1) (0x147cb07b0) | probably a rotation for shape casts | [inferred] |
| 12 | [rsp+0x58] | a float from its parameter block | | [unknown] |
| 13 | [rsp+0x60] | name string | debug name | [static] |
| 14 | [rsp+0x68] | a u32 from its parameter block | | [unknown] |
| 15 | [rsp+0x70] | exclusion list (built by 0x1405515d0) | | [static] |

| Result offset | Meaning | Evidence |
|---|---|---|
| +0x00 | pointer; the debug menu reads +0x28 of it | [static]; meaning [unknown] |
| +0x08 | result store; hit points are Vec4 at `[store+0x18]` + index × 16 | [static] |
| +0x10 | handle; when non-zero, release with `0x142f8ebb0(&result+0x10, store)` | [static] |
| +0x18 | index of the first hit | [static] |
| +0x1c | number of hits; 0 = no hit | [static] |
| +0x28..+0x3f | internal buffer, freed through the allocator at `[0x1491ee490]` (slot 1) when +0x38 is non-zero | [static] |

**Asynchronous batched queries.** `0x142f8e670(qs, &handle, 5, name)` (52 call sites) takes a
slot. From and to go to `[[store+0x28]+0x15e8]` + slot × 0x20 (from at +0, to at +0xc). The preset
index goes to `[[store+0x28]+0x15a8]` + slot × 4. A pending bit is set in `[[store+0x28]+0x15b0]`
[static, 0x1423e25ee–0x1423e277c]. The AI wraps this as `0x1423e2500([0x149fe2630], name, type,
&agent id, from, to, exclusion list, preset hash, flags)`, which returns a request number that is
polled in later frames (entries of 0x70 bytes) [static]. The answer comes later [inferred], so
this is a poor fit for a mouse click.

**Ray cast entities.** ServerRaycastEntity (table 0x14877dde8) and ClientRaycastEntity
(0x148776cc8) share the event handler 0x1426c29b0. Event 0x3cc36bda goes to the interface at +0x40,
slot 1, which schedules a deferred job [static]. Terrain variants exist (ServerTerrainRaycastEntity
0x14877ced0, ClientTerrainRaycastEntity 0x14877c3f0) [static]. They are not useful to the plugin
[inferred].

### 2.10 Settings that matter

Offsets are [static]; values are [dump].

| Group | Offset | Field | Game value | Note |
|---|---|---|---|---|
| DrakeSystem | +0x93 | EnableDrake | true | |
| DrakeSystem | +0xA1 | EnableBakedNavmesh | true | |
| DrakeSystem | +0xAD | AttemptLoadPipelineNavmesh | true | |
| DrakeSystem | +0xA8 | EnableNavMeshGeneration | true | |
| DrakeSystem | +0x92 | PauseNavMeshGeneration | false | |
| DrakeSystem | +0x99 | EnableDynamicUpdate | true | |
| DrakeSystem | +0xA9 | UseTileCache | false | |
| DrakeSystem | +0xA5 | EnableNavLinks | true | |
| DrakeSystem | +0xB1 | EnablePathVariation | true | Probably makes repeated takes differ; turn it off for takes [inferred]. |
| DicePathfinding | +0x30 | RunPathfindingOnJobs | true | Paths come from worker jobs, so a walk starts a frame or more after the request [inferred]. |
| DrakeDebug | +0xF8, +0xF2, +0x50, +0x20 | Enable, EnableNavMesh, StartPos, EndPos | not read | A built-in debug path test [static]. |

## 3. Routes, ranked

| Rank | Route | Result on screen | Crash risk | Effort | First experiment |
|---|---|---|---|---|---|
| 1 | A: drive the AI path follower | the game's own starts, turns and stops | medium (thread, request layout) | medium | live checks 1–10 |
| 2 | B: own spline, transform writes and a clip | as good as our clip handling; sliding likely | low per write; medium if the game fights the writes | high | live check 17 |
| 3 | C: steer the soldier through its input | the game's own movement on our path | medium | medium-high (input location unknown) | open question 6 |
| 4 | D: the level's waypoint entities | the game's own movement, but only on level-made paths | low | low to test, high to extend | live check 15 |

### 3.1 Route A: drive the AI path follower (recommended)

**How it would work.**

1. Map the actor's soldier to its AI slot. Read all 128 path followers at once and match each body
   position (+0x420, then +0x60) to the soldier's position. The other way is soldier, AI control
   component +0x50 (agent id), the table at 0x14950db70, then the slot [static].
2. Once per level, find the AI update object: search private memory for the table value
   0x14873e2a0. Add a table probe on it. From then on the plugin runs its queued work inside slot 17,
   once per AI update, on the AI's thread: requestMove, cancel, status and projection [inferred].
3. In the editor, marks are world points picked as in 3.5, each with a speed. A click starts a new
   path (mode 0). Shift-click adds a stop: either append a request (mode 1), or resend the whole
   path as one multi-point request, as the game's waypoint follower does [static; choice inferred].
4. In the film, a cue sends the request; the timeline shows its status; a stop cancels it.
5. While an actor is being directed, keep its brain from issuing its own moves (see open question
   2).
6. For repeatable takes, turn off EnablePathVariation (DrakeSystem +0xB1) [inferred].

**Known.** Function addresses, most of the request layout, status codes, queue behaviour, the
speed enum and where the modules live [static].

**Unknown.** Whether slot 17 gives the right thread (live check 5). Whether the brain overrides the
request. The fields +0x50 to +0x64, +0x68, +0x70 and +0x75 to +0x79. How to set end facing and
stance. Whether multi-point and appended requests go on without a stop. Whether the director's
future actors will have AI agents at all; today's actors are level NPCs, which do.

**Risk.** Crash: medium. The likely causes are a call on the wrong thread, or a request the
game's copy code (0x1424212f0) does not expect. Effort: medium.

**First experiment.** Live checks 1–10, in order.

### 3.2 Route B: own spline, transform writes and a clip (fallback)

**How it would work.** Reuse the plugin's camera-path curve (Catmull-Rom) for actor paths,
re-parametrised by arc length so the speed is even. Each tick: position = curve(s), heading = the
curve's tangent. Write the soldier's transform: client soldier +0x13F0 (rotation rows) and +0x1420
(position) [lead]. The server side probably needs its own write, for example the teleport lead,
slot 128 of the server soldier's table = `0x14502C0D0(serverSoldier, &LinearTransform, 0)` [lead].
Play a walk or run loop (see the actors-animation report) with playback rate = path speed / clip
speed.

**What stops the feet sliding** [inferred unless tagged]:

- Match the speed. Read the clip's root speed from its root motion (the delta trajectory;
  "DctDeltaTrajectory" at 0x14855c0f0 [static]). Keep the playback rate within about ±15 % of 1, or
  the stride looks wrong.
- Better: advance along the path by the clip's own root movement each frame, not by the clock. Then
  the feet only slip sideways in turns.
- Turns: limit the turn rate, round corners to a minimum radius, and use turn clips for sharp
  corners.
- Starts and stops: blend idle, start clip, loop, stop clip, idle. Place the stop so its root
  movement ends on the mark. Motion warping (WarpTrajectoryDriver) is the engine's own tool for
  that [static name].
- Ground: keep the actor on the navmesh (projection) or on a down ray each tick. The game's foot IK
  may help if the clip plays through the soldier's own animation graph.
- Stop the actor's own AI and physics from fighting the writes.

**Known.** Client transform offsets [lead]; the curve code is already in the plugin.

**Unknown.** Whether written transforms stick, and which side wins (server or client). Clip
playback itself.

**Risk.** Crash: low per write. Effort: high for good quality.

**First experiment.** Live check 17.

### 3.3 Route C: steer the soldier through its input

**How it would work.** The plugin follows its own path, but moves the soldier like a player. Each
AI tick it writes the soldier's move and turn input (ConceptMoveFB, ConceptMoveLR, ConceptYaw)
toward the next path point. The game's character physics and motion matching do the rest, so the
feet do not slide [inferred]. In older Frostbite games, fun-bots drives bots by input along
recorded traces (see `web-frostbite-modding.md`) [web].

**Known.** The concept names, SoldierEntryInputExtent, and an engine track that records soldier
input on timelines (ServerRecordEntryInputTrack) [static].

**Unknown.** Where an AI soldier's input state lives; whether the AI overwrites it every tick; the
thread.

**Risk.** Crash: medium. Effort: medium to high.

**First experiment.** Open question 6: follow the code around the input-track name (0x14014f2b0 and
0x14014f3c0) to see how the engine reads and writes a soldier's input [inferred].

### 3.4 Route D: the level's waypoint entities

**How it would work.** Find ServerDiceAIWaypointFollowerEntity instances in the level and send them
Start, Stop, Pause and Resume. To hold a scripted walker without an event, set bit 0x200 of its
WaypointFollowingModule +0xa4, which is what the Pause handler does [static].

**Known.** The events and handlers [static].

**Unknown.** Whether the level keeps these entities in a list the plugin can walk; the waypoint
data layout; how to make new paths at run time.

**Risk.** Low for events on existing entities. Limited to paths the level designers made.

**First experiment.** Live check 15. It also helps route A, because a waypoint's data names the
speed, stance and wait fields by their values.

### 3.5 Picking a point with the mouse (needed by every route)

| Rank | Way | How | Risk |
|---|---|---|---|
| P1 | Physics ray, then navmesh snap | Cast from the camera through the mouse with 0x142f8ec90 (Collision or OnlyStaticAndTerrain preset). Then project the hit onto the navmesh. | Needs plugin code: 15 arguments, and `vcall` passes 4. Needs a game-thread call point (GameView slot 28 or AI slot 17). |
| P2 | Navmesh only | Step along the camera ray and project each sample with backend slot 15. Stop at the first sample at or below the surface, then refine by halving. | Slower. Only finds walkable ground. |
| P3 | Depth buffer | Depth under the mouse through the Streamline tap. | Only with DLSS on [lead]. |
| P4 | Asynchronous ray queries | 0x142f8e670, or the AI wrapper 0x1423e2500. | The answer comes frames later; the result layout is [unknown]. |

The camera ray [inferred from lead values]: the free camera looks along the negative third row of
its rotation (FreeCamera +0x180 rows, +0x1b0 position) [lead]. Its 55° field of view is vertical:
the Streamline constants show a y scale of 1.921 = 1 / tan(27.5°) and an x scale of
1.0806 = 1.921 / 1.7778 [lead]. For a mouse point (mx, my) in −1..1, the direction is
forward + mx × aspect × tan(fov / 2) × right + my × tan(fov / 2) × up.

## 4. Live checks for the lead

Read these first:

- Commands as the plugin takes them today: `r <address> <length>`, `w <address> <hex bytes>`,
  `q <address>` (region info only, not a read), `find <hex bytes> [max] [align] [rw|private|image|any]`,
  `vprobe add <object> [slots]`, `vprobe list`, `vcall <object> <slot> <function> [a] [b] [c] [d]`,
  `setting get|set|restore <group> <offset> <type> [value]`. Addresses are plain hex or
  `exe+<rva>`. There is no dereference syntax and no arithmetic, so read pointers with `r A 8` and
  write sums such as Z+0x40 as one number, worked out by hand or in a script.
- Checks 7–12 and 14 pass pointers to memory that the game reads. The plugin has no command that
  hands out its own memory today. They need a small addition first: a plugin-owned scratch page
  (for example a `scratch` command that returns a 4 KB page from VirtualAlloc). Below, that page is
  Z.
- Checks 9–14 and 17 make an NPC move. That changes the picture.
- Below, Pi is the path follower of slot i: `r S+0xc91e0 8` gives P, and Pi = P + i × 0x12d0.

| # | Check | Commands | Expected result |
|---|---|---|---|
| 1 | Navmesh present | `setting get DrakeSystem 0x93 bool`; `setting get DrakeSystem 0xA1 bool`; `r 0x149f501b8 8` → M; `r M+0x10 24` → three pointers, the third (B, at +0x20) equal to one of the first two; `r B 8` → T; `r T+0x78 8` → F. Also `r 0x149f501b0 8`. | 1 and 1. M non-zero. T inside .rdata (0x147abd000–0x1491d2514). F inside .text (0x140001000–0x146a9f59f): the projection function. Zeros would mean no navmesh in this level, and route A cannot work there. |
| 2 | AI system and module arrays | `r 0x14a02bf10 8` → S; `r S+0xc91e0 8` → P; `r P 8`; `r P+0x12d0 8`; `r S+0xc9840 8`; `r S+0xc9240 8` | S and P non-zero. Both reads of P give 0x1487436a8 (the PathfollowingModule table). This confirms base and stride. |
| 3 | Map slots to soldiers | `r P 0x96800` (all 128 path followers, 616,448 bytes). For each slot i at offset i × 0x12d0: u32 +0x10 (agent id), u32 +0x2c and +0x30, byte +0x3ba, qword +0x420 (body). Then `r <body>+0x60 12` for each non-null body. Compare with the soldiers' positions (`actor soldiers`, or `r <soldier>+0x1420 12`). Check that the int32 at 0x14950db70 + 4 × agent id equals i (corrected below, section 'Checked against decompiled code'). | One enabled slot (+0x3ba = 1) per AI soldier (31 in the level tested on 2026-12-06), with positions equal within a few cm. The table maps each agent id back to its slot (corrected below, section 'Checked against decompiled code'). |
| 4 | An NPC that walks by itself | For its slot: `r Pi+0x2c 8` once a second for 10 s; `r Pi+0xe0 16`. | +0x30 non-zero while it moves and 0 when it stops. +0x2c grows when its brain re-plans. This gives the normal rhythm of brain orders. |
| 5 | Find the AI update call point | `find a0e2738401000000 4 8 private` → X (each hit is an object's +0x40). `vprobe add X 24`, wait 2 s, `vprobe list`. | One or two hits. Slot 17 (function 0x14237aca0) is called about 30 times a second, always on one thread. If there is no hit or slot 17 is silent, see open question 1. |
| 6 | A harmless call on that thread | For a walking NPC with active id A (check 4): `vcall X 17 0x14243c560 Pi A`; then `vcall X 17 0x14243c560 Pi 0`. | Values 2 and 0. Calls into the path follower work from there. |
| 7 | Navmesh projection (needs Z) | Write a query at Z: +0x00 the NPC's position plus 1.0 in y (four floats, w = 0); +0x10 sixteen 00 bytes; +0x20 sixteen ff bytes; +0x30 `0000004000000040` (a = b = 2.0, a guess); +0x38 the u16 at Pi+0x42c; +0x3a `00`; +0x3c `00000000`. Zero 0x18 bytes at Z+0x40. `vcall X 17 F B Z Z+0x40`, then `r Z+0x40 0x18`. | Byte +0x14 = 01, and the point about 1 m lower than the input, on the ground. If 00, try larger a and b. |
| 8 | Pick a target | Repeat check 7 for a point 5 m in front of the NPC. | A navmesh point G. |
| 9 | The gate: move an idle NPC (needs Z) | Request R = Z+0x100: zero 0x80 bytes, then R+0x10 = R+0x40, R+0x18 = R+0x50, R+0x20 = R+0x50, R+0x30 = R+0x40 (8-byte pointers); R+0x40 = G (four floats, w = 0); R+0x58 `00000000ffffffff`; R+0x60 `ffffffff`; R+0x64 `ffffffff`; R+0x68 `0000803f` (1.0); R+0x6c `03000000` (Walk); R+0x70 `0000003f` (0.5 m, a guess); R+0x74 `00` (replace); R+0x76 `01`; R+0x79 `01`. `vcall X 17 0x14243c2f0 Pi R` → N. Then `vcall X 17 0x14243c560 Pi N` a few times. | N non-zero and equal to the u32 at Pi+0x2c. Within a second the NPC walks to G with its normal walk and stops there. Status goes 1 or 2, then 3. Value 0 means the module is off or the list was rejected. Status 4 or 5 means no path. Status 2 with no movement means the brain or the locomotion is not following. A fault means the layout is wrong. |
| 10 | Does the brain take over? | After check 9: `r Pi+0x2c 4` every second for 20 s. | If it rises without our calls, the brain issues its own moves, and with mode 0 they replace ours. Then try the brain pause lead, or only use idle NPCs. |
| 11 | Speed and gait | Repeat check 9 with R+0x6c = 00 to 06. Sample the position 1 s apart. | Speed rises with the value; 6 (Sprint) is clearly fastest. Patrol (2) and the Investigate values may also change the pose; that needs the user's eyes. |
| 12 | RTS queue | Send a request with mode 0, then a second with R+0x74 = `01` (append). Then send one request with two points: R+0x10 = Z+0x200, R+0x18 = Z+0x220, R+0x20 = Z+0x220, two Vec4 at Z+0x200 and Z+0x210, R+0x30 left at R+0x40. | While the second waits: `r Pi+0xe0 16` shows end − begin = 0xa0, and its status is 1, then 2. Note whether the NPC stops between the two. The two-point request should go through the first point without stopping [inferred]. |
| 13 | Cancel | During a walk: `vcall X 17 0x14243c500 Pi N`. | The NPC stops; status 6 (aborted) (corrected below, section 'Checked against decompiled code'). |
| 14 | Repeatable paths | `setting set DrakeSystem 0xB1 bool 0`; run check 9 twice from the same start and log the position every 0.5 s; then `setting restore DrakeSystem 0xB1`. | The same path both times. |
| 15 | Waypoint entities in this level | `r 0x149a5afe8 8` (ServerDiceAIWaypointFollowerEntity class info 0x149a5af70 + 0x78) and `r 0x149a5aec8 8` (ServerDiceAIWaypointEntity 0x149a5ae50 + 0x78). A non-zero value is the link inside the first instance; instance = link − 0x98 [lead]. Then `r <instance> 0x100`. | Unknown. Zero may only mean the class keeps no instance list. If found, the waypoint's data shows speed, stance and wait values that name the fields. |
| 16 | Ray cast inputs (read only) | `r 0x1498806a8 8`; `r 0x1498806b0 8`; `r 0x149ad4ad0 8` → root of the preset map; walk the nodes with `r <node> 0x28` (+0x00 right, +0x08 left, +0x20 key, +0x24 index) to the key 0xb0b9bde0. | Both worlds non-zero. The Collision preset has an index. The cast itself needs plugin code (P1 in 3.5). |
| 17 | Transform writes (route B) | Pick an idle NPC. `w <soldier>+0x1420 <x y z as floats>` to 1 m away. Read it back after 0.1 s and 1 s. | It snaps back (the server or physics wins) or it stays. This tells whether route B needs a server-side write. |

## 5. Open questions

1. Is slot 17 of the object holding table 0x14873e2a0 called once per AI update, on the thread that
   updates the path followers? If the `find` misses, who owns that object? Its constructor is
   0x142383da0 and its destructor 0x1423841e0.
2. Does the NPC's brain replace a request made by the plugin? Can the brain be paused without also
   stopping the path follower? Leads: ActionFunction_PauseBrain, the "Pause" event to 0x1437AA230
   [lead].
3. What do the request fields +0x50, +0x58, +0x60, +0x64, +0x68, +0x70 and +0x75 to +0x79 mean? How
   does a scripted walk set end facing and stance (AIStanceType), and through which module?
4. Does a multi-point request pass its middle points without stopping? Does an appended request
   start without a stop?
5. Will the director's own actors have AI agents? If they are spawned as campaign AI characters,
   yes; if not, routes B and C apply.
6. Does DiceAISoldierLocomotion move the soldier through its input concepts or directly? Where does
   an AI soldier's input state live, and does the AI rewrite it every tick?
7. Does the AI follow the world's time scale (slow motion), and does it still update when the world
   is frozen?
8. Which realms do the two navmesh managers belong to (hashes 0x98be5555 and 0xbf0f9789)?
9. What are the projection's a and b (agent definition +0x50 and +0x4c): units and usual values?
10. What do ray cast arguments 3, 8, 10, 12 and 14, and result +0x00, mean?
11. What does a waypoint carry (speed, stance, wait, look-at)? Its field names are hashed, and the
    hash function is not known.
12. Can WarpTrajectoryDriver (motion warping) make an actor stop exactly on a mark, facing a chosen
    way?
13. What is the ML motion synthesis module (MotionSynth, onnxruntime) used for?
14. For route B: does a written soldier transform stick, and which side wins, server or client?

## 6. Sources

Static:

- Campaign executable, build 1.0.387.51411, research copy in `re\`. Read with Python and capstone
  (scripts not committed). Every address in this note is a virtual address in that file.
- Type records and names: `re\typemap.json` and `re\type_names.txt`, made by the scripts in
  `tools\research`.
- Settings field offsets: `re\settings_dump.txt`. Game values: the lead's live settings dump of
  2026-12-06 [dump].
- Earlier live findings of the project (free camera, soldier transform, Streamline constants,
  teleport and brain pause leads) [lead].

Web:

- Recast/Detour: https://github.com/recastnavigation/recastnavigation
- Detour navmesh magics 'DNAV' and 'DNMS':
  https://github.com/recastnavigation/recastnavigation/blob/main/Detour/Include/DetourNavMesh.h
- Detour tile-cache magic 'DTLR':
  https://github.com/recastnavigation/recastnavigation/blob/main/DetourTileCache/Include/DetourTileCacheBuilder.h
- Detour queries (findNearestPoly, findPath, and raycast, which "casts a 'walkability' ray along
  the surface of the navigation mesh"):
  https://github.com/recastnavigation/recastnavigation/blob/main/Detour/Include/DetourNavMeshQuery.h
- x64 calling convention (first four arguments in registers, the rest on the stack):
  https://learn.microsoft.com/en-us/cpp/build/x64-calling-convention
- Related notes in this folder: `web-frostbite-modding.md` (fun-bots drives bots by input along
  traces; Portal AI orders). Clip playback: the actors-animation report. Portal-style "AI move to":
  the modbuilder report.

## Checked against decompiled code (2026-12-07)

The functions the routes rest on were decompiled to Hex-Rays pseudocode, and 39 claims of this note
were checked against them. An independent reviewer then re-read the disassembly and tried to
overturn each verdict; it agreed on 38 and raised one (the debug-menu ray cast) from partly right
to confirmed. Result: 21 confirmed, 3 wrong and corrected, 14 partly right, 1 not settled
statically.

Six more claims, skipped by the first pass, were checked by the reviewer and hold (the rows "Also
checked"). Rows are [static] unless tagged. m is a path follower, S = `[0x14a02bf10]`, body =
`[m+0x420]`, and ctx is the per-slot context the AI update hands to each follower (row "Follower
update chain"). The first pass had the body +0x1f1 test the wrong way round; the rows give the
reviewer's reading, quoted from the code.

| Claim (short) | Verdict | What the code shows (with addresses) |
|---|---|---|
| requestMove's return value (2.4, section 1) | confirmed | Four gates return 0: m+0x3ba = 0 (0x14243c312); waypoints begin = end (0x14243c321–329); r+0x74 not 0 or 1 (0x14243c32b–336); the full check 0x14243df40 (0x14243c3a6), which fails on a full queue (4 waiting, or the queue's begin not at its inline room m+0x100). Then `inc dword [rdi+0x2c]` (0x14243c3af), and `mov eax,edi` (0x14243c4eb) returns the id zero-extended, so the `vcall` value is clean. To add to 2.4: a bad mode and a full queue also return 0. |
| Mode 0 replaces, mode 1 appends; click and shift-click (2.4, section 1, route A step 3, check 10) | partly right | Mode 0 always clears the queue (call 0x14243e060 at 0x14243c359). It sets the abort flag m+0x3b8 only when the registry entry exists and the definition's byte +0x54 is 0 (0x14243c365–398). Mode 1 jumps straight to 0x14243c39f. The abort acts at once while the path is pending (reset at 0x14243a5fb–604). While following, it acts at once when body+0x1ef = 0, or when body+0x1f0 and body+0x1f1 are both set; otherwise it waits. Code at 0x14243b8c2–8df: `cmp byte [rax+0x1ef],0; je abort`, `cmp byte [rax+0x1f0],0; je defer`, `cmp byte [rax+0x1f1],0; jne abort` (rax = body). Click = mode 0 and shift-click = mode 1 is a UI choice, not code. |
| cancel (2.4) | confirmed | 0x14243c500: when id = [m+0x30] it does `mov byte [m+0x3b8],1`; otherwise it erases the queued entry through 0x14243df80. While following, the stop waits on the same body test as mode 0 (row above). No finished entry is pushed, so a cancelled id reads 0 afterwards. |
| status returns 0, 1 or 2 (2.4; checks 6, 9, 13) | confirmed | 0x14243c560 matches 2.4, but it returns in AL only (`mov al,2`, `mov al,1`, `xor al,al`); the rest of rax is left as it was, for example an iterator pointer. The plugin's `vcall` reply shows the full rax (`TableCall` in `src/plugin/commands.cpp`), so read only its low byte. |
| Statuses 3 to 7 come from the follower (2.4 status table) | partly right | The follower pushes only three finished entries: 0x14243cc70 writes 0x203 (status 3, countdown 2), 0x14243cc10 writes 0x204 (status 4), 0x14243ce10 writes 0x205 (status 5). A scan of 0x142400000–0x142460000 for writes to +0x388 finds only these, the constructor (0x142439bd5) and the aging (0x14243a5a2), which counts each entry down once per update. The reset pushes nothing. 6 and 7 appear only in the move-to action's switch (jump table 0x1414fcf4c: 0 "Unknown Reason"; 1, 2 and 7 running; 3 the success check; 4 "Unreachable"; 5 "Pathfollow Failed"; 6 "Aborted"). The action sets 6 itself (0x1414fc903). |
| start: projection, then path request (2.2, 2.4) | confirmed | No body gives status 5 (0x14243c5e1–5f7, through 0x14243ce10). Gates: def+0x55 (0x14243c62d) and [req+0x50] = 0 (0x14243c633). a = def+0x50 and b = def+0x4c on the stack, layer m+0x42c, manager `[0x149f501b8]`, projection call at 0x14243c666. The path query is built at 0x14243c670–774 and requested at 0x14243c787; m+0x28 = 1 (0x14243c7d4). Only caller: the idle state (0x14243b5fb), with req = m+0x40. Two notes: the start uses the projected point without testing the projection's result (0x14243c66b). The registry result is dereferenced without a null test (0x14243c624/629); low risk, because 0x14243d2b0 runs first and leaves no body when the entry is missing, so the request fails with status 5 before that point. |
| Queue, follower fields, module table, slot 17, requestMove callers (2.3, 2.4) | confirmed | Queue push at 0x14243c442–48b. The module constructor points +0xe0/+0xe8 at this+0x100 (inline room for 4 entries) and +0xf0 at this+0x380. 0x1424212f0 copies src +0/+8 (the shared pointer), the vector at +0x10/+0x18, then +0x50..+0x79; 0x142376ba0 allocates through [0x1491ee5b8] with dst+0x28 as the allocator. m+0x3ba = ([[ctx]+0x279] = 0) on every update (0x14243a51b–52b); m+0x20 = ctx (0x14243a514); the future at +0x3c0 is read at 0x14243b8e5, the u16 layer at +0x42c at 0x14243c64b. Table 0x1487436a8: 0x142439b30 (`lea rax,[0x14950bfd0]; ret`), 0x142439ff0, 0x1404f4e30, 0x1406364c0, 0x1404e97a0. 0x14237aca0 matches 2.3; its pointer is at 0x14873e328 = 0x14873e2a0 + 17 × 8. The requestMove callers in 2.4 are call sites + 1; the calls are at 0x1414fcaa2, 0x1414fcd6b, 0x142388954, 0x142389948, 0x142496676 and 0x14249be5d. |
| Move request layout (2.5) | partly right | The same defaults are written in requestMove (0x14243c3d5–429), in the move-to action (0x1414fc9d4–a2d, 0x1414fcc97–cf6) and in the reset. Fixes: the real default of +0x58 is -1 in both dwords; the "Default" column shows what the action sends (low dword = data+0x64 with bit 0 cleared, high dword -1). +0x70 is not copied from data+0x38: the action calls slot 5 of the object at [data+0x38] and stores the float it returns. The blank defaults are +0x70 = 0, +0x75 = 0 and +0x77 = 0. The rest of the mapping holds: +0x50 from data+0x5c, +0x60 from +0x58, +0x64 from +0x60, the qword at +0x68 from +0x50 (so +0x6c from +0x54), +0x75 from +0x6b, +0x76 from +0x6a, +0x79 from +0x6c, and +0x74 = 0. The meanings stay [inferred]: no reader of +0x68..+0x76 was found in 0x14243a000–0x14243f000. |
| Module arrays (2.3; check 2) | confirmed | Init stores at 0x142398da1–ddd (base [S+0xc91c0], stride [S+0xc91bc] = 0x12d0, then [S+0xc91e0] = [S+0xc91c0] at 0x142398ddd), 0x142398ecd–f09 and 0x14239a18d–1c9. Type sizes 4816, 368 and 104 bytes. Only constructed slots hold live modules, and the module destructor 0x14243a030 writes the same table pointer, so a dead slot can look valid: check 2's "both reads of P give 0x1487436a8" holds for constructed slots only. Tell live slots by the slot bitset at S+8/S+0x10. |
| Path follower +0x10 is the agent id (2.3, 2.4; check 3) | wrong | The offset is right, but +0x10 holds the AI slot (0..0x7f), not a separate agent id. Agent creation allocates the slot (0x14239b530 calls 0x1423a6190), stores it (`mov [r14],slot` at 0x14239b53f) and passes &slot to the module constructor 0x142439b40 (0x14239bb44–53, its only caller), which writes `[rcx+0x10] = [rdx]` (0x142439b59). |
| Table 0x14950db70 maps agent id to slot (2.3; route A step 1) | partly right | It maps a handle index to the slot. Its writer is 0x1424978d0, which no code calls directly; a pointer to it sits at 0x148747108. It fills 256 entries with -1 (from 0x148a63040). Then, for each live slot, it finds a component X of the slot's entity (0x1423fc300, by ClassInfo 0x14934b060 through [entity+0x68]) and takes h = [X+0x48]. When the high 32 bits of h are not -1 and its low 16 bits not 0xffff, it writes the slot into the entry indexed by the high 32 bits (0x1424979e3). Entries are removed at 0x14239e494–4b6. The readers (0x142386f14, 0x142387caa, 0x142496302) index it with the first u32 of an ECS context struct. Path follower +0x10 and the control component's +0x50 already hold the slot, so neither is an index into this table. |
| Soldier to agent id through +0x50 (2.3; route A step 1) | partly right | The lookup is right (move-to action, 0x1414fc830–894): an is-a cast (0x1414ff430) on ClassInfo 0x149967ba0 (ServerBFSoldierEntity), then [soldier+0x1700]; otherwise 0x1412c6610 searches the components at [obj+0x68] by the id range of ClassInfo 0x149507ef0. Then it reads +0x50, compares it with 0x7f and multiplies by 0x12d0. The value at +0x50 is the slot itself: agent creation writes [rbx+0x50] = slot (0x142379842–88e, 0x142379b03–b4b). |
| Agent registry 0x1423cc720 (2.3) | partly right | The key is the slot (movsxd; bucket = key mod [rcx+0x20], buckets at [rcx+0x18]; node +0 key, +8 value, +0x10 next, with an end-sentinel check). It uses [S + 0x20 + key × 0x168] + 0xc0 (through 0x140def7f0), then tail-jumps to 0x1423cc540, which scans the 0x28-byte entries of [value+0x20]. The definition also holds byte +0x54, the gate for the mode-0 abort. |
| Body at m+0x420: position +0x60, radius +0x190; match slots by position (2.4; route A step 1; check 3) | partly right | body+0x60 = [ctx]+0x70 is written only while following (0x14243baf6–bb01), so it is stale for an idle NPC. 0x14243d2b0 selects an existing body; it does not create one. It finds it by a 16-byte GUID in a map at m+0x3e0 (node+0x30), caches the GUID at m+0x410, sets m+0x428, m+0x42c, body+0x78 and body+0x80, and stores m+0x420 (0x14243d513). When the body changes, it calls the old body's vtbl+0x38 and, if the state is not 0, fails the request with status 5. The move-to "stopped short" test is abs(dy) ≤ 2.0 (0x148a58c48) and a horizontal distance below body+0x190 + 0.25, so +0x190 behaves like an arrival radius [inferred]. Match slots to soldiers through the agent record (S + 0x20 + slot × 0x168, entity at +0x10) or the AI position ([S+0xc9150] + slot × 0x2a0 + 0x70). |
| Follower update chain under slot 17 (2.3) | partly right | The followers are updated by a slot-bitset loop in 0x14239e560 (0x14239eb90–ec33, reached from 0x14237d0f0), which builds a per-slot context and calls 0x14243a4f0. Context: +0 [S+0xc9150] + slot × 0x2a0 (the AI record: +0x70 position; the follower is on only while +0x279 = 0), +8 [S+0xc9930] + slot × 0x1c, +0x10 [S+0xc9870] + slot × 0x30, +0x18 [S+0xc9510] + slot × 0x10, +0x20 [S+0xc91b0] + slot × 0x60, +0x28 [S+0xc9570] + slot × 0x40, +0x30 [S+0xc9330] + slot × 0x120, +0x38 [S+0xc9210] + slot × 0x180. The chain 0x142438220 (called at 0x14239eb01 with [S+0xc9900]) → 0x142438d80 → 0x142438f60 is an AI teleport path: 0x142438f60 sets the abort flag, clears the queue (0x1424393f3, 0x142439401) and calls slot 128 (+0x400) of [r12]'s table (0x14243942a), the server soldier's teleport slot in the project notes [lead]. |
| 0x142383da0 constructor, 0x1423841e0 destructor (2.3; open question 1) | partly right | 0x142383da0 is a factory, and itself slot 2 of 0x14873e2a0 (stored at 0x14873e2b0). It allocates 0x130 bytes and writes table pointers at +0 (0x14873e930), +0x38 (0x14873eb08), +0x40 (0x14873e2a0, at 0x142383f57), +0x48 (0x14873e100), +0x80 (0x14873e0f8) and +0x90 (0x14873e120). Only 0x142383f34 and 0x1423841f1 reference 0x14873e2a0. 0x1423841e0 is the destructor of the sub-object at +0x40: it sets [this] back to 0x14873e2a0. Slot 0 (0x142384760) frees 0xd0 bytes. |
| A slot-17 probe is the call point, on the AI's thread (section 1; route A step 2; check 5; open question 1) | not settled statically | 0x14237cdd0 needs the thread's TLS realm hash to be 0xbf0f9789 or 0x98be5555 on entry (0x14237ceca–cfd), or it dereferences null at 0x14237cf02. So whoever calls slot 17 already runs in that realm. The realm swap at 0x14237d162–1e9 comes after the follower update (0x14237d0f0), so a probe and the followers see the same realm. How often slot 17 runs, on which thread, and whether it is called through the object's table (which a table probe needs) are left to check 5. |
| requestMove works on any agent slot (2.6) | partly right | It also needs a valid mode, room in the queue, a live slot, AI record +0x279 = 0 (else m+0x3ba = 0), a body at m+0x420 and a registry entry. It takes no lock, so it must not race the slot's own update. |
| Ray cast 0x142f8ec90 and its call counts, the walk mode, presets and their map, query systems, the debug menu (section 1, 2.9) | confirmed | Arguments 5–15 are read from rsp+0x170..0x1c0; argument 13's slot is reused at 0x142f8f07e. The lock at qs+0x9b8 is a shared (reader) count with a pause spin, released at 0x142f8f17c, so casts may run at the same time. 165 and 52 E8 calls; neither function is a jump target. Walk mode constants 500 (0x148a619c0), (0,1,0,0) (0x147cb0840) and 1.8 (0x148a58a70); FreeCamera slot 26 is called at 0x14365275b; GameView checks at 0x143652209, 0x14365221c and 0x143652222–24a, dispatch at 0x14365247d. All 11 preset hashes recomputed, each constant at its address; the event hashes in 2.2 and 2.6 match too. The map's key compare is signed (`jl` at 0x1436525a0); a miss calls 0x140718160 at 0x1436525db. The AI reads 0x1498806b0 16 times (for example 0x14237d529, 0x1423e25b3). The call at 0x140e49b5b passes "ServerDebugMenuInAim::updateWithBasicRaycast" (0x1485d6a18) as its debug name. |
| Ray cast arguments (2.9; open question 10) | partly right | The walk mode (0x1436526a3–716) passes argument 12 = 0.0 ([rbp+0x58]) and argument 14 = 0 ([rbp+0x5c]). The callee checks: arg 6 in [0, 10000] (0x148a59694); arg 7 ≠ 0; arg 9 a bit index into the enable bitmap [[qs+0x28]+0x1238]; arg 10 within ±10000; arg 11 a unit quaternion within 1.5e-5 (0x148a57bf8); arg 12 in [0, 10) (0x148a5920c); arg 14 < 256, and its bit 0x40 clears bit 0x20. Arg 12 becomes a rounded frame index from [[qs+0x28]+0x1b08], and index 0 takes a second lock at qs+0x9bc, so it is most likely a frame or time offset into a history [inferred]. Arg 15 is a list of 16-byte elements; the u32 at +8 of each is copied out. The query proper is the call to 0x142f5b100 at 0x142f8f14f. Arguments 3, 8, 10 and 14 stay open. |
| Ray cast result (2.9) | partly right | +0x00 is the query system itself (argument 1, written at 0x142f8f1ca); the +0x28 the debug menu reads is [qs+0x28], the scene the cast reads for its enable bitmap (+0x1238), frame counter (+0x1b08) and +0x1b94. +0x08 is the store. +0x10 is argument 3 (0x142f8f1be). +0x18 is always 0 on this path. +0x1c is the hit count. The cast fills 32 bytes at +0x28..+0x47. Cleanup at 0x143652761 and 0x143652778. |
| Settings (2.10; route A step 6; check 14) | confirmed | Offsets match `re\settings_dump.txt` (DrakeSystemSettings +0xb1 EnablePathVariation, DicePathfindingSettings +0x30 RunPathfindingOnJobs, the rest spot-checked). Values match the live dump `build\live\settings-level-full.txt`. That EnablePathVariation off gives repeatable takes stays [inferred] until check 14. |
| Also checked: projection 0x142607060 (2.2; check 7) | confirmed | With a null backend (mgr+0x20) it returns 0 and copies pos to out (0x142607069–087). The query is as in 2.2; +0x10 is sixteen zero bytes from 0x147cb0a30. Result +0x10 and +0x14 are zeroed before `call [rax+0x78]` (slot 15, 0x1426070fb). It returns `movzx eax, byte [R+0x14]` and copies R+0..0xf to out whatever the result, and nothing initialises R+0..0xf before the call. So a caller must test the returned byte. Check 7 zeroes the result first, so it is safe. |
| Also checked: active backend, the AI's projection call (2.2) | confirmed | 0x1426048ca–14260491b calls slot 13 (+0x68) on both backends (+0x10, +0x18), then sets +0x20 = [+0x18] when it is non-null and its byte +0x3d0 is set, else [+0x10]. The AI's call matches 2.2 (0x14243c62d–666). |
| Also checked: Detour magics (2.1) | confirmed | The addresses in 2.1 are those of the 32-bit immediates; the instructions start 2–4 bytes earlier: `cmp [rdx],DNAV` at 0x1428edd3d, `mov [rsp],DNAV` at 0x1428f0956, `mov [rax],DNMS` at 0x142916d2d, `cmp [rdi],DNMS` at 0x1429173f4, `cmp [rax],DTLR` at 0x1428ffcf6, `mov [rsp+0x70],DTLR` at 0x142959aeb, `cmp [rbx],DTLR` at 0x142959e93. Each value occurs in the file only there. |
| Also checked: waypoint handlers (2.6) | confirmed | Pause (0x14241ff20) sets bit 0x200 of [S+0xc9840] + slot × 0x170 + 0xa4 with `or`; Resume (0x14241fee0) clears it with `and` 0xfffffdff. Both act only when the follower entity's +0x80 (path id) is not -1. Start (0x14241ff60) reads the slot at 0x14241ff6a, tests bit 0x4 of +0xa4, then reads +0x38. Stop (0x14241fe90) calls 0x14234d030 on [0x14a02c048] and stores eax at +0x88. The slot is used without a range check (movsxd, then imul 0x170). |
| Also checked: speed and stance enums (2.7) | confirmed | 0x147152930 (`cmp ecx,6`, jump table 0x14715298c, 7 entries) gives the DesiredMoveSpeed values in 2.7. 0x1471361a0 gives AIStanceType 0 Invalid, 1 Stand, 2 Crouch, 3 Prone, and 4 Count. |
| Check 3: +0x10 is the agent id, and the table maps it back to i (section 4) | wrong | +0x10 is the slot (rows above), so expect Pi+0x10 = i. To test the table instead, read X+0x48 of the soldier's component with ClassInfo 0x14934b060 and check that the entry indexed by its high 32 bits holds i. Compare positions with the AI position, not body+0x60. |
| Check 5: one or two hits; slot 17 about 30 times a second on one thread (section 4) | partly right | Only the factory writes 0x14873e2a0 into a live object (the destructor writes it back during teardown), so a hit is the sub-object at +0x40, the right object for `vprobe`. Slot 3 (0x142384040) exchanges a global (`mov rax,[0x149857190]; mov [0x149857190],rcx`) and slot 4 clears it; no code reads it. So [0x149857190] is only a hint: it may be stale or 0, so accept it only if [value] = 0x14873e2a0. The call rate and the thread stay unknown. |
| Check 9: N = Pi+0x2c; status 1 or 2, then 3; 0 = module off or list rejected (section 4) | partly right | Read the status from the low byte of the reply. Status 3 can be read for about 3 updates (countdown 2, aged at the start of each update); after that the id reads 0, so 2 followed by 0 also means done. A target within 0.25 m (3D distance from the AI position to the last waypoint, 0x148a58128) succeeds at once. A return of 0 also means a bad mode or a full queue. Write R+0x58 = `ffffffffffffffff` (or `feffffffffffffff`, as the action does), not `00000000ffffffff`. The start copies that qword into the path query at Q+0x60 (0x14243c721–725), and the game never sends a 0 low dword. If it is an include mask, a 0 may fail every path with status 4 [inferred]. |
| Check 13: the NPC stops and the status reads 6 (section 4) | wrong | A cancel pushes no finished entry, so expect status 0 afterwards; 6 belongs to the move-to action only. The stop is deferred while body+0x1ef is set and either +0x1f0 or +0x1f1 is clear. |

### What this changes for the routes

- **Route A, step 1.** The AI control component's +0x50 (`[soldier+0x1700]+0x50` for a
  ServerBFSoldierEntity) and path follower +0x10 are both the slot. Do not pass them through the
  table at 0x14950db70. Match by position through the AI position or the agent record (S + 0x20 +
  slot × 0x168: +0x10 the entity, +0x18 the ServerAIControlComponent), not body+0x60. Tell live
  slots by the slot bitset at S+8/S+0x10.
- **Route A, step 3.** A click (mode 0) always empties the queue, but stops the walk in progress
  only when the agent definition's byte +0x54 is 0, and the stop may wait on the body (+0x1ef,
  +0x1f0, +0x1f1). A shift-click (mode 1) can chain without a stop [static]: on success 0x14243cc70
  takes the next queued request and adopts the path prepared at m+0x3d0, and if that path is ready
  (state 2) it follows it at once (0x14243c820, then 0x14243b680). How the next path gets prepared
  (0x14243bd50, 0x14243ce80) is not traced; check 12 settles it. The queue holds 4: a fifth
  request returns 0, and a re-path (future state 3, 0x14243b9ef–ba6b) with 4 waiting drops the
  active request with no status (0x14243ba1e → 0x14243ba68).
- **Route A, step 4.** The follower reports only 3, 4 and 5, each for about 3 updates; after that,
  and after a cancel or a drop, the id reads 0. So the film keeps its own record of what it sent.
  A walking flag that needs no call: the per-slot output record [S+0xc9210] + slot × 0x180
  (ctx+0x38), written every update. Its byte +9 is set in state 2 (following [inferred]); +0x80 is
  the last waypoint, with a valid byte at +0x90.
- **Route A, risk.** requestMove takes no lock, so it is called only from inside the AI update,
  never from a plugin thread. The TLS realm is not an extra risk: a slot-17 probe runs in the same
  realm as the followers. The start does not test the navmesh projection's result (0x14243c66b),
  and a failed projection can hand on an uninitialised point; the plugin should project each mark
  itself and send only points that passed [inferred].
- **Route B and the teleport lead.** 0x142438f60 is the AI's own teleport path: it aborts the walk
  and clears the queue before it calls entity slot 128 (0x14243942a). A director teleport of an AI
  soldier should cancel its walk the same way [inferred]. The object in r12 and the call's
  arguments are not traced yet.
- **Picking (P1).** Pass argument 12 = 0.0 and argument 14 = 0, as the walk mode does; the cast
  checks the range of arguments 6, 10, 11, 12 and 14. Casts may run side by side (reader lock).
- **Live checks.** Check 2: a dead slot can show the table pointer too. Check 3: expect Pi+0x10 =
  i. Check 5: try [0x149857190] before the search. Checks 6, 9 and 13: keep only the low byte of a
  status. Check 9: R+0x58 all ff. Check 13: expect status 0, and maybe a late stop.
