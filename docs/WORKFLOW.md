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

## The loader

`BF6 Director.cmd` at the root (or `.\bf6 play`) is the way to start a session by hand. It
starts the campaign if it is not running (non-elevated, as `up` does), waits 45 seconds past
the window so the logo can go by (`-PlayWaitSeconds n` changes that; attaching during the logo
once left the game stuck there), attaches the plugin, and says to load a mission: the free
camera and the editor come up by themselves. A game that is already running is attached; one
the director is already in is left alone. A game that runs as administrator is attached through
the scheduled task (`bf6 attach`, below). A `bf6.exe` with no window (a game that hung, or is
still closing) is refused with a message: end it in Task Manager first. The loader takes no
machine lock: the person at the screen owns the machine.

## Live session

```powershell
.\bf6 play               # the loader (above)
.\bf6 up                 # take the machine, start the campaign, wait for its window, inject.\bf6 status             # game, plugin, pipe, machine lock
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
| `wq <addr> <value>` / `wd` / `wb` / `wf` | Writes one value: 8, 4 or 1 bytes of a whole number (decimal or `0x` hex; refused when it does not fit), or a 4-byte float (`wf`, refused unless finite). The reply gives the value `before` (to put it back) and `after` (read back). Use these rather than `w` for anything that is a number: bytes typed by hand are how a pointer once lost a digit and crashed the game |
| `wptr <addr> <value>` | Writes an 8-byte pointer, only if it is 0 or points at committed memory that can be read now (guard pages count as unreadable); otherwise nothing is written. Replies like `wq` |
| `mem alloc <size>` / `mem free <addr>` / `mem list` | Memory of the plugin's own (zeroed, read-write, whole pages, 1 byte to 1 MiB a block) for structs built by hand and passed into the game: an event, a request, a string. `free` takes only a block the plugin gave out. Blocks still out when the plugin leaves stay where they are (the log names them), because the game may hold on to what it was given |
| `seek <value>...` / `seek state` / `seek hits <value> [max]` | Finds every 8-byte aligned place in the game's private read-write memory that holds one of up to 16 values, reading only pages that are in memory (it never pages anything in), on a low-priority thread of its own (about 5 GB in 17-30 s in a level). Seeking a class's function table finds every live object of that class. `state` says whether it runs, how far it is, how much it read and how many places each value had; `hits` gives where (at most 4096 kept for each value). One scan at a time; the plugin's own copies of the values are never found |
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
| `fly legacy on` / `fly legacy off` / `fly legacy state` | Whether the game's windows get legacy mouse messages while the free camera holds the raw input. On by default: without them a click on the game's window does not bring it to the front. The game reads the mouse through raw input and its polling calls, which are held back while the free camera is on, not through these messages. Replies say how the mouse is registered now |
| `input state` / `input block on\|off` / `input move <dx> <dy>` / `input button left\|right\|middle down\|up` / `input click left\|right\|middle` / `input wheel <notches>` / `input key <vk> down\|up` | `state`: what the game itself reads from the mouse and keyboard (DirectInput, `GetAsyncKeyState`/`GetKeyState`, `GetCursorPos`) and its calls to hold the cursor (`ClipCursor`, `SetCursorPos`), and how much is held back while the free camera is on. `block` holds it back or gives it back by hand. The others send real input through the system, only while the game is in front: they change what the user sees |
| `window state` / `window borderless on` / `window borderless off` / `window size <width> <height>` / `window full` | The game's window, which has no frame of its own while the editor is up: the editor's top bar is its title bar. `size` gives the game's picture that size (640x360 to 7680x4320) around its middle, kept on its screen; `full` makes the picture fill its screen up to the taskbar, which stays in view, or puts it back where and as large as it was (F11 in the editor). `state` gives the style now and the game's own, the window and client rectangles on the screen (`[x, y, width, height]`), where the client was when the frame came off (`client_at_take`), the frame that goes back (`insets`), the screen (`monitor`) and its part without the taskbar (`work`), the 16:9 sizes that fit on that screen (`sizes`), the last size asked for (`asked`), whether the picture fills its screen (`full_screen`), whether a side or a corner is being dragged (`resizing`, towards `resize_to`), and counts of frames taken off, put back, moves sent while dragging and sizes given to the picture (`resizes`). `borderless off` keeps the game's frame until `borderless on` |
| `path add` / `path remove` / `path clear` / `path seconds <n>` / `path play` / `path stop` / `path pause` / `path resume` / `path state` | The camera path of the view being flown: `add` places a key at the view as it is, `remove` takes the last one away, `seconds` sets the time from key to key (3 by default), `play` flies from the first key through all of them. Every reply gives the number of keys, the duration, and whether and where it is playing |
| `time state` / `time freeze` / `time resume` / `time toggle` / `time scale <x>` / `time faster` / `time slower` / `time restore` | The speed of the world: 1 is normal, 0 is frozen, at most 4. `faster` and `slower` step through 0.1, 0.25, 0.5, 1, 2, 4. `restore` puts back what the game had. In the supported build the plugin finds the time scale by itself |
| `time use <address>` | Says where the time scale is (a float), for a process that is not the supported build |
| `ui on` / `ui off` / `ui state` / `ui page <camera\|look\|world\|actor>` / `ui run <action>` | The editor, drawn into the frames the game presents (see "The editor"). `state` gives the swap chain and queue it draws on, the picture's size and format, frames presented and drawn, `monitor` (where the editor shows the game's picture, in the picture's pixels), `page` (the page its Properties panel shows), `browser` (the animation browser is open) and `popouts` (the effect windows that are open). `page` turns that panel to another page from the editor's next frame on. `run` does one of the editor's actions in its next frame, by the id its action search knows it by: `animations` opens or closes the animation browser; `exposure-settings`, `dof-settings`, `bloom-settings`, `vignette-settings` and `grain-settings` an effect's window; `full-screen`, `canvas`, `interface`, `freeze`, `key` and the others as in `src/ui/director_ui.cpp` |
| `film state` / `film key` / `film unkey [frame]` / `film playhead <frame>` / `film play [start]` / `film stop` / `film clear` / `film length <frames>` / `film move <from> <to>` | The film the editor shows, for the camera in use: `key` keys the flown view at the playhead and moves the playhead on three seconds, `unkey` without a frame takes the last key away, `play start` plays from the first key. Every reply gives the frame rate, length, playhead, whether it plays, and the camera's keys |
| `look state` / `look set <name> <value>` / `look reset <name>` | What the editor's Camera, Look and World pages change, by name: `fov`, `roll`, `speed`; `brightness`, `fade`, `sharpness`, `tone` (4 the game's own, 3 filmic, 0 flat), `exposure-shift`, `exposure-fixed`, `exposure`, `bloom`, `bloom-amount`, `vignette`, `vignette-amount`, `grain`, `grain-amount` (0 none, 3 the level's own), `grain-size` (1 the level's own, 2 twice as coarse), `grain-saturation` (0 to 100 percent: 0 grey, as the level's own grain is; given while the game's own grain is in, it forces the grain at the level's amount, and back at 0 the game's own returns), `grain-hue` (the grain's colour in degrees, 30 at first: orange), `grain-moving`, `grain-soft`, `lens`, `occlusion`, `reflections`, `dof`, `dof-focus`, `dof-blur`; `frozen`, `world-speed`, `interface`, `canvas`, `ground`, `particles`, `sky`, `soldiers` (the level's soldiers; 0 hides every one that is not an actor), `own-soldier` (0, the director's default, keeps the person's own soldier out of the picture). `state` says which can be reached now, their values, and which the plugin has changed. `reset` puts the game's own back |
| `frame stats` | Measures the next frame the game presents, before the editor is drawn over it: mean red, green and blue (0 to 1), `detail` (how much a pixel differs from the next, which grain raises and blur lowers) and `change` (how much the picture differs from the one measured before, -1 for none). One short stall of the game's queue per measurement |
| `frame save <name> [editor\|depth]` | The next frame the game presents, as `<name>.png` in a `shots` folder next to the plugin (`build\live\shots`), with the same numbers as `frame stats`. With `editor`, the frame with the editor drawn over it. With `depth`, the depth the game last handed to DLSS, as a grey picture (near light, far dark, nothing drawn black), with its range, the share of empty pixels and the distance at the middle in metres; it needs `sltap on`, and the game hands over a depth only with DLSS or DLAA on (see "Depth"). Only the game's own frame is read, never the screen, so it works with the game behind other windows. Names are letters, digits, `-` and `_` |
| `sltap on` / `sltap off` / `sltap state` | Passes the game's calls into Streamline (NVIDIA's layer for DLSS) through the plugin on their way, which notes what the game tags each frame (the depth among it) and the camera it hands over; `off` puts the calls back as they were. Only in the supported build. `state` gives how many tag calls, tags, camera constants and feature evaluations passed, the last depth tag (`null` when none came) and the last camera: near and far planes, field of view, aspect, whether depth is inverted, position, forward and `view_to_clip` |
| `setting get <group> <offset> <type>` / `setting set <group> <offset> <type> <value>` / `setting restore <group> <offset>` / `setting restore all` / `setting list` | Any field of the game's settings groups, by the group's name and the field's offset in its instance (`build\live\settings-level-full.txt` lists them). Types `bool`, `u8`, `int`, `uint`, `float`. The game's own value is kept at the first write and put back by `restore` and when the plugin unloads; `list` names what is changed now. For trying a field before it goes into the editor |
| `actor list` / `actor soldiers` / `actor frame <soldier id>` / `actor show <actor>` / `actor hide <actor>` | The film's actors and the level's soldiers (see "Actors and animations"). `list` gives the actors whose soldiers are in the level, as the outliner shows them: the actor's item, its soldier's id and name, place, heading, distance from the camera and whether it is drawn, and how many soldiers the plugin has hidden. `soldiers` gives every soldier of the level, with whether the director hid it (`hid`) and the actor it plays, if any. `frame` brings the camera to a soldier. `show` and `hide` take an actor's item and draw its soldier or stop drawing it (with its shadow and the marker over it), as the Visible switch on its page does. Actors are added with `ui run add-actor`. Hidden soldiers are drawn again when the free camera is left and when the plugin unloads |
| `keys state` / `keys set <id> <1\|2> <key\|none>` / `keys reset <id\|all>` / `keys size <0.75 to 1.5>` / `keys label on\|off` / `keys animations on\|off` / `keys accent <RRGGBB\|name>` | The person's settings, as Settings shows them: the keys of every action (two each), the editor's size, the camera's label on the picture, the editor's small animations and its accent (six hex digits, with or without `#`, which PowerShell reads as a comment unless quoted; or `amber`, `lime`, `cyan`, `blue`, `violet`, `pink`). A change is written to `Documents\BF6 Director\settings.json`, as one made in Settings is. `state` also gives the file, a problem reading it if there was one, and whether a key is being captured |
| `cursor state` | The system's cursor over the game's window: whether it shows, its shape, where it is, the game's own idea of it, and the plugin's part (the window's subclass, the hooks on the game's `ShowCursor` and `SetCursor`) |
| `anim scan` / `anim state` / `anim list [max] [words...]` | The animation clips of the level: `scan` reads them out of the game's memory on a thread of its own (see "Actors and animations"), `state` says whether it reads, how far it is, how many clips it found and how long it took, `list` gives up to `max` (20 by default, at most 5000) whose path holds every word, with their frames and frame rate |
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

