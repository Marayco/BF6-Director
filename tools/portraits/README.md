# The catalog's pictures

"Select your actor" shows a picture of every kind of soldier a level can make. The pictures are
made beforehand: taken once in the game with this tool, kept as PNG files in `assets/portraits`
(160 by 200, named after the kit they show), and packed into the plugin and the UI lab by the
build (`scripts/pack-portraits.ps1`, `src/core/portrait_pack.h`). A kind without a picture shows
a figure on its card.

```powershell
py -3.12 tools/portraits/take_portraits.py                 # every kind the level lists
py -3.12 tools/portraits/take_portraits.py --only 3,7      # some, by their number in `stage kinds`
py -3.12 tools/portraits/take_portraits.py --again         # cut the cards anew from the last run's frames
```

The game runs a level with the plugin in it (`bf6 play`), the editor up. For each kind the tool
adds an actor as + does (or takes again the one an earlier run left in the film), stands him on
a spot, puts the free camera in front of him, freezes the world and saves frames of the game's
own picture (`frame save`: the frame the game presents, never the screen): him as the game
draws him; then, without ambient occlusion, reflections and bloom, which reach past his
outline, the same view with him and without him, twice in turn. He is cut out where every frame
with him differs from every frame without him (`cutout.py`; leaves shimmer from one frame to
the next in a frozen world too, and differ in some pairs only), set in front of a studio's dark
wall, lit and saved. Then he is parked out of the way, hidden, on a place of his kind's own;
the actors stay in the film until a new film or the plugin's leaving takes them away.

It moves the free camera, makes soldiers and freezes the world for a moment each: whoever sits
at the game sees all of it. Say so first. It takes about 15 seconds a kind.

`--spot X Y Z` and `--facing DEG` say where each one stands and which way he faces; the camera
goes 2.4 m in front of him. They are for the light: the defaults are a place in the yard of the
campaign's first level where the low sun is in front of him and a little to his side. In another
level, find such a place first (fly there, put an actor down, turn him until his face is lit).

The studio light: the level's light leaves some soldiers dark (in the first run a soldier's
middle brightness ran from 0.06 to 0.30 of white). One whose middle brightness is under 0.30 is
lifted to it, every pixel's brightness raised to one power with its colour kept, so black stays
black and nothing burns out; one nearly black is lifted only as far as the power 0.5 takes him,
and one in good light is left as he is (`cutout.lit`).

`--again` takes nothing new: it cuts every card again from the frames the last run left in
`build/live/shots` (`portrait-NN-a.png`, `-m0`, `-b0`, `-m1`, `-b1`), as the cut-out is now. Use
it after a change to `cutout.py`. Every run with the game writes the kinds it saw to
`build/live/shots/portraits-kinds.json`, so `--again` needs the game only when that list is not
there. `--only` works with it too.

Look the pictures over before they are committed: `build/live/shots/portraits-sheet.png` has
every cut-out at the frame's scale. A soldier that turned his head or lowered his weapon as the
frames were taken is taken again with `--only`.

Needs numpy and Pillow (`py -3.12 -m pip install numpy pillow`). `cutout.py` and what
`take_portraits.py` works out without the game are tried offline by
`tests/portrait_cutout_tests.py`; the taking itself only runs against the game.
