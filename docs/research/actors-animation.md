# Actors, part 2: making a soldier play any animation

Research note for BF6 Director, written 2026-12-06. It covers the campaign executable, build
1.0.387.51411.

**Method.** I read the executable statically, using capstone over the functions listed in
`.pdata` and scanning strings and pointers. This pass had no access to the running game.
Facts from earlier live sessions are marked [live].

Other notes cover spawning actors, ModBuilder and actor paths. This one covers only how an
actor plays animation.

**Evidence tags**

- **[static]**: read from the executable at the given virtual address. The image base is
  0x140000000. The executable is not relocated, so these are also its run-time addresses.
- **[live]**: measured in the running game in an earlier session.
- **[web]**: from the given URL.
- **[inferred]**: my reading of the evidence. It is not proven.
- **[unknown]**: not known yet.

## 1. Question and short answer

**Question.** Can the director make a soldier play any of the game's animations from its own
timeline? It has to be smooth, scrubbable and pausable, and exact to the frame for
frame-by-frame renders.

**Short answer.**

- **Very likely yes.** The engine can already put a clip on a character from a timeline. It
  drives the clip from an absolute time, not a running clock, which is what a director needs.
  [static]
- **How the engine does it.** A timeline's ANT control track owns a small block of data,
  called the *owner block* here. Each tick, the track writes the timeline's current time into
  that block, in seconds.
  - An `FBProxyController` reads that time and converts it to ANT ticks (60 a second).
  - It evaluates its list of clip entries at exactly that time, going backward as well as
    forward. Each entry has its own weight curve.
  - The track plugs the controller into a *proxy variable* of the character's ANT graph. It
    keeps the previous controller so it can put it back. [static]
- **Most promising route (R1): drive that timeline proxy.** It takes three steps:
  1. Watch an active one in a level, read-only.
  2. Stop its track's feed and write the time ourselves. This is the scrub test.
  3. Build our own owner block and controller for a director actor.
- **Fallback for "play this now" (R2): a MotionMachine external state.** This is how the AI
  plays scripted one-shots. It runs on its own clock, so it does not scrub. [static, inferred]
- **Confidence.**
  - High that the mechanism exists and reads an absolute time. [static]
  - Medium that the plugin can drive a level's own cinematic character this way.
  - Low to medium that we can build and plug our own proxy on any soldier without crashes.
    This holds until the live checks in section 4 are done.

**The six questions in brief**

| Question | Answer |
|---|---|
| 1. Animation runtime | **Gameplay:** MotionMachine controllers inside each character's ANT graph (layers, external-state slots and channels). **Cinematics:** timelines whose ANT tracks plug an FBProxyController into a proxy variable of the graph. Criterion sequences also drive scripted scenes by writing MotionMachine channels. [static] |
| 2. Routes to an arbitrary clip | 1. R1, timeline proxy. 2. R2, external state. 3. R3, clip-data swap (a test aid). 4. R4, graph channels and requests (locomotion only). 5. R5, final-pose override (last resort). See section 3. |
| 3. Length, root motion, blends | **Length:** a clip carries its frame rate, and a DCT clip its frame count [live]. Every codec also has TrimOffset, TrimmedDuration and EndFrame fields [static]; their offsets must be read live. **Root motion:** DeltaTrajectory channels [static]. **Blends:** a weight curve for each timeline entry, plus Override, Additive and Subtractive layers. Blend times are seconds × 60. [static] |
| 4. Skeletons | Each animation asset carries a ChannelToDofAsset and a DofSetList, which map its channels onto a rig. [static] A soldier has two ANT animatables, for the 1P arms and the 3P body. [live, static] A 3P clip should fit every character on the same rig. [inferred] |
| 5. Hold a pose, set the time, time scale per entity | In R1 the time is ours. Writing the same time holds the pose, and any time can be set directly. [static] No time scale per entity was found. [unknown] ANT has TimeScale, SpeedScale and PlaybackRate controllers, but they are nodes in a graph asset. [static] |
| 6. `SimulationTime.TimeScale = 0` | Soldiers stop dead. [live] Their animation very probably stops too, since the graph's time step is scaled. [inferred] Scrubbing in a frozen world needs the pose to be evaluated even when the time step is 0. Whether that happens is [unknown]: see live checks 5 to 8. |

**How this serves the user's plan**

- **Any NPC doing any animation.** R1 can carry any clip that fits the target's rig.
- **Walking on a queued path, with smooth transitions.** The game's own locomotion and AI is
  the natural driver (R4, and the actor-paths note). R1's per-entry blend curves cover
  hand-placed clips.
- **Record mode.** The engine has its own sequence recorder and recording tracks (2.4). They
  are a lead, not explored here.
- **Customizable weapons.** Not covered here.

## 2. What the engine has

### 2.1 The layers

```
Soldier (ClientSoldierEntity, 0x1850 bytes)
 |- +0x1230, +0x1300  ANT animatable entities [live]: 1P arms and 3P body
 |     \- ANT graph of controllers -> pose -> skinning
 |          |- MotionMachine controllers (gameplay): layers, external-state slots, channels
 |          \- proxy variables, filled from outside
 |- Timeline (TimelineEntity) -> ANT control track -> FBProxyController in a proxy variable
 \- Criterion sequence -> MotionMachine channels (scripted scenes)
```

ANT is EA's animation middleware. Battlefield 3 already used it in Frostbite. [web] In this
build it runs on the client only: `GameAnimation.ClientEnable` is true and `ServerEnable` is
false. [live] So nothing on the server side should fight a pose that the client sets.
[inferred] (corrected below, section 'Checked against decompiled code')

### 2.2 Animatable classes

| Class | Size | Vtable | Notes |
|---|---|---|---|
| Animatable (ANT core) | 0x1A0 | 0x148586768 | ClassInfo 0x149235CC0, record 0x14AD5E5A0 [static] |
| AntAnimatableEntity | 0x860 | 0x14885FBC8 | ClassInfo 0x149ABB460 [static] |
| GameAnimatable | 0x7F0 | 0x14885FE68 | ClassInfo 0x1495EF300 [static] |
| ClientAntAnimatableEntity | 0x9E0 | 0x148844670 | 51 slots, ClassInfo 0x149AA87B0 [static] |
| ServerAntAnimatableEntity | 0x920 | 0x1488442E0 | [static] |
| ClientSubStepAntAnimatableEntity | 0x560 | 0x1485C2F60 | [static] |
| ClientDiceAntAnimatableEntity | (0xD8 in its type record) | 0x1485C31B8 | [static] |
| SharedAnimationManager | 0x260 | 0x1488476F0 | [static] |
| SceneOpMatrix (ANT job scheduler) | 0xE8 | 0x148586740 | [static] |

- **The soldier.** ClientSoldierEntity has vtable 0x1489AF7C8, ClassInfo 0x149AE3B00 and
  constructor 0x1450893C0. [static]
- **Its base class.** ClientCharacterEntity's constructor (0x140D02BF0) clears +0x12F8,
  +0x1300, +0x1308 and +0x1310, so the animatable pointers are filled in later. [static]
- **1P and 3P.** The strings "Owner1pAntAnimatableEntity" (0x14863CD08) and
  "Owner3pAntAnimatableEntity" (0x14863CCD8) show the split. [static] They have no code
  references.

### 2.3 The cinematic path: timeline ANT tracks

**Track classes** [static]

| Class | Size | Vtable |
|---|---|---|
| TimelineEntity | 0x528 | 0x1489E1260 |
| ANTControlTrack (abstract; slots 21, 22, 24, 25 are pure) | 0x1C0 | 0x1489DC858 |
| ClientANTControlTrack | 0x1C8 | 0x1489DBCB0 |
| ClientAnimationPoseTrack | 0x320 | 0x1489DBDC8 |
| AnimationPoseLayerTrack | 0xC0 | 0x1489DCE10 |
| ANTEvalTrack | 0x88 | 0x1489DC968 |
| ANTBoneTrack / ANTBoneAnimationTrack | 0x250 / 0x68 | 0x1489DC078 / 0x1489DBEF0 |
| ANTFloatTrack | | 0x1489DC4A0 |
| ProxyAnimatableEntityTrack | 0xA8 | 0x1489DA160 |
| FbClipAssetTrack / FbClipAssetLayer | 0xA8 / 0x78 | 0x1488C37E0 / 0x1488C3338 |
| SequencePlaybackTrack | 0xB0 | 0x148725398 |
| ExternalTimeTrack | | 0x1489E5F88 |
| DiceAnimationRecordingTrack | 0x90 | 0x1485B6890 |

#### How a track plugs a clip in

This happens on activation, in `0x1453C3510`. [static]

1. **Find the target.** `0x1453C3EE0` resolves the track's target X. The kind of target is
   chosen by a type GUID at track data +0x68. `[X+0x08]` is an ANT instance, with a variable
   table at +0x48.
2. **Fill the owner block** at track +0x78 from the track's data (`0x1453DBAB0`).
3. **Get the controller's inputs** by reading a variable of the instance. The variable is
   named by the static descriptor object at `0x149756CC0` (vtable 0x1485296F0, type id
   0x1591603C).
