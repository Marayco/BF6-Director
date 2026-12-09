<h1 align="center">BF6 Director</h1>

<p align="center"><b>A filmmaking suite inside the Battlefield 6 campaign.</b><br>
Fly the engine's own free camera through a level, key camera paths on a timeline, set the look and the world, and cast the level's soldiers, in an editor drawn over the game's own picture.</p>

<p align="center">
  <img src="https://img.shields.io/badge/status-foothold-orange.svg" alt="Status: foothold">
  <img src="https://img.shields.io/badge/platform-Windows_x64-blue.svg" alt="Platform: Windows x64">
  <img src="https://img.shields.io/badge/game-Battlefield_6_campaign_1.0.387-4b6b3c.svg" alt="Game: Battlefield 6 campaign 1.0.387">
  <img src="https://img.shields.io/badge/graphics-Direct3D_12-555555.svg" alt="Graphics: Direct3D 12">
  <img src="https://img.shields.io/badge/editor-Dear_ImGui_1.88-8A2BE2.svg" alt="Editor: Dear ImGui 1.88">
  <img src="https://img.shields.io/badge/plugin-0.20.0-c98a1b.svg" alt="Plugin 0.20.0">
</p>

<p align="center">
  <img src="docs/media/editor.jpg" width="100%" alt="BF6 Director's editor in the campaign: two cameras and the keys of one on the left, the game's picture in the middle with the camera's label and framing guides, the Camera page on the right, and both camera paths on the timeline along the bottom">
</p>

## What it is

The Battlefield 6 campaign ships with more of a film studio than it shows: a free camera, a full set of render settings, hundreds of animation clips and a level full of soldiers. BF6 Director is a plugin loaded into the running campaign that hands those to a director. As soon as a level is up, the game's view switches to the engine's own free camera, your soldier stands still, and an editor appears over the game's picture: fly the camera, key its path on a timeline and play it back, change the look and the world, and take the level's soldiers into the film as actors. It belongs to the same family as MGSV Director and flies with the same keys.

## The editor

Everything happens in the game's own window. Cameras and their keys sit on the left, the game's picture in the middle, one page of properties at a time on the right, and the timeline along the bottom, with a lane of keys for every camera. The editor's top bar is the window's title bar: it drags the window, holds the menus and a search of every action, and ends in minimise, full screen and close. Drag a side or a corner of the editor and the game's picture follows at its new size.

<table>
  <tr>
    <td width="25%"><img src="docs/media/page-camera.jpg" width="100%" alt="The Camera page: the camera's name and key count, field of view, roll and fly speed"></td>
    <td width="25%"><img src="docs/media/page-look.jpg" width="100%" alt="The Look page: Game, Natural and Film presets, brightness, sharpness, tone, fade, exposure, depth of field, bloom, vignette, grain, lens distortion, ambient occlusion and reflections"></td>
    <td width="25%"><img src="docs/media/page-world.jpg" width="100%" alt="The World page: frozen time and its speed, the game's interface, the blank canvas, ground, sky, particles, your soldier and the level's soldiers"></td>
    <td width="25%"><img src="docs/media/page-actor.jpg" width="100%" alt="The Actor page: the actor's soldier, whether it is drawn, where it stands, buttons to bring the camera to it or recast it, and the animation clips of the level"></td>
  </tr>
  <tr>
    <td align="center"><sub>Camera</sub></td>
    <td align="center"><sub>Look</sub></td>
    <td align="center"><sub>World</sub></td>
    <td align="center"><sub>Actor</sub></td>
  </tr>
</table>

<sub>The four pages of the properties panel. The raised plate slides to the page you pick, and the page comes in from its side.</sub>

## Looks

<table>
  <tr>
    <td width="33%"><img src="docs/media/look-game.jpg" width="100%" alt="The base camp with the game's own look"></td>
    <td width="33%"><img src="docs/media/look-natural.jpg" width="100%" alt="The same frame with the Natural look: no vignette, grain or lens distortion, softer glow and sharpening"></td>
    <td width="33%"><img src="docs/media/look-film.jpg" width="100%" alt="The same frame with the Film look: filmic tone, grain, a light vignette and a little more glow"></td>
  </tr>
  <tr>
    <td align="center"><sub>Game</sub></td>
    <td align="center"><sub>Natural</sub></td>
    <td align="center"><sub>Film</sub></td>
  </tr>
</table>

