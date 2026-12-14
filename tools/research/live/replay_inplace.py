"""Experiment (run live 2026-12-14):
recorded transforms (stream 3) written onto the LIVE objects through the stream's own Deserialize, with
the recorder's own id map (SimulationMapCreated) and view 0, at the manager's end-of-tick call.

  replay_inplace.py <pid> <take> <streams.json from replay_streams.py> check [x y z]
  replay_inplace.py ... lift <dy> <reach> <x> <y> <z>     objects within reach of the point: recorded transform, dy higher
  replay_inplace.py ... restore <reach> <x> <y> <z>       the recorded transforms as they are

Needs a table probe on the manager (`vprobe add 0x14990AD50`) and a take of the same run of the game.
Only objects the take never updated are chosen (the game is not writing them), every id is looked up in
the recorder's map first, and each record is checked to be the live view's object of that id. The saved
frames are the game's own (`frame save`).
"""
import json, math, os, struct, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "live"))
sys.path.insert(0, HERE)
from bf6live import Plugin
from take_read import read_take

MGR = 0x14990AD50
M64 = (1 << 64) - 1
PREFIX = 3
MATRIX = 31                                  # a 4x3 transform in the payload: three rows, then the place
SLOT = 96

def spread(v):
    t = (~v + (v << 18)) & M64
    u = t ^ (t >> 31)
    w = (21 * u) & M64
    x = w ^ (w >> 11)
    y = (65 * x) & M64
    return (y ^ (y >> 22)) & 0xFFFFFFFF

class IdMap:
    def __init__(self, p, at):
        self.p = p
        self.body = p.u64(at + 8)
        self.count, self.mask, self.add = p.u32(self.body + 64), p.u32(self.body + 200), p.u64(self.body + 240)
        self.keys, self.values = p.u64(self.body + 216), p.u64(self.body + 224)
    def find(self, ident):
        v = (ident + self.add) & M64
        i = spread(v) & self.mask
        for _ in range(64):
            k = self.p.u64(self.keys + 8 * i)
            if not k:
                return None
            if k == v:
                return self.p.u64(self.values + 8 * i)
            i = (i + 1) & self.mask
        return None