4. **Make the controller.**
   - `0x1408C77F0` takes 0xF0 bytes from the ANT allocator, under the tag
     "FBProxyController".
   - `0x1408BF6D0(controller, owner block, inputs)` constructs it.
   - The track stores it at track +0x160. It is reference counted at +0x08 and released
     through vtable +0x20.
5. **Plug it in.**
   - A second descriptor, at `0x1497571D0` (vtable 0x14852C2B8, type id 0x3E933205), names
     the *proxy variable* of the target's instance.
   - The variable's value object holds the current controller at +0x10.
   - The track keeps that controller at track +0x168 and writes its own in its place.

The two descriptors are static objects, so every ANT control track uses the same proxy
variable. [static] So any graph that has that variable can probably be driven from a
timeline. [inferred]

#### Looking up a variable on an instance

The lookup is `0x14058D930`, called from descriptor vtable +0x98, `0x14058CE00`. [static]

- **The key.** The descriptor's dword at +0x28 packs two numbers:
  - a table index, in the low 12 bits;
  - a byte offset, in the next 11 bits.
- **The block.** `block = [instance + 0x60 + index * 8]`. That is the table at +0x48, plus
  0x18.
- **The value.** It is at `block + offset`, if bit `offset` is set in the bit array at
  `block + 0x71C`.
- **The fallback.** Otherwise a slow path, `0x1408821B0`, looks it up.

So the proxy variable of a soldier can be found with plain memory reads (live check 4).

#### The time feed, every tick

Track vtable slot 8 (+0x40, `0x1453C2C80`) calls `0x1453C3070`. Both are [static].

- **It asks the track's time source**, `[track+0x18]`:
  - vtable +0xB0 returns the range: start, end, and a mode at +0x18;
  - vtable +0xC8 returns the current time.
- **It writes three values:**
  - the time to track +0x14C (block +0xD4), at 0x1453C30DF;
  - the start to +0x13C (block +0xC4);
  - the end to +0x140 (block +0xC8).
- **It updates the flags byte** at +0x154 (block +0xDC), at 0x1453C318C. It sets 0x04 for
  mode 1 and 0x08 for mode 2, and clears 0x02 and 0x10.
- **With no controller** at +0x160 but an object at +0x170, it writes the time to that
  object's +0xD4 and +0x2B0 instead.
  - That object has the same block layout (see `0x1453C31C0`). [static]
  - It is another, larger owner type, at least 0x2C8 bytes. [inferred]

#### The owner block (ClientANTControlTrack +0x78)

| Block | Track | Meaning | Evidence |
|---|---|---|---|
| +0x00 | +0x78 | Table of 0x18-byte items, picked by entry +0x54. The first dword is a kind; 1 and 2 are handled. | [static] 0x1408C0B0F; meaning [inferred] |
| +0x20 | +0x98 | Pointer to the clip entries, 0x68 bytes each. | [static] 0x1408C0923 |
| +0x40 / +0x48 | +0xB8 / +0xC0 | Vector of 0x20-byte weight-curve records, keyed by entry index. | [static] 0x1408C0A66 |
| +0x60, +0x80 | +0xD8, +0xF8 | Curve data passed to the weight function `0x1408BF480`. | [static] 0x1408C0B84 |
| +0xC4 | +0x13C | Range start, in seconds. | [static] 0x1453C30EA |
| +0xC8 | +0x140 | Range end, in seconds. | [static] 0x1453C30F3 |
| +0xD4 | +0x14C | **Current time, in seconds.** | [static] written 0x1453C30DF, read 0x1408C23AE |
| +0xD8 | +0x150 | State. At 2, the controller answers queries with 0. | [static] 0x1408C1982 |
| +0xDC | +0x154 | Flags: 0x01 no phase; 0x02 free-run (time = previous + time step); 0x04, 0x08 track mode; 0x10 no event window; 0x20 skip update; 0x80 read by the track after each tick. | [static] 0x1408C0765, 0x1408C23A3, 0x1408C23C7, 0x1408C22F3, 0x1453C31EB; names [inferred] |
| +0xDD | +0x155 | 0x01: restart at range start and clear every active entry. | [static] 0x1408C23DC |
| +0xE0 | +0x158 | Back pointer to the controller, set by its init `0x1408BF800` (corrected below, section 'Checked against decompiled code'). | [static] |
| | +0x160 | The FBProxyController. | [static] 0x1453C36D0 |
| | +0x168 | The controller that was in the proxy before. | [static] 0x1453C3722 |
| | +0x170 | Alternative target with the same block layout. | [static] 0x1453C30FB |

**Clip entry** (0x68 bytes; [static], meanings [inferred])

| Offset | Meaning |
|---|---|
| +0x38 | Start, in seconds (0x1408C0939) |
| +0x3C | Length, in seconds (0x1408C09A6) |
| +0x54 | Index into block +0x00 (0x1408C0B0F) |
| +0x58 | Mode (0x1408C0943) |
| +0x5C | Type; types 1 and 2 take a special path (0x1408C099F) |

#### FBProxyController (0xF0 bytes)

| Offset | Meaning | Evidence |
|---|---|---|
| +0x00 | Vtable 0x14856E948. Slot 11 (+0x58) is the update, `0x1408C0730`. | [static] pointer at 0x14856E9A0 |
| +0x10 | Vtable 0x14856E920 | [static] |
| +0x30 to +0x40 | References to the controller's inputs | [static] |
| +0x50 | Vtable 0x14856E9E8, a query interface. It forwards to the first active entry using interface hash 0x317458A7 (0x1408C1800, 0x1408C18E0, 0x1408C1960). | [static] |
| +0x60 | Owner block | [static] |
| +0x88 | One "active" byte per entry | [static] |
| +0x94 | Previous time, in ticks | [static] 0x1408C237A |
| +0xA0 | Entry count | [static] |
| +0xAC | Time offset, in seconds, subtracted from the block time | [static] 0x1408C23B6 |
| +0xB0 / +0xB4 | Current / previous time, in seconds | [static] 0x1408C088C |
| +0xB8, +0xC8 | One object and one controller per entry | [static] |
| +0x18 to +0x24 | Phase within the range, ticks since the start, range length in ticks, and the remaining fraction | [static] 0x1408C22C0 |

**How the time is worked out** (`0x1408C2370`) [static]

- **Flag 0x02 set:** the controller runs free: time = previous + time step.
- **Otherwise:** time = (block time − controller +0xAC) × 60, in ticks.
- **Flag 0x10:** previous = current, so no event window.
- **Block +0xDD bit 0x01:** restart at the range start.

So when a track feeds it, the controller never accumulates time. The same block time gives
the same clip time. [static]

**What the update does** (`0x1408C0730`) [static]

1. It compares each entry's span, [start, start + length], with the window [previous,
   current]. A flag records whether time went forward or backward, so it works both ways.
2. It activates entries with `0x1408C1C40`.
3. It weights each entry with `0x1408BF480`; the default weight is 1.0.

**One more creator** [static]

The `AntEvalHelper` constructor, `0x1453D9770`, also builds an FBProxyController. It belongs
to an EvaluationHelper of 0x858 bytes (vtable 0x148844B90), made by `0x1453DB460`. It is
another place that evaluates a graph through a proxy. [inferred]

#### Timeline events

TimelineEntity's vtable slot 5 (+0x28) is the event handler, `0x145401CB0`. [static]

| Event (djb2-xor hash) | What it does |
|---|---|
| Play 0x7C8AA301 | Calls sub-object (+0x40) vtable +0x80 |
| Pause 0x0DD8DDF7 | Calls +0x88 |
| Stop 0x7C89BB7D | Calls +0x90, or sets a stop state with FLT_MAX (`0x145422540`) |
| 0xCA6BDD65, 0xF3ED3123 | Handled; names [unknown] |
| Any other | Forwarded to the tracks (`0x145409E50`) |

- **Guard.** The handler runs only when byte +0x28 bit 0x08 is set and byte +0xB0 is not 0.
- **No seek event.** No Seek (0x7C89FA7D) or SetTime (0xA4259012) compare was found in the
  timeline code (0x1453F0000 to 0x145420000). [static] To drive a level timeline's time, use
  the time source or the ExternalTimeTrack instead. [inferred]

### 2.4 Criterion sequences and the recorder

**Criterion sequences.** A SequenceContainerAsset (string 0x14857ADC0) is played by
SequenceContainer entities. Its characters write MotionMachine channels. [static]

| Class | Size | Vtable |
|---|---|---|
| ClientSequenceContainerSpawnEntity | | 0x1487244F0 |
| ClientSequenceContainerControllerEntity | | 0x148724940 |
| ClientSequenceCharacterEntity | 0x1E0 | 0x148724BA0 |
| CommonSequenceCharacterMMChannelWriter | 0x20 | 0x148725738 |
| SequenceManagerProxyEntity | | 0x148725280 |

A timeline plays a sequence through SequencePlaybackTrack.

**The recorder.** The engine records motion-machine output and plays it back:

