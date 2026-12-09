"""Live check of a performance's timing (k6, 2026-12-08): speed, reverse, in point and freeze frame on a
clip of an actor; the moment the cue is held at and where his travel takes him.
t_timing.py <pid> <item> [phases: s r]  (s: standing film, r: running film)"""
import math, os, struct, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bf6live import Plugin  # noqa: E402

PID = int(sys.argv[1])
ITEM = int(sys.argv[2])
PHASES = sys.argv[3:] or ["s", "r"]
CUE = "AI_3P_SP_Rifle_Alert_Stand_React_Explosion_From_Back_02"
START = 30
p = Plugin(PID)
fails = []


def check(name, ok, detail=""):
    print(("PASS " if ok else "FAIL ") + name + (f"  [{detail}]" if detail else ""))
    if not ok:
        fails.append(name)


def q(a):
    return struct.unpack("<Q", p.read(a, 8))[0]


def comp_of(server, table):
    comps = q(server + 0x68)
    count = p.read(comps + 8, 1)[0]
    for i in range(count):
        c = q(comps + 0x10 + 32 * i + 0x10)
        if c and q(c) == table:
            return c
    return 0


cues = p.command("stage cues")["cues"]
parts = {}
for c in cues:
    state = int(c["state"], 16)
    arr = q(state + 0x80)
    n = struct.unpack("<I", p.read(arr - 4, 4))[0]
    for i in range(min(n, 8)):
        pt = q(arr + 8 * i)
        if pt and q(pt) == 0x1488B9EE0:
            parts[state] = (c["name"], pt)
            break
made = {m["client"].upper(): m for m in p.command("stage made")["made"]}
actor = next(a for a in p.command("actor list")["actors"] if a["item"] == ITEM)
server = int(made[actor["id"].upper()]["server"], 16)
player = comp_of(server, 0x1488B3218) + 0x6230


def clock():
    """(length, offset, time scale) of the cue part in his mailbox, or None."""
    layer = p.read(player + 0x3B8, 1)[0]
    st = q(player + 0x220 + layer * 0x20) if layer < 12 else 0
    if st not in parts:
        return None
    name, part = parts[st]
    ln, off = struct.unpack("<ii", p.read(part + 0x70, 8))
    return (ln, off)


def server_pos():
    return struct.unpack("<3f", p.read(server + 0x240, 12))


def pose():
    a = next(a for a in p.command("actor list")["actors"] if a["item"] == ITEM)
    return (a["x"], a["z"], math.degrees(a["heading"]))


def flat(a, b):
    return math.hypot(a[0] - b[0], a[2] - b[2])


def clip(**timing):
    words = []
    for k, v in timing.items():
        words += [k, ("on" if v else "off") if isinstance(v, bool) else str(v)]
    r = p.command(f"film clip set {ITEM} 0 " + " ".join(words))
    assert r.get("ok"), r


def at(frame, settle=1.2):
    p.command(f"film playhead {frame}")
    time.sleep(settle)
    return clock(), server_pos()


def held(c):
    return c[1] if c and c[0] == c[1] else None


p.command("film stop")
for c in p.command("film clip list")["clips"]:
    if c["item"] == ITEM:
        p.command(f"film clip remove {ITEM} 0")
r = p.command(f"film clip add {ITEM} {START} 0 {CUE}")
check("the clip is on his track", r.get("ok") is True, str(r)[:200])
length = next(c for c in p.command("film clip list")["clips"] if c["item"] == ITEM)["length"]
L = round(next(c["seconds"] for c in cues if c["name"] == CUE) * 60)
HALF = length // 2
print("clip", START, "+", length, "cue", L)

