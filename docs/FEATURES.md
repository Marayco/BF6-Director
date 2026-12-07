# What the editor does, and what to keep

A guide to BF6 Director's editor as it is in plugin 0.14.0, and a record of the parts that the
first full review (Phase 1, 2026-12-06) called right, so that later work keeps them. How to
build, run and test it, and every command, are in [WORKFLOW.md](WORKFLOW.md).

![The editor in the campaign](media/editor.jpg)

## The parts of the editor

| Part | What it holds |
|---|---|
| Top bar | The menus (File, Edit, View, Timeline, Effects, Settings, Help), the film's name, Search actions, buttons that show and hide the outliner, timeline and properties, undo and redo, and the window's own buttons: minimise, full screen and close. It is the window's title bar: drag it to move the window, double click it for full screen. |
| Outliner (left) | Cameras, each with its colour and its number of keys; the keys of the camera in use, with their timecode and field of view; the actors. |
| Monitor (middle) | The game's own picture, at the shape of the game's frame. Over it: the camera's label (optional), framing guides (G), an aspect gate (Shift+G), and a notice while the world is frozen. |
| Properties (right) | One page at a time: Camera, Look, World, Actor. |
| Timeline (bottom) | The transport (to start, step back, play, step forward, to end), where the playhead is and how long the film is, Play Cine, and a lane of keys for every camera. |
| Status bar | A hint for what to do next; the picture's size, the film's frame rate and the editor's size. |

## Flying

The free camera and the editor come up by themselves once a level is loaded (F8 or F2 brings
them back after `freecam off`). Hold the right mouse button to fly, with MGSV Director's keys:

| Key | Does |
|---|---|
| W A S D | Forward, left, back, right |
| Space or E / Ctrl or Q | Up / down |
| Mouse | Look |
| Wheel | Zoom: 2 degrees of field of view a notch, 5 to 150 |
| Z / C, R | Roll at 45 degrees a second; level the camera |
| Shift / Alt (held) | Four times faster / slower |
| Minus / plus | Slower / faster flight |
| Middle click | Key the camera at the playhead |
| L | Take the last key away |
| Left / Right | Slow the world down / speed it up |

Your soldier stands still and ignores the mouse and the keyboard while the editor is up; the
pointer can leave the window.

## Camera paths

- **Keying.** A middle click while flying, or K over the editor, keys the camera in use at
  the playhead. When the playhead already has a key, a key from the flight goes one second
  after the last one, so keys can be laid down one after another without touching the
  timeline.
- **Retiming.** Drag a key along its lane. `[` and `]` jump between keys, Delete takes away
  the key at the playhead, the arrows step a frame, Home and End go to the ends.
- **Playing.** Space plays and pauses from the playhead; F3 (or the Play Cine button, there
  once a camera has three keys) plays the camera's path from the start, F4 stops. N freezes
  the world, and a playing film waits for it.
- **Cameras.** + in the outliner adds a camera with its own colour and lane. Each keeps its
  field of view and roll at every key.
- **Films.** File > Save keeps the film in `Documents\BF6 Director\Films` as a `.bf6film`
  (JSON). Every change can be undone (Ctrl+Z) and redone (Ctrl+Y).

## The pages

- **Camera**: field of view, roll, fly speed.
- **Look**: Game, Natural and Film presets; brightness, sharpness, tone (Game, Filmic,
  Flat), fade to black; exposure shift and fixed exposure; depth of field; bloom, vignette,
  film grain, lens distortion; ambient occlusion and reflections. Exposure, depth of field,
  bloom and vignette have a sliders button that opens their settings in a window of their
  own, which can be moved; several can be open at once.
- **World**: frozen time and its speed; the game's interface; the blank canvas; ground, sky,
  particles; your soldier (hidden by default: a director's scene starts without the
  player); the level's soldiers.
- **Actor**: the actor's soldier, whether it is drawn, where it stands, buttons that bring
  the camera to it or recast it with the soldier in the middle of the picture, and the way to
  the animation browser.

Every control is a setting of the game's own engine, written while the game runs and put
back as the game had it when the free camera is left or the plugin unloads. A control goes on
a page only once it has been seen to change the game's picture (measured on the game's own
frames; the settings that did nothing are listed in WORKFLOW.md).

## Actors and animations

Actors are, for now, a stand-in: the level's own soldiers, borrowed. Turn the camera to a
soldier and click + beside Actors: the soldier nearest the middle of the picture becomes the
actor (never your own, nor one that is already another actor's). The animation browser lists
the clips the level has loaded, read out of the running game, in folders and with a search
that matches every word anywhere in a clip's path. Playing a clip, moving and posing an actor
and giving it its own model and weapons are what the actor research is about.

## Search, keys and settings

- **Search actions** (Ctrl+K, or the field in the top bar): every action of the editor by
  name, with its group and its key. Enter runs it.
- **Keys** (Settings > Keys): every action can have two keys; the defaults are MGSV
  Director's. Click a key, press the new one; the × beside a key takes it away. F1 shows all
  of them on one sheet.
- **Editor** (Settings > Editor): the editor's size, 75 to 150 percent of what it takes by
  itself at the window's size; the camera's label on the picture; the editor's small
  animations.
- Both are kept in `Documents\BF6 Director\settings.json`, which can be read and mended by
  hand.

## The window

While the editor is up the game's window has no Windows frame. Full screen comes from the
button in the top bar, F11 or a double click on the bar, and goes back to where the window
was. Drag any side or corner of the editor to give the game's picture another size; it
follows live, and the new size shows in the middle of the picture while you drag.

## What stays

The Phase 1 review (2026-12-06) named these as right. Later work keeps them as they are and
builds around them:

- **The look of the interface.** Its tabs and buttons, and the raised plate under the chosen
  tab or option (the "mini backdrop"), with the recessed wells for values, the seams and the
  soft shadows that go with it.
- **The camera path system.** Keying from the flight, the lanes, retiming by dragging, Play
  Cine.
- **The camera labels in the outliner.** Quiet and clean.
- **Search actions.** As it is.
- **Editor size in Settings.** The way to fit the editor to a screen and to the eyes.
- **Amber means where you are.** The page shown, the option chosen, the playhead and its
  timecode, and nothing else.

What the same review changed, in 0.14.0:

- **One option lit.** A row of choices lights the chosen option only (Editor size had lit
  three at once).
- **The timecode** is in the editor's own type, in the same well as the film's length beside
  it, amber, with digits that keep still while it runs. It had been a seven-segment display,
  out of step with the rest.
- **The camera label** on the picture can be switched off: Settings > Editor, or View >
  Camera label.
- **Small, quick motions.** The raised plate slides to the tab or option you choose and the
  amber goes with it; a page comes in from the side of its tab, fading up; switches slide;
  hover light fades in and out; menus fade in. Each takes a tenth to a fifth of a second, and
  Settings > Editor > Animations turns them off.