- CriterionSequenceRecorder (string 0x148723090);
- SequenceRecordingPlayback (0xD30 bytes, vtable 0x148723498);
- MotionMachineSequenceRecorderTrack (0x148723600);
- ClientSequenceRecorderGhost (0x148723818);
- SequenceRecorderInterfaceEntity (0x1487234E0).

The recorder's states are Disabled, Enabled, PickSequence, Loading, Playback, ReadyToRecord,
Recording and Saving (strings at 0x1487238E0 to 0x1487239D0). [static] How it is driven is
[unknown]. It is a lead for record mode and for capturing an NPC's performance to scrub
later.

### 2.5 The gameplay path: MotionMachine and external states

**MotionMachine classes** [static]

| Class | Size | Vtable |
|---|---|---|
| ClientMotionMachineComponent | 0xB410 | 0x1488B4060 (ClassInfo 0x149637740) |
| PlayMotionMachineExternalStateEntity | 0x210 | 0x1488B2298 |
| ClientMotionMachineRequestEntity | 0x190 | 0x1488B2BE0 |
| MotionMachineProxyBankEntity | 0x50 | 0x1488B2368 |
| MotionMachineControllableTrack | 0x210 | 0x1488B6F70 |
| MotionMachineControllerTrack | | 0x1488B61D0 |
| ClientMotionMachineRootMotionTrack | | 0x1488B64F8 |
| ClientMotionMachineRecordingTrack | | 0x1488B6930 |
| ClientFbProxyControllerEntity | 0x11A0 | 0x148843F58 |
| ClientProxyBankEntity | | 0x148844070 |
| ClientWriteAntGameStateEntity | | 0x1488449D0 |
| ClientAntEventEntity | | 0x148844808 |

**External states.** The relevant strings are MotionMachineExternalStateController
(0x148533280), MotionMachineExternalStateSlotAsset (0x148533BC8) and
MotionMachineExternalStateControllerAsset (0x148533BF0). States update in four passes:
PreSim, PostSim, PrePres and PostPres (strings at 0x1488B9478 to 0x1488B98A8). [static]

**The GOAP action that plays a state** (`0x141519770`) [static]

- **Its fields.** The action holds the state asset at +0x90, the slot byte at +0x7D and the
  parameters at +0x30.
- **How it reaches the animation side.** It calls soldier vtable +0x58 to get the
  controllable, then controllable vtable +0x18 to get what is called the *animatable* here.
- **The animatable's vtable** has these slots:
  - +0x08 returns the motion machine, which must equal `state + 0x78`;
  - +0x38 plays: `PlayExternalState(state, params, 0)`;
  - +0x58 stops a slot;
  - +0x78 reports whether a state is playing.
- **Current state.** Controllable vtable +0x20 returns the state playing in a slot.
- **A limit.** An error string at 0x1486479B0 reads "PlayExternalState needs to execute on a
  BFSoldier."

**The entity form.** PlayMotionMachineExternalStateEntity handles events in `0x143BEE9F0`.
[static]

| Event | What it does |
|---|---|
| Play 0x7C8AA301 | Stores the animatable at +0x208 |
| Stop 0x7C89BB7D | |
| Abort 0x0C3EFF6F | Calls vtable +0x60 with `[this+0x170]` |
| 0xA4E2324B | Calls vtable +0x10 with the slot (data +0x6D) and the state (data +0xA8) |
| 0xDEB14E92 | Name [unknown] |
| 0xE2C10E42 | Calls vtable +0x50 |

### 2.6 Clips and codecs

**ClipControllerAsset.** The asset that names a clip.

- **Code.** Name string 0x14854BEF8; type hash 0x5CC5CE9D (from 0x14077CC90); copy function
  0x14077CCB0. [static]
- **Layout:**
  - +0x18 is the name string. [static, live]
  - +0x30, +0x38, +0x40 and +0x48 are references. +0x40 is the animation asset. [static,
    live]
  - +0x50, +0x54, +0x58 and +0x5C are dwords. +0x54 is the frame rate: 60, or 30 for
    cinematics. [static, live]
  - +0x60 to +0x65 are bytes. [static]
- **Its vtables** are 0x14854C688 (+0x00), 0x14854C670 (+0x20) and 0x14854C650 (+0x28).
  [live]
- **Which controller it builds.** The create function is `0x1407DEED0` (called through +0x28).
  It builds an ExtendedClipController if any of these holds: float +0x5C > 0, byte +0x63 is
  not 0, or byte +0x64 is 1. Otherwise it builds a plain ClipController. [static]

**ClipController** (0xB0 bytes)

- **Code.** Constructor 0x1407DDE60, vtable 0x1485568C0. [static]
- **Layout:**
  - +0x60: the asset.
  - +0x1C and +0x6C: the rate (corrected below, section 'Checked against decompiled code').
  - +0x70: the sampler.
  - +0x78: a reference to the animation data, held from construction on. [static]
  - +0x08 to +0x14 are probably the time block (phase, time, length, remaining). +0x48 is
    probably an optional time source. [inferred]

**Codecs.** Each codec registers its fields by index, not by byte offset (see
`0x1407A2D46` to `0x1407A2FB1`). So field offsets must be read live. [static]

| Codec | Registration | Extra fields |
|---|---|---|
| Dct | 0x1407A2C40 | NumVec3, NumFloat, NumCompressedQuat, NumCompressedVec3, NumCompressedVecFloat, Cycle, KeyTimes, Data |
| Vbr | 0x1407AB8C0 | |
| Raw | 0x1407A8700 | |
| Frame | 0x1407F7F00 | |
| Curve | 0x140842080 | FPS |
| Eclipse | 0x1407A0A90 | |
| Stream | 0x1407672D0 | |

All of them share the AnimationAsset fields: CodecType, AnimId, TrimOffset, TrimmedDuration,
EndFrame, ChannelToDofAsset, DofSetList and BaseFlags (strings from 0x148547098 to
0x148547268). [static]

**DctAnimationAsset** (0x70 bytes; factory `0x1407A3000`)

- **Vtables:** 0x14854EBE0 at +0x00 and 0x14854EBC8 at +0x20. [static]
- **Name** at +0x18. An empty name points at 0x149840FA4. [static]
- **Fields** start at +0x28. [static]
- **Frame count:** the float at +0x34. [live]

**A second clip path.** Frostbite also has its own clips: NativeAnimation (0x1488C3260), the
FbClipAsset entities (0x1488C3248 to 0x1488C32E8) and FbAclCompressedClipData (0x1488C3288).
[static] "Acl" is very probably the open-source Animation Compression Library. [inferred, web]
This path is separate from ANT clips. Which assets use it is [unknown].

**The clips in memory.** 587 to 756 clips were found in memory, and the list grows with what
the game touches. [live] Paths such as `Animations/Kingston/Assets/Cinematic/RTC/...` are
real-time cinematic clips. [live, inferred]

### 2.7 Time units, blends, root motion, skeletons

**Time units**

- ANT works in ticks of 1/60 s. [static]
  - The float 60.0 at 0x148A593E4 converts seconds to ticks, at 0x1408C23BE and 0x1408C22DE.
  - The float 1/60 at 0x148A57E60 converts back, at 0x1408C0881.
- The simulation runs at 30 Hz (`SimulationTime.MaxSimFps` 30, `ForceSimRate` 30). [live] So
  one simulation step is about 2 ticks. [inferred]

**Blends**

- In a timeline, each entry has a weight curve (see 2.3). [static]
- Layers blend as Override, Additive or Subtractive (the ANT layer-blend enum strings near
  0x1489DF168). [static]
- Blend times are given in seconds and multiplied by 60, for example in the request fields
  +0x25C, +0x260 and +0x268 of ClientFbProxyControllerEntity. [static]

**Root motion**

- The DeltaTrajectory family carries it: DeltaTrajectoryRigOpAsset (0x14854EA30),
  DeltaTrajectoryBinding (0x14855F488) and DctDeltaTrajectoryNode (0x14855C200). [static]
- The log string "DctDeltaTrajectory (anim=%s, prevTime=%f, curTime=%f)" at 0x14855C0F0 shows
  that root motion is taken over a [previous, current] window. [static]
- Timelines have MotionMachineRootMotionTrack (string 0x1488B7C88), and
  `GameAnimatable.OverrideTrajectoryScale` is at +0x20. [static]
- Whether a soldier's body follows a clip's root motion when the clip plays through a proxy
  is [unknown].

**Skeletons**

- Each animation asset names a ChannelToDofAsset (0x148547240) and a DofSetList
  (0x148547258), which map its channels onto the degrees of freedom of a rig. SkeletonAsset
  (0x14885C620) exists. [static]
- So a clip fits any graph whose rig uses the same channel map. [inferred]
  - 3P soldier clips should fit every soldier.
  - 1P clips belong to the first-person arms animatable and will not fit the 3P body.
  - Cinematic clips may need their own rig and face rig; this is [unknown].
- After a clip, HumanIK (`Ant.UseHIK` true) and the ANT physics world
  (`EnableFrostbiteAntPhysicsWorld` true) may still adjust the pose. [live values]
  - These steps may carry state from frame to frame, so the pose could depend on more than
    the clip time. [inferred]

