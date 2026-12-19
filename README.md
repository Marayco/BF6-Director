# BF6 Director

![License: MIT](https://img.shields.io/badge/license-MIT-green.svg) ![Platform: Windows x64](https://img.shields.io/badge/platform-Windows_x64-blue.svg) ![Game: Battlefield 6 campaign 1.0.387.51411](https://img.shields.io/badge/game-BF6_campaign_1.0.387.51411-4b6b3c.svg)

A filmmaking tool for the Battlefield 6 single-player campaign. Key camera paths on a timeline, stage actors and vehicles, and export stills or video.

**Windows x64 · Campaign only · [Build from source](#quick-start)**

<p align="center">
  <img src="assets/screenshots/bf6-director-demo.gif" width="100%" alt="BF6 Director campaign cinematic montage with a soldier, a helicopter overhead, and an explosion"><br>
  <sub>Campaign cinematic demo.</sub>
</p>

<table><tr>
  <td width="50%"><img src="assets/screenshots/actors-cast.jpg" width="100%" alt="Four actors of different soldier kinds standing with their weapons in the campaign's base"><br><sub>Actors cast from the soldier kinds the level has loaded.</sub></td>
  <td width="50%"><img src="assets/screenshots/actor-pose.jpg" width="100%" alt="An actor crouched mid-performance under a shelter"><br><sub>An actor mid-performance.</sub></td>
</tr><tr>
  <td width="50%"><img src="assets/screenshots/actor-rifle-night.jpg" width="100%" alt="An actor aiming a rifle under a highway at night"><br><sub>An actor with a weapon given on the Actor page.</sub></td>
  <td width="50%"><img src="assets/screenshots/explosion.jpg" width="100%" alt="A film vehicle blown up on its cue, with a helicopter's flight path drawn in the picture"><br><sub>A vehicle explodes on its cue in the timeline.</sub></td>
</tr><tr>
  <td width="50%"><img src="assets/screenshots/actor-picker-close.jpg" width="100%" alt="The Select your actor picker: a grid of soldier portraits, the chosen kind outlined with a badge counting its actors in the film, its name, and Back and Select buttons"><br><sub>Select your actor: every soldier kind the level has, with a count of how many are in the film.</sub></td>
  <td width="50%"><img src="assets/screenshots/actor-picker.jpg" width="100%" alt="The actor picker open in the running game, the chosen soldier standing in a barracks on a ring where he will be placed"><br><sub>In the game: the chosen soldier stands in the picture before you place him.</sub></td>
</tr></table>

<details>
<summary>Editor and more screenshots</summary>

<p align="center">
  <img src="assets/screenshots/editor.jpg" width="100%" alt="The editor over a desert highway map, with attack helicopters and tanks in the picture, the camera's keys on the left, the Camera page on the right, and a timeline with an actor's walk, vehicle drives and flights"><br>
  <sub>The editor in the running campaign: cameras on the left, properties on the right, the film's timeline along the bottom.</sub>
</p>

<table><tr>
  <td width="50%"><img src="assets/screenshots/blast-actor.jpg" width="100%" alt="An actor thrown by the blast of the vehicle beside him, played at a quarter speed"><br><sub>An actor caught in the blast, scrubbed at 0.25x.</sub></td>
  <td width="50%"><img src="assets/screenshots/actors-marks.jpg" width="100%" alt="Two actors made for the film standing on their marks, the chosen one ringed, with the Actor page and its performances on the right"><br><sub>Actors made for the film, each on a mark you drag in the picture.</sub></td>
</tr><tr>
  <td width="50%"><img src="assets/screenshots/helicopter-crash.jpg" width="100%" alt="A helicopter crashing in flames on the tarmac in front of hangars"><br><sub>A helicopter's flight ending in a crash.</sub></td>
  <td width="50%"><img src="assets/screenshots/vehicle-flyer.jpg" width="100%" alt="A close side view of a placed light vehicle with a mounted gun"><br><sub>One of the campaign's vehicles placed in the film.</sub></td>
</tr></table>

</details>

## Quick start

**Requires:** Windows x64, your own copy of Battlefield 6 (campaign build `1.0.387.51411`), Visual Studio C++ Build Tools (x64) with the Windows SDK, Python 3.12, and a [KinHook](https://github.com/Marayco/KinHook) checkout.

1. Copy `local.example.json` to `local.json` and set `kinhookRoot` and `gameDir`.
2. Run `.\bf6 build` from the repository root.
3. Open **BF6 Director.cmd** and load a mission. The free camera and editor open automatically.

No packaged release yet.

## Features

- **Free camera and camera paths.** The engine's own free camera, keyed onto the timeline with a middle click or K. Several cameras per film, a lane and colour for each, keys dragged to retime them, an ease per key, undo and redo, films saved and opened as files, and Play Cine (F3).
- **Camera rigs.** A camera can be your own, watch an actor, follow one, or look through an actor's eyes.
- **Record mode.** F6 records a take in first person and puts it on the timeline, with the scene around it.
- **Look.** Game, Natural and Film presets over the game's own render settings: brightness, sharpness, tone, fade, exposure, depth of field, bloom, vignette, film grain, lens distortion, ambient occlusion and reflections.
- **World.** Freeze time or change its speed, night and sun, and hide the interface, ground, sky, particles, your soldier or the level's soldiers.
- **Actors.** Make soldiers of any kind the level has loaded, place, drag and turn them, give them a weapon, put the level's performances and any loaded animation clip on their track, and draw walks with a gait (walk, run, crouch). Actors can be copied, recast and posed from a pose shelf.
- **Vehicles.** Place any of the campaign's vehicles (tanks, helicopters, jets, cars, guns), draw drives and flights for them, and blow them up on a cue. Scrubbing back puts the vehicle back whole.
- **Lights.** Switch the level's lights on and off from the timeline.
- **Export.** Stills (PNG) and video (.mp4) of the film, saved to `Documents\BF6 Director`.
- **Maps.** `bf6d map <name>` loads any of the campaign's nine maps, and each map keeps its own film.
- **Editor.** Search actions (Ctrl+K), rebindable keys, sizing that follows Windows scaling, resizable panels and full screen.

<details>
<summary>Controls</summary>

Hold the right mouse button to fly.

| Key | Does |
|---|---|
| W A S D | Forward, left, back, right |
| Space or E / Ctrl or Q | Up / down |
| Mouse, wheel | Look, zoom |
| Z / C, R | Roll, level the camera |
| Shift / Alt (held) | Faster / slower |
| Minus / plus | Slower / faster flight |
| Middle click, K | Key the camera at the playhead |
| L | Remove the last key |
| Left / Right | Slow the world down / speed it up |
| N | Play or pause the timeline |
| F2 or F8 | Free camera and editor on or off |
| F3 / F4 | Play Cine / stop |
| F6 | Record a take; F6 or F8 ends it |
| Ctrl+K | Search actions |
| F11 | Full screen |

Every key can be changed in Settings > Keys.

</details>

<details>
<summary>Build and session commands</summary>

```powershell
.\bf6 build      # compile everything and run the offline tests (no game needed)
.\bf6 play       # start the campaign if needed and attach the director
.\bf6 reload     # swap a new build of the plugin into the running game
.\bf6 down       # unload, close the game
```

`local.json` keys: `kinhookRoot` (KinHook checkout), `gameDir` (Battlefield 6 folder, with `SP\bf6.exe` inside), and optional `machineLock` and `machineBusyProcesses`. Nothing is installed into the game folder.

</details>

## Limits

- Single-player campaign only, on one executable build (1.0.387.51411). The plugin refuses any other build.
- Actors are the soldier kinds the level has loaded, with their kit's look.
- A map loaded by command starts its mission from the beginning, and the game's Continue then points at that mission. Back up your save first.
- A film opened on a different map than it was made on keeps its actors and vehicles at the old positions.
- Not done yet: driving a vehicle by hand, actors in vehicle seats, opening doors, and starting straight into a level.

## Notices

Unofficial fan project, not affiliated with or endorsed by Electronic Arts or DICE. Battlefield 6 and Frostbite are trademarks of Electronic Arts. The demo and images in `assets/` are captured from the game. The artwork shown belongs to Electronic Arts. This repository ships no game files. Dear ImGui keeps its own licence ([notices](THIRD_PARTY_NOTICES.md)). The rest of the project's code is released under the [MIT licence](LICENSE); it does not cover Electronic Arts' artwork.
