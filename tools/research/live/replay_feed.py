"""Experiment (run live 2026-12-14): one object of one
stream, made in the engine's replay view through the stream's own Deserialize, from the bytes a take
holds for it; then updated, then ended.

  replay_feed.py <pid> <take file> <streams.json from replay_streams.py> <prefix> <step> [state.json]
  steps: start | make | say | end | idle | stop | look

Needs a table probe on the manager (`vprobe add 0x14990AD50`). Each step is one run, so a look at the
game fits between them. Only for a stream whose readers name no asset (qword 3 of the context is null).
"""
import json, os, struct, sys, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "live"))
sys.path.insert(0, HERE)
from bf6live import Plugin
from take_read import read_take

MGR = 0x14990AD50
START, STOP = 0x1450F5280, 0x1450F52B0
SET_TIMES, BEGIN, END, POST = 0x1450F4A20, 0x1450F4AC0, 0x1450F4B10, 0x1450F5A70
MAKE, SAY, GONE = 3 << 27, 0, 2 << 27
CTX, TIMES, TAB8, TAB7, IDS, META, RECS, CMDS, PAYLOAD, BLOB, STREAMS = 0, 0x80, 0x100, 0x140, 0x180, 0x200, 0x300, 0x400, 0x480, 0x600, 0x1000
SIZE = 0x2000