<sub>One frozen frame of a campaign level with the three presets of the Look page; each starts from the game's own look. A control goes on the Look page only once it has been seen to change the game's picture.</sub>

<table>
  <tr>
    <td width="50%"><img src="docs/media/effect-window.jpg" width="100%" alt="Depth of field focused at 20 metres on a truck and two soldiers, with the effect's settings in a window of its own over the picture"></td>
    <td width="50%"><img src="docs/media/blank-canvas.jpg" width="100%" alt="The blank canvas: the ground, the particles, the interface and the level's soldiers taken out, the buildings and vehicles left standing"></td>
  </tr>
  <tr>
    <td align="center"><sub>Effects with settings open in windows of their own, as in a compositor</sub></td>
    <td align="center"><sub>World: the blank canvas</sub></td>
  </tr>
</table>

## Actors, animations and the rest

<table>
  <tr>
    <td width="50%"><img src="docs/media/animation-browser.jpg" width="100%" alt="The animation browser: 704 clips read out of the running level, in folders on the left and as a searchable list on the right, beside the Actor page"></td>
    <td width="50%"><img src="docs/media/search-actions.jpg" width="100%" alt="Search actions: every action of the editor by name, with its group and its key"></td>
  </tr>
  <tr>
    <td align="center"><sub>The animation browser: the clips the level has loaded</sub></td>
    <td align="center"><sub>Search actions (Ctrl+K)</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/media/settings-keys.jpg" width="100%" alt="Settings, Keys: every binding with its two keys, grouped by where it works"></td>
    <td width="50%"></td>
  </tr>
  <tr>
    <td align="center"><sub>Settings: every key can be changed</sub></td>
    <td></td>
  </tr>
</table>

## Features