In the supported build the free camera comes on by itself as soon as the game is in a level
(the plugin tries every two seconds), and the editor comes up with it, with a pointer (see
"The editor"). There is no going back to first person for now: **F8** (or F2) only starts
the free camera if it is off. `freecam off` leaves it and stops the automatic start until
`freecam on` or F8. The camera starts from what the player is looking at, with the game's
field of view.

As in MGSV Director's Creation Suite, the camera flies while the **right mouse button** is
held:

| Key | Action |
|---|---|
| Right mouse button, held | Fly with the keys below and the mouse; let go and the mouse is the editor's pointer again |
| W A S D | Fly |
| Space or E / Ctrl or Q | Up / down |
| Mouse | Look. Turns more slowly the further the view is zoomed in |
| Mouse wheel | Zoom: the field of view, 2 degrees a notch, 5 to 150 (while flying; otherwise the editor's) |
| Z / C | Roll left / right, 45 degrees a second |
| R | Level the camera |
| - / + | Flight speed down / up, a quarter a press (0.1 to 400 m/s; starts at 6) |
| Shift / Alt | Four times as fast / a quarter as fast |

Flying is level whatever the roll: the sideways keys move along the level right axis and
the up keys straight up.

While the free camera is on, these are pressed, not held:

| Key | Action |
|---|---|
| N | Pause and unpause: the world freezes and a film that is playing holds with it |
| Left / Right | Over the editor (always, for now) the editor's: step the playhead. Time slower / faster (0.1 to 4 times) only with the editor down (`ui off`); otherwise on the World page |
| Middle mouse button, with the right one held | Key the camera at the playhead, at the view as it is, and move the playhead on three seconds |
| L | Take the camera's last key away; the playhead goes where it was |
| F3 | Play the film from the camera's first key |
| F4 | Stop playing |
| F7 | Switch whose eyes the game takes for the player's: the camera's (the default) or the player's own (`freecam state` says which). With the player's the game's picture stays on the player, so it is for experiments only |

The keys are MGSV Director's, except F8 and F7. With the free camera off they do nothing:
the game has them then. Over the editor the mouse and most keys are the editor's; F8 (F2),
N, F3, F4 and F7 still act, the right mouse button still flies, and N types an n while a
text field has the keyboard. Left, Right and L are the editor's there (it steps the
playhead with the arrows and unkeys with Delete). Tab is the editor's too: the editor is
always up with the free camera.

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
is the foreground window. The game's own display stays on screen.