def main():
    pid, take_path, streams_path, step = int(sys.argv[1]), sys.argv[2], sys.argv[3], sys.argv[4]
    rows = json.load(open(streams_path))
    mine = [r for r in rows if r["prefixes"] and r["prefixes"][0][0] == PREFIX and len(r["prefixes"]) == 1]
    if len(mine) != 1:
        raise SystemExit("prefix %d names %d streams" % (PREFIX, len(mine)))
    stream, deserialize = mine[0]["object"], mine[0]["deserialize"]
    take = read_take(take_path)
    said = set()
    for t in take:
        for r in t.records:
            said.add(r.id)
    with Plugin(pid) as p:
        if p.u64(stream) != mine[0]["table"] or p.u64(p.u64(stream) + 15 * 8) != deserialize:
            raise SystemExit("the stream is not what the list says (another game?)")
        rec = p.u64(p.u64(MGR + 0x20))
        created = IdMap(p, p.u64(rec + 1408))
        slot = p.u64(stream + 0x60)
        def record(handle):
            v = handle + 16
            msb = v.bit_length() - 1
            return p.u64(stream + 0xB8 + 8 * (msb - 4) + 8) + 96 * (v & ((1 << msb) - 1))
        def state(handle):
            return p.u64(p.u64(slot + 8 * (handle >> 11)) + 8 * (handle & 2047))
        def place_in_state(handle, want):
            raw = p.read(state(handle), 0x90)
            best = None
            for off in range(0, 0x90 - 11, 4):
                x, y, z = struct.unpack_from("<3f", raw, off)
                if abs(x - want[0]) < 0.01 and abs(z - want[2]) < 0.01:
                    best = (off, round(y, 3))
            return best, struct.unpack_from("<ii", raw, 0x80)

        if step == "check":
            cx, cy, cz = (float(v) for v in sys.argv[5:8]) if len(sys.argv) > 7 else (0.0, 0.0, 0.0)
        reach = float(sys.argv[6 if step == "lift" else 5]) if step != "check" else 22.0
        at = 7 if step == "lift" else 6
        if step != "check":
            cx, cy, cz = (float(v) for v in sys.argv[at:at + 3])
        chosen = []
        for ident, o in sorted(take.base.items()):
            if ident >> 55 != PREFIX or not o.payload or len(o.payload) != 95 or ident in said:
                continue
            x, y, z = struct.unpack_from("<3f", o.payload, MATRIX + 36)
            if not (0.5 < math.hypot(x - cx, z - cz) <= reach) or abs(y - cy) > 8:
                continue
            if struct.unpack_from("<I", o.payload, 0)[0] != 0:
                continue
            chosen.append((ident, o, (x, y, z)))
        alive = []
        for ident, o, place in chosen:
            v = created.find(ident)
            if v is None:
                continue
            h = (v & 0xFFFFFFFF) - 2
            alive.append((ident, o, place, h))
        print("%d still objects of stream %d within %.0f m, %d alive in the recorder's map" % (len(chosen), PREFIX, reach, len(alive)))
        bad = 0
        for ident, o, place, h in alive:
            r = record(h)
            if p.u64(r + 0x40) != ident or p.read(r + 0x59, 1)[0] != 0 or h >= 9 * 2048:
                bad += 1
        print("records that are not the live view's object of that id: %d" % bad)
        for ident, o, place, h in alive[:3]:
            print("   %x handle %d recorded place %s | live state: place at %s, from..to %s" % (
                (ident, h, tuple(round(v, 3) for v in place)) + place_in_state(h, place)))
        if step == "check" or not alive or bad:
            return

        dy = float(sys.argv[5]) if step == "lift" else 0.0
        payloads = []
        for ident, o, place, h in alive:
            b = bytearray(o.payload)
            struct.pack_into("<f", b, MATRIX + 40, place[1] + dy)
            payloads.append(bytes(b))
        n = len(alive)
        CTX, TAB8, TAB7, STREAMS = 0, 0x100, 0x140, 0x1000
        IDS = 0x2000
        META = IDS + 8 * n
        RECS = META + 16 * n
        CMDS = RECS + 32 * n
        PAYLOAD = (CMDS + 4 * n + 15) & ~15
        SIZE = (PAYLOAD + SLOT * n + 0xFFF) & ~0xFFF
        block = int(p.command("mem alloc %d" % SIZE)["addr"], 16)
        image = bytearray(SIZE)
        for k, payload in enumerate(payloads):
            image[PAYLOAD + SLOT * k:PAYLOAD + SLOT * k + len(payload)] = payload
            struct.pack_into("<Q", image, RECS + 32 * k + 8, block + PAYLOAD + SLOT * k)
            struct.pack_into("<Q", image, META + 16 * k + 8, block + RECS + 32 * k)
            struct.pack_into("<Q", image, IDS + 8 * k, alive[k][0])
            struct.pack_into("<I", image, CMDS + 4 * k, k)              # kind 0: say
        for tab in (TAB8, TAB7):
            struct.pack_into("<Q", image, tab + 16, block + IDS)
        for i in range(512):
            struct.pack_into("<Q", image, STREAMS + 8 * i, stream)      # only tested for null: every reference is looked up
        ctx = [p.u64(rec + 1416), p.u64(rec + 1408), 0, 0, 0, block + META, n, block + TAB7, block + TAB8, block + CMDS, n, block + STREAMS]
        struct.pack_into("<12Q", image, CTX, *ctx)
        for a in range(0, SIZE, 0x1000):
            p.write(block + a, bytes(image[a:a + 0x1000]))
        if b"".join(p.read(block + a, 0x1000) for a in range(0, SIZE, 0x1000)) != bytes(image):
            raise SystemExit("the block did not take the image")
        print("step %s: %d objects, block %x (%d bytes)" % (step, n, block, SIZE), flush=True)

        def stats(tag):
            r = p.command("frame stats")
            print("  %-7s r %.4f g %.4f b %.4f detail %.4f change %.4f" % (tag, r["r"], r["g"], r["b"], r["detail"], r.get("change", -1)), flush=True)
        stats("before"); time.sleep(0.4); stats("before")
        p.command("frame save inplace-%s-a" % step)
        line = "vcall 0x%X 31 0x%X 0x%X 0x%X" % (MGR, deserialize, stream, block + CTX)
        reply = p.command(line)
        print("  %s -> %s (the commands end at %x)" % (line, reply, block + CMDS + 4 * n), flush=True)
        for wait in (0.3, 0.6, 1.5):
            time.sleep(wait)
            stats("after")
        p.command("frame save inplace-%s-b" % step)
        for ident, o, place, h in alive[:3]:
            want = (place[0], place[1] + dy, place[2])
            print("   %x live state: place at %s, from..to %s" % ((ident,) + place_in_state(h, want)))
        print("  ", p.command("mem free 0x%X" % block))

if __name__ == "__main__":
    main()