- **The free camera.** The engine's own free camera, flown with MGSV Director's keys: hold the right mouse button and use W A S D, Space and Ctrl, the mouse, the wheel to zoom, Z and C to roll, R to level, Shift and Alt for speed, minus and plus to change it. Your soldier stands still and ignores the mouse and keys while you fly.
- **Camera paths on a timeline.** Middle click while flying (or K) keys the camera at the playhead. Every camera has its own colour and lane; drag keys to retime them, step and scrub, and play the path back with Space, or from the start with Play Cine (F3). Several cameras per film, undo and redo for every change, and films saved and opened as files.
- **Record mode.** Record (F6), left of Search actions in the top bar, puts you back in first person with a timer at the top right; play as you like, then F6 again (or F8) and you are back in the free camera with the take on the timeline as a camera of its own, its keys thinned from what the game showed.
- **Time.** N plays and pauses the timeline; the World page freezes the world, and the film's actors still perform through it. Left and Right slow the world down and speed it up while flying.
- **Look.** Three presets and the controls under them: brightness, sharpness, tone, fade to black, exposure shift and fixed exposure, depth of field, bloom, vignette, film grain (with its own window: amount, size, saturation and colour, moving, soft), lens distortion, ambient occlusion and reflections. Every one is a setting of the game's own renderer, put back as it was when you leave.
- **World.** Frozen time and its speed, the game's interface (hidden by default), ground, sky, particles, your own soldier (hidden by default), the level's soldiers (hidden by default, so only the actors show), a blank canvas that takes most of the level out at once, and a button that takes the level's own soldiers out of the level altogether.
- **Actors.** Click + and Select your actor opens: a picture of every kind of soldier the game has loaded with the level (22 in the campaign's first). Select one and the game makes that soldier for the film; the pointer carries him over the ground, and a click puts him down. Click an actor in the picture to pick it, Ctrl+click to pick more, drag to move them along the ground, R to turn them, or set X, Y, Z and Facing: each placed actor stays on its mark, in a frozen world too. A removed actor's soldier leaves the level again, and an actor whose soldier is gone (a film opened, the level loaded again) gets a new one on its mark by itself.
- **Performances.** Play the level's ready-made performances on an actor, or put them on its track of the timeline with +: they play when the film does, the actor shows the moment the playhead is at when you scrub, and a frozen world holds them.
- **Stills and video.** File > Export still saves the picture, without the editor, as a PNG in Documents\BF6 Director\Stills. File > Export a video of the camera's path writes the path frame by frame as an .mp4 in Documents\BF6 Director\Videos, no frame dropped.
- **The animation browser.** The level's animation clips, read out of the running game, in folders and with a search that matches every word anywhere in a clip's path.
- **Search actions.** Ctrl+K finds any action of the editor by name and shows its key.
- **Keys and settings.** Every key can be changed (two per action, MGSV Director's by default). The editor's size follows the screen's scale in Windows (100, 125, 150 percent), the same in a window as at full screen, and goes from 50 to 150 percent of that, by choice or by a number of your own; the outliner, the properties panel and the timeline are sized by dragging their edges; its accent is amber or a colour of your own; the camera's label on the picture and the editor's small animations can be switched off.
- **The window.** No Windows frame while the editor is up; full screen from the title bar, F11 or a double click; sides and corners that size the game's picture live.

## Status

| | |
|---|---|
| **Works today** | The free camera, the editor in the game, camera paths on the timeline with saved films, video and still export, record mode, the Look and World pages, effect windows, actors made for the film (placed, moved, turned, kept on their marks) with the level's performances on the timeline, the animation browser, search actions, changeable keys, and the window's size and full screen. |
| **Partly there** | Actors are new soldiers, but only of the kinds the game has loaded with the level, with the look and weapon of their kind, and they perform only the level's ready-made cues. Clips can be browsed, not yet played. |
| **Being researched** | Any character, any animation clip and its own weapons for an actor, paths for actors to walk, empty levels without missions or other soldiers, a launcher that goes straight into a level, and a white studio for one actor. |

## How it runs

BF6 Director is a plugin loaded into the running campaign by its own tool, `bf6d`, from the project's build folder; nothing in the game's folder changes. The plugin answers commands over a pipe, which is how the live workflow and its tests drive it, and draws the editor into the frames the game presents, on the game's own Direct3D 12 queue. It works with the single-player campaign only, and refuses any executable but the one build it was made for.

## Building

You need Windows x64, the Visual Studio C++ build tools (x64) with the Windows SDK, Python 3.12 and a checkout of [xHook](https://github.com/Marayco/xHook). Copy `local.example.json` to `local.json` and fill it in.

Once built, double-click **BF6 Director.cmd** at the root to start the game (if it is not running) and attach the director; load a mission and the free camera comes up by itself.

```powershell
.\bf6 build      # compile everything and run the offline gate (no game needed)
.\bf6 play       # the loader: start the campaign if needed and attach the director
.\bf6 up         # start the campaign and load the plugin (for tests: takes the machine lock)
.\bf6 reload     # swap a new build of the plugin into the running game
.\bf6 down       # unload, close the game
```

- [What the editor does, and the parts of it to keep](docs/FEATURES.md)
- [Development and live-test workflow](docs/WORKFLOW.md): every command, the free camera, the editor, actors and animations
- [Feasibility and first plan](docs/2026-12-06-feasibility.md)
- [Research scripts](tools/research/README.md)

## Layout

| Path | Contents |
|---|---|
| `src/core` | Portable code shared by everything: command protocol, build fingerprint, the film, keys, layout and motion |
| `src/plugin` | The in-game DLL: command pipe, memory probe, table probes, the free camera, the editor's host, on xHook |
| `src/ui` | The editor's interface, drawn with Dear ImGui |
| `src/tool` | `bf6d`: launch, inject, eject, reload, commands, screenshots, input |
| `tools/live` | Python client for the running game |
| `tools/research` | Static readers for the executable, and exploration scripts for the running game |
| `tools/ui-lab` | Runs the interface in a window of its own, without the game |
| `tools/portraits` | Takes the pictures of the kinds of soldier for Select your actor, in the running game |
| `assets/portraits` | Those pictures; the build packs them into the plugin and the UI lab |
| `third_party` | Dear ImGui, under its own licence ([notices](THIRD_PARTY_NOTICES.md)) |
| `tests` | Offline tests, one program per file |
| `scripts` | Build and live-session scripts |
| `docs/media` | The pictures in this file, taken from the game's own frames through the plugin |

## Scope

- Single-player campaign only, on one fixed executable build (1.0.387.51411). The plugin
  refuses any other executable.
- In-house hooking through [xHook](https://github.com/Marayco/xHook). No MinHook or
  other hooking framework.
- This repository ships no game files. Dumps, IDA databases and copies of the executable stay
  in `re/`, which git ignores. Nothing is installed into the game folder.

## Related

MGSV Director, the sibling project for Metal Gear Solid V, set the scope and the keys. Valorant Director set the shape of this page.

Battlefield 6 and Frostbite belong to Electronic Arts. This project is not affiliated with or
endorsed by Electronic Arts.
