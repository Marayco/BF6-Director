# Live exploration scripts

What was used on 2026-12-06 to find the soldiers, the players and the camera in a running
campaign level. They are exploration scripts: written to answer one question each, with no
tests, and with addresses of build 1.0.387.51411 written into some of them. Read one before
relying on it.

They talk to the plugin over its pipe (`tools/live/bf6live.py`), so the plugin must be
loaded in the game, and they read the executable copy and the type map from `re/`. Run them
from the repository root. The game is found by name; set `BF6PID` when more than one
`bf6.exe` is running.

```powershell
py -3.12 tools/research/live/census.py <pid> build/live/census.json          # vtables in use
py -3.12 tools/research/live/name_vt2.py build/live/census.json build/live/census.txt
py -3.12 tools/research/live/census_typed.py <pid> build/live/census-typed.json   # class infos in use
py -3.12 tools/research/live/entities.py build/live/entities.txt             # the engine's instance lists
py -3.12 tools/research/live/soldiers.py 2                                   # every soldier, twice, 2 s apart
py -3.12 tools/research/live/roots.py build/live/static-roots.txt            # named objects reachable from .data
py -3.12 tools/research/live/paths.py <address>:<size> ...                   # pointer paths from .data to objects
py -3.12 tools/research/live/d.py <address> [length]                         # annotated dump
py -3.12 tools/research/live/mats.py <address> <length>                      # transforms inside an object
py -3.12 tools/research/live/snap.py <address> <length> [seconds]            # what changed between two reads
py -3.12 tools/research/live/refs.py <address> ...                           # who points at an address
py -3.12 tools/research/live/freecam.py state                                # the GameView and its free camera
py -3.12 tools/research/live/freecam.py survey                               # which camera-system slots the game calls
py -3.12 tools/research/live/timescale.py measure 3                          # soldier travel, sim ticks, camera updates a second
py -3.12 tools/research/live/check_time_path.py time                         # the plugin's freeze against the game (also: path, frozen)
py -3.12 tools/research/live/camcopies.py                                    # every copy of the free camera's position in memory
py -3.12 tools/research/live/lookat_scan.py                                  # which soldier objects hold the camera's position
py -3.12 tools/research/live/npc_diff.py 5                                   # what in the nearest soldiers changes with the camera
```

The last five switch the free camera on and off or freeze the world: they change what is
on the screen of whoever is playing. Say so first.

Static helpers that only read the executable copy: `asm.py <address> [length]` and
`asm.py <vtable> vt [slots]` (disassembly, vtable listing), `fnrange.py <low> <high>`
(functions in a range), `grepasm.py <low> <high> <regex>` (search the disassembly of a
range), `xref.py <address> ...` (code that refers to an address), `find_class_vt.py
<census.json> <regex>` (vtables whose type getter names a class).

`exe.py` and `lv.py` are the shared helpers (executable as addressable memory; live reads
and pointer naming). `exe.py` reads `build/live/census-typed-01.json` when it exists, to
name class infos that are only filled in at start-up; run `census_typed.py` once per build.

Notes that cost time to learn:

- `find` in the plugin stops after 20 s, which covers the low heaps and the image but not
  the large heaps above `0xC00000000`. `refs.py` therefore misses references from there.
- Both censuses stop at 120 s; with another game running they covered about 10 GB. Counts
  are lower bounds.
- A type getter found in a vtable slot other than 0 usually belongs to the next vtable.
  `name_vt2.py` only trusts slot 0.
