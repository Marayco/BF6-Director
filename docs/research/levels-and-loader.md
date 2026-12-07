# Empty maps and a loader

Research note for BF6 Director. Campaign executable 1.0.387.51411.
Static analysis of the executable only. The running game was not touched for this note.
Addresses are absolute: image base 0x140000000, and the executable has no ASLR, so they are
also the run-time addresses.

## 1. Question and short answer

The questions:

1. Which levels the campaign ships, and how they map to missions.
2. How a level is chosen and loaded.
3. Which command-line arguments exist, and whether any skip intros, logos, menus or
   "press any key".
4. How to get an empty map: no NPCs, no mission, only the place.
5. How to load another level from inside the running game.
6. What a loader started by `bf6d` can do, without touching the install.

| Question | Short answer | Confidence |
|---|---|---|
| Levels | One campaign level, `GLA_SP_Campaign`, plus a boot level, `SP_BootLevel`. Each mission is a detached sub-level (a "DSub") loaded into the campaign level. The executable names only one DSub: `DSUB_SP_Infiltration`. The ordered mission list lives in the settings at run time (`SinglePlayerLevels.Levels`). One read gets it. | High for the structure. The names need the live read. |
| How a level loads | One function, `0x1435AF390`, posts a "load level" message carrying a level setup: level path, layer pairs, start point, mission DSub. The level-control entity, the campaign's mission start, the boot-from-context code and save reloads all call it. Only the very first level at server start takes another path (`0x1435AC062`). The campaign starts a mission by copying the running setup, writing the mission's DSub into it, and calling that function. | High (read from code). |
| Load from inside the game | The plugin can do what the campaign does: copy the running setup, set the DSub, call `0x1435AF390` on a game thread. Untested. | Medium. The thread and what the plugin loses across a load are open. |
| Loader from a cold start | The game has its own "start in mission X" path: `-forceCrossLaunch <DSub path>` writes a launch context and restarts the game with `-launchExperience` (corrected below, section 'Checked against decompiled code'). At boot, an entity reads the DSub from that context and loads the level named in its own data (presumably the campaign level) with that DSub. `-InitialDSubLevel` also exists, but it only reaches the first level the server builds from settings, which is probably the boot level. | Medium. Never run. |
| Skips | `-nosplash` removes the splash window only. "Press any key" has a test switch (`BFUI.AutoTestSkipPressStart`) that the plugin can set once attached. Generic `-Group.Field value` arguments are switched off in this build. No switch was found for intro movies or shader compilation. | Medium. |
| Empty map | No empty level ships. Levers: `Server.IsAiEnabled` (read once by the engine), layer pairs in the level setup, the DSub events `Preload`/`StreamIn`/`StreamOut`, and what the plugin already does (hide soldiers, interface off, freeze time). | Low until the live checks run. |

The most promising route: a plugin command that loads a chosen mission from inside the game
(Route 1). It copies the game's own way of starting a mission, so it needs no menus. For a
cold start, the game's own cross-launch (Route 2) is the candidate (corrected below, section 'Checked against decompiled code'). "Not loading what we do not
need" is out of reach for now: the mission's data loads as a whole. What can be cut is the
front end and the AI.

## 2. What the engine has

Evidence tags:

