# What the editor does, and what to keep

A guide to BF6 Director's editor as it is in plugin 0.16.1, and a record of the parts that the
first full review (Phase 1, 2026-12-06) called right, so that later work keeps them. How to
build, run and test it, and every command, are in [WORKFLOW.md](WORKFLOW.md).

![The editor in the campaign](media/editor.jpg)

## The parts of the editor

| Part | What it holds |
|---|---|
| Top bar | The menus (File, Edit, View, Timeline, Effects, Settings, Help), the film's name, Search actions with Record at its left and Play Cine at its right, buttons that show and hide the outliner, timeline and properties, undo and redo, and the window's own buttons: minimise, full screen and close. It is the window's title bar, as thin as a Windows one, with the window's buttons drawn the way Windows draws them: drag it to move the window, double click it for full screen. |
| Outliner (left) | Cameras, each with its colour and its number of keys; the keys of the camera in use, with their timecode and field of view; the actors. |
| Monitor (middle) | The game's own picture, at the shape of the game's frame. Over it: the camera's label (optional), framing guides (G), an aspect gate (Shift+G), and a notice while the world is frozen. |
| Properties (right) | One page at a time: Camera, Look, World, Actor. |
| Timeline (bottom) | The transport (to start, step back, play, step forward, to end), where the playhead is and how long the film is, and a lane of keys for every camera. |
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
| F6 | Record a take in first person; F6 (or F8) again ends it |

Your soldier stands still and ignores the mouse and the keyboard while the editor is up; the
pointer can leave the window.

## Camera paths

- **Keying.** A middle click while flying, or K over the editor, keys the camera in use at
  the playhead. When the playhead already has a key, a key from the flight goes one second
  after the last one, so keys can be laid down one after another without touching the
  timeline.
- **Retiming.** Drag a key along its lane. `[` and `]` jump between keys, Delete takes away
  the key at the playhead, the arrows step a frame, Home and End go to the ends.
- **Playing.** Space plays and pauses from the playhead; F3 (or Play Cine in the top bar, which
  lights up once a camera has three keys) plays the camera's path from the start, F4 stops. N freezes
  the world, and a playing film waits for it.
- **Cameras.** + in the outliner adds a camera with its own colour and lane. Each keeps its
  field of view and roll at every key.
- **Films.** File > Save keeps the film in `Documents\BF6 Director\Films` as a `.bf6film`
  (JSON). Every change can be undone (Ctrl+Z) and redone (Ctrl+Y).

## Record mode

Record (F6, the Record button in the top bar, or Timeline > Record a take) leaves the free camera for first person: the game has
the mouse and the keys again, the world runs at its own speed, your soldier is drawn, and the
editor gives way to a timer at the top right (a red dot, the time, and the key that stops the
take: "F6 to stop", or whatever key Record has in Settings > Keys). The director's look stays
as it was. F6 again, or F8, ends the take and brings back the free camera and the editor, where
the take is the film's newest camera, "Take 1", "Take 2" and so on: selected, the playhead at its
start, its keys on the timeline. Every change is one undo step.

The keys come from the view the game showed on every frame it presented. A view the game shows
on several frames in a row is counted once (its camera moves at its own pace); one held for
longer than a tenth of a second was held still and stays so. A key goes wherever the film's own
path through the keys would stray from the take by more than a centimetre or a fifth of a degree,
and at least one goes in every second, so a still or steady stretch keeps handles to edit.

## The pages

- **Camera**: field of view, roll, fly speed.
- **Look**: Game, Natural and Film presets; brightness, sharpness, tone (Game, Filmic,
  Flat), fade to black; exposure shift and fixed exposure; depth of field; bloom, vignette,
  film grain, lens distortion; ambient occlusion and reflections. Exposure, depth of field,
  bloom, vignette and film grain have a sliders button that opens their settings in a window
  of their own, which pops out of the button as it opens and can be moved; several can be open
  at once. Film grain's window sets how strong and how coarse the grain is (1 is the level's own
  size), its saturation and colour (0 percent is grey, as the level's own grain is), whether it
  moves from frame to frame as on film or holds still, and whether it is soft or crisp to the
  pixel.
- **World**: frozen time and its speed; the game's interface (hidden by default); the blank
  canvas; ground, sky, particles; your soldier (hidden by default: a director's scene starts
  without the player); the level's soldiers that are not actors (hidden by default).
- **Actor**: whether the actor is drawn; the soldier who plays it, chosen from a list of the
  level's soldiers, nearest first; its mark (X, Y and Z, Place in the picture, Let go or Keep
  here); a button that brings the camera to it; the level's ready-made performances (cues) to
  play on it; and the way to the animation browser.

Every control is a setting of the game's own engine, written while the game runs and put
back as the game had it when the free camera is left or the plugin unloads. A control goes on
a page only once it has been seen to change the game's picture (measured on the game's own
frames; the settings that did nothing are listed in WORKFLOW.md).

