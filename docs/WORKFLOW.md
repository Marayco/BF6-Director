# Development and live-test workflow

How to build BF6 Director, check it without the game, and work against the running campaign.

## One-time setup

1. Visual Studio C++ build tools (x64) and the Windows SDK. Python 3.12 for the live client
   and the research scripts.
2. A checkout of [xHook](https://github.com/m4rc3lsowhat/xHook).
3. Copy `local.example.json` to `local.json` and fill it in. Git ignores `local.json`.

| Key | Meaning |
|---|---|
| `xhookRoot` | xHook checkout. `XHOOK_ROOT` or `build.ps1 -XHookRoot` override it. |
| `gameDir` | Battlefield 6 folder. The campaign executable is `SP\bf6.exe` inside it. |
| `machineLock` | Optional lock file shared with other projects that start games on this machine. |
| `machineBusyProcesses` | Optional process names that mean the machine is taken. |

## Build and offline gate

```powershell
.\bf6 build
```

This compiles with MSVC `cl` directly (no CMake) and then runs every offline test. Nothing in
this gate starts or needs the game.

| Test | What it covers |
|---|---|
| `protocol_tests.exe` | Command tokens, numbers, addresses, hex payloads, one-line JSON replies |
| `game_build_tests.exe` | The build fingerprint; also the real header when `re\bf6_sp_*.exe` exists |
| `bf6live_tests.py` | Settings-map walk and field tables against a synthetic memory image |
| `live_loop_tests.ps1` | Inject, command, read, write, search, eject and reload against a stand-in process |

The loop test proves the tooling. It proves nothing about Battlefield 6: what the engine
exposes is only established by a live session.

Outputs: `build\plugin\bf6director.dll` (+ `.map`), `build\tool\bf6d.exe`, `build\tests\`.

## Live session

```powershell
.\bf6 up                 # take the machine, start the campaign, wait for its window, inject
.\bf6 status             # game, plugin, pipe, machine lock
.\bf6 cmd info           # one plugin command
.\bf6 live settings      # engine settings groups found in the running game
.\bf6 live get SimulationTimeSettings.TimeScale
.\bf6 live set SimulationTimeSettings.TimeScale 0.25
.\bf6 shot               # PNG of the game window in build\live\shots
.\bf6 key esc            # synthetic input: key, click <x> <y>, type <text>, focus
.\bf6 reload             # rebuild the plugin and swap it into the running game
.\bf6 log                # tail of build\live\bf6director.log
.\bf6 down               # eject, close the game, release the machine
```

Properties this workflow keeps:

- **Nothing is written into the game folder.** The plugin is loaded from a private copy in
  `build\live`, so the build output is never locked and can be rebuilt while the game runs.
- **One supported build.** The plugin fingerprints the host executable and unloads itself
  from anything that is not campaign build 1.0.387.51411.
- **Clean unload.** `eject` asks the plugin to leave; the plugin stops its pipe and frees
  itself from its own thread. Hot reload is eject plus inject and takes well under a second.
- **A bad address is an error reply.** Reads and writes go through xHook's fault-contained
  memory helpers.
- **One game at a time.** `up` refuses to start while the machine lock is held by someone
  else or a listed process is running; `-WaitMinutes n` waits instead. `down` releases only
  a lock that `up` took.

### Plugin commands

Sent with `bf6 cmd <command>` or `bf6 live raw <command>`. Every reply is one JSON object
with `"ok"`.

| Command | Result |
|---|---|
| `ping` | Plugin version, protocol version, process id |
| `info` | Executable, base, image size, timestamp, build, sections |
| `mods` | Loaded modules |
| `r <addr> <len>` | Bytes as hex (up to 1 MiB) |
| `w <addr> <hex>` | Writes bytes to writable memory |
| `str <addr> [max]` | C string |
| `q <addr>` | Region state, type, protection, owning module |
| `scan <pattern> [section] [max]` | Pattern scan of the executable, `??` wildcards |
| `find <hex> [max] [align] [kind]` | Searches committed memory; kind is `rw`, `private`, `image` or `any` |
| `census <low> <high> <code low> <code high> [max] [samples] [kind]` | Counts 8-byte aligned pointers into `[low, high)` whose target starts with a pointer into `[code low, code high)`. With the read-only data and code sections as the ranges, that is every vtable in use and how many objects carry it. Stops after 120 s and says whether it finished |
| `probe add <addr>` / `probe remove <addr>` / `probe list` | A probe is a register-preserving hook on an address the game passes through by itself. It counts the passes and reports the thread and the first two arguments of the last one. Up to eight. Cannot be placed in Battlefield 6: see below |
| `call <probe addr> <function> [a] [b] [c] [d]` | Runs `function(a, b, c, d)` at a probe, on the game thread that passes it, and returns the result. Withdrawn if the probe is not passed within 3 s; a fault inside the call is reported, not passed on |
| `vprobe add <object> [slots]` / `vprobe remove <object>` / `vprobe list` | A table probe watches the virtual functions of one object: the object gets a copy of its function table whose entries pass through the plugin. `list` gives, for every slot that has been called, the function, the count and the thread of the last call. Without `slots`, every entry up to the first that does not point at code (at most 256) |
| `vcall <object> <slot> <function> [a] [b] [c] [d]` | Like `call`, at a slot of a table probe: runs the next time the game calls that slot of that object, on that thread |
| `freecam on` / `freecam off` / `freecam state` | The free camera of the supported game build: switches the game view to the engine's free camera, starting from what the player sees, and flies it (see "The free camera"). Refused in any other process |
| `fly on <transform> [fov]` / `fly off` / `fly state` | Flies the 4x4 transform at an address from the mouse and keyboard, which the plugin takes for itself meanwhile. With a second address, a float holding the field of view in degrees, the wheel zooms. `state` gives the position, heading, pitch, roll, field of view, speed and how many mouse and key events have arrived |
| `fly speed <m/s>` / `fly fov <degrees>` | Sets the flight speed (0.1 to 400) or the field of view (5 to 150) of the flight in progress |
| `fly to <x> <y> <z> [<yaw> <pitch> <roll>]` | Puts the camera being flown somewhere, and optionally turns it (radians, as `fly state` reports them). Replies once the flight has taken it |
| `path add` / `path remove` / `path clear` / `path seconds <n>` / `path play` / `path stop` / `path pause` / `path resume` / `path state` | The camera path of the view being flown: `add` places a key at the view as it is, `remove` takes the last one away, `seconds` sets the time from key to key (3 by default), `play` flies from the first key through all of them. Every reply gives the number of keys, the duration, and whether and where it is playing |
| `time state` / `time freeze` / `time resume` / `time toggle` / `time scale <x>` / `time faster` / `time slower` / `time restore` | The speed of the world: 1 is normal, 0 is frozen, at most 4. `faster` and `slower` step through 0.1, 0.25, 0.5, 1, 2, 4. `restore` puts back what the game had. In the supported build the plugin finds the time scale by itself |
| `time use <address>` | Says where the time scale is (a float), for a process that is not the supported build |
| `ui on` / `ui off` / `ui state` | The editor, drawn into the frames the game presents (see "The editor"). `state` gives the swap chain and queue it draws on, the picture's size and format, frames presented and drawn, and `monitor`: where the editor shows the game's picture, in the picture's pixels |
| `film state` / `film key` / `film unkey [frame]` / `film playhead <frame>` / `film play [start]` / `film stop` / `film clear` / `film length <frames>` / `film move <from> <to>` | The film the editor shows, for the camera in use: `key` keys the flown view at the playhead and moves the playhead on three seconds, `unkey` without a frame takes the last key away, `play start` plays from the first key. Every reply gives the frame rate, length, playhead, whether it plays, and the camera's keys |
| `look state` / `look set <name> <value>` / `look reset <name>` | What the editor's Camera, Look and World pages change, by name: `fov`, `roll`, `speed`, `brightness`, `fade`, `exposure-fixed`, `exposure`, `bloom`, `vignette`, `grain`, `dof`, `dof-focus`, `dof-blur`, `frozen`, `world-speed`. `state` says which can be reached now, their values, and which the plugin has changed. `reset` puts the game's own back |
| `frame stats` | Measures the next frame the game presents, before the editor is drawn over it: mean red, green and blue (0 to 1), `detail` (how much a pixel differs from the next, which grain raises and blur lowers) and `change` (how much the picture differs from the one measured before, -1 for none). One short stall of the game's queue per measurement |
| `freecam eyes player` / `camera` / `all` / `only <place>...`, `freecam askers` | Whose eyes the game takes for the player's while the free camera is on (see "The free camera"). `askers` lists the places in the game's code that asked for the active camera, how often, and which answer each gets |
| `vprobe redirect <object> <slot> <function>` / `vprobe restore <object> <slot>` | Points one slot of a table probe at another function with the same arguments and result: the game's calls through that slot run it instead. `restore` points it back. Taking the probe off undoes it too |
| `load <path>` | Loads another copy of the plugin (a `bf6director*.dll` from the folder the running copy is in). Follow it with `unload`: the new copy takes over the pipe |
| `log <text>` | Writes a marker line to the log |
| `unload` | Removes every probe and table probe and makes the plugin leave the process |

Addresses are absolute (`0x149856950`), relative to the executable (`exe+0x9856950`) or to a
module (`d3d12.dll+0x10`). The campaign executable has no ASLR, so absolute addresses from
static analysis are valid at run time.

`find` skips the plugin's own scratch memory and stack, and `r` wipes its buffer, so a
search does not report the plugin's leftovers. One exception: a search for text that a
recent `str` reply contained can also find that reply.

`call` and `vcall` exist because the engine is not safe to call from the plugin's own pipe
thread: find a point the game's update passes every frame, check with `probe list` or
`vprobe list` that it is being passed and by which thread, then hand calls to it.

Which probe to use. A probe on an address needs a few bytes of executable memory within
2 GB of the code it hooks. Battlefield 6 leaves none: around its image, 9.6 GB is reserved
and the only free pieces are slivers too small to allocate (measured 2026-12-06), so
`probe add` fails there with `allocation_failed`. A table probe patches no code and needs
no memory near it, at the price of only seeing calls made through one object's function
table. In Battlefield 6, use table probes.

A table probe changes one pointer in the object (its first field). It is taken off by
`vprobe remove` or `unload`; if the game destroys the object first, the object's own
destructor has already put its table back and nothing is left to undo.

### The free camera

In the supported build, **F8** (or F2) switches the free camera on and off while the game's
window is in front; `freecam on` and `freecam off` do the same from outside. The camera
starts from what the player is looking at, with the game's field of view.

| Key | Action |
|---|---|
| W A S D | Fly |
| Space or E / Ctrl or Q | Up / down |
| Mouse | Look. Turns more slowly the further the view is zoomed in |
| Mouse wheel | Zoom: the field of view, 2 degrees a notch, 5 to 150 |
| Z / C | Roll left / right, 45 degrees a second |
| R | Level the camera |
| - / + | Flight speed down / up, a quarter a press (0.1 to 400 m/s; starts at 6) |
| Shift / Alt | Four times as fast / a quarter as fast |

Flying is level whatever the roll: the sideways keys move along the level right axis and
the up keys straight up.

While the free camera is on, these are pressed, not held:

| Key | Action |
|---|---|
| Tab | The editor and a pointer come up and the camera holds still; Tab again, and the camera is flown again |
| N | Pause and unpause: the world freezes and a film that is playing holds with it |
| Left / Right | Time slower / faster: 0.1, 0.25, 0.5, 1, 2, 4 times |
| Middle mouse button | Key the camera at the playhead, at the view as it is, and move the playhead on three seconds |
| L | Take the camera's last key away; the playhead goes where it was |
| F3 | Play the film from the camera's first key |
| F4 | Stop playing |
| F7 | Switch whose eyes the game takes for the player's: the player's own or the camera's (`freecam state` says which) |

The keys are MGSV Director's, except F8 and F7. With the free camera off they do nothing:
the game has them then. While the editor is up the mouse and most keys are its own; only
Tab, F8 (F2), N, F3, F4 and F7 still act, and N types an n while a text field has the
keyboard.

Time. Freezing writes 0 to the game's time scale (`TimeScale` of the `SimulationTime`
settings group). The simulation stops; the game goes on drawing and the camera goes on
flying. Leaving the free camera, or unloading the plugin, puts back the value the game had.

Camera paths. The keys above place the camera's keys on the editor's timeline (see "The
editor"). The `path` commands are the older path without a timeline: keys three seconds
apart unless `path seconds` says otherwise, flown as one smooth curve through all of them
(position, heading, pitch, roll and field of view) on the wall clock, so a path can be flown
through a frozen world or a slowed one. While a path plays the mouse and keys do not steer;
at the end the camera stays on the last key.

How it works. The engine has a free camera of its own in the retail build; the plugin
switches the game view to it (`GameView::setMode`, run at a table probe on the game view)
and then writes the camera's transform and field of view itself, about 250 times a second,
from a thread of its own. While it flies, the process's raw mouse and keyboard
registrations point at a window of the plugin, so the game receives no input and the
soldier stays where it stands; they are put back exactly as they were when flying stops,
when the plugin is unloaded, and if the camera goes away with its level.

Whose eyes. With the engine's free camera active, the game takes the camera for the player's
eyes: it asks the camera manager's view for the active camera (slot 31 of the view's
function table, about 2,000 times a second) and gets the free camera. Twelve places in the
game's code ask. Four of them want to know where the player is (level logic that reacts to
the player coming near, a player event, the camera transform published to level logic);
the plugin answers those with the player's own camera, through a redirected slot of a table
probe on the view. The other eight are about the picture and the sound and keep the free
camera. `freecam eyes camera` (or F7) gives the engine's own behaviour back, `freecam eyes
all` answers every place with the player's camera, `freecam askers` shows who asked.
Whether this stops characters from looking at the camera has not been seen on screen yet.

What it does not do yet. The player's own soldier turns a little when the mouse moves: a
second path for the mouse into the game that the raw-input switch does not close (turning
the camera by command does not turn the soldier). Raw input reaches the plugin whether or
not the game is in front; it is counted and otherwise ignored unless a window of the game
is the foreground window. The game's own display stays on screen. Nothing is recorded.

### The editor

The editor is drawn into the game's own frames (Dear ImGui, on the game's swap chain and
command queue). Tab brings it up while the free camera is on, `ui on` from outside. Its parts:
on the left the cameras and the keys of the one in use; in the middle a monitor with the
game's picture as it was before the editor was drawn; on the right one page at a time
(Camera, Look, World); along the bottom the timeline, with a lane of keys for each camera.
Clicking or dragging on the timeline moves the playhead and the camera goes where its keys
say; a key dragged along its lane is retimed. K keys the camera at the playhead (an existing
key there is updated once the view differs), Delete takes the key at the playhead away,
Space plays, `[` and `]` jump between keys. The Fly button (or Tab) puts the hands back on
the camera to frame the next shot. Ctrl+K searches every action, F1 lists the keys.

Playing, the flight moves the film on, one step at a time, so a played camera moves as
smoothly as it is flown; the film runs on the wall clock and waits for a world frozen with N.

The pages change the game's own settings, and only those seen to change the picture (each
written in the running game and the presented frame measured with `frame stats`, 2026-12-06):

| Page | Control | Setting |
|---|---|---|
| Camera | Field of view, roll, fly speed | the free camera itself |
| Look | Brightness (-1 to 1, 0 the game's own) | `Render.WorldBrightnessAdjustment` (+0xE4) |
| Look | Fade to black (0 to 1) | `Render.ForceWorldFadeAmount` (+0x158; -1 when not forced) |
| Look | Fixed exposure, exposure (EV) | `PostProcess.ForceEVEnable` (+0x389), `ForceEV` (+0x260) |
| Look | Depth of field, focus distance, blur | `PostProcess.ForceDofEnable` (+0x224, an int: 1 forced, -1 not), `ForceDofFocusDistance` (+0x1D8), `ForceDofBlurFactor` (+0x258); switched on it starts from 5 m and 0.5 |
| Look | Bloom, vignette, film grain | `PostProcess.BloomEnable` (+0x368), `VignetteEnable` (+0x380), `FilmGrainEnable` (+0x364) |
| World | Frozen, speed | `SimulationTime.TimeScale` (see Time) |

Written, kept by the game and without any effect on the picture, so left out:
`PostProcess` Brightness, Contrast and Saturation (+0x60, +0x50, +0x20),
`ColorGradingEnable` (+0x348), `VisualEnvironment.SunRotationX`/`Y` (+0x20, +0x28),
`UI.DrawEnable` (+0x47). The game's own values are kept at the first change and put back
when the free camera is left and when the plugin is unloaded.

How the monitor gets the picture: before drawing, the plugin copies the frame the game is
presenting into a texture of its own (same size and format, 1280x720 R10G10B10A2 in the
game) and shows it through a view that ignores the frame's alpha. The keyboard is read with
`GetAsyncKeyState` on the presenting thread, characters through the keyboard layout of the
game's window; the wheel comes from the free camera's raw input while the camera is held.

Not done yet: nothing is saved; there is one shot; no actor; the film plays on the wall
clock, not frame by frame for a render.

### Memory

The campaign commits far more memory than it uses: 24.4 GB on 2026-12-06, on a 16 GB machine
whose commit limit was then reached, and the game crashed in its renderer on a failed
allocation. While a game is running, check the headroom before starting anything that
needs memory (a build, the loop test, IDA):

```powershell
(Get-CimInstance Win32_OperatingSystem).FreeVirtualMemory / 1MB    # GB of commit left
```

### A game that runs as administrator

The campaign executable is flagged to run as administrator. When the user starts it
themselves it is elevated, and tools that are not elevated cannot open the process:
`bf6 inject` fails with "cannot open process (error 5)" and `bf6 status` cannot see the
plugin even when it is loaded. Attach once from an elevated prompt (or
`Start-Process -Verb RunAs`, which asks):

```
build\tool\bf6d.exe inject --pid <pid> --dll build\plugin\bf6director.dll
```

From then on everything goes over the pipe, which does not need elevation: the pipe is
opened to the account the game runs as. A new build is swapped in with `load` and `unload`,
without another prompt. The cost of that convenience: while the plugin is loaded, any
program running as the same user can send it commands, including memory writes and calls
inside an elevated process.

### bf6d

`bf6` is a thin wrapper over `build\tool\bf6d.exe`, which can be used directly
(`bf6d help`). Every verb prints one JSON object and exits 0 when `"ok"` is true, so it is
easy to script. `--pid` selects a process; without it the single running `bf6.exe` is used.

`shot` asks the window for its own picture. A window that cannot give one (this game's
renders black that way) can only be copied off the screen, and the screen shows whatever is
in front. So the screen is copied only while the window is the foreground window; otherwise
`shot` fails and says so. Bring the game to the front before taking a picture of it.

### Python client

`tools/live/bf6live.py` keeps one pipe connection open and adds engine knowledge on top of
the probe commands. It can be imported:

```python
import bf6live
with bf6live.Plugin(bf6live.find_game_pid()) as game:
    groups = bf6live.settings_instances(game)       # {name: instance address}
    scale = game.f32(groups["SimulationTimeSettings"] + 0x20)
```

Field names and offsets come from `re/settings_dump.txt` (see `tools/research`); instances
come from the running game.

## Stand-in process

`build\tests\host_stub.exe` is the target the loop test injects into. The plugin enters a
process that is not the supported build only when that process has `BF6D_ALLOW_FOREIGN=1`
in its own environment, and then offers the probe commands only.

With `--d3d12` it presents 1280x720 frames of one flat colour through a Direct3D 12 swap
chain (with the debug layer where Windows has it), leaving the picture's alpha at 0 as a
game may. It counts the pixels of what it presented that are not its colour, and, inside a
rectangle the test writes into it (`rect`), how many are: that is how the loop test proves
that the editor is drawn, that it leaves the frame alone when hidden, and that its monitor
shows the host's own picture.
