# BF6 Director

A filmmaking suite for the Battlefield 6 campaign, in the same family as MGSV Director:
stage actors, key cameras and motion on a timeline, set the look, and render frame by frame
with the game's own engine.

**Status: foothold.** The editor runs in the game, with cameras on a timeline; the level's
soldiers can be listed, framed and hidden, and its animation clips browsed, but not yet
played. What exists:

- the test bench the rest is built on: a plugin that loads into the campaign executable and
  answers commands, the tool that puts it there and takes it out again, and an offline gate
  for both;
- a free camera in the campaign. As soon as the game is in a level the plugin switches to
  the engine's own free camera, freezes the soldier and brings up the editor; there is no
  first person for now. As in MGSV Director, hold the right mouse button to fly
  with W A S D, Space and Ctrl and the mouse, the wheel to zoom, Z and C to roll, minus and
  plus for the speed ([details](docs/WORKFLOW.md#the-free-camera));
- time control in the free camera: N freezes and unfreezes the world, Left and Right slow
  it down and speed it up;
- the editor in the game, over the game's picture, with the cameras and their keys, a
  timeline to scrub, retime and play, and pages for the camera, the look (presets,
  brightness, sharpness, tone curve, fade, exposure, depth of field, bloom, vignette, grain,
  lens distortion, ambient occlusion, reflections) and the world (time, the game's
  interface, ground, sky, particles, the other soldiers, a blank canvas)
  ([details](docs/WORKFLOW.md#the-editor)). Exposure, depth of field, bloom and vignette
  keep their settings in windows of their own. A middle click with the right mouse button
  held keys the camera at the playhead, F3 plays, F4 stops. The editor's top bar is the
  window's title bar: the Windows caption goes while it is up, the bar drags the window, and
  its buttons minimise it, make the picture fill the screen (also F11) and close the game
  (after asking). Its sides and corners size the game's picture, which follows live. The
  soldier ignores the mouse and keyboard while the editor is up, and the cursor can leave the
  window;
- the level's soldiers in the editor's outliner and on its Actor page: framed, hidden one by
  one, or all but the one the film is about; the person's own soldier is hidden by default.
  The level's animation clips, read out of the running game, are in a browser window of
  their own, searched by name and walked by folder
  ([details](docs/WORKFLOW.md#actors-and-animations));
- the same interface as a stand-alone lab (`tools/ui-lab`), for working on it without the
  game.

- [Feasibility and first plan](docs/2026-12-06-feasibility.md)
- [Development and live-test workflow](docs/WORKFLOW.md)
- [Research scripts](tools/research/README.md)

```powershell
.\bf6 build      # compile, run the offline tests
.\bf6 up         # start the campaign and load the plugin
.\bf6 down       # unload, close the game
```

## Layout

| Path | Contents |
|---|---|
| `src/core` | Portable code shared by everything: command protocol, build fingerprint |
| `src/plugin` | The in-game DLL: command pipe, memory probe, table probes, the free camera, on xHook |
| `src/ui` | The editor's interface, drawn with Dear ImGui |
| `src/tool` | `bf6d`: launch, inject, eject, reload, commands, screenshots, input |
| `tools/live` | Python client for the running game |
| `tools/research` | Static readers for the executable, and exploration scripts for the running game |
| `tools/ui-lab` | Runs the interface in a window of its own, without the game |
| `third_party` | Dear ImGui, under its own licence ([notices](THIRD_PARTY_NOTICES.md)) |
| `tests` | Offline tests, one program per file |
| `scripts` | Build and live-session scripts |

## Scope

- Single-player campaign only, on one fixed executable build (1.0.387.51411). The plugin
  refuses any other executable.
- In-house hooking through [xHook](https://github.com/m4rc3lsowhat/xHook). No MinHook or
  other hooking framework.
- This repository ships no game files. Dumps, IDA databases and copies of the executable stay
  in `re/`, which git ignores. Nothing is installed into the game folder.

Battlefield 6 and Frostbite belong to Electronic Arts. This project is not affiliated with or
endorsed by Electronic Arts.