| Tag | Meaning |
|---|---|
| [static] | Read from the executable, at the address given. |
| [earlier-live] | A value seen in the running game in an earlier session (the plugin's settings dump, `build\live\settings-level-full.txt`, not committed). Not re-checked for this note. |
| [install] | Folder and file names under `<install>`, read only, names only. |
| [web] | From the web page given. |
| [inferred] | My reasoning from the above. |
| [unknown] | Not known. |

### 2.1 Levels and missions

| Name | Where it shows up | Tag |
|---|---|---|
| `Game/GlacierSP/Levels/SP_BootLevel/SP_BootLevel` | String `0x1485F5C38`. The level named in the launch context (2.6). | [static] |
| `GLA_SP_Campaign` | String `0x1485E4E80`. Stored by `0x140EA4110` at +0x510 of a telemetry object, next to `SP_BootLevel` (+0x528) and `SinglePlayer0` (+0x540). | [static] |
| `SinglePlayer0` | String `0x1485E4DE0`. The game mode in the launch context. | [static] |
| `Game/GlacierSP/Levels/DSUB_SP_Infiltration/DSUB_SP_Infiltration` | String `0x1485F6140`. The default DSub of `-forceCrossLaunch`. The only DSub named in the executable. | [static] |
| `gla_sp_campaign`, `sp_bootlevel` | Folders with `.toc` files under `<install>\Update\BF6_SAN1_DLC\Data\Win32\SP\game\glaciersp\levels\`. The tables of contents are not plain text; no names inside. | [install] |
| `mp_abbasid`, `mp_badlands`, `mp_eastwood`, `flow_mainmenu` | Folders under `<install>\Data\Win32\game\glaciermp\levels\` and `...\glacierflow\`. Shared data; not targeted by this executable as far as seen. | [install] |

The campaign has nine missions: Always Faithful, The Rock, Operation Gladius, Night Raid,
No Sleep, Moving Mountains, Nile Guard, Operation Ember Strike, Always Forward. Places include
North Africa, New York, Gibraltar and Tajikistan [web]. Which DSub is which mission is
[unknown], including which mission `DSUB_SP_Infiltration` is.

**The mission table.** The settings group `SinglePlayerLevels` (class `SinglePlayerLevelSettings`,
ClassInfo `0x1492EFA00`) has one field, `Levels` at +0x20 [static]:

| Part | Layout | Tag |
|---|---|---|
| `Levels` | Pointer to an array of pointers. The count is the u32 just before the array, with the top bit cleared (`[array-4] & 0x7FFFFFFF`). | [static] |
| Entry | 0x30-byte object (element type ClassInfo `0x1492EE460`, record `0x14ACE3C30`): string at +0x18, string at +0x20, 32-bit value at +0x28. | [static] |
| Entry +0x20 | A mission's DSub path. `0x141299AB0` copies it into the level setup's DSub slot (+0x20) before it loads a mission (at `0x141299BBE`). | [static] |
| Entry +0x18, +0x28 | Not read by any code I traced. | [unknown] |

Readers: `0x14129BA40` (entry +0x20 by index), `0x14129B930` (index of a name, compared
case-insensitively against entry +0x20), `0x1461AD5A0` (the same for the interface). They share
the cached group pointer at `0x149FE0C28`; the group getter is `0x1412A0AA0` [static]. In a
running mission the array was present [earlier-live].

### 2.2 The level setup, and the one function that loads a level

A level setup has this layout [static]. It is read off the code that builds, copies and frees
setups (`0x143687720`, `0x141299AB0`, `0x1411B8BA0`, `0x1404F0C20`):

| Offset | Type | Meaning | Tag |
|---|---|---|---|
| +0x00 | string | Level path. | [static] |
| +0x08 | array of {string key, string value}, 16 bytes each | Layer inclusion pairs. The empty array is the static `0x14806B030` (count 0 at `0x14806B02C`). | [static] |
| +0x10 | string | Filled from the level's default record when no DSub is given (2.4). | [static]; meaning [unknown] |
| +0x18 | string | Start point. | [static] |
| +0x20 | string | Initial DSub: the mission. | [static] |
| +0x28, +0x2C, +0x2E | u32, u16, u8 (corrected below, section 'Checked against decompiled code') | Unknown. `0x1404F0C20` clears +0x2E. | [static]; meaning [unknown] |

Helpers [static]: copy a setup `0x147412210(dst, src)`; set a string
`0x140C52160(string*, text, length)` (the engine makes its own copy); free a string
`0x1404F6F80`; free the pair array `0x1409DDA60`.

**`0x1435AF390(const LevelSetup* setup, byte b, bool flag)`** [static]:

1. Allocates a 0x48-byte message (table `0x1488484F0`, ids `0xC6E40BA0` and `0xF8429A0E`).
2. Copies the setup into it at +0x18 (`0x147412210`) and stores `flag` at +0x44.
3. Finds the queue registered under `0x98BE5555` (tree at `0x149381F38`) and posts the message
   through `0x1421AC2F0` with the float 0.6 (`0x148A583A0`), [inferred] a delay in seconds.
4. Calls `0x1435E2620` on `[0x149875B30]+0x98`.

`b` only goes to the allocator, and every caller leaves it as whatever the register holds
[static], so it is [inferred] unused. The setup now running is at
`[[0x149875B30]+0xB8]+0x148` [static]: RestartLevel reads it there (`0x140E0EDFA`), and so does
the campaign (`0x141299B73`). `[0x149875B30]+0xB8` is null outside a level [inferred from the
null checks] (corrected below, section 'Checked against decompiled code').

### 2.3 Who calls it

| Caller | What it does | Tag |
|---|---|---|
| Event handler `0x140E0ED70` of ServerLevelControlEntity (slot 5 of table `0x1485D1D08`; BFServerLevelControlEntity's table `0x148623388` shares it) | `LoadLevel` (`0xE9F0E7F5`): `0x140E0F120` builds a setup from the entity's data and posts it (`0x140E0F48C`). `RestartLevel` (`0x3037A544`): posts the running setup again (`0x140E0EE12`). `0x0213036D`: the same builder with the flag set; name unknown. `0x56203A8A`: `0x140E0EE40`; name unknown. | [static] |
| `0x141299AB0`, called on `[0x149852BC8]`, the save-game manager ([inferred] BFSaveGameManager, 0xE8 bytes) | Needs `ProfileOptionsManager.EnableLoad` (+0x21, checked at `0x141299B17`). Picks the save slot (`0x1410F1B30(1)`). With no save in the slot: copies the running setup, sets +0x20 to the +0x20 string of mission number `[manager+0xE0]` in `Levels`, posts. With a save: sets the level and the layer pairs from the slot's record, posts. | [static] |
| `0x1411B8BA0`, boot from the launch context | Reads `DSubLevel` (`0x1411B8C67`) and `ContinueFromCheckpoint` (`0x1411B8CE8`). Continue with a save: calls `0x141299AB0`. Otherwise builds a new setup: level = a string property of the entity's own data (field hash `0xB2499485`), +0x20 = the context's DSub; posts at `0x1411B8E6A`. | [static] |
| `0x1404F0C20` | Copies the running setup, applies a save game (`0x14363BBE0`), posts. | [static] |
| `0x140E0F718`, `0x140E48DEC`, `0x14129A2B0`, `0x14139D23A`, `0x14140C195`, `0x1435AF150`, a jump at `0x1412A1238` | Not read. | [static] |

The event ids are djb2 hashes with xor (`h = 5381; h = h * 33 ^ c`) of plain names. Matches:
`LoadLevel`, `RestartLevel`, `Activate` (`0xDEAA09DC`), `Deactivate` (`0x72F6CC1D`), `Preload`
(`0xCE6D3F44`), `StreamIn` (`0xD27BC17E`), `StreamOut` (`0x21F3F677`) [static, names by hash].

Which thread normally runs `0x1435AF390` is [unknown]. Entity events run in the server's update
[inferred]. The message is handled later, through the queue [static], so the caller's thread
probably matters less than for a direct call [inferred].

### 2.4 How the first level is chosen at start-up

The server start (`0x1435AC062`) builds the first setup [static]. If its creation info names a
level, it copies that (`0x147412370`). Otherwise it calls `0x143687720`, which reads the
settings group `Game` (GameSettings) and the command line:

| Setup part | Source | Tag |
|---|---|---|
| Level (+0x00) | `Game.Level` (+0x20). Or `Game.InstallationLevel` (+0x60) when `[0x149FCE618]+0x1C0` is set and that string is not empty. | [static] |
| DSub (+0x20) | `-InitialDSubLevel <path>` (read at `0x143687939`; default `Game.InitialDSubLevel`, +0x38). Skipped when empty or when it starts with a dash. | [static] |
| Start point (+0x18) | `Game.StartPoint` (+0x90), when a DSub was given. | [static] |
| No DSub given | `0x143687A40(level, start point)` picks a record from a per-level table (`[0x149909170]+0x20`, records 0x18 bytes: name, ?, default flag at +0x10): the record named like the start point, or the first default one. Its name goes to +0x10. | [static] |
| Layer pairs (+0x08) | `Game.DefaultLayerInclusion` (+0x70), parsed by `0x14366BEE0`. | [static] |
| Save game | `-saveGame <name>`, applied after the setup is built (`0x1435AC55F` → `0x14363D650`). | [static] |

`-startpoint <name>` is written into `Game.StartPoint` at boot (`0x1404EE410`, write at
`0x1404EE4E3`) [static].

Which level is first in this build is [unknown]. The launch context names `SP_BootLevel` as
its level, so the boot level is probably first [inferred]. Then `-InitialDSubLevel` would be
applied to the boot level, where a mission DSub may not exist. The engine reports that case
with "DetachedSubLevel '%s' not found. Did you build it with the current level?" (`0x14884F290`,
used at `0x1435F5D2D` and `0x1435F6C70`) [static]. Live check 3 settles it.

In a running mission, `Game.InitialDSubLevel` held a string of its own, not the shared empty
string `0x149840FA4`; `Game.StartPoint` and `Game.InstallationStartPoint` were empty
[earlier-live].

### 2.5 Sub-levels, layers and beats

- **DSub control.** ServerDSubLevelControlEntity (table `0x14884FCF0`) handles `Preload`,
  `StreamIn` and `StreamOut` in slot 5, `0x1435F3680` [static]. Logic can stream a DSub in and
  out without a level load [inferred].
- **DSub manager.** After a DSub change, `0x1435F5DC4` sends a message to every connection
  (`0x1435DEC90` over `[[0x149875B30]+0x98]+0x45C8` to `+0x45D0`) and records `DSubLevel` in a
  data object (`0x1435F670D`) [static]. Its meaning is [inferred].
- **Layer pairs.** `0x14366BEE0` splits `Game.DefaultLayerInclusion` at `;` (`0x1485E2988`),
  then at `=` (`0x1485A6404`) [static]. One key is known: `IsSaveGame` (`0x1486121E8`), which
  `0x141299DA0` removes and sets again [static]. `GameMode=SinglePlayer0` is likely another
  [inferred]. `Game.EnableDefaultLayerInclusion` (+0xD2) was True [earlier-live].
- **Beats.** The content-beats runtime has BeatSubLevelManager, SubLevelControlBeat (0x1730
  bytes) and ServerBeatDirectorEntity [static]. How beats choose sub-levels is [unknown].
- **Scenery versus mission logic.** Whether a mission's DSub carries the scenery, the logic, or
  both is [unknown]. This decides how an empty map can be made.

### 2.6 The launch context: the game's own "start in mission X"

[static], all of it:

1. The boot code `0x1404EB270` asks for `-forceCrossLaunch` (`0x1404EB5FA`). If present, it calls
   `0x1410F3BE0`.
2. `0x1410F3BE0` builds a context: Level = the `SP_BootLevel` path; DSubLevel = the argument's
   value, or `DSUB_SP_Infiltration` when there is none; GameMode = `SinglePlayer0`;
   ContinueFromCheckpoint = false; a DeeplinkUrl `home?interactableId=...`.
3. `0x1410F34B0` writes it, with ExperienceType 1, to `launchcontext.dbo` (`0x1485F5D60`) in a
   folder under `%TEMP%` (`0x1410F1220`; the folder's name comes from `0x149F0CEC0`, set at run
   time).
4. `0x1410F2B80` builds a new command line from the current one. It removes `-Level `,
   `-forceCrossLaunch` and `-Game.DefaultLayerInclusion` with their values, then adds
   `-launchExperience` and `-dataPath "<path>"` (`0x1410F2D14`; the path from `0x1410F2560`: the
   module's folder plus `SP\`) (corrected below, section 'Checked against decompiled code').
5. `0x1410F2950` starts that command line (CreateProcessA at `0x1410F2A6E`) and ends the current
   process with exit code 0 (TerminateProcess at `0x1410F2AD1`) (corrected below, section 'Checked against decompiled code').
6. At the next start, `0x1410F1570` loads `launchcontext.dbo` only when `-launchExperience` is on
   the command line, into the data object at `0x1492A8B90`.
7. Readers: the boot interface (`0x146341E8F`), `0x1411B8BA0` (2.3), and the Lua module
   `launchcontext` (registered by `0x1404EAB60`; functions `getExperienceType`, `get`, `isValid`,
   `0x1410F4310`).

So the executable has a complete path from one argument to a running mission [static]. It has
not been run [unknown]. Two weak points: whether `-dataPath` (module folder plus `SP\`) is right
when the campaign executable relaunches itself, and the platform hand-over (2.8) (corrected below, section 'Checked against decompiled code').

### 2.7 The command line

| Fact | Address | Tag |
|---|---|---|
| Argument store: +0x00 count, +0x08 argument array. Filled once by `0x140C645D0` (flag `0x149840EFD`). | `0x14A05AF40` | [static] |
| `commandline.txt` (`0x1485A7280`) is read from the current folder first. Its arguments win; real arguments are added only when not already there (`0x140C59170`, `0x140C59900`). | `0x140C645D0` | [static] |
| Argument prefixes: `-` and the en dash (0x96); one or two dashes; `+name` also accepted. | `0x1485A66E8` | [static] |
| Getter `0x140C59240(store, name, default)`: case-insensitive. Returns the next token when that is not itself an argument, else the argument itself (a bare `-x` returns `-x`), else the default. Presence test: `0x140C59030`. | | [static] |

Arguments the code reads one by one, relevant here [static]:

| Argument | Reader | Effect |
|---|---|---|
| `-InitialDSubLevel <path>` | `0x143687720` | DSub of the first setup built from settings (2.4). |
| `-startpoint <name>` | `0x1404EE410` | Writes `Game.StartPoint`. |
| `-saveGame <name>` | `0x1435AC062` | Save applied to the first setup. |
| `-forceCrossLaunch [path]` | `0x1404EB270` | Launch context and restart (2.6). |
| `-launchExperience` | `0x1410F1570` (text search) | Loads the launch context. |
| `-nosplash` | `0x144F3EAA0` | No splash window. Nothing else. |
| `-dataPath`, `-skipcfg`, `-loadPlatformGameCfg` | `0x1454D9751`, `0x1454E0670` | Data folder; `Scripts\[Win32]\Game.cfg` is not loaded unless asked. |
| `-RenderDevice.Fullscreen*`, `-noBorder`, `-noResize`, `-mainWindow` | `0x146001B50` and others | Window. |
| `-Timeline.RenderFrames` | `0x1453F5900` | Not explored here. |

No argument was found for movies, intros, menus or "press any key" [static: none among the
getter's call sites].

**Generic `-Group.Field value` arguments are switched off.** The Lua start-up `0x144F47170` runs
`commandLine = {}` (built by `0x142183890`: `commandLine = {` then `}`, nothing between) and
`allowCommandlineSettings = false` (the literal `f` plus `alse` at `0x1485219B5`) before
`Scripts/Game/Startup.lua` [static]. The code that touches the argument store (137 references
in 86 functions or function pieces): the ones I read take single names, and none sits in the
settings manager's code [static]. I did not read all 86. So such arguments are ignored, except names the code
reads one by one, like `-RenderDevice.FullscreenWidth` [inferred]. Other notes in this folder assume these arguments
work; live check 10 settles it.

### 2.8 Boot flow, intros, "press any key", loading screens

- The interface's boot flow, `BFUIBootFlowStateDriver` (`0x147BBEEB0`), has the bindings
  `IntroStateBinding`, `ShadersStateBinding`, `ControllerPairingStateBinding`,
  `CompletedStateBinding` and the flags `HasUnlocks`, `FromBoot`, `PrologueCompleted`,
  `FromPrologue`, `BootFromActivites` [static].
- Its update `0x1463418D8` reads `BFUI.AutoTestSkipPressStart` (+0x6E) at `0x146341B45` and
  skips a state step when it is set; `0x14633BD25` reads it too [static]. That this is the
  "press any key" screen is [inferred].
- It asks the launch context at `0x146341E8F` (`0x1410F1810`, then `0x140C6EE60`) and moves to
  state 3 on the result [static]; meaning [inferred].
- `BFUI.LoadingMoviesEnabled` (+0x6C, True [earlier-live]): no reader through the group's
  main cache `0x1497D04E8` [static]. Read elsewhere or not at all: [unknown].
- `BFUI.QuitToFrontend` (+0x68) is read at `0x145FE1CDE` [static].
- Shader compilation: `BFSettings.EnableShaderPreload` (+0x47, True [earlier-live]) exists;
  not traced [unknown].
- The platform hand-over: the first process ends and a second one starts during platform
  start-up (seen live by this project). The executable has no 0x1337 constant [static]. Whether
  arguments and the current folder survive the hand-over is [unknown] (live check 4).

### 2.9 Levers for an empty map

| Lever | Evidence | What it may do |
|---|---|---|
| `Server.IsAiEnabled` +0x157 (True [earlier-live]) | Read once, at `0x140E47C13` (code piece `0x140E47BA4`, cache `0x1498409A0`). When 0, two objects made through the function pointers `0x149851EE0` and `0x149851ED8` (kept at +0x238 and +0x240 of their owner) are not made [static]. | [inferred] the level's AI system. When the read happens (start-up or each load) is [unknown]. |
| `ServerGame.DisableCutscenes` +0x9B, `LoadSavePoint` +0x9C, `SavePoint` +0x28 | No reader through the group's cache `0x149FDE4D8` (34 uses; only `Playlist` +0x30, at `0x140E0C005`) [static]. | [unknown]. Maybe read by level logic, maybe dead. |
| `BFSPEncounter.DisableUnspawnLogic` +0x20 (True), `DiceAISpawnSettings.GamemodeAutoSpawn` +0x20 (False) | Settings exist [static]; values [earlier-live]. | [unknown] |
| Layer pairs | 2.5 | Depends on the keys the level uses [unknown]. |
| DSub `StreamOut` | 2.5 | Could remove a mission's sub-level at run time [inferred]. |
| What the plugin does today | Hide soldiers, interface off, ground and particles off, freeze time. | Visual only; the AI keeps running. |

### 2.10 Classes for live counts

Found from each class's type function (`lea rax, [ClassInfo]; ret`) and the `.rdata` slot that
holds it, slot 0 of the class's table by this project's earlier findings [static]. The ClassInfo
is the parent pointer of the class's 8-byte reference record in `re\typemap.json` [static].

| Class | ClassInfo | Table |
|---|---|---|
| ServerLevelControlEntity | `0x149952F10` | `0x1485D1D08` |
| BFServerLevelControlEntity | `0x14996A690` | `0x148623388` |
| ServerDSubLevelControlEntity | `0x149AB80D0` | `0x14884FCF0` |
| ServerDSubLevelManagerEntity | `0x149AB81F0` | `0x14884FDD8` |
| ClientDSubLevelManagerEntity | `0x149AB6A50` | `0x14884B2B0` |
| ServerSubLevelEntity | `0x149AA99E0` | `0x1488482A0` |
| ClientSubLevelEntity | `0x149AB7050` | `0x14884AF58` |
| ServerSPAICharacterSpawnEntity | `0x149974420` | `0x148643230` |
| ServerDiceAISpawnerEntity | `0x14996F2C0` | `0x14862CCA8` |
| ServerSinglePlayerStartPointEntity | `0x1499659B0` | `0x14860FCA8` |
| ServerBFCheckpointEntity | `0x14995F6B0` | `0x1486010C0` |
| ServerBeatDirectorEntity | `0x14999AAE0` | `0x148713248` |
| MoviePlayerEntity | `0x149ACE490` | `0x1488C1530` |
| StreamingMoviePlayerEntity | `0x149ACE820` | `0x1488C1C00` |
| BFUISinglePlayerLoadingScreenWidgetEntity | `0x1497E79D0` | `0x147BB7450` |

## 3. Routes ranked

| # | Route | Gives | Risk | First experiment |
|---|---|---|---|---|
| 1 | Plugin loads a mission from inside the game: copy the running setup, set +0x20, call `0x1435AF390` on a game thread. | Any mission, no menus. Also a cheap "restart this mission". | Medium | Live checks 1 to 3 (read only), then 11. |
| 2 | The game's own `-forceCrossLaunch <DSub path>`. | Cold start straight into a mission, done by the game. | Medium (corrected below, section 'Checked against decompiled code') | Live check 9 (the player starts the game with the argument). |
| 3 | Plugin sets front-end switches right after it attaches: `BFUI.AutoTestSkipPressStart` 1, `BFUI.LoadingMoviesEnabled` 0. | Fewer screens before Route 1 or 2. | Low | Live check 6, then set them before the "press any key" screen. |
| 4 | Empty map: `Server.IsAiEnabled` 0 before a Route 1 load, then `StreamOut` of logic sub-levels if they exist, then hide and freeze as today. | A mission's place with no AI. | Medium-high | Live check 12. |
| 5 | `-InitialDSubLevel`, `-startpoint`, `-saveGame` on the command line, or in a `commandline.txt` in a folder the loader picks. | A mission at start without a restart, if the first level is the campaign level. | Low to try; probably no effect | Live check 3 decides it before any launch. |
| 6 | Load a multiplayer map folder in the campaign executable. | More places. | High | None yet. |

### Route 1: a "level load" command in the plugin

- **How.** One call on a game thread, as the campaign's own `0x141299AB0` does it:
  1. Allocate 0x30 bytes. Copy the running setup into them: `0x147412210(buffer, S+0x148)`,
     where `S = [[0x149875B30]+0xB8]`.
  2. Set the mission: `0x140C52160(buffer+0x20, path, length)`, with the path from the mission
     table (live check 2). Leave the rest, so the layer pairs and level stay as they are.
  3. Post: `0x1435AF390(buffer, 0, 0)`.
  4. Free the copy: `0x1404F6F80` on +0x20, +0x18, +0x10 and +0x00, `0x1409DDA60` on +0x08.
  Run it where the plugin already runs calls on a game thread (a table-probe slot, as the free
  camera's switch does). Before it: free camera off, time running. Right after posting: take
  table probes off objects the level owns, because the load tears them down.
- **Known.** The setup layout, the copy, string and post functions, where the running setup is,
  and that the game does exactly this [static].
- **Unknown.** Whether posting from that thread is safe. What the second argument does. What
  the plugin keeps across a load (Present hook: probably; GameView and FreeCamera: unknown). Whether
  loading in the same level keeps the scenery loaded and only swaps the DSub.
- **Risk.** Medium. A wrong call can crash the game. A right call ends the player's current
  mission, so tell them first.
- **First experiment.** Live check 11: re-post the running setup unchanged (what `RestartLevel`
  does), then a different DSub.

### Route 2: the game's own cross-launch

- **How.** Start `<install>\SP\bf6.exe -forceCrossLaunch Game/GlacierSP/Levels/<DSub>/<DSub>`.
  The game writes the context, restarts itself with `-launchExperience` (corrected below, section 'Checked against decompiled code'), and the boot code
  loads the level named in its entity's data, [inferred] the campaign level, with that DSub
  (2.6, 2.3). `bf6d launch --exe <install>\SP\bf6.exe --
  -forceCrossLaunch <path>` can pass it when launching is allowed; the player can also add it to
  their own start. Nothing under `<install>` changes; the context file goes under `%TEMP%`.
- **Known.** The whole chain in code [static].
- **Unknown.** The `-dataPath` it adds, the platform hand-over on the restart, the conditions
  `0x1411B8BA0` checks first (entity +0x58, +0x59, +0x5B, +0x5C, +0x5D and the manager's +0x50),
  and whether the intro and the "press any key" screen still show.
- **Risk.** Medium: the restart may not survive the hand-over, and a bad DSub path gives the
  "not found" error (corrected below, section 'Checked against decompiled code'). Do not put `-forceCrossLaunch` in a `commandline.txt`: it would be read
  again after the restart [inferred].
- **First experiment.** Live check 9 with the default DSub.

### Route 3: front-end switches from the plugin

- **How.** `setting set BFUI 0x6E bool 1` and `setting set BFUI 0x6C bool 0` as soon as the
  plugin is in, before the boot flow reaches those screens.
- **Known.** The boot flow reads +0x6E [static].
- **Unknown.** Whether +0x6C has a reader. Whether the plugin can be in before the first screen.
  Shader compilation and intro movies have no known switch.
- **Risk.** Low. `setting restore` puts them back.

### Route 4: an empty map

- **How.** `setting set Server 0x157 bool 0`, then a Route 1 load. Count soldiers with
  `actor soldiers`. If the mission's logic sits in sub-levels of its own, `StreamOut` them
  through a ServerDSubLevelControlEntity. Hide and freeze what is left, as now.
- **Known.** The switch's one reader [static]. The DSub events [static].
- **Unknown.** Whether the switch is read per load. Whether a mission runs without AI or stalls.
  Which sub-levels carry scenery and which carry logic.
- **Risk.** Medium-high. Mission logic may wait forever for AI that never comes. That can be
  fine for filming, but may also break streaming.

### Route 5: native start arguments

- **How.** `-InitialDSubLevel <path>` (with `-startpoint`, `-saveGame` if useful).
- **Known.** They are read in this build [static].
- **Unknown.** Which level they reach first. If it is the boot level, they do not help [inferred].
- **First experiment.** Live check 3. Only if `Game.Level` is the campaign level is this worth
  a start.

### Route 6: multiplayer maps

Folders for three multiplayer maps are in the shared data [install]. Nothing shows whether this
executable can load them, or with which game mode and layers [unknown]. Not for now.

## 4. Live checks for the lead

`r`, `str`, `find`, `setting`, `vcall` and `actor` are the plugin's commands (`docs\WORKFLOW.md`).
"`a+0x10`" means: add 0x10 to the value read before. Checks 1 to 8 only read. Check 9 needs the
player to start the game. Checks 10 to 12 change the game: tell the player first.

1. **The setup now running.** `r 0x149875B30 8` gives G. `r G+0xB8 8` gives S (0 in menus) (corrected below, section 'Checked against decompiled code').
   `r S+0x148 0x30` gives five pointers. `str` the ones at +0x00, +0x10, +0x18 and +0x20. For
   the array A at +0x08: `r A-4 4` gives the count n (clear the top bit); `r A n*16`; `str` each
   key and value.
   Expected: +0x00 is the campaign level's path, +0x20 a `.../DSUB_SP_<Name>/DSUB_SP_<Name>`
   path, and the pairs hold something like `GameMode`/`SinglePlayer0`, perhaps `IsSaveGame`.
   Settles the setup layout and names the running level and DSub.
2. **The mission table.** `setting get SinglePlayerLevels 0x20 uint` gives the field's
   `address` F. `r F 8` gives A. `r A-4 4` gives n (clear the top bit). `r A n*8` gives the
   entries. For each entry E: `r E 0x30`, then `str` the pointers at E+0x18 and E+0x20, and note
   the u32 at E+0x28.
   Expected: about nine to eleven entries, each +0x20 a DSub path, +0x18 a short name or id.
   Settles question 1.
3. **The `Game` strings.** For each offset 0x20, 0x38, 0x60, 0x70, 0x80, 0x90:
   `setting get Game <offset> uint` gives F; `r F 8` gives P; `str P 200`.
   Expected: Level, InitialDSubLevel (the running mission), InstallationLevel,
   DefaultLayerInclusion (pairs joined with `;`), and two empty strings.
   If Level is the boot level, Route 5 is out. If it is the campaign level, Route 5 is worth a try.
4. **The arguments that reached the game.** `r 0x14A05AF40 0x10`: u32 count at +0, array pointer
   at +8. `r <array> count*8`, then `str` each (corrected below, section 'Checked against decompiled code').
   Expected: the executable path and the start's arguments. Shows whether arguments survive the
   platform hand-over.
5. **The save-game manager.** `r 0x149852BC8 8` gives M. `r M+0xE0 1` gives the mission number,
   `r M+0x50 1` a flag.
   Expected: the mission number points at the running DSub's row from check 2.
6. **Switches.** `setting get Server 0x157 bool` (expect 1), `setting get ServerGame 0x9B bool` (0),
   `setting get ServerGame 0x9C bool` (0), `setting get BFUI 0x6C bool` (1),
   `setting get BFUI 0x6E bool` (0), `setting get Client 0x179 bool` (0),
   `setting get ProfileOptionsManager 0x21 bool` (1).
   Expected: the values of the earlier dump.
7. **The launch context.** `r 0x1492A8B90 0x10`: zero unless the game started with
   `-launchExperience`. `r 0x149F0CEC0 0x20`, then `str` any pointer in it: the folder under
   `%TEMP%` for `launchcontext.dbo`.
8. **What is in the level.** `find <hex> 100 8 rw` with these table addresses as little-endian
   bytes: ServerSubLevelEntity `a082844801000000`, ClientSubLevelEntity `58af844801000000`,
   ServerDSubLevelControlEntity `f0fc844801000000`, ServerDSubLevelManagerEntity
   `d8fd844801000000`, ServerLevelControlEntity `081d5d4801000000`, BFServerLevelControlEntity
   `8833624801000000`, ServerSPAICharacterSpawnEntity `3032644801000000`,
   ServerDiceAISpawnerEntity `a8cc624801000000`.
   Then `find 47616d652f476c616369657253502f4c6576656c732f 200 1 any` (the text
   `Game/GlacierSP/Levels/`) and `str` each hit.
   Expected: a few objects of each class, and every level and DSub path the game holds.
9. **Cross-launch (the player starts the game).** Start with
   `-forceCrossLaunch Game/GlacierSP/Levels/DSUB_SP_Infiltration/DSUB_SP_Infiltration`.
   Expected: the game restarts itself once and comes up in that mission without the main menu (corrected below, section 'Checked against decompiled code').
   Then check 4 (expect `-launchExperience` and `-dataPath`) and check 7 (expect non-zero).
   Refuted if it stops at the restart, or lands in the menu.
10. **Do generic settings arguments work? (the player starts the game).** Start with
    `-BFUI.LoadingMoviesEnabled false`, then `setting get BFUI 0x6C bool`.
    Expected from this note: 1, the argument ignored. If 0, they work, and Route 3 can move to
    the command line.
11. **The load function (changes the game).** Free camera off, `time resume`. With the table
    probe on the GameView (`[0x14986C4F8]+0xB0`) that the free camera already uses:
    `vcall <GameView> 28 0x1435AF390 <S+0x148> 0 0`.
    Expected: a loading screen after about 0.6 s, then the same mission from its start.
    For another mission, before that call: `vcall <GameView> 28 0x140C52160 <S+0x168> <text>
    <length>`, with `<text>` the E+0x20 pointer from check 2. This changes the running setup in
    place; the load replaces it anyway (corrected below, section 'Checked against decompiled code'). Expected: that mission loads.
    Refuted if nothing happens (the queue is not served from that thread) or the game stops.
    Take the table probes off right after.
12. **AI off (changes the game).** `setting set Server 0x157 bool 0`, then the load of check 11,
    then `actor soldiers`. Expected, if the switch works: only the player's soldier.
    Then `setting restore Server 0x157`.

## 5. Open questions

1. Is the first level at start-up the boot level or the campaign level? (Check 3.)
2. Which DSub is which mission, and what are entry +0x18 and +0x28 in `Levels`? (Check 2.)
3. Do arguments and the current folder survive the platform hand-over? (Check 4.)
4. Is `0x1435AF390` safe from the thread of GameView slot 28? What is its second argument?
5. What does the plugin keep across a level load: the Present hook, the GameView and
   FreeCamera, its table probes?
6. Do mission DSubs hold the scenery, or only the mission? Does the campaign level load with no
   DSub, and what is its default record?
7. Which layer keys does the campaign use besides `IsSaveGame`?
8. When is `Server.IsAiEnabled` read, and what are the two objects it gates?
9. What are events `0x0213036D` and `0x56203A8A` of the level control entity?
10. Is the `-dataPath` of the cross-launch right when the campaign executable restarts itself? (corrected below, section 'Checked against decompiled code')
11. Where are the intro and the shader-compile screens decided, and does
    `BFUI.LoadingMoviesEnabled` have a reader?
12. Can this executable load the multiplayer maps in the shared data?

## 6. Sources

- The campaign executable, build 1.0.387.51411, a copy in `re\`, read with capstone from Python
  (`tools\research\common.py`, `tools\research\disasm_func.py` and small scripts not kept).
- `re\typemap.json`, `re\type_names.txt`, `re\settings_dump.txt`: type and settings tables made
  by `tools\research`.
- `build\live\settings-level-full.txt`: settings values from an earlier live session, not
  committed.
- `docs\WORKFLOW.md`: the plugin's commands.
- `docs\research\web-cinematics-campaign.md`, `docs\research\web-frostbite-modding.md`: other
  notes on the same ground. Where they assume `-Group.Field value` arguments, see 2.7.
- Folder names under `<install>`, read only.
- Mission list: https://www.gfinityesports.com/article/battlefield-6-campaign-full-mission-list-and-story-length [web]

## Checked against decompiled code (2026-12-07)

Two passes checked this note against the executable [static]: Hex-Rays pseudocode of the
functions the routes rest on, then an independent reviewer who re-read the disassembly and tried
to overturn each verdict. Of the 34 claims checked (L1 to L34), 23 are confirmed, none is wrong
and corrected, 11 are partly right and none is left unsettled statically; the reviewer moved four
verdicts (L7 and L19 from confirmed to partly right, L20 from wrong to partly right, L29 from
partly right to confirmed). It also raised seven points the first pass had missed (M1 to M7),
three of which show the note's text to be wrong (M1 to M3); the gravest is that Route 2's
cross-launch is expected to crash this install.

Rows are [static] unless tagged. G = `[0x149875B30]`; S = `[G+0xB8]`, the level object;
server = `[G+0xC8]`; msg = the 0x48-byte message `0x1435AF390` posts.

| Claim (short) | Verdict | What the code shows (with addresses) |
|---|---|---|
| L19, M1, M2. The cross-launch strips three arguments, adds `-dataPath` (module folder plus `SP\`), starts the new command line and ends the old process with code 0 (2.6 steps 4-5; Route 2; live check 9; open question 10) | partly right | The strip list holds. 0x1410F1D80 cuts from the first match (0x143018730) to the next '-' (0x1410F1E76-0x1410F1EB4), so a value that contains '-' is cut there. The exe started is not the running one. 0x1410F2950(exe, args) quotes exe as the first token and calls CreateProcessA with lpApplicationName NULL (0x1410F2964-0x1410F2A6E). In 0x1410F2B80, with experience type 1 (0x1410F383A), IsDigitalOrISOBuild (ExperienceSettings+0x2C, read at 0x1410F2BD9; True [earlier-live]) and the Steam flag [0x1493836F1] set (`sete` after `SteamInternal_SteamAPI_Init` returns 0, 0x144F500B6), exe = 0x1410F2560(0x1410F1F30()) (0x1410F31BF-0x1410F31E4). 0x1410F1F30 is GetModuleFileNameA(NULL); 0x1410F2560 joins its folder (0x140C52720 keeps the trailing separator), `SP\` (0x1485F5D74) and the exe name, so `<install>\SP\bf6.exe` starts `<install>\SP\SP\bf6.exe`. Digital without Steam: a platform launch with "bf_content004" (0x1410F328B), no CreateProcessA. Not digital: 0x1410F2B10 adds `SP\` only when [0x149908AC0] != 0, else the same exe. Unknown experience types crash on purpose (0x1410F326B, 0x1410F32C5, 0x1410F3456). When CreateProcessA fails, 0x1410F2A78-0x1410F2AA9 logs "LaunchCurrentExeCreateProcessLastError" and 0x1410F2ABC (`mov dword ptr [0],edi`) crashes; TerminateProcess(GetCurrentProcess(), 0) runs only on success. M1: `-dataPath` is appended at 0x1410F301F only when the command line lacks it (0x1410F2FFA); its value is 0x1454D96F0() (0x1410F3048): the `-dataPath` argument, else `GAME_DATA_DIR`, else a path from the module. **Correction:** 0x1410F2560 builds the exe path, not `-dataPath`, which is the running game's own and consistent. On this install the cross-launch is expected to run `<install>\SP\SP\bf6.exe`, a path that should not exist (not checked: the install is off-limits), and then crash (M2). The web notes' "starts the same exe again" is wrong for this build. |
| L7, M3. The running setup is at S+0x148 (RestartLevel reads it at 0x140E0EDFA, the campaign at 0x141299B73), and S is null outside a level (2.2; live check 1, "S (0 in menus)") | partly right | The addresses hold (0x141299B73-0x141299B85, 0x140E0EDFA-0x140E0EE0B). The null part does not. [G+0xB8] has one writer, `mov [rdx+0xb8],rsi` at 0x1435AEACA (rdx = G, reloaded at 0x1435AEAB2), once per load. G's constructor 0x1404F0540 zeroes it, and nothing clears it after that. A level change releases the old level at 0x1435ADEAA-0x1435ADEC8: `mov [r13+0x80],rbx` clears server+0x80, `lock xadd [rcx+8],-1` drops the reference, and the last reference deletes it through [vtable+0]. [G+0xB8] is left as it was. The level destructor 0x140E47A50 and its base 0x1435A21A0 never reference 0x149875B30. The null tests at 0x140E0EDAF (RestartLevel), 0x141299C40 and 0x14140BD50 only matter before the first level. **Correction:** S is null only before the process's first level. After that it stays set, in a boot or front-end level too, and between the release at 0x1435ADEAA and the next store it can point at a freed level. To tell a load from a running level, read the server: +0xD9 or +0xF1 set means a load is in progress, +0xF8 is the level being loaded, +0x80 the running level. |
| L30. The message is handled later, through the queue, so the caller's thread probably matters less [inferred] (2.3) | partly right | Handler 0x1435AEEC0 takes the type at [msg+0xC]: 0xAB12C7A3 re-post, 0xB455ADA6 quit, 0xF8429A0E load. A load, in order: busy (server+0xD9 at 0x1435AEEF5, +0xF1 at 0x1435AEF02) goes to 0x1435AF157, which calls 0x14487F690(type 0x1495E52F8, new setup, server+0xA0, 0, &byte) and returns. Server.AllowInterruptLevelLoading ([server+0x88]+0x166, 0x1435AEF16) off with server+0xF8 set returns at 0x1435AF150: the post is dropped. An empty level path does not end the handling: server+0xF0 = 0, a call to 0x1435AF4C0, then 0x1435AEF7E and a full load. No running level (server+0x80 null) goes straight to a full load (0x1435AEF57). Otherwise server+0xD9 = 1 and the predicate (slot 11) chooses keep (server+0xF0) or a full load. Each path that goes on copies the setup to server+0xA0 (0x1435AEF97). **Correction:** a post made while a load runs is handed to 0x14487F690 (probably kept as pending; not read yet) or dropped. Check the server flags before posting and read them back afterwards. |
| L31. Unknown: whether a load in the same level keeps the scenery and only swaps the DSub (Route 1; open question 6) | partly right | The predicate 0x1436875B0 (server slot 11) takes the new setup in r8 (0x1436875BF). It returns 0 unless GameSettings+0xD4 (KeepResourcesOverTransitions) is set (0x1436875FE), the level paths match (0x14368762F), the GameMode pairs match and the new setup's +0x2C is clear (0x143687700). A kept level gets the setup through 0x143686060(level+0x118, setup) (0x1435AF137) unless +0x2E is set (0x1435AF07D). Otherwise the handler asks for a full load with `mov byte [rdi+0xF1],1` (0x1435AF019). Slot 17 (`call [rax+0x88]` at 0x1435AF020) is 0x1435AF270, `movzx eax,byte [rcx+0xDB]; ret`, in all three server tables that carry this handler (0x148847D30, 0x1485D6D08, 0x1485FB110). If [server+0xDB] is set and [server+0xDC] clear, the handler tail-jumps to [[server+0xE8]]+0x28(server+0xA0, [server+0x98], count) (0x1435AF03B-0x1435AF068); otherwise the server update does the load. **Correction:** KeepResourcesOverTransitions was False [earlier-live], so every Route 1 load is a full reload. Slot 17 only reads +0xDB; the first pass had it run the load. |
| L32. Live check 11: write the new DSub into the running setup (`0x140C52160` on S+0x168), then post S+0x148; "the load replaces it anyway" (section 4, check 11) | partly right | The handler passes level+0x148 as the old setup to the predicate (0x1435AEF64) and to slot 17 (0x1435AF00F). A post that is dropped or kept as pending (L30) leaves the edited DSub in the running setup, where a later RestartLevel (0x140E0EDFA) would load it. The write also races the job threads that read that string. **Correction:** post a block of its own, as Route 1 does: copy, set +0x20, post, free. The unchanged re-post in check 11's first step is what RestartLevel does (L28). |
| L20. Argument store 0x14A05AF40: +0x00 count, +0x08 argument array (2.7); live check 4: "array pointer at +8", then `r <array>` | partly right | 0x140C646E2 `mov [r12+rax*8+8],rsi` with r12 = 0x14A05AF40 (0x140C6467A), then 0x140C646E7 `inc dword [0x14A05AF40]`. The char* entries sit inline from 0x14A05AF48; the string pool starts at 0x14A05CF48. The 2.7 row is right for an inline array; live check 4's pointer does not exist. **Correction:** `r 0x14A05AF40 4` gives the count, then `r 0x14A05AF48 count*8` and `str` each entry. Entry 0 is the exe path. |
| L2. `0x1435AF390` stores `flag` at msg+0x44; setup layout "+0x28, +0x2C, +0x2E: u32, u16, u8, unknown" (2.2) | partly right | msg+0x44 is +0x2C of the setup copy at msg+0x18, so the store holds. 0x147412210 copies +0x28 as one dword and +0x2C, +0x2D and +0x2E as three bytes. The predicate 0x1436875B0 refuses to keep the level when the new setup's +0x2C is set (0x143687700). The handler reads the copied setup's +0x2E and +0x2D at server+0xCE and +0xCD (0x1435AEFA4, 0x1435AEFAD): with +0x2D set and +0x2E clear it calls 0x14363EC60(server+0x98, server+0xA0), then clears +0x2D if that array is empty; +0x2E set skips the apply to a kept level (0x1435AF07D). **Correction:** +0x28 u32; +0x2C u8, force a full load (the post's third argument lands here); +0x2D u8, meaning [unknown]; +0x2E u8, skip the apply to a kept level. |
| L28. RestartLevel (`0x3037A544`) posts the running setup again (`0x140E0EE12`) (2.3) | partly right | 0x140E0EDA8-0x140E0EDB7 returns unless [G+0xB8] is set. 0x140E0EDBD builds a message (table 0x14884EA08, ids from 0x148A5BED0), and 0x140E0EDF5 sends it synchronously through 0x1421ABC60. Then `xor r8d,r8d` (0x140E0EE01) and the post of S+0x148 (0x140E0EE12). **Correction:** RestartLevel runs only when [G+0xB8] is set, sends a synchronous message first, then posts S+0x148 with flag 0. |
| M4. Event `0x0213036D`: "the same builder with the flag set" (2.3; open question 9) | confirmed, clarified | The flag is the builder's own `dl`: 0x140E0EE1C `mov dl,1`, then `jmp 0x140E0F120`. With it set, 0x140E0F120 first calls 0x140E0EE40 (0x140E0F15D-0x140E0F161), the function event 0x56203A8A tail-jumps to (0x140E0EDA3). The post still passes flag 0 (0x140E0F485), so 0x0213036D is not a forced reload. Of the 12 callers of 0x1435AF390, only 0x14140C545 (piece 0x14140C195, `mov r8b,1` at 0x14140C53E) passes 1; what triggers it is not read yet. |
| L11, M5. `0x141299AB0`: the EnableLoad gate and slot `0x1410F1B30(1)`; no save: copy, +0x20 from `Levels[manager+0xE0]`; a save: level and pairs from the record; then the post (2.3 row 2) | partly right | Gate +0x21 through the cache 0x149FE0C48 (getter 0x1412A0B60). No save when the record's +0xC is 0. 0x141299B91 `movzx r8d,byte [rsi+0xe0]`, then 0x14129BA40 returns the empty string 0x149840FA4 for an index past the count or a null entry (0x14129BAD4). The save path also needs [0x1498760E0]+0x17A set, 0x14129B580(manager) false and [G+0xB8] non-null; otherwise it returns 0 and posts nothing. **Correction:** add those three conditions, and the second caller 0x1411B4F4F (besides 0x1411B8D5E). An out-of-range mission number posts an empty DSub. |
| L13. `0x143687720`: level, DSub, start point and +0x10 from `Game` and `-InitialDSubLevel` (2.4) | partly right | Offsets match the GameSettings record 0x14ABD7980 (InitialDSubLevel 0x38, InstallationLevel 0x60, InstallationStartPoint 0x80, StartPoint 0x90). In installation mode ([0x149FCE618]+0x1C0 set) the start point handed to 0x143687A40 is Game.InstallationStartPoint (+0x80) when it is not empty. The DSub branch always uses +0x90. **Correction:** add the InstallationStartPoint case. |
| L33. `-RenderDevice.Fullscreen*` and the other window arguments are read by `0x146001B50` (2.7) | partly right | 0x146001C4F tests for `perftest` (presence test 0x140C59030), and `je 0x146001D59` skips every RenderDevice.* read (FullscreenWidth at 0x146001C6E to FullscreenOutputIndex at 0x146001D39). **Correction:** the RenderDevice.* arguments are read only together with `-perftest`. |
| L1, L3. The message and its copy of the setup; the second argument only reaches the allocator (2.2) | confirmed | Allocator at 0x1435AF3C9, then 0x147412210(msg+0x18, setup) at 0x1435AF3FF. The category 0xC6E40BA0 is djb2-xor("Server"). The handler 0x1435AEEC0 reads the type at [msg+0xC] (0x1435AEEC7), takes 0xF8429A0E at 0x1435AEEE6 and points rbx at msg+0x18 (0x1435AEEF1); the server's listener at server+0x58 reaches it through 0x141128050 and 0x1435AF230. `dl` is spilled at 0x1435AF395 and reaches only the allocator's fifth argument; all 12 callers set only r8. Passing 0 is fine. |
| L4, L5, L6. The 0.6 delay, the queue under `0x98BE5555`, the call to `0x1435E2620` (2.2 steps 3-4) | confirmed | 0.6f is loaded at 0x1435AF47F and posted through 0x1421AC2F0 (0x1435AF493). The pump 0x1421ABFC0 advances the queue's clock at 0x1421ABFEA by a delta handed down from the server update (0x1435AD7BC); whether that delta follows SimulationTime.TimeScale is not settled statically. The lookup 0x1421954A0 (0x1435AF46A) is find-or-insert: a key not yet registered gives a node that is not ready, and `cmp byte [rcx+0x40],0; cmovne rbx,rcx; mov rcx,[rbx+0x30]` (0x1435AF487-0x1435AF48F) then reads through null. G is read with no null test (0x1435AF498-0x1435AF49F). 0x1435E2620 is called only when [G+0x98] is non-null (0x1435AF4A6); it takes a lock at [G+0x98]+0x46B8 and sends 0xC67D277B/0x25E68C3A to every connection. **Additions:** the delay is 0.6 s of the queue's clock, so keep world time running until that is measured. Check that G is non-null and the queue node is ready before calling. |
| L8, L9, L10. Route 1 steps 1 to 4: copy into a raw 0x30-byte block, set +0x20, post with (buffer, 0, 0), free (Route 1) | confirmed | 0x141299B73-0x141299B8C: rcx = rbp+0xF (raw stack), rdx = S+0x148, call 0x147412210. The copy constructor assigns every field, so raw memory is fine; this path has no null test on S. 0x141299BBA `lea rcx,[rbp+0x2F]` (copy+0x20), text and length from 0x14129BA40, call 0x140C52160 at 0x141299BBE. 0x141299BCC `xor r8d,r8d`, the post at 0x141299BD3, then 0x1404F6F80 on +0x20, +0x18 and +0x10, 0x1409DDA60 on +0x08 and 0x1404F6F80 on +0x00. 0x1411B8BA0 sets and frees its DSub the same way. |
| L12, L14, L15, M6. The first level at server start; `Game.Level` at +0x20; `-startpoint` (2.4) | confirmed | The server constructor 0x1435ABE20 first parses Game.DefaultLayerInclusion with 0x14366BEE0(&setup, Game+0x70) (0x1435AC4BB). Then it copies the creation info's level with 0x147412370, which also replaces the pairs, or calls 0x143687720. Then it applies `-saveGame` (0x14363D650) and copies the setup to server+0xA0; there is no post. GameSettings (record 0x14ABD7980) has the parent ClassInfo 0x1496B5F20, RuntimeSimulationSettings, whose record 0x14AB6F910 has the string `Level` at +0x20; its default text is "Game.Level is not set in Game.cfg". `-startpoint`: the getter at 0x1404EE47F, the GameSettings cache 0x149840930 (0x1404EE4C2), `add rcx,0x90` (0x1404EE4D9), the write at 0x1404EE4E3. **Corrections:** the layer pairs in 2.4 come from the constructor before the branch, not from 0x143687720 (M6). The "No `Level` field" line in web-frostbite-modding.md is wrong: Level is inherited. |
| L16, L17, L18. The cross-launch gate and setup in `0x1411B8BA0`; the launch context from `0x1410F3BE0` (2.3; 2.6 steps 1-3; Route 2) | confirmed | 0x1411B8BA0: +0x58, +0x59 and the manager's +0x50 ([0x149852BC8]+0x50) must be set; +0x5B skips the user test; 0x1416A61A0 null, or its slot +0x10 true and +0x18 false, sets +0x5A = 1 and returns; +0x5D set calls 0x1433B23B0(+0x30, +0x38, 0xDDDB84CC) and then waits for +0x5C. It reads `DSubLevel` and `ContinueFromCheckpoint`, and a save calls 0x141299AB0. Otherwise it takes the level from 0x144F5FF30/0x144F5FDC0 with field hash 0xB2499485 into +0x00, the DSub into +0x20, and calls 0x1435AF390(&setup, x, 0). 0x1404EB5FA, 0x1410F3BE0 and 0x1410F34B0 match the note; 0x1410F34B0 calls 0x1410F2B80 with experience type 1 (`mov ecx,1` at 0x1410F3835). The getter 0x140C59240 returns a bare argument with its own dash, and 0x1410F3BE0 compares the value with "-forceCrossLaunch" to pick `DSUB_SP_Infiltration`. **Additions:** the gate also writes +0x5A = 1. A bare `-forceCrossLaunch` needs one ASCII dash. Route 2 fails further on (L19). |
| L21, L22, L23, L24. `commandline.txt`; the getter; generic `-Group.Field value` arguments off; `0x1421AFC70` (2.7; the web notes) | confirmed | `commandline.txt` is opened with a relative CreateFileA (0x140C6462C); entry 0 is GetModuleFileNameA; real arguments merge through 0x140C59170 (0x140C6484D) and 0x140C59900 (0x140C6485C, 0x140C64891), or through 0x140C59890 (0x140C64901) when there is no file. The getter's dash set 0x1485A66E8 is {0x2D, 0x96}, its compare 0x143018A00 is case-insensitive, and its three returns are as 2.7 says. The store's code references are 99 getter calls, 11 indexed reads, 2 presence tests, 2 adds and 1 merge. Every name is a literal or comes through a fixed wrapper, and the readers of the whole list copy arguments and touch no settings. `allowCommandlineSettings = false` is written unconditionally (0x144F472EA-0x144F4730D). `-Game.DefaultLayerInclusion` and `-Level` appear only in the relaunch strip code (0x1410F2CBD, 0x1410F2C43). 0x1421AFC70 resolves the fixed name "Render.TimeRegulator" (0x1421AFCCE, resolver 0x1421B1440, parse 0x14487FD60) and is called only from 0x1453F4885 and 0x1453F4957. **Notes:** this note is right on generic arguments; the web notes' `-Group.Field value` routes do not work in this build. 0x1421AFC70 is a helper for timeline render frames, not a command-line applier. A separate reader of "/native_data/User.cfg" (0x144F44220, next to "UserConfigEnabled") reads install data, which this project does not change. |
| L25, L26, L27. `BFUI.AutoTestSkipPressStart` (+0x6E) read twice; `LoadingMoviesEnabled` (+0x6C) not read through the main cache; `Server.IsAiEnabled` read once (2.8; 2.9; Routes 3 and 4) | confirmed | Both +0x6E reads load the cache 0x1497D04E8 first: 0x146341B45 `cmp`/`jne` past the call 0x146338340, and 0x14633BD25 `cmovne` picks another state index. They sit in the functions at 0x1463418C0 and 0x14633BCA0; the 0x1463418D8 of 2.8 is a piece of the first. No displacement 0x6C follows a load of 0x1497D04E8; a reader through another base is not excluded. IsAiEnabled: 0x140E47C0C/0x140E47C13 on the ServerSettings cache, stores to +0x238 and +0x240 at 0x140E47C25 and 0x140E47C4C. The level destructor 0x140E47A50 deletes exactly +0x240 and +0x238, so both objects belong to the level object that 0x140E48030 makes for each load. Other +0x157 accesses sampled sit on unrelated structs. **Addition:** the switch is read once per level object, so once per load. |
| L29, M7, L34. The callers "not read", among them `0x1435AF150`; the event ids are djb2-xor of plain names (2.3) | confirmed | Every address in the "Not read" row is a code piece start, not a call site. The calls are at 0x140E0F72D, 0x140E48DF3, 0x14129A314, 0x14139D298, 0x14140C545 and 0x1435AF1DA; 0x1412A1238 is the jump itself. Piece 0x1435AF150-0x1435AF1DF opens with the handler's drop epilogue and also holds the busy path (0x1435AF157), the quit (0x1435AF186) and the re-post `jmp 0x1435AF390` at 0x1435AF1DA: message 0xAB12C7A3 re-posts its own setup (msg+0x18) with flag 0 after 0x14359D0C0(server+0x98, [msg+0x48], [msg+0x50]). All seven hashes recomputed; the handler compares 0xE9F0E7F5 (0x140E0ED77) and 0x3037A544 (0x140E0ED8D). |

### What this changes for the routes

- **Route 2 and live check 9 are expected to crash this install; do not run them as they
  stand.** With IsDigitalOrISOBuild True [earlier-live] and Steam initialised (not read live),
  the relaunch starts `<install>\SP\SP\bf6.exe`, which should not exist, and a failed
  CreateProcessA is a deliberate crash. Without Steam it hands over to a platform launch instead.
  Either way it does not restart the running exe (L19, M2). The `-dataPath` it adds was never the
  weak point (M1). For a cold start, what is left is Route 5, if check 3 shows the campaign level
  first, or a normal start followed by Route 1 [inferred].
- **Route 1, before the post.** Check that G is non-null, that the queue's node (key 0x98BE5555,
  tree 0x149381F38) has byte +0x40 set, and that the server is idle: server = `[G+0xC8]`, +0xD9
  and +0xF1 clear, +0xF8 zero, +0x80 set (L5, L7, L30). A non-null S proves nothing, and during a
  load S can point at a freed level, so copy S+0x148 only while the server is idle. Keep world
  time running: the post waits 0.6 s on the queue's clock, and whether that clock stops at
  TimeScale 0 is open (L4).
- **Route 1, the arguments and the result.** Pass 0 as the second argument (L3); a third argument
  of 1 forces a full load (L2). Every Route 1 load is a full reload anyway, since
  Game.KeepResourcesOverTransitions was False [earlier-live] (L31). After the post, read the
  server flags back: a post made during a load is kept by 0x14487F690 or dropped (L30).
- **Route 1, the thread.** 0x1435AF390 also calls 0x1435E2620, which takes a lock at
  [G+0x98]+0x46B8 and messages every connection (L6). Whether that is safe from the GameView
  slot-28 job thread is still open.
- **Route 4.** Server.IsAiEnabled is read once per level object, so once per load, and writing 0
  before a Route 1 load fits (L27). That the read falls inside the load is [inferred].
- **Live checks.** Check 1: expect S to be non-zero in menus too (L7); to tell a load from a
  running level, read the server's +0xD9, +0xF1, +0xF8 and +0x80. Check 4: `r 0x14A05AF40 4`,
  then `r 0x14A05AF48 count*8` (L20). Check 10 now only confirms what the code shows (L23).
  Check 11: for another mission, post a block of its own (`mem alloc`; copy, set +0x20, post,
  free), never S+0x168 written in place, and run the Route 1 checks above first (L32).
