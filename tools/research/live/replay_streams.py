"""Read-only: the StateStream manager's streams in a running game, and which replay-id prefix
(id >> 55) the objects of each carry.

  replay_streams.py <pid> <out.json>

A stream keeps its objects' records in chunks from stream + 184 (first chunk pointer at + 8). Where the
replay id sits in a record and how long a record is differ by stream, so the first chunk is scanned for
values that look like ids. A stream without objects shows none. The list is for one run of the game:
every address in it is a heap address.
"""
import collections, json, os, struct, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "live"))
from bf6live import Plugin

MGR = 0x14990AD50


def main():
    pid, out = int(sys.argv[1]), sys.argv[2]
    rows = []
    with Plugin(pid) as p:
        node, seen = p.u64(MGR + 4264), set()
        while node and node not in seen and len(rows) < 400:
            seen.add(node)
            table, _, nxt, name_hash = struct.unpack("<QQQI", p.read(node, 0x30)[:28])
            slots = struct.unpack("<34Q", p.read(table, 34 * 8))
            found = collections.Counter()
            try:
                chunk = p.u64(node + 192)
                raw = p.read(chunk, 0x800) if 0x10000 < chunk < 0x7FFFFFFFFFFF else b""
            except Exception:
                raw = b""
            for at in range(0, len(raw) - 8, 4):
                v = struct.unpack_from("<Q", raw, at)[0]
                top, low = v >> 55, v & ((1 << 55) - 1)
                if 2 <= top < 512 and 0 < low < (1 << 24):
                    found[top] += 1
            rows.append({"object": node, "table": table, "deserialize": slots[15], "serialize": slots[14],
                         "hash": name_hash, "prefixes": found.most_common(3)})
            node = nxt
    with open(out, "w") as f:
        json.dump(rows, f)
    known = [r for r in rows if r["prefixes"]]
    print(len(rows), "streams,", len(known), "with a prefix read")
    for r in sorted(known, key=lambda r: r["prefixes"][0][0]):
        print("  prefix %-4d x%-3d  stream %X  deserialize %X  %s" % (
            r["prefixes"][0][0], r["prefixes"][0][1], r["object"], r["deserialize"],
            "" if len(r["prefixes"]) == 1 else "also %s" % r["prefixes"][1:]))


if __name__ == "__main__":
    main()