### Record mode

`record start` (the Record button, F6) leaves the free camera for first person: the flight
stops and gives back the raw input, `game_input` stops holding the game's reads and its cursor
clip, the world's speed is put back, every soldier the plugin hid is drawn, and
`GameView::setMode(2)` gives the game its own camera. The overlay stays up in recording mode:
it draws only the timer (`ui/record_badge`), feeds the editor no input, copies no picture, and
the window keeps no frame while the cursor is the game's (`game_window::LendCursor`). On every
frame presented the recorder (`plugin/record`) reads the view's active camera; when that is the
player's camera (table `0x1486F7DB0`) its world transform at `+0x50` (laid out as the free
camera's) and field of view at `+0xD8` become a sample, stamped with the time of the present.
`core/take` leaves out repeats of the same view, keeps holds, puts the take on the film's
frames and thins it to keys against the film's own path (`KeysOfTake`); `AddTake` makes it a
camera, one undo step. `record stop` (F6 or F8) goes back into the free camera from the
player's view, then adds the take and puts the camera at its first frame. `record state` shows
the take so far (`elapsed`, `samples`, `frames`, `missed`: frames whose view could not be
read); `record view` reads the player's view without recording.

### The editor

The editor is drawn into the game's own frames (Dear ImGui, on the game's swap chain and
command queue). It is up whenever the free camera is on; `ui on` and `ui off` show and hide
it from outside. Its parts:
on the left the cameras, the keys of the one in use and the film's actors; in the middle
a monitor with the game's picture as it was before the editor was drawn; on the right one
page at a time (Camera, Look, World, Actor); along the bottom the timeline, with a lane of
keys for each camera.
Clicking or dragging on the timeline moves the playhead and the camera goes where its keys
say; a key dragged along its lane is retimed. K keys the camera at the playhead (an existing
key there is updated once the view differs), Delete takes the key at the playhead away,
Space plays, `[` and `]` jump between keys. Hold the right mouse button to frame the next
shot. Ctrl+K searches every action, F1 lists the keys.