if "s" in PHASES:
    print("--- standing")
    c, mark = at(0)
    h_mark = pose()[2]
    c, p_mid = at(START + length // 2)
    check("forward: halfway in, halfway through the cue", held(c) == HALF, str(c))
    c, p_end = at(START + length + 30)
    h_end = pose()[2]
    forward = flat(mark, p_end)
    check("forward: his travel takes him off the mark", forward > 0.3, f"{forward:.3f} m")

    clip(speed=0.5)
    c, _ = at(START + length // 2)
    check("half speed: halfway in, a quarter through the cue", held(c) in (HALF // 2, HALF), str(c))
    lst = p.command("film clip list")["clips"][0]
    check("the clip says half speed", abs(lst["speed"] - 0.5) < 1e-6, str(lst))

    clip(speed=1, reverse=True)
    c, p_start = at(START)
    check("reversed: at its start, the cue's end", held(c) == L, str(c))
    check("reversed: at its start he stands on his mark", flat(mark, p_start) < 0.05, f"{flat(mark, p_start):.3f} m")
    c, _ = at(START + length // 2)
    check("reversed: halfway in, halfway back", abs(held(c) - (L - HALF)) <= 1 if held(c) is not None else False, str(c))
    c, p_rend = at(START + length + 30)
    h_rend = pose()[2]
    back = flat(mark, p_rend)
    # Run backwards from his mark, the cue undoes its travel: he ends where the start would be if the mark were the
    # end, i.e. mark - R(-turn) * travel, facing mark - turn. (A cue that turns 180 deg ends where it ends forwards.)
    turn = math.radians(h_end - h_mark)
    dx, dz = p_end[0] - mark[0], p_end[2] - mark[2]
    guesses = [(mark[0] - (math.cos(s * turn) * dx - math.sin(s * turn) * dz),
                mark[2] - (math.sin(s * turn) * dx + math.cos(s * turn) * dz)) for s in (1, -1)]
    off = min(math.hypot(p_rend[0] - g[0], p_rend[2] - g[1]) for g in guesses)
    dh = (h_rend - (h_mark - (h_end - h_mark)) + 180) % 360 - 180
    check("reversed: he ends where his travel undone takes him", abs(back - forward) < 0.1 and off < 0.1 and abs(dh) < 3,
          f"back {back:.3f} m, forward {forward:.3f} m, off the guess {off:.3f} m, heading off {dh:.1f} deg")

    clip(reverse=False, **{"in": 48})
    c, p_in = at(START)
    check("begun 48 in: at its start, 48 through the cue", held(c) == 48, str(c))
    check("begun 48 in: at its start he stands on his mark", flat(mark, p_in) < 0.05, f"{flat(mark, p_in):.3f} m")
    c, _ = at(START + 24)
    check("begun 48 in: 24 frames on, 72 through", held(c) == 72, str(c))

    clip(hold=True, **{"in": 40})
    moments = []
    places = []
    for f in (START + 5, START + 40, START + 90):
        c, pos = at(f)
        moments.append(held(c))
        places.append(flat(mark, pos))
    check("frozen: the same moment all through", moments == [40, 40, 40], str(moments))
    check("frozen: he stays on his mark", max(places) < 0.05, str([round(x, 3) for x in places]))
    clip(hold=False, **{"in": 0})

if "r" in PHASES:
    print("--- running")

    def run_through(seconds=3.0):
        p.command(f"film playhead {START - 10}")
        time.sleep(1.0)
        p.command("film play")
        seen = []
        t0 = time.perf_counter()
        while time.perf_counter() - t0 < seconds:
            fs = p.command("film state")
            seen.append((round(fs["time"], 1), held(clock())))
            time.sleep(0.02)
        p.command("film stop")
        return seen

    clip(speed=2)
    s = run_through()
    moments = [m for _, m in s if m is not None]
    rising = sum(1 for a, b in zip(moments, moments[1:]) if b > a)
    check("twice as fast: posed, moving forward", len(moments) > 20 and rising > 10 and max(moments) == L,
          f"{len(moments)} posed samples, {rising} rises, last {moments[-3:]}")
    t_full = next((t for t, m in s if m == L), None)
    check("and through the cue in half the clip", t_full is not None and t_full <= START + length / 2 + 6,
          f"cue end reached at frame {t_full}")

    clip(speed=1, reverse=True)
    s = run_through()
    moments = [m for _, m in s if m is not None]
    falling = sum(1 for a, b in zip(moments, moments[1:]) if b < a)
    check("reversed: posed, moving backward", len(moments) > 20 and falling > 10 and min(moments) <= 2,
          f"{len(moments)} posed samples, {falling} falls, first {moments[:3]}, last {moments[-3:]}")
    clip(reverse=False)

p.command("film stop")
print("FAILED:", fails if fails else "none")