### 2.8 Settings that matter

Group names are as the plugin's `setting` command expects them. Values are those of the level
read live in an earlier session. [live]

| Group, field | Offset | Level value | Why it matters |
|---|---|---|---|
| Ant UpdateEnable | +0x84 bool | true | Global switch for ANT updates [inferred] |
| Ant ForcePoseUpdate | +0x7A bool | false | Might force pose evaluation in a frozen world [inferred] |
| Ant EnableJobs, EnablePoseJobs | +0x85, +0x86 bool | true, true | Pose work runs on job threads [inferred] |
| Ant UpdateLoddingEnable | +0x82 bool | true | Animation detail level by distance |
| Ant DisableModelAnimationCulling | +0x83 bool | false | Off-screen or tiny actors may stop animating |
| Ant ForceLodDistance | +0x24 float | -1.0 | |
| Ant UseHIK | +0x7E bool | true | HumanIK after clips |
| Ant ClientEmulatesServer | +0x7D bool | false | |
| GameAnimation ClientEnable, ServerEnable | +0x28, +0x29 bool | true, false | ANT on the client only |
| SoldierAnimationCulling RoundRobinCount, SignificanceCullingThreshold | +0x20, +0x24 | | Far soldiers probably update in turns [inferred] |
| GameAnimatable OverrideTrajectoryScale | +0x20 bool | | Root motion scale |
| Sequence EnableFidelityModes | +0x28 bool | | |
| SimulationTime TimeScale | +0x20 float | 1.0 | 0 stops soldiers [live] |

MotionMachineSleep (Enabled +0x2C, CooldownTime +0x28, and velocity thresholds +0x20 and
+0x24) exists in the executable. [static] It was not among the level's groups. [live]

## 3. Routes, ranked

### R1. Drive a timeline proxy (the cinematic path) — recommended

**How it works.** The director keeps an owner block for each actor clip. Every frame it
writes film time minus the clip's start into block +0xD4, with flag 0x02 clear. The
FBProxyController in the actor's proxy variable then evaluates the clip at exactly that time.

- **Scrub:** write any time.
- **Pause and hold:** write the same time.
- **Cross-fade:** use two entries with weight curves, or two blocks.

**There are three steps.**

1. **Observe (read-only).** Find a live ClientANTControlTrack with a controller at +0x160 and
   read its block while a cinematic plays (live checks 2 and 3).
2. **Take over the time.** Redirect that track's slot 8 to the game's empty function
   0x1404E97A0 with `vprobe redirect`, so the track stops feeding. Then write block +0xD4
   ourselves (live check 6). This proves scrubbing and exactness on the engine's own objects,
   with no calls into the engine.
3. **Our own actor.** Plug a controller into the director actor's proxy variable (live
   check 4 finds it):
   - allocate with `0x1408C77F0`;
   - construct with `0x1408BF6D0(controller, our block, inputs)`, where the inputs come from
     the 0x149756CC0 variable;
   - swap value +0x10 with the reference counts kept right;
   - keep the old controller and put it back when done.

   The simplest block is a copy of a live track's block with the clip reference changed. The
   0x18-byte items at block +0x00 probably name the clip (corrected below, section 'Checked against decompiled code'); how is [unknown].

**Known.** [static]

- The time feed, the block layout and the controller's time arithmetic.
- That evaluation is absolute (it does not accumulate) and works both ways.
- How the proxy variable is found and swapped.

**Unknown.**

- Whether soldiers' 3P graphs have the proxy variable.
- The 0x18-byte item and the entry fields beyond start and length.
- Whether evaluation happens when the time step is 0.
- Root motion through a proxy.
- Whether the AI's MotionMachine output overrides a proxy.

**Thread and calls.**

- Reads and float writes are safe from any thread, since an aligned 4-byte write cannot
  tear. At worst a frame uses the previous time. [inferred]
- Step 3's calls should run where the game plugs proxies: on the timeline's thread, inside
  a table probe on a live track's slot 8 (`vcall <track> 8 <function> a b c d`). [inferred]
- For frame-by-frame renders, write the time, wait for a simulation step and a present, then
  capture. [inferred]

**Risk.**

- Step 1: none.
- Step 2: low to medium. A cinematic may stick; `vprobe restore` puts it back.
- Step 3: medium to high. These are hand-built engine objects with reference counts, and
  the proxy variable is shared by every timeline that targets that actor.

**Effort.** Steps 1 and 2 take one session. Step 3 takes several.

**First experiment.** Live checks 2, 3 and 6.

### R2. Play a MotionMachine external state (the GOAP path)

**How it works.** Call the animatable's vtable +0x38 as `PlayExternalState(state, params, 0)`.
The state must belong to the soldier's motion machine. Stop with +0x58 and poll with +0x78.

**Pros.** It is the AI's own path for scripted actions, so transitions and blending come
from the graph.

**Cons.**

- It plays only states that already sit in the graph's external-state slots.
- An arbitrary clip needs a state whose clip has been swapped (R3).
- It runs on the graph's time step, so it does not scrub. Scrubbing would mean writing the
  state's ClipController time each tick, and that layout is [inferred] only.
- The AI may abort or replace the state.
- The parameters struct (action +0x30) is [unknown].

**Thread and calls.** The AI's simulation-step thread. Use `vcall` from a table probe on the
soldier or its controllable; find the slot with `vprobe list`. [inferred]

**Risk.** Medium. **Effort.** Medium.

**First experiment.** Live check 11 (read a level's external-state entities), then play a
known state on an NPC.

### R3. Swap a clip's data (a test aid)

**How it works.** Write ClipControllerAsset +0x40 so it points at another clip's animation
asset.

- **It is global.** Every user of that asset changes. [inferred]
- **Built controllers ignore it.** A ClipController holds its sampler (+0x70) and data
  reference (+0x78) from construction. [static] Only controllers built after the swap see it.
  [inferred]

**Use.** A cheap proof that a clip fits another character. It also gives R2 arbitrary clips.

**Risk.** Medium. The other clip brings its own ChannelToDof map, so a clip for the same rig
should be safe; a different rig may crash. [inferred] **Effort.** Low.

**First experiment.** Live check 12.

### R4. Graph channels and requests

**How it works.** Write MotionMachine channels the way Criterion's MMChannelWriter and
ClientWriteAntGameStateEntity do, or send ClientMotionMachineRequestEntity requests.

**Limit.** This only picks among behaviours the graph already has: speed, stance, turn, cover
and so on. It cannot play an arbitrary clip.

**Use.** Walk cycles with the game's own transitions, for queued paths (see the actor-paths
note).

**Risk.** Low to medium. **Effort.** Medium; channel ids are hashed.

**First experiment.** Find ClientWriteAntGameStateEntity objects (vtable 0x1488449D0) and read
which game-state keys they write.

### R5. Override the final pose (last resort)

**How it works.** After the graph is evaluated and before skinning, overwrite the bone
transforms.

**Needs.** The pose buffer layout, and our own decoding of the clip: DCT, VBR and the rest. ACL
has an open-source decoder; ANT's codecs do not. [inferred]

**Use.** Only to hold a captured pose.

**Risk.** High: races with the pose jobs. **Effort.** Very high.

## 4. Live checks for the lead

Notation:

- `S` is a soldier's address from `actor soldiers`.
- Angle brackets mean an address the lead works out.
- Checks marked **writes** change what the user sees, so tell the user first.
- `seek` is the new value scan. If it is not loaded, use `find <8-byte little-endian hex> 64 8`
  instead. For ClientANTControlTrack use `b0bc9d4801000000`; for FBProxyController use
  `48e9564801000000`.

### 1. Which animatable is which

**Run:**

- `q <S+0x1230>` → A, and `q <S+0x1300>` → B.
- `q <A>` and `q <B>` to read their vtables.

Do this for the player and for an NPC.

**Expected:** each vtable is one of 0x148844670 (ClientAntAnimatableEntity), 0x14885FBC8,
0x14885FE68, 0x1485C31B8 or 0x1485C2F60. One of the two is the 1P arms; an NPC may have it
null or idle.

**If not:** read slot 0 of the unknown vtable (`q <vtable>`, then `r <slot 0> 8`). The
`lea rax,[rip+X]` there gives the ClassInfo.

### 2. Find the cinematic machinery in the level

**Run:**

- `seek 0x1489DBCB0 0x14856E948 0x1489DBDC8 0x1489E1260 0x148725398 0x1488B2298 0x1488B4060 0x148586768 0x1488449D0`
- `seek state` until done, then `seek hits <value> 64` for each value.

**Expected:**

- ClientANTControlTrack objects (0x1489DBCB0) appear in a level with in-engine cutscenes.
- FBProxyController objects (0x14856E948) appear only while a track is active (corrected below, section 'Checked against decompiled code').

**Confirm** an FBProxyController hit: `q <hit+0x10>` = 0x14856E920 and `q <hit+0x50>` =
0x14856E9E8.

The counts of 0x148586768 (ANT Animatable) and 0x1488B4060 (MotionMachine) should roughly
match the soldier count.

