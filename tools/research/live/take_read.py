# Reads a take the plugin saved with `replay tap save <name>` (build\live\replays\<name>.bf6take):
# the records the game's replay recorder gathered, tick by tick. The format is in
# src/core/replay_take.h. For study outside the game; nothing here talks to the game.
#
#   take_read.py <file> summary            ticks, times, records and bytes a tick
#   take_read.py <file> ids [n]            what each replay id takes over the whole take, largest first
#   take_read.py <file> tick <index>       every record of one tick (index from 0; -1 the newest)
#   take_read.py <file> id <id> [n]        the first n records of one id (hex id), with their first bytes
#   take_read.py <file> repeat             how much each tick repeats of the tick before, in bytes
#   take_read.py <file> check              base and ticks played through: do they fit together?
#   take_read.py <file> streams            what each stream takes (a replay id's stream is id >> 55)
import struct
import sys
from collections import defaultdict

HEAD = struct.Struct("<8sIII")
OBJECT = struct.Struct("<QdIII")
TICK = struct.Struct("<dII5dII")
RECORD = struct.Struct("<dQIIIIII")
STREAM_SHIFT = 55
TICK_ID = 1


class Record:
    __slots__ = ("time", "id", "payload", "blob", "flags", "torn", "ended")

    def __init__(self, time, id_, payload, blob, flags, marks):
        self.time, self.id, self.payload, self.blob, self.flags = time, id_, payload, blob, flags
        self.torn, self.ended = bool(marks & 1), bool(marks & 2)


class Object:
    __slots__ = ("time", "flags", "payload", "blob")

    def __init__(self, time, flags, payload, blob):
        self.time, self.flags, self.payload, self.blob = time, flags, payload, blob


class Take(list):
    """The ticks, oldest first; `base` is what was alive before the first (id -> Object) or None."""

    base = None


class Tick:
    __slots__ = ("time", "number", "has_header", "times", "records")


def read_take(path):
    with open(path, "rb") as f:
        data = f.read()
    name, count, has_base, base_objects = HEAD.unpack_from(data, 0)
    if name != b"BF6TAKE2":
        sys.exit("not a take: %s" % path)
    at = HEAD.size
    ticks = Take()
    if has_base:
        ticks.base = {}
        for _ in range(base_objects):
            id_, time, flags, payload_size, blob_size = OBJECT.unpack_from(data, at)
            at += OBJECT.size
            if at + payload_size + blob_size > len(data):
                sys.exit("the take is not whole: its base is cut short")
            ticks.base[id_] = Object(time, flags, data[at:at + payload_size],
                                     data[at + payload_size:at + payload_size + blob_size])
            at += payload_size + blob_size
    for _ in range(count):
        head = TICK.unpack_from(data, at)
        at += TICK.size
        tick = Tick()
        tick.time, tick.number, tick.has_header = head[0], head[1], bool(head[2])
        tick.times = head[3:8]
        n_records, n_bytes = head[8], head[9]
        raw = [RECORD.unpack_from(data, at + i * RECORD.size) for i in range(n_records)]
        at += n_records * RECORD.size
        blob = data[at:at + n_bytes]
        at += n_bytes
        tick.records = [
            Record(r[0], r[1], blob[r[2]:r[2] + r[3]], blob[r[4]:r[4] + r[5]], r[6], r[7]) for r in raw
        ]
        ticks.append(tick)
    if at != len(data):
        sys.exit("the take is not whole: %d of %d bytes read" % (at, len(data)))
    return ticks