def main():
    pid, take_path, streams_path, prefix, step = int(sys.argv[1]), sys.argv[2], sys.argv[3], int(sys.argv[4]), sys.argv[5]
    state_path = sys.argv[6] if len(sys.argv) > 6 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "feed_state.json")
    state = json.load(open(state_path)) if os.path.exists(state_path) and step != "start" else {}
    with Plugin(pid) as p:
        def call(function, *args, at=MGR):
            line = "vcall 0x%X 31 0x%X %s" % (MGR, function, " ".join("0x%X" % a for a in args))
            reply = p.command(line)
            print("  %-70s -> %s" % (line[25:], reply), flush=True)
            if not reply.get("ok"):
                raise SystemExit("the call was not made; stopping")
            return reply
        def stats(tag):
            r = p.command("frame stats")
            print("  %-10s r %.4f g %.4f b %.4f detail %.4f" % (tag, r["r"], r["g"], r["b"], r["detail"]), flush=True)
        def maps():
            replay = p.u64(MGR + 0x20)
            channel = p.u64(replay + 0x10)
            if not channel:
                return None
            index = struct.unpack("<i", p.read(channel + 4, 4))[0]
            rec = p.u64(replay)
            group = struct.unpack("<4Q", p.read(rec + 1424 + 32 * index, 32))
            return {"channel": channel, "index": index, "view": p.read(channel, 1)[0], "replay": group[0], "reverse": group[1],
                    "compartment": group[2], "fourth": group[3]}
        def count(id_map):
            return p.u32(p.u64(id_map + 8) + 64) if id_map else -1
        def view_line(stream):
            v1 = p.u64(MGR + 0x1070 + 8)
            slot = p.u64(stream + 0x60 + 8)
            m = maps()
            print("  view 1 context %x  stream's view 1 slot %x  replay map holds %d  reverse %d  compartment %d" % (
                v1, slot, count(m["replay"]) if m else -1, count(m["reverse"]) if m else -1, count(m["compartment"]) if m else -1), flush=True)
            return slot

        if step == "start":
            rows = json.load(open(streams_path))
            mine = [r for r in rows if r["prefixes"] and r["prefixes"][0][0] == prefix and len(r["prefixes"]) == 1]
            if len(mine) != 1:
                raise SystemExit("prefix %d names %d streams" % (prefix, len(mine)))
            stream, deserialize = mine[0]["object"], mine[0]["deserialize"]
            table = p.u64(stream)
            if table != mine[0]["table"] or p.u64(table + 15 * 8) != deserialize:
                raise SystemExit("the stream is not what the list says (another game?)")
            take = read_take(take_path)
            objs = sorted((i, o) for i, o in take.base.items() if i >> 55 == prefix and o.blob and o.payload)
            if not objs:
                raise SystemExit("the take holds no object of that stream with a blob")
            ident, obj = objs[0]
            block = int(p.command("mem alloc %d" % SIZE)["addr"], 16)
            state = {"stream": stream, "deserialize": deserialize, "block": block, "id": ident,
                     "payload": obj.payload.hex(), "blob": obj.blob.hex(), "ticks": 0}
            print("stream %x  deserialize %x  block %x  id %x  payload %d bytes  blob %d bytes" % (
                stream, deserialize, block, ident, len(obj.payload), len(obj.blob)), flush=True)
            stats("before")
            call(START, MGR, 0, 0)
            time.sleep(0.5)
            m = maps()
            if not m:
                raise SystemExit("no channel after StartReplay")
            print("  channel", {k: (hex(v) if isinstance(v, int) and v > 9 else v) for k, v in m.items()}, flush=True)
            state.update(m)
            slot = view_line(stream)
            if not slot:
                print("  the stream has no slot for view 1: nothing can be fed to it")
            json.dump(state, open(state_path, "w"))
            return

        stream, block = state["stream"], state["block"]
        if step == "look":
            view_line(stream)
            stats("now")
            r = p.command("ui state")
            print("  frames", {k: r.get(k) for k in ("frames", "skipped", "faults") if k in r})
            return
        if step == "stop":
            call(STOP, MGR)
            time.sleep(2.5)
            print("  view 1 context %x  channel %x" % (p.u64(MGR + 0x1070 + 8), p.u64(p.u64(MGR + 0x20) + 0x10)))
            stats("after")
            return

        m = maps()
        if not m or m["view"] != 1:
            raise SystemExit("no replay channel on view 1: run start first (%s)" % m)
        payload, blob = bytes.fromhex(state["payload"]), bytes.fromhex(state["blob"])
        kind = {"make": MAKE, "say": SAY, "end": GONE, "idle": None}[step]
        # everything the reader is handed, in one block of the plugin's
        image = bytearray(SIZE)
        image[PAYLOAD:PAYLOAD + len(payload)] = payload
        image[BLOB:BLOB + len(blob)] = blob
        struct.pack_into("<Q", image, RECS + 8, block + PAYLOAD)
        struct.pack_into("<Q", image, RECS + 24, block + BLOB)
        struct.pack_into("<Q", image, META + 8, block + RECS)
        struct.pack_into("<Q", image, IDS, state["id"])
        for tab in (TAB8, TAB7):
            struct.pack_into("<I", image, tab + 8, 0)
            struct.pack_into("<Q", image, tab + 16, block + IDS)
        struct.pack_into("<I", image, CMDS, (kind or 0) | 0)
        struct.pack_into("<Q", image, STREAMS + 8 * (state["id"] >> 55), stream)
        ctx = [m["compartment"], m["replay"], m["reverse"], 0, 1, block + META, 1, block + TAB7, block + TAB8, block + CMDS, 1, block + STREAMS]
        struct.pack_into("<12Q", image, CTX, *ctx)
        v0 = p.u64(MGR + 0x1070)
        image[TIMES:TIMES + 40] = p.read(p.u64(v0 + 48) + 24, 40)
        p.write(block, bytes(image))
        if p.read(block, SIZE) != bytes(image):
            raise SystemExit("the block did not take the image")
        print("step %s, tick %d of view 1" % (step, state["ticks"] + 1), flush=True)
        view_line(stream)
        call(SET_TIMES, MGR, 1, block + TIMES)
        call(BEGIN, MGR, 1)
        if kind is not None:
            call(state["deserialize"], stream, block + CTX)
        call(END, MGR, 1, 0)
        call(POST, MGR, 1, 0)
        state["ticks"] += 1
        json.dump(state, open(state_path, "w"))
        time.sleep(0.4)
        view_line(stream)
        stats("after")

if __name__ == "__main__":
    main()