### 3. Read an active track

**Run:** for a track T, `q <T+0x160>` → P. A value that is not 0 means the track is active.

**Expected:**

- `q <P+0x60>` = T+0x78, and `q <T+0x158>` = P (corrected below, section 'Checked against decompiled code').
- `r <T+0x13C> 0x1A` shows start (+0x13C), end (+0x140) and time (+0x14C) as floats, and the
  flags byte at +0x154. Expect 0x04 or 0x08 set and 0x02 clear.
- Read twice, 1 s apart, during the cinematic: the time grows by about 1.0.
- `q <T+0x98>` → E. Then `r <E> 0x68`: floats +0x38 (start) and +0x3C (length) in seconds,
  and dwords at +0x54, +0x58 and +0x5C.

**Refutes the block layout:** P+0x60 is not T+0x78.

### 4. Is there a proxy variable on a soldier?

**Run:**

1. `r 0x1497571D0 0x30`. The first qword is 0x14852C2B8. The dword at +0x28 is K.
   - index = K & 0xFFF
   - offset = (K >> 12) & 0x7FF
2. Take the soldier's ANT instance I. It is probably an object with vtable 0x148586768 from
   check 2. [inferred] Match it to the soldier by finding its address inside `r <B> 0x9E0`,
   where B is the 3P animatable from check 1. (The track's own instance is `[X+0x08]`, where
   X is what `0x1453C3EE0(T)` returns. Getting X needs a call, so use the positive control
   below to confirm I instead.)
3. `q <I+0x60+index*8>` → block BL.
4. Read the dword at BL+0x71C+(offset>>5)*4 and test bit (offset & 31).
5. `q <BL+offset>` → V, then `q <V+0x10>` gives the controller in the proxy.

**Positive control:** do the same for a cinematic character during its scene. There
`q <V+0x10>` should equal that track's P.

**Expected (R1 works on soldiers):** the bit is set for soldiers too, and V is a valid
object. A clear bit is not a no, because the slow path (`0x1408821B0`) may still find the
variable.

### 5. Threads and rates

**Run:**

1. `vprobe add <P>`, `vprobe add <T>` and `vprobe add <I>`.
2. Wait 2 s, then `vprobe list`.
3. `time freeze`, then `vprobe list` again.
4. `time resume`.

**Expected:** P slot 11 (the update) and T slot 8 (the feed) run on job threads, at the
simulation rate (about 30 a second) or the frame rate.

**What it tells us:** where and how often an actor's time must be written, and whether a
frozen world still evaluates.

### 6. Scrub a cinematic character (writes)

**Run:**

1. Get a character from the cinematic on screen, then `time freeze`.
2. `vprobe redirect <T> 8 0x1404E97A0` to stop the track's feed.
3. `frame save scrub-a`.
4. Write a time 1 s later: `w <T+0x14C> <float, little-endian hex>`. For example, 2.5 is
   `00002040`.
5. Wait half a second, then `frame save scrub-b`.
6. Write the first time back and `frame save scrub-c`.
7. `vprobe restore <T> 8`, then `time resume`.

**Expected for R1:** scrub-b shows a different pose, and scrub-c matches scrub-a exactly.

**If scrub-b equals scrub-a:**

- Check 5 decides whether the controller is still called while frozen.
- If it is not, repeat with `time scale 0.01` instead of freezing.
- Or repeat with `setting set Ant 0x7A bool 1` (ForcePoseUpdate).

### 7. Does gameplay animation stop with the world?

**Run:**

1. Frame an idle NPC close up and `time freeze`.
2. `frame save idle-a`, wait 1 s, then `frame save idle-b`.
3. `time resume`.

**Expected:** the two frames are identical, so ANT runs on scaled time.

**Refutes:** breathing or sway between the frames means ANT runs on time that is not scaled.

### 8. ANT switches (writes)

**With the world running:**

1. `setting set Ant 0x84 bool 0` (UpdateEnable).
2. Watch a walking NPC. Expect poses held while bodies slide, or everything held. This
   answers whether animation can stop while the world runs.
3. `setting restore Ant 0x84`.

**With the world frozen:**

1. `setting set Ant 0x7A bool 1` (ForcePoseUpdate).
2. Repeat check 7.
3. `setting restore Ant 0x7A`.

### 9. Clip layout and length

**Run:** pick three clips from `anim list 20 <word>` from different folders. For each clip C:

- `r <C> 0x68`: float +0x54 (frame rate), float +0x5C, and bytes +0x60 to +0x65.
- `q <C+0x40>` → D, then `q <D>` to read the codec vtable. DCT is 0x14854EBE0.
- `r <D> 0x70`.

**Expected:** for DCT, the frame count is the float at +0x34. Frame count ÷ frame rate gives
the length in seconds. Find TrimOffset, TrimmedDuration and EndFrame among +0x28 to +0x6C by
these relations.

### 10. Culling for distant actors

**Run:**

1. Read the defaults: `setting get Ant 0x83 bool`, `setting get Ant 0x82 bool`,
   `setting get SoldierAnimationCulling 0x20 uint` and
   `setting get SoldierAnimationCulling 0x24 uint`.
2. Frame a soldier 60 m or more away and compare `frame stats` change over time, first by
   default, then with `setting set Ant 0x83 bool 1` and `setting set Ant 0x82 bool 0`.
3. `setting restore all`.

**Expected:** a far soldier animates at a lower rate by default. For renders, set both.

### 11. External states (read-only)

**Run:** for a PlayMotionMachineExternalStateEntity X from check 2:

- `r <X> 0x210`.
- `q <X+0x38>` → data. The slot is the byte at data +0x6D.
- `q <data+0xA8>` → state. Then `r <state> 0x100`.
- `q <state+0x78>`: expect a ClientMotionMachineComponent (0x1488B4060) from check 2.

**What it tells us:** whether a state names a ClipControllerAsset directly, which decides
whether R2 plus R3 can play any clip.

### 12. Clip-data swap (writes; last)

**Run:**

1. Find an NPC whose idle loops on screen, and its idle clip C1 in `anim list` (a 3P idle).
   Pick another 3P clip C2.
2. Keep the old value: `q <C1+0x40>`.
3. Write C2's +0x40 value (8 bytes, little-endian) into C1+0x40.
4. Let the idle restart, then `frame save swap-b`.
5. Write the old value back.

**Expected:** the NPC plays C2's motion once a new controller is built.

**Refutes:**

- No change at all means the controllers are cached.
- A crash means the channel maps do not fit.

## 5. Open questions

- **The proxy variable.**
  - Do soldiers' 3P graphs have it? (Live check 4.)
  - Do other characters, cinematic ones included, have it?
  - Is it what the descriptor at 0x1497571D0 names in every graph?
- **The data behind the block.**
  - What is the 0x18-byte item at block +0x00, and how does it name a clip? (corrected below,
    section 'Checked against decompiled code')
  - What do clip-entry fields +0x58 and +0x5C mean?
- **Time.**
  - Does ANT evaluate the pose when the time step is 0?
  - Does `Ant.ForcePoseUpdate` change that?
- **What can break frame-exactness.** Do HumanIK, the ANT physics world or secondary motion
  keep state between frames? Is a scrubbed pose the same when reached from either direction?
- **Root motion.**
  - Does a clip's DeltaTrajectory move the soldier when the clip plays through a proxy?
  - Or must the director place the actor every frame, which the actors-spawn note covers?
- **AI.**
  - Does the AI's MotionMachine output override or blend with a proxy?
  - Is pausing the AI brain needed? An earlier lead is an event to `0x1437AA230` with the
    Pause hash.
- **Timelines.**
  - What are the two unknown event hashes, 0xCA6BDD65 and 0xF3ED3123?
  - Can a level timeline be driven through ExternalTimeTrack?
- **Native clips.** Which assets use the NativeAnimation and ACL path rather than ANT clips?
- **The recorder.** How is SequenceRecorder started, and does recording work in the
  campaign? This bears on record mode.
- **Weapons.** Does a weapon in 3P hands follow body clips, or does it need its own clip on
  the weapon's animatable? Customizable weapons are not covered here.

## 6. Sources

**Static**