def play(ticks):
    """The base with every tick applied, as core/replay_take.cpp Live::Apply does it. Gives the
    objects alive at the end and counts of what was made, ended and never made."""
    alive = dict(ticks.base or {})
    made = ended = orphans = blobless = 0
    orphan_streams = defaultdict(int)     # ends of an id nobody holds
    blobless_streams = defaultdict(int)   # objects first heard of without a blob
    for t in ticks:
        for r in t.records:
            if r.id == TICK_ID:
                continue
            if r.ended:
                if r.id in alive:
                    del alive[r.id]
                    ended += 1
                else:
                    orphans += 1
                    orphan_streams[r.id >> STREAM_SHIFT] += 1
            elif r.blob or r.id not in alive:
                if r.blob:
                    made += 1
                else:
                    blobless += 1
                    blobless_streams[r.id >> STREAM_SHIFT] += 1
                alive[r.id] = Object(r.time, r.flags, r.payload, r.blob)
            else:
                alive[r.id] = Object(r.time, alive[r.id].flags, r.payload, alive[r.id].blob)
    return alive, made, ended, orphans, blobless, orphan_streams, blobless_streams


def check(ticks):
    if ticks.base is None:
        print("no base: the take does not say what was alive before its first tick")
    else:
        size = sum(len(o.payload) + len(o.blob) for o in ticks.base.values())
        blobless = sum(1 for o in ticks.base.values() if not o.blob)
        print("base: %d objects, %d bytes, %d without a blob" % (len(ticks.base), size, blobless))
    alive, made, ended, orphans, blobless, orphan_streams, blobless_streams = play(ticks)
    updates = sum(1 for t in ticks for r in t.records if r.id != TICK_ID and not r.ended and not r.blob)
    print("ticks: %d records that update, %d made, %d ended" % (updates, made, ended))
    print("orphans (the end of an id nobody holds; 0 when base and ticks fit): %d%s" % (
        orphans, ("  by stream " + str(sorted(orphan_streams.items()))) if orphans else ""))
    print("first heard of without a blob: %d%s" % (
        blobless, ("  by stream " + str(sorted(blobless_streams.items()))) if blobless else ""))
    print("alive at the end: %d objects, %d bytes" % (
        len(alive), sum(len(o.payload) + len(o.blob) for o in alive.values())))


def streams(ticks):
    share = defaultdict(lambda: [0, 0, 0, 0, 0, set()])
    for o_id in (ticks.base or {}):
        share[o_id >> STREAM_SHIFT][4] += 1
    for t in ticks:
        for r in t.records:
            s = share[r.id >> STREAM_SHIFT]
            s[0] += 1
            s[1] += len(r.payload) + len(r.blob)
            s[2] += 1 if r.blob else 0
            s[3] += 1 if r.ended else 0
            s[5].add(r.id)
    print("%6s %9s %11s %6s %6s %6s %6s" % ("stream", "records", "bytes", "made", "ended", "ids", "base"))
    for stream, s in sorted(share.items()):
        print("%6d %9d %11d %6d %6d %6d %6d" % (stream, s[0], s[1], s[2], s[3], len(s[5]), s[4]))