The top bar holds the menus (File, Edit, View, Timeline, Effects, Settings, Help): every
item is an action of the same registry that the search, the shortcut sheet and the keys use.
Films are saved and opened from the File menu (`Documents\BF6 Director\Films`, one
`.bf6film` each, JSON), and every change can be undone. Settings has two pages: Keys (every
binding, two keys each, MGSV Director's by default) and Editor (the editor's size, its accent,
the camera's label on the picture, and the editor's small animations), kept in
`Documents\BF6 Director\settings.json`. [FEATURES.md](FEATURES.md) walks through all of it.

The animations (0.14.0) are eased in `core/motion.h`: a value moves toward its target so that
95 percent of the way is covered in a set time, the same at any frame rate. The raised plate
under the chosen page or option slides to a new one in 0.16 s and the accent of the word goes
with it; a page comes in from the side of its tab, fading up, in 0.2 s (`ui/ui_style.h`
`Fade` and `Shift` move what was drawn into the page's draw list); switches slide in 0.14 s;
the hover light of buttons fades in 0.1 s; a menu fades in over 0.12 s. A control that was not
drawn in the frame before shows its state at once, so nothing moves when a page or a window
first appears. Off (Settings > Editor > Animations), every change shows at once.

Playing, the flight moves the film on, one step at a time, so a played camera moves as
smoothly as it is flown; the film runs on the wall clock and waits for a world frozen with N.

The pages change the game's own settings, and only those seen to change the picture (each
written in the running game and the presented frame measured with `frame stats`, 2026-12-06):