- The campaign executable, build 1.0.387.51411, a copy kept in `re\`.
- It was read with the PE helper in `tools\research\common.py` and with throwaway capstone
  scripts that are not in the repo.
- Field names and offsets of settings classes come from `re\settings_dump.txt`.

**Live** (earlier sessions of this project)

- The plugin's clip scan.
- The soldier and animatable offsets.
- `SimulationTime.TimeScale` at 0.
- The level's settings values.

**Web**

- GDC Vault, "Modular Rigging in Battlefield 3": DICE used EA's ANT animation system, known
  from FIFA, in Frostbite.
  https://gdcvault.com/play/1015989/Modular-Rigging-in-Battlefield
- Computer Graphics World describes ANT as EA's modular animation middleware.
  https://digital.copcomm.com/i/26447/16
- Animation Compression Library (ACL), open source:
  https://github.com/nfrechette/acl and
  https://nfrechette.github.io/2017/06/25/introducing_acl

## Checked against decompiled code (2026-12-07)

Two passes checked this note against the executable [static]: Hex-Rays pseudocode and disassembly
of the functions the routes rest on, then an independent reviewer who re-read every critical or
disputed claim in the disassembly, spot-checked the rest and tried to overturn each verdict; it
upheld all of them and sharpened several corrections, which the table gives. Of the 39 claims
checked (C01 to C39), 21 are confirmed, 3 are wrong and corrected, 15 are partly right and none is
left unsettled statically. The reviewer also checked 10 claims the first pass had missed (M1 to
M10): 5 are confirmed, 2 are wrong and corrected (M1 by a live finding) and 3 are partly right.

| Claim (short) | Verdict | What the code shows (with addresses) |
|---|---|---|
| M1. Nothing on the server side should fight a pose the client sets (2.1) | Wrong [live] | In the [live notes](live-2026-12-06.md), section 8, a play request on the server MotionMachine changed the visible pose, and the same request on the client one showed nothing. **Correction:** ANT running on the client only does not keep server MotionMachine state away from the client graph, so a client proxy may compete with it. |
| C16. Block +0xE0 (track +0x158) points back at the controller, so live check 3 expects `q <T+0x158>` = P (2.3 block table; live check 3) | Wrong | Init `0x1408BF800` takes ctrl+0x60 (`lea rsi,[rcx+0x60]`, 0x1408BF81D) and stores it at block +0xE0 (0x1408BF874). **Correction:** block +0xE0 = P+0x60, the controller's field that holds the block pointer. Live check 3 should expect `q <T+0x158>` = P+0x60. |
| C36. ClipController +0x1C and +0x6C are the rate (2.6) | Wrong | Ctor `0x1407DDE60` fills both from +0x28 of the interface query QI(inputs[3]+0x20, 0xBA1ABF34). The dumper `0x1407DEB80` labels +0x1C "TicksAbsolute" and +0x68 "NumTicks". **Correction:** +0x1C is the absolute tick, +0x6C its start value and +0x68 the clip length in ticks. None is a rate. |
| C23. The 0x18-byte items at block +0x00 probably name the clip (R1 step 3; section 5) | Wrong | Init walks the entries as [block+0x20] + i×0x68 (0x1408BFB70..0x1408BFB7B), reads entry +0x00 (`mov rcx,[rsi]`, 0x1408BFB7F) and then its +0x20 (0x1408BFB92). **Correction:** the clip is entry +0x00, used through QI(asset+0x20, 0x4EBA93FC); entry +0x28 and +0x30 are derived from it. The 0x18-byte items are optional extras of kind 1 or 2. |
| M3. FBProxyController objects appear only while a track is active (live check 2) | Wrong | AntEvalHelper (0x1453D9CC0/0x1453D9CD4) and FBProxyControllerAsset nodes inside graphs (create `0x1408C7830`) make them too. **Correction:** tell them apart by +0x58: 0 for track and AntEvalHelper controllers (0x1408BF78F), the asset for graph-made ones. |
| C08. `0x1453C3EE0` resolves the target X from the GUID at data +0x68; `[X+8]` is the ANT instance; getting X needs a call (2.3; live check 4) | Partly right | GameplaySim GUID ([0x1495EC410]+8, 0x1453C3EED..0x1453C3F1E): X = [`0x1453CA240`(T)+0x40], a load (0x1453C3F2D); a 0 return falls through. AnimationEcs GUID (0x1453C3F37..0x1453C3F60): X = `0x1453C3FA0`(T). Default (0x1453C3F6F): slot 24 `0x1453C94A0` returns E+0x40 with E = [[T+0x1C0]]−8, then two loads (0x1453C3F80, 0x1453C3F2D). **Correction:** in the default case X needs no call: X = [[E+0xF20]+0x40] and I = [X+8], all plain reads (slot 24 has no side effects). For a ClientCharacterEntity, [E+0xF20] = E+0x1228 (ctor, 0x140D0313F), so X = [E+0x1268] [inferred; confirm live]. |
| C11. The controller's inputs are read from the variable named by `0x149756CC0` (2.3; R1 step 3) | Partly right | The value V1 is loaded and tested at 0x1453C3627/0x1453C362A; O = [V1+0x18] (0x1453C362F). `mov rcx,[rcx+0x20]` at 0x1453C364B is a load: the value goes to [rsp+0x70] and into `0x145002390` (r8b = 1, 0x1453C365C), whose result R goes to [rsp+0x68]. Then come 0 (0x1453C3540) and inst+0x48 (0x1453C3613). A missing V1 (0x1453C3643) or O reaches 0x1453C364B and faults. **Correction:** inputs = `{O = [V1+0x18], R = 0x145002390([O+0x20], _, 1), [O+0x20], 0, inst+0x48}`. The engine's own activation faults if V1 or O is missing. |
| C07. Every ANT control track uses the same proxy variable, and T+0x160 not 0 means the track is active (2.3; live check 3) | Partly right | `0x1453C4390` (called at 0x1453C3533) picks a branch. Branch A calls `[rax+0xC0]` (0x1453C388D) and `0x14356A6E0` (0x1453C3CE9), fills the +0x170 object (0x1453C3D2C) and never reaches the plug code (0x1453C360C..0x1453C3771). The event handler also takes +0x170 first, else block T+0x78 when +0x160 is set (0x1453C2A47). **Correction:** only branch-B tracks plug a controller into the proxy variable. To find active tracks, read both +0x160 and +0x170. |
| C02. Slot 8 (`0x1453C2C80`) calls the feed `0x1453C3070` every tick (2.3 time feed; R1 step 2) | Partly right | Slot 8 tests the update pass and a float (0x1453C2CA2), can fire the +0x1A4 event through `0x145409E50` (0x1453C2D7B), then switches on updateInfo+0x18: a tail jump to the feed (0x1453C2DCA), or the feed and then `0x1453C31C0` (0x1453C2DD7/0x1453C2DDF). **Correction:** the feed runs only on the matching pass. Slot 8 feeds the time, forwards flag 0x80 to the entity and can fire the +0x1A4 event; redirecting it stops all three. |
| C17. Block +0xD8 is a state; at 2 the controller answers queries with 0 (2.3 block table) | Partly right | The update sets 2 itself (0x1408C1000) when the service at [0x149840F40]+0x60, called through its vtable +0x18 with [r12+8], answers more than 0 (0x1408C0FE3..0x1408C0FFB). The filler sets 0 (0x1453DC641), init 1 (0x1408C0224), the destructor 3 (0x1408C0599). **Correction:** 0 filled, 1 bound, 2 set by the update on that answer (`0x1408C1960` then returns 0.0), 3 released. A copied block must be reset to 0. |
| C15. Block flags +0xDC: 0x01 no phase, 0x02 free-run, 0x04/0x08 track mode, 0x10 no event window, 0x20 skip update, 0x80 read by the track (2.3 block table) | Partly right | The update writes 0x40 (previous time past ctrl+0x9C: 0x1408C0885, 0x1408C100D..0x1408C1028) and 0x80 (ctrl+0x90 above 0: 0x1408C1036..0x1408C104C) on every update. The track passes bit 7 (0x1453C31F5) to slot 26, which writes its entity's +0x13C (0x1453C996A). The filler clears 0x20/0x40 and sets 0x02 (0x1453DC69C, 0x1453DC6CA, 0x1453DC6D7). 0x01 also turns off the wrap logic (0x1408C24A5). **Correction:** 0x01 no phase and no wrap; 0x02 free-run, set by the filler, cleared by every feed tick; 0x04/0x08 one-tick wrap signals; 0x10 no event window; 0x20 skip the update; 0x40 set past ctrl+0x9C; 0x80 set while an entry is active, copied to the entity's +0x13C when track data +0x8B is set. |
| C18. Block +0xDD bit 0x01 restarts at the range start and clears every active entry (2.3 block table) | Partly right | Tested at 0x1408C23DC. The start read at 0x1408C23E5 is stored without the ×60 of the normal path (0x1408C23BE). The actives are cleared at 0x1408C2410..0x1408C242A, and the bit stays set. **Correction:** the restart treats a start in seconds as ticks, which is right only for a start of 0, and repeats while the bit is set. Keep it clear. |
| C22. Clip entry: +0x38 start, +0x3C length, +0x54 item index, +0x58 mode, +0x5C type (2.3 clip entry) | Partly right | The offsets are right. Init rewrites entries in place: +0x50 = 2.0 by default (0x1408BFB82), then the rate (0x1408BFEFF); +0x3C at 0x1408C011D; +0x5C at 0x1408C0124 and 0x1408C0138. **Correction:** +0x00 is the clip (C23), +0x58 a bool and +0x5C a remapped enum. Init changes +0x3C, +0x50 and +0x5C. |
| C19. The controller works from an absolute time, (block time − ctrl+0xAC) × 60 ticks, never accumulated, so any time can be set, backward or forward (section 1; 2.3; R1) | Partly right | The ×60 path is 0x1408C23AE..0x1408C23BE. But a forward-only marker clamp sits at 0x1408C2439..0x1408C248F, 0x04/0x08 pin the time to an end, and 0x02 lets it run free. ctrl+0xAC is 0 in practice: its only writers in 0x1408BF000..0x1408C8000 are the two constructors, and both write 0 (0x1408BF7D0; 0x1408C78BA/0x1408C795F). **Correction:** the time is absolute only while 0x02, 0x04, 0x08 and +0xDD bit 0 are clear. A forward jump across N markers lands after N+1 updates; a backward one lands in one. |
| C26. AntEvalHelper's ctor `0x1453D9770` builds an FBProxyController; it belongs to a 0x858-byte EvaluationHelper with vtable 0x148844B90 (2.3, one more creator) | Partly right | 0x148844B90 is AntEvalHelper's own table. Its block is at this+0x38 (0x1453D9CD0), and the controller is built at 0x1453D9CC0/0x1453D9CD4. It keeps no pointer to it: the controller goes only into [V+0x10] (0x1453D9D34), after the old one is notified through QI 0x3BB3B0E9 (0x1453D9D07..0x1453D9D20). The old one is released, not saved (0x1453D9D3D..0x1453D9D46); then byte this+0x28 = 1. **Correction:** the 0x858-byte EvaluationHelper is AntEvalHelper's member at +0x30. AntEvalHelper shows how to build and plug a controller, not how to restore one. |
| M2. One more creator: AntEvalHelper is the only other maker of FBProxyControllers (2.3) | Partly right | FBProxyControllerAsset makes them too: vtable 0x14856F838 (slot 4 `0x1408C7780` returns its name, slot 5 `0x1408C7790` type hash 0x2DED66FB), interfaces 0x14856F820 at +0x20 and 0x14856F8A0 at +0x28, whose slot 3 is the create `0x1408C7830`. The create takes 0xF0 bytes tagged "FBProxyController" (0x1408C787F), builds the base with `0x14088A070`, sets +0x58 = the asset (0x1408C78F1), takes +0xA8 bit 2 from asset+0x40 (0x1408C7952..0x1408C7971), reads the owner block pointer once from an instance variable named by the descriptor at asset+0x38 (0x1408C7977..0x1408C7990), then runs init `0x1408BF800`. With that variable empty, +0x60 stays 0 and init and the update do nothing (0x1408BF82A, 0x1408C075F). **Correction:** three creators, not two: the track, AntEvalHelper and FBProxyControllerAsset. |
| M5. The timeline's event handler `0x145401CB0` runs only when byte +0x28 bit 0x08 is set and +0xB0 is not 0 (2.3 timeline events) | Partly right | The event table is right (0x145401CE1..0x145401D21; other ids go to `0x145409E50`(this+0x58, .., r9b = 1)). With bit 0x08 clear the event is not dropped: it tail-jumps to `0x145422CF0` (0x145401CC3..0x145401CCC), which takes a per-index lock and clones the event. **Correction:** such an event is deferred, not dropped [inferred]. Only +0xB0 = 0 drops one (`ret` at 0x145401E42). |
| C37. ClipController +0x08 to +0x14 are probably the time block (2.6) | Partly right | +0x08 is the reference count: the controller ctors zero it (0x1408BF6F0; base ctor `0x14088A070` at 0x14088A097) and owners increment it. `0x1408C22C0` writes the time block at +0x18..+0x24, and the dumper reads +0x1C as TicksAbsolute. **Correction:** +0x08 is the reference count; the time block is +0x18..+0x24. |
| M4. R1 writes film time minus the clip's start into block +0xD4 (R1) | Partly right | The update already compares each entry's own span (start at entry +0x38, read at 0x1408C0939) with [previous, current], and ctrl+0xAC is 0 (C19). **Correction:** block +0xD4 carries the track-local time. Subtracting the clip's start is right only when entry +0x38 is 0. |
| C25. Redirecting slot 8 to the empty `0x1404E97A0` stops the feed, so block +0xD4 can be written by hand (R1 step 2; live check 6) | Partly right | `0x1404E97A0` is `ret 0`. The redirect also stops what C02 lists. The track's event handler `0x1453C28C0` (slot 20) can still end the track: 0x795A83E1 always (slot 23 `0x1453C93D0` runs the deactivation `0x1453C3D70`, then slot 25 `0x1453C98D0` releases +0x1C0; with +0x178 bit 0 set, also `0x14356AE60`(+0x170) and the deactivation again, 0x1453C2942..0x1453C2968); OnStopped (0xB9D8CE6D) when +0x178 bit 0 is set; 0x58331814 (0x1453C2C28): slot 22 (a `ret 0` stub here), the deactivation when +0x178 bit 0 is set, then +0x188 = +0x180 and +0x1BC = 0. **Correction:** after the redirect, read T+0x154 and clear 0x04/0x08 if set. Expect 0x795A83E1, OnStopped or 0x58331814 to end the test and put the saved controller back. |
| C24. The simplest block is a copy of a live track's block with the clip reference changed (R1 step 3) | Partly right | Init writes each entry in place through [[ctrl+0x60]+0x20] + i×0x68 (0x1408BFB70..0x1408BFB7B; writes at 0x1408BFB82, 0x1408BFEFF, 0x1408C011D, 0x1408C0124, 0x1408C0138). A shallow copy shares block +0x20, so changing the copy's entry +0x00 changes the live track's clip too. **Correction:** give the copy its own entries array (+0x20) and other vectors before editing entry +0x00; set +0xD8 = 0 and +0xE0 = 0; clear 0x02, 0x04, 0x08, 0x10 and 0x20 in +0xDC and bit 0 of +0xDD; set +0xC4 and +0xC8. Or fill the block with `0x1453DBAB0`. |
| C34. R3's swap is global, controllers already built ignore it, and live check 12 reads "no change" as cached controllers (R3; live check 12) | Partly right | MotionMachine clip evaluation `0x143CE3260` re-resolves node+0x28 on every call (0x143CE3326, 0x143CE333B), reads asset+0x40 (0x143CE3360) and gets a sampler from `0x14089FC20`; the node+0x48 path does the same. **Correction:** a +0x40 swap shows at once on MotionMachine clip nodes, but not on ANT ClipControllers built before the swap. |
| C31. Live check 3 expects flag 0x04 or 0x08 set and 0x02 clear at T+0x154 (live check 3) | Partly right | 0x04/0x08 are one-tick wrap signals (C15), so normally clear. The update sets 0x80 when ctrl+0x90 is above 0 (0x1408C1036..0x1408C104C), that is while a clip entry is active, and only then is it passed on as visibility. **Correction:** during play expect 0x02, 0x04 and 0x08 clear, 0x80 set while an entry is active, and 0x40 near or past the end. |
| C01, C03, C04, C05. Track classes and slot 8; what the feed writes; the flags it sets; the +0x170 object (2.3) | Confirmed | [0x1489DBCF0] = `0x1453C2C80`; slots 21, 22, 24 and 25 of 0x1489DC858 are 0x1466FE086, `jmp [0x147ABE0E0]` (`_purecall`). The feed writes the time (`movss [rsi+0x14C],xmm0`, 0x1453C30DF), the start (0x1453C30EA) and the end (0x1453C30F3), from time-source vtable +0xC8 (0x1453C30CE) and +0xB0; the controller reads block +0xD4 at 0x1408C23AE. Flags at 0x1453C316B..0x1453C318C; the update writes that byte too (C15). The +0x170 object gets +0xD4 and +0x2B0 (0x1453C3105/0x1453C310D), +0xC4/+0xC8 through `0x14356B000`, flags and mode (+0x2B4) through `0x14356AF80`. +0x160 is tested first; the two are alternatives (C07). |
| C06. Activation in `0x1453C3510`: target, filler, inputs, allocation, construction, store, swap (2.3) | Confirmed | For branch B (C07), in order: `0x1453C4390` (0x1453C3533), `0x1453C3EE0` (0x1453C355A), filler on track+0x78 (0x1453C3607), slot 19 of 0x149756CC0 on inst+0x48 (0x1453C3621), allocation (0x1453C369C), ctor (0x1453C36B2), +0x160 (0x1453C36D0), lookup of 0x1497571D0 (0x1453C36FC), +0x168 (0x1453C3722), `mov [rdx+0x10],rbx` (0x1453C3771). It runs on OnStarted (djb2-xor 0xB8DEB0A5, 0x1453C2932 → 0x1453C2980); OnStopped (0xB9D8CE6D) deactivates when +0x178 bit 0 is set. The handler also compares OnTeleport (0x728C8FA5, 0x1453C2B6A); 0xFC71AB63 tail-jumps to slot 21 (`0x1453C9770`). Still unnamed: 0x795A83E1, 0x58331814, 0xFC71AB63, 0x815B9CE8. |
| C09, C10, C12, C13. The controller's allocation, constructor and reference count; the proxy swap (2.3) | Confirmed | Allocation: [0x149233EC8] vtable +8 with (0xF0, "FBProxyController" at 0x14856E548, 1, 8, 0). Ctor `0x1408BF6D0`: +0x58 = 0 (0x1408BF78F), +0x60 = block (0x1408BF79A), +0xAC = 0 (0x1408BF7D0), then init (0x1408BF7E4). Counts: `inc dword [rax+8]` with no lock (0x1453C36CD); release by −1 and vtable +0x20 (0x1453C36DC..0x1453C36E5). The plug writes value +0x10 with no notify (0x1453C3771). Deactivation restores [T+0x168] through `0x14088A9A0`([X+8], [T+0x168], 1) (0x1453C3D9C..0x1453C3DA6) but keeps its own reference until the next activation overwrites +0x168 (0x1453C372E..0x1453C3737). More fields: +0x58 the owning asset (M2); +0x90 above 0 while an entry is active; past +0x9C the update sets flag 0x40; +0xA8 bit 2 from a graph's asset. |
| C14. The variable lookup `0x14058D930`: key, block, bit array, slow path (2.3; live check 4) | Confirmed | It needs byte desc+0x2B not 0 (0x14058D934). Index = K & 0xFFF, offset = (K >> 12) & 0x7FF; block = [inst+0x60+index×8]; bit test at block+0x71C; slow path `0x1408821B0`. Slot 19 falls back to desc+0x40. |
| C20, C21, C27, C28, C29, C30. The update, the weight curves, the query interface, the phase, 60 ticks a second, the seek values (2.3; 2.7; live check 2) | Confirmed | The update exits only on a null block or flag 0x20 (0x1408C075F/0x1408C0765), sets +0xB0 = current/60 (0x1408C088C), activates with `0x1408C1C40` (0x1408C0AF1) and weights with `0x1408BF480` (0x1408C0B84). Weight records: 0x20 bytes at block+0x40, byte weights at 30 samples a second in block+0x60 plus a float table in block+0x80 (read at 0x1408C0A66). The hash 0x317458A7 is loaded at 0x1408C184D; a fourth forwarder is `0x1408C1870`; only `0x1408C1960` tests state 2. `0x1408C22C0` writes +0x18..+0x24 unless flag 0x01 is set. 60.0 at 0x148A593E4 (0x1408C238C), 1/60 at 0x148A57E60 (0x1408BFB60). The seek values are 0x1489DBCB0 and 0x14856E948 little-endian; both constructors write +0x10 and +0x50 (`0x1408BF6D0`; 0x1408C78FC/0x1408C7907). |
| C32, C33, C38, C39. ClipControllerAsset +0x40; the ClipController's asset, sampler and data; the create function; the type hash (2.6) | Confirmed | Evaluation reads [asset+0x40] at 0x143CE3360, right after the 0x5CC5CE9D test. The ClipController ctor reads it at 0x1407DDF7E and keeps the asset (+0x60), a sampler from `0x14089FC20` (+0x70, 0x1407DDFC7) and a reference to the animation data (+0x78, 0x1407DE003/0x1407DE007). Slot 3 of 0x14854C650 is `0x1407DEED0` (this = asset+0x28), with the three tests as stated; both kinds are 0xB0 bytes. Slot 5 of 0x14854C688 is `0x14077CC90`, which returns 0x5CC5CE9D, compared at 0x143CE3355. |
| C35. The 23:23 crash came from the mistyped node pointer, read during clip evaluation ([live notes](live-2026-12-06.md), section 9; R3) | Confirmed | In `0x143CE3260`: node+0x28 (0x143CE3326) goes to the resolver `0x143CE0AD0`, which returns [node+0x28] unchecked (0x143CE333B); 0x143CE3343 only tests for null; then `mov rdx,[rax]` (0x143CE334C), `call [rdx+0x28]` (0x143CE3352) and `cmp eax,0x5CC5CE9D` (0x143CE3355). The resolver's map key 0xBF0F9789 is djb2-xor("RealmEx_Client"). **Rule:** check that [ptr] = 0x14854C688 before writing a node's +0x28. |
| M7. PlayMotionMachineExternalStateEntity's event table (2.5) | Confirmed, incomplete | The rows are right: Abort → vtable +0x60 with [this+0x170]; 0xA4E2324B → +0x10 with data+0x6D and data+0xA8; 0xE2C10E42 → +0x50; 0xDEB14E92 → `0x143BEDF60`. Missing: Play also requires the animatable's vtable +0x08 to equal [[data+0xA8]+0x78], registers callbacks through vtable +0xA8, +0x88 and +0x98, plays through vtable +0x38(state, data+0x20, 0) and keeps the result at +0x170, which Abort uses. Stop calls the animatable's vtable +0x48. |
| M6, M8, M9, M10. No seek event in the timeline code; the GOAP action; the ClientCharacterEntity ctor; T+0x98 holds the entries (2.2; 2.3; 2.5; live check 3) | Confirmed | Neither 0x7C89FA7D nor 0xA4259012 is a 4-byte immediate in 0x1453F0000..0x145420000. GOAP `0x141519770`: soldier vtable +0x58 (0x141519815), +0x18 (0x14151983E), the play through +0x38 (0x141519A1E) after two calls to `0x141518D90`; its three error strings (0x1486479B0, 0x148647A98, 0x148647A70) are referenced. `0x140D02BF0` clears +0x12F8..+0x1310 (0x140D0318E, 0x140D03195); it also embeds an object at +0x1220 (vtables 0x1485B7C00 there and 0x1485B7C10 at +0x1228; 0x140D02DE3/0x140D02DEE) and sets +0xF18 = this+0x1220 and +0xF20 = this+0x1228 (0x140D03134/0x140D0313F), the field the resolver reads (C08). T+0x98 = block+0x20, the entries array init indexes. |

**What this changes for the routes**

- **R1 step 3, the clip.** The clip is entry +0x00 of the entries array at block +0x20, not a
  0x18-byte item (C23). Init rewrites entries in place, so a copied block needs its own entries
  array before its clip changes, and its state, +0xE0 and flags reset (C24, C17). Filling our
  block with the track's own filler, `0x1453DBAB0`, avoids the copy.
- **R1 step 3, the plug.** Build the inputs as
  `{O = [V1+0x18], R = 0x145002390([O+0x20], _, 1), [O+0x20], 0, inst+0x48}` and check V1 and O
  first: the engine's own activation faults without them (C11). Copy the track's plug, not
  AntEvalHelper's, which drops the old controller (C26). Swap and restore with `0x14088A9A0` /
  `0x14088AA50`, keep our own reference to the saved controller (C13), and touch reference counts
  only on the track's thread, since they are not atomic (C12).
- **R1, which time to write.** The track-local time, not film time minus the clip's start (M4).
  It is absolute only while flags 0x02, 0x04, 0x08 and +0xDD bit 0 are clear. A forward jump
  across N markers lands after N+1 updates (C19), so a frame-by-frame render should let the pose
  land before it captures.
- **R1, a second way in.** An FBProxyControllerAsset node in a graph takes its owner block once,
  when it makes its controller, from an instance variable named at asset+0x38 (M2). A block put
  into that variable first would be driven without a hand-built controller. [inferred, untested]
- **R1, new risks.** The server MotionMachine can change the visible pose (M1) [live], so a
  client proxy may compete with it. A track whose data +0x8B is set copies flag 0x80 into its
  entity's +0x13C (C15). That is very likely the visibility byte the plugin writes to hide
  soldiers [inferred], so a cinematic could show a soldier the director hid. The update can also
  put a block in state 2, where the controller answers 0, when the service at
  [0x149840F40]+0x60 says so (C17); what that service is, is not known.
- **Live check 2.** FBProxyController hits also come from graphs and AntEvalHelper. +0x58 tells a
  graph's (the asset) from a track's (0) (M3).
- **Live check 3.** A track can be active through +0x170 instead of +0x160 (C07). Expect
  `q <T+0x158>` = P+0x60 (C16). During play expect 0x02, 0x04 and 0x08 clear, 0x80 set while an
  entry is active, and 0x40 near the end (C31).
- **Live check 4.** In step 1, also check that byte +0x2B of the descriptor is not 0; the fast
  lookup needs it (C14). Step 2 needs no call: for a soldier S, check `q <S+0xF20>` = S+0x1228,
  then `q <S+0x1268>` → X and `q <X+8>` → I (C08, M9). [inferred until checked]
- **Live check 6.** The redirect also stops the flag 0x80 copy and the +0x1A4 event (C02). After
  it, read T+0x154 and clear 0x04/0x08 if set. The events 0x795A83E1, OnStopped and 0x58331814
  can still end the track and put the saved controller back (C25).
- **R3 and live check 12.** A +0x40 swap shows at once on MotionMachine clip nodes. Only ANT
  ClipControllers built earlier keep the old data, so "no change" alone does not mean cached
  controllers (C34). Write pointers with `wptr`, never as typed bytes, and check what they point
  at first: a node's +0x28 must point at a ClipControllerAsset (table 0x14854C688). The 23:23
  crash was a mistyped pointer read by this evaluator (C35).
- **R2.** The ClipController time a scrub would write is +0x1C (TicksAbsolute in the engine's own
  dumper), and +0x68 is the clip length in ticks (C36, C37). Writing it is untested.

See 'Checked against decompiled code' in live-2026-12-06.md for corrections to this note's entity-event claims.