def summary(ticks):
    if not ticks:
        print("empty")
        return
    records = [len(t.records) for t in ticks]
    payload = [sum(len(r.payload) for r in t.records) for t in ticks]
    blobs = [sum(len(r.blob) for r in t.records) for t in ticks]
    made = [sum(1 for r in t.records if r.blob) for t in ticks]
    torn = sum(1 for t in ticks for r in t.records if r.torn)
    span = ticks[-1].time - ticks[0].time
    print("ticks %d, numbers %d..%d, times %.3f..%.3f (%.2f s)" % (
        len(ticks), ticks[0].number, ticks[-1].number, ticks[0].time, ticks[-1].time, span))
    for name, values in (("records", records), ("payload bytes", payload), ("blob bytes", blobs), ("made", made)):
        print("  %-14s min %d  mean %.0f  max %d  total %d" % (
            name, min(values), sum(values) / len(values), max(values), sum(values)))
    print("  torn records %d, distinct ids %d" % (torn, len({r.id for t in ticks for r in t.records})))
    steps = sorted(b.time - a.time for a, b in zip(ticks, ticks[1:]))
    if steps:
        print("  tick to tick: min %.4f  median %.4f  max %.4f s" % (steps[0], steps[len(steps) // 2], steps[-1]))
    gaps = sum(1 for a, b in zip(ticks, ticks[1:]) if b.number != a.number + 1)
    print("  ticks whose number does not follow the one before: %d" % gaps)


def ids(ticks, most):
    share = defaultdict(lambda: [0, 0, 0, 0, set()])
    for t in ticks:
        for r in t.records:
            s = share[r.id]
            s[0] += 1
            s[1] += len(r.payload)
            s[2] += len(r.blob)
            s[3] += 1 if r.blob else 0
            s[4].add(len(r.payload))
    total = sum(s[1] + s[2] for s in share.values()) or 1
    print("%d ids; %-18s %8s %12s %10s %5s  sizes" % (len(share), "id", "records", "payload", "blob", "made"))
    for id_, s in sorted(share.items(), key=lambda kv: -(kv[1][1] + kv[1][2]))[:most]:
        sizes = sorted(s[4])
        shown = ",".join(str(x) for x in sizes[:6]) + ("..." if len(sizes) > 6 else "")
        print("  0x%016X %8d %12d %10d %5d  %s  (%.1f%%)" % (
            id_, s[0], s[1], s[2], s[3], shown, 100.0 * (s[1] + s[2]) / total))


def one_tick(ticks, index):
    t = ticks[index]
    print("tick %d, time %.4f, times %s, %d records" % (t.number, t.time, ["%.4f" % x for x in t.times], len(t.records)))
    for i, r in enumerate(t.records):
        print("  %4d 0x%016X t %.4f payload %7d blob %6d flags %02X%s%s  %s" % (
            i, r.id, r.time, len(r.payload), len(r.blob), r.flags, " torn" if r.torn else "",
            " ended" if r.ended else "", r.payload[:24].hex()))


def one_id(ticks, id_, most):
    shown = 0
    for t in ticks:
        for r in t.records:
            if r.id != id_:
                continue
            print("tick %d t %.4f payload %d blob %d flags %02X  %s%s" % (
                t.number, r.time, len(r.payload), len(r.blob), r.flags, r.payload[:48].hex(),
                ("  blob " + r.blob[:32].hex()) if r.blob else ""))
            shown += 1
            if shown >= most:
                return
    if not shown:
        print("no record of id 0x%X" % id_)


def repeat(ticks):
    total = same = matched = 0
    for before, tick in zip(ticks, ticks[1:]):
        earlier = defaultdict(list)
        for r in before.records:
            earlier[r.id].append(r.payload)
        seen = defaultdict(int)
        for r in tick.records:
            total += len(r.payload)
            place = seen[r.id]
            seen[r.id] += 1
            partners = earlier.get(r.id)
            if not partners or place >= len(partners) or len(partners[place]) != len(r.payload):
                continue
            matched += len(r.payload)
            same += sum(1 for a, b in zip(partners[place], r.payload) if a == b)
    print("payload bytes %d, with a partner in the tick before %d (%.1f%%), equal to it %d (%.1f%%)" % (
        total, matched, 100.0 * matched / (total or 1), same, 100.0 * same / (total or 1)))


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__ or "usage: take_read.py <file> summary | ids [n] | tick <index> | id <id> [n] | repeat")
    ticks = read_take(sys.argv[1])
    verb = sys.argv[2]
    if verb == "summary":
        summary(ticks)
    elif verb == "ids":
        ids(ticks, int(sys.argv[3]) if len(sys.argv) > 3 else 30)
    elif verb == "tick" and len(sys.argv) > 3:
        one_tick(ticks, int(sys.argv[3]))
    elif verb == "id" and len(sys.argv) > 3:
        one_id(ticks, int(sys.argv[3], 16), int(sys.argv[4]) if len(sys.argv) > 4 else 20)
    elif verb == "repeat":
        repeat(ticks)
    elif verb == "check":
        check(ticks)
    elif verb == "streams":
        streams(ticks)
    else:
        sys.exit("usage: take_read.py <file> summary | ids [n] | tick <index> | id <id> [n] | repeat | check | streams")


if __name__ == "__main__":
    main()
