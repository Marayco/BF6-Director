# BF6 Director

A filmmaking suite for the Battlefield 6 campaign, in the same family as MGSV Director:
stage actors, key cameras and motion on a timeline, set the look, and render frame by frame
with the game's own engine.

**Status: foothold.** There is no editor yet. What exists:

- the test bench the rest is built on: a plugin that loads into the campaign executable and
  answers commands, the tool that puts it there and takes it out again, and an offline gate
  for both;
- a free camera in the campaign. F8 switches to the engine's own free camera and the plugin
  flies it with MGSV Director's keys while the soldier holds still: W A S D, Space and Ctrl,
  the mouse, the wheel to zoom, Z and C to roll, minus and plus for the speed
  ([details](docs/WORKFLOW.md#the-free-camera));
- the editor's interface as a stand-alone lab, not yet in the game.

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
