# BF6 Director

A filmmaking suite for the Battlefield 6 campaign, in the same family as MGSV Director:
stage actors, key cameras and motion on a timeline, set the look, and render frame by frame
with the game's own engine.

**Status: research.** There is no plugin and nothing to install. The first pass established
what the game's engine exposes and defined the test that decides whether the project
continues.

- [Feasibility and first plan](docs/2026-12-06-feasibility.md)
- [Research scripts](tools/research/README.md)

## Scope

- Single-player campaign only, on one fixed executable build (1.0.387.51411).
- In-house hooking through [xHook](https://github.com/m4rc3lsowhat/xHook). No MinHook or
  other hooking framework.
- This repository ships no game files. Dumps, IDA databases and copies of the executable stay
  in `re/`, which git ignores.

Battlefield 6 and Frostbite belong to Electronic Arts. This project is not affiliated with or
endorsed by Electronic Arts.