| Page | Control | Setting |
|---|---|---|
| Camera | Field of view, roll, fly speed | the free camera itself |
| Look | Game, Natural, Film | presets of the controls below. Natural: no vignette, grain or lens distortion, bloom 0.12, sharpness 0.5. Film: the filmic tone, vignette 0.6, bloom 0.3, sharpness 0.3. Game: the game's own of each |
| Look | Brightness (-1 to 1, 0 the game's own) | `Render.WorldBrightnessAdjustment` (+0xE4) |
| Look | Sharpness | `WorldRender.TemporalAAPostSharpeningAmount` (+0x3D0; the game's 1) |
| Look | Tone: Game, Filmic, Flat | `Render.DisplayMappingVersion` (+0x138, an int: the game's 4; 3 more contrast and colour; 0 brighter shadows, softer highlights) |
| Look | Fade to black (0 to 1) | `Render.ForceWorldFadeAmount` (+0x158; -1 when not forced) |
| Look | Exposure shift (EV), with the game's metering still at work | `PostProcess.ForceEVCompensation` (+0x1E0) with its switch (+0x35E) |
| Look | Fixed exposure, exposure (EV) | `PostProcess.ForceEVEnable` (+0x389), `ForceEV` (+0x260) |
| Look | Depth of field, focus distance, blur | `PostProcess.ForceDofEnable` (+0x224, an int: 1 forced, -1 not), `ForceDofFocusDistance` (+0x1D8), `ForceDofBlurFactor` (+0x258); switched on it starts from 5 m and 0.5 |
| Look | Bloom and its amount, vignette and its amount, film grain | `PostProcess.BloomEnable` (+0x368), `ForceBloomScale` (+0x30, three floats, -1 when not forced), `VignetteEnable` (+0x380), `ForceVignetteScale` (+0x1C4, two floats), `FilmGrainEnable` (+0x364) |
| Look | Film grain's window: amount, size, saturation, colour, moving grain, soft grain | `PostProcess.ForceFilmGrainColorScale` (+0x40, three floats, -1 when not forced; 3 is the level's own): the red, green and blue scales of one grey pattern (at 10, 0, 0 only red moved), so the amount is the strongest of the three and the saturation and colour are how much less the other two are (`core/grain_tint.h`); a saturation given over the game's own grain forces the amount at 3, and back at 0 the game's own returns. `ForceFilmGrainTextureScale` (+0x1BC, two floats; the level's own is 1.5 and the editor's size is 1.5 over it, so 1 is the level's own and a larger size a coarser grain), `ForceFilmGrainRandomEnable` (+0x2F0, an int: -1 not forced, 0 one pattern holds still), `ForceFilmGrainLinearFilteringEnable` (+0x1D4, an int: 0 crisper). Measured 2026-12-07 with the world frozen, so that only the grain moved; the day before they had been put down as ignored by a measure that could not see grain |
| Look | Lens distortion | `WorldRender.FilmicEffectsEnable` (+0x827): off, the edges of the picture stop bending and lose their colour fringes |
| Look | Ambient occlusion, reflections | `PostProcess.DynamicAOEnable` (+0x375), `ScreenSpaceRaytraceEnable` (+0x37F) |
| World | Frozen, speed | `SimulationTime.TimeScale` (see Time) |
| World | Game interface | `Render.RenderPlaneOverlayEnable` (+0x1D7): objectives, compass, markers and the dots over soldiers, all together |
| World | Ground, sky, particles | `VisualTerrain.DrawEnable` (+0x1A8), `WorldRender.SkyRenderEnable` (+0x237; off the sky is black), `EmitterSystem.EnableRendering` (+0x15A) |
| World | Your soldier, level soldiers | the visibility byte of each soldier (+0x13C of the entity): off, the person's own soldier, or every soldier of the level that is not an actor, goes, soldiers who come later too |
| World | Blank canvas | the interface, the ground, the particles and the other soldiers off together |
| Actor | Visible | the visibility byte of that soldier |

Written, kept by the game and without any effect on the picture, so left out:
`PostProcess` Brightness, Contrast and Saturation (+0x60, +0x50, +0x20) and their three
channels, Hue, `ColorGradingEnable` (+0x348), `ColorGradingForceUpdateAlways` (+0x34D),
`LocalExposureEnable`, `AdaptationTimeEnable`, `EVClampEnable`, `ForceVignetteColor`;
`VisualEnvironment.SunRotationX`/`Y` (+0x20, +0x28) and
`SkyRotationPhi`; `WorldRender` `SkyRenderMode`, `SkyCelestialEnable`, `GBufferForceAlbedo`,
`SkyHeightFogEnable`, `SkyDepthFogEnable`; `Render` `StaticModelEnable`,
`StaticModelMeshesEnable`, `EntityRenderEnable`, `EdgeModelsEnable`,
`DisplayMappingSdrPeakLuma`; `VegetationSystem.Enable`, `Decal.DrawEnable`,
`ParticipatingMedia.VolumetricRenderingEnable`; `SyncedBFSettings` `EnableNameTag`,
`PingMarkersEnabled`, `NoHud`; `UI.DrawEnable` (+0x47). `RimeSettings.DrawEnable` (+0x61)
hides the whole interface, the same as the interface switch. Changed the picture but not
kept: `WorldRender` `LensDirtEnable` and `LensFlaresEnable` (small), `OutdoorKeyLightEnable`
(the sun's light: the game's exposure chases it for seconds). So the buildings and props of
a level cannot be hidden, the interface goes only as a whole, and the level's own colour
grading stays. The game's own values are kept at the first change and put back when the
free camera is left and when the plugin is unloaded.

Effects with more than a switch keep their settings in a window of their own, as an effect's
controls open in a compositor: fixed exposure, depth of field, bloom, vignette and film grain
have a sliders button on their row that opens the window beside it (the page keeps only the
switch). Each window can be moved, several can be open at once, Esc closes the one opened
last (the animation browser counts as one of them), and `ui state` lists the open ones
under `popouts`.

`WorldRender.GenericEntityRendererEnable` (+0x78E) off removes the buildings, the props and
the soldiers together, so it cannot make a backdrop for one actor; it is left out.

### Actors and animations

An actor is an item of the film, and the plugin gives it a soldier of the level to play it
(0.13.0; a stand-in until the director has soldiers of its own). + beside Actors in the
outliner (`ui run add-actor`) takes the soldier nearest the middle of the picture: its chest,
1.2 m up, inside the field of view, the nearer of two within a degree of each other; never the
person's own, one that already plays another actor, or one the game itself keeps hidden. The
soldier is chosen before the actor is made, so adding one is a single step of undo. The Actor
page shows whether the soldier is drawn (a switch), where it stands, a button that brings the
camera to it, one that recasts the actor with the soldier now in the middle of the picture,
and how many animation clips the level has, with a button that opens the animation browser.
A double click on an actor's row brings the camera to it.

Who is drawn: the person's own soldier by its switch on the World page (hidden by default);
actors unless hidden on their page; the level's other soldiers by "Level soldiers" on the
World page (drawn by default). The director draws again only a soldier it hid itself, never
one the game hides. It applies this every 250 ms while the free camera is on, and at once on
a change.

The person's own soldier is not drawn while the free camera is on: a director's scene
starts without the player in it. "Your soldier" on the World page draws it again, and its
Reset hides it. It comes back when the free camera is left and when the plugin unloads.

The animation browser is a window of its own over the workspace, because a level has
hundreds of clips: it can be moved and sized, the clips' folders are on its left and the
clips of the chosen folder on its right, and its search matches every word anywhere in the
path. It opens where it was left, at the size it was given.

The clips are read out of the game's memory, the first time the browser asks and on
"Find again": the plugin walks the game's committed memory for the clip assets' function
table and reads each clip's path, frame rate and, for compressed clips, its length. It reads
only the pages that are in the game's working set (about 5 GB of its 16.5 GB in the
session measured), so it never makes the game page anything in; clips held only in pages
that are not resident are missed, and the count changes a little between readings (587, 715
and 756 in one level). A reading took 14 s and cost the game about 6 percent of its frame
rate meanwhile. The search matches every word anywhere in the path (`3p reload` finds the
third-person reloads); a row shows the clip's name, its length when known, and its folder.
Playing a clip on a soldier is not in yet.

How the monitor gets the picture: before drawing, the plugin copies the frame the game is
presenting into a texture of its own (same size and format, 1280x720 R10G10B10A2 in the
game) and shows it through a view that ignores the frame's alpha. The keyboard is read with
`GetAsyncKeyState` on the presenting thread, characters through the keyboard layout of the
game's window.

The pointer is the system cursor. While the free camera is on, the plugin holds back the
game's own reads of the mouse and keyboard (measured in the game: it polls
`GetAsyncKeyState`/`GetKeyState` and `GetCursorPos`, not DirectInput) and its hold on the
cursor, so the soldier ignores them and the cursor moves as on the desktop and can leave
the window. The editor draws it into the frame, because the game hides the system one.
While the right mouse button flies the camera, the cursor is held where it is. `ui state`
gives `pointer`: `cursor`, `flying`, or `away` with the game not in front.

The window. While the editor is up the game's window has no Windows caption or frame, and
the editor's top bar is its title bar: pressing and dragging the bar where there is no
control moves the window, and its far right has minimise, full screen and close (close asks
first, then sends the window WM_CLOSE). Taking the frame off changes only the frame: the
client area keeps its place and its size. The game's own style comes back, with the frame
around the client where it is then, when the editor goes down and when the plugin is
unloaded. A thread of the plugin's makes every change, because a style change from another
thread waits on the window's thread; it looks again twice a second and takes the frame off
again if the game put its own back.

The picture's size. The game draws its picture as large as its window's client area and
follows a new client size with a new size of its swap chain; the editor follows that
(measured 2026-12-06: 1280x720 to 1600x900, 1920x1080 and back, no frame skipped). The
`Window` settings group (position, width, height) is ignored at run time. So the picture is
sized through the window:

- Drag any side or corner of the editor: the picture follows the cursor, and its size shows
  in the middle of the monitor while dragging and in the status bar. Each new size costs
  the game about 150 to 200 ms (ten in two seconds held it to ten frames a second), so
  while the cursor moves a new size goes out at most every 300 ms, or once it rests for
  100 ms, and once more where it is let go. Not smaller than 960x540.
- Full screen: the button between minimise and close, F11, or a double click on the top
  bar. The picture fills its screen's work area, so the taskbar stays in view as beside a
  maximised app (a screen without a taskbar is covered whole); again puts it back where and
  as large as it was. A full-screen picture cannot be dragged by its top bar.
- `window size <width> <height>` from outside.
- A size from full screen or `window size` waits until the game has caught up with the one
  before: a second after it at least, with the picture at the client's size and 30 frames
  presented since (at most five seconds, for a game that does not present). On 2026-12-07 two
  full-screen clicks 1.7 s apart hung the game for good: its drawing threads waited inside the
  NVIDIA driver on a graphics card with nothing to do (0 % on every engine, no driver reset),
  and no plugin thread took part. Since 0.15.2. Such a game has to be ended in Task Manager: it
  runs as administrator.

The editor's scale is the smaller of width/1920 and height/1080, in steps of 0.05, kept
between 0.7 and 2.5, so it takes about the same share of the window at every resolution
(0.7 at 1280x720 and below: the smallest text is then 9 px).

Not done yet: a clip cannot be played on an actor; actors cannot be moved or posed; the film
plays on the wall clock, not frame by frame for a render.

### Depth

A backdrop behind one actor (white, for the "white studio") needs to know, per pixel, what
is the actor and what is behind it. The game's own picture does not say; its depth does.
In this build depth leaves the game only through Streamline, NVIDIA's layer for DLSS: the
game tags its depth and motion for DLSS each frame (`slSetTagForFrame`) and hands over its
camera (`slSetConstants`). The executable calls them through pointers in its `.data`
(`slSetTagForFrame` at `0x149F736E8`, `slSetConstants` at `0x149F73708`,
`slEvaluateFeature` at `0x149F736C8`); `sltap on` swaps those pointers for the plugin's
(each checked against `sl.interposer.dll`'s own export first), and `sltap off` swaps them
back.

Measured 2026-12-06: the camera passes about 160 times a second (near plane 0.06 m, far
100,000 m, field of view 0.96 rad, depth inverted, the position that of the free camera;
`view_to_clip` is a reversed infinite projection, so a depth value d is 0.06 / d metres).
But with the graphics settings of that session (DLSS not in use) nothing was tagged and
nothing evaluated, so there was no depth to read. DLSS or DLAA has to be on in the game's
graphics settings for a depth to come through; that has not been tried yet.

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

Pass `--dll build\plugin\bf6director.dll`, the build output. `inject` makes its own copy in
`build\live` and first deletes the earlier copies there; since 2026-12-07 it spares the file
it was handed, but a copy of your own in that folder is still the wrong thing to pass.

A start without administrator rights does not work on this install: the game stops on its
logo (`bf6 up` starts it that way, so it stops there too). Without anyone at the screen, the
game can only be started, and the plugin attached, through two scheduled tasks that run as
administrator. They are registered once, with one prompt:

```
bf6 elevated install     # one prompt; `bf6 elevated remove` takes them away (one prompt)
bf6 start                # starts the campaign as administrator, no prompt
bf6 attach               # once the level is up: bf6d inject as administrator, no prompt
```

Each task runs `scripts\elevated.ps1 -Task start|attach` in a console host without a window
(`conhost --headless`, so nothing flashes on the screen) and at normal priority (a task's
default, below normal, would pass on to the game). What the tasks do is written in the
script, so changing it needs no new registration and no prompt. The headless host does not
pass on exit codes; the replies are `build\live\start.json` and `build\live\attach.json`.

The cost: any program running as the same user can then start the game as administrator and
load whatever is at `build\plugin\bf6director.dll` into it, even while nobody is at the
screen, and whatever `scripts\elevated.ps1` says runs as administrator.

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