## Actors and animations

Actors are, for now, a stand-in: the level's own soldiers, borrowed. Turn the camera to a
soldier and click + beside Actors: the soldier nearest the middle of the picture becomes the
actor (never your own, nor one that is already another actor's); the Actor page's Played by
list gives it any other soldier of the level. While the free camera is on, only the actors are
drawn.

Actors are placed as in a studio. Click one in the picture to pick it (a ring at its feet, its
name over it), Ctrl+click to pick more, and drag to move every picked actor along the ground.
Place in the picture puts an actor where the next click lands; X, Y and Z set its mark by
number. A placed actor keeps its mark: the plugin puts its soldier back on it whenever the level
moves him more than 0.4 m away, and moves him with it while it is dragged. The mark is saved with
the film and undone with Ctrl+Z. An actor cannot be turned yet: the game keeps each soldier's
heading. The Perform list plays the level's ready-made performances (an explosion flinch, a
patrol idle, a crowd vignette) on the actor.

The animation browser lists
the clips the level has loaded, read out of the running game, in folders and with a search
that matches every word anywhere in a clip's path. Playing a clip, moving and posing an actor
and giving it its own model and weapons are what the actor research is about.

## Stills

File > Export still writes the game's next frame, without the editor, as a PNG to
Documents\BF6 Director\Stills, named after the film and the time. File > Show the stills folder
opens it.

## Search, keys and settings

- **Search actions** (Ctrl+K, or the field in the top bar): every action of the editor by
  name, with its group and its key. Enter runs it.
- **Keys** (Settings > Keys): every action can have two keys; the defaults are MGSV
  Director's. Click a key, press the new one; the × beside a key takes it away. F1 shows all
  of them on one sheet.
- **Editor** (Settings > Editor): the editor's size, 75 to 150 percent of what it takes by
  itself at the window's size; its accent, one of six colours or any of your own as #RRGGBB
  (a colour too close to the greys, the red or the green, or too dark to read on, is named as
  such under it); the camera's label on the picture; the editor's small animations.
- Both are kept in `Documents\BF6 Director\settings.json`, which can be read and mended by
  hand.

## The window

While the editor is up the game's window has no Windows frame. Full screen comes from the
button in the top bar, F11 or a double click on the bar; it fills the screen up to the
taskbar, which stays in view as it does beside any app, and goes back to where the window
was. In full screen the window keeps its place and size, as a maximised window does. Otherwise,
drag any side or corner of the editor to give the game's picture another size; it follows
live, and the new size shows in the middle of the picture while you drag.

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
- **The accent means where you are.** The page shown, the option chosen, the playhead and its
  timecode, and nothing else. It is amber unless Settings > Editor > Accent says otherwise.

What the same review changed, in 0.14.0:

- **One option lit.** A row of choices lights the chosen option only (Editor size had lit
  three at once).
- **The timecode** is in the editor's own type, in the same well as the film's length beside
  it, in the accent, with digits that keep still while it runs. It had been a seven-segment display,
  out of step with the rest.
- **The camera label** on the picture can be switched off: Settings > Editor, or View >
  Camera label.
- **Small, quick motions.** The raised plate slides to the tab or option you choose and the
  accent goes with it; a page comes in from the side of its tab, fading up; switches slide;
  hover light fades in and out; menus fade in; since 0.15.0, windows pop out of what opened
  them. Each takes a tenth to a fifth of a second, and Settings > Editor > Animations turns them
  off.

What the person asked for next, on 2026-12-07, with After Effects beside it:

- **Full screen like an app's.** It leaves the taskbar in view (it had covered the whole
  screen), and a full-screen window has no sides to drag.
- **A thinner top bar.** 32 units instead of 44, its controls 24 high; the window's own buttons
  are full-height cells as Windows draws them, close turning red. Menus open right under it. The
panel and undo buttons are 20 high with a short shadow, so they sit in the middle of the bar
with room above and below (0.15.2).
- **Windows that pop out.** An effect's window grows out of its sliders button and fades in,
  over about a fifth of a second; opened from the Effects menu or Search actions, it grows from
  its own middle, as the animation browser and Settings do. A window that is already open does
  not pop again, and with animations off nothing moves.
- **Film grain's own settings.** Amount, size, moving grain and soft grain, in its window.
- **An accent of your own** (0.15.1). Settings > Editor > Accent: six colours that each read
  well on the editor's greys, or any colour typed as #RRGGBB, applied at once and kept in the
  settings file.
- **Grain saturation and colour** (0.15.1). The game's grain is one grey pattern, and each of
  its colour scale's three numbers scales it in one channel (measured: at 10, 0, 0 only red
  moved). So the grain can take a colour, all of it one hue, from grey to that hue at full
  strength. Grain with several colours in it at once, as After Effects can make, is beyond what
  the game's grain does.
