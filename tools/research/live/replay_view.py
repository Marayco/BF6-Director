"""Experiment (run live 2026-12-14): start the engine's
replay, give its view ticks through the StateStream manager's own per-view calls, make it the
active view for a moment, and stop the replay. Needs a table probe on the manager
(`vprobe add 0x14990AD50`) and a block from `mem alloc 64` for the tick's times.

  replay_view.py <pid> <block> [ticks] [seconds active]
"""
import os, struct, sys, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "live"))
from bf6live import Plugin

MGR = 0x14990AD50
START, STOP, ACTIVE = 0x1450F5280, 0x1450F52B0, 0x1450F3CC0
SET_TIMES, BEGIN, END, POST = 0x1450F4A20, 0x1450F4AC0, 0x1450F4B10, 0x1450F5A70

def main():
    pid, block = int(sys.argv[1]), int(sys.argv[2], 16)
    ticks = int(sys.argv[3]) if len(sys.argv) > 3 else 3
    drawn = float(sys.argv[4]) if len(sys.argv) > 4 else 2.0
    with Plugin(pid) as p:
        def call(function, *args):
            line = "vcall 0x%X 31 0x%X 0x%X %s" % (MGR, function, MGR, " ".join("0x%X" % a for a in args))
            reply = p.command(line)
            print("  %-60s -> %s" % (line[25:], reply), flush=True)
            return reply
        def view(i):
            return p.u64(MGR + 0x1070 + 8 * i)
        def stats(tag):
            r = p.command("frame stats")
            print("  %-22s r %.4f g %.4f b %.4f detail %.4f" % (tag, r["r"], r["g"], r["b"], r["detail"]), flush=True)
        def ctx(tag, c):
            raw = p.read(c, 0x98)
            q = struct.unpack("<8Q", raw[:64])
            print("  %s: current %x pending %x first %x  n %d  render %x  n %d | flags %s" % (
                tag, q[0], q[1], q[2], q[3] & 0xFFFFFFFF, q[6], struct.unpack("<I", raw[56:60])[0], raw[144:150].hex()), flush=True)

        v0 = view(0)
        t = p.u64(v0 + 48)                       # view 0's tick being drawn
        times = p.read(t + 24, 40)
        p.write(block, times)
        print("times", struct.unpack("<5d", times), flush=True)
        stats("before")
        print("StartReplay", flush=True)
        call(START, 0, 0)
        time.sleep(0.3)
        v1 = view(1)
        print("view 1 context %x" % v1, flush=True)
        if not v1:
            return
        ctx("view 1", v1)
        for n in range(ticks):
            print("tick %d" % n, flush=True)
            call(SET_TIMES, 1, block)
            call(BEGIN, 1)
            call(END, 1, 0)
            call(POST, 1, 0)
            time.sleep(0.2)
            ctx("view 1", v1)
        time.sleep(0.5)
        ctx("view 1", v1)
        stats("fed, view 0 drawn")
        print("SetActiveView 1", flush=True)
        call(ACTIVE, 1)
        time.sleep(drawn / 2)
        stats("view 1 drawn")
        print(p.command("frame save ssr-fed-view1"), flush=True)
        time.sleep(drawn / 2)
        print("SetActiveView 0", flush=True)
        call(ACTIVE, 0)
        time.sleep(0.7)
        stats("view 0 again")
        print("StopReplay", flush=True)
        call(STOP, 0)
        time.sleep(0.5)
        print("view 1 after stop %x" % view(1), flush=True)
        stats("after stop")

main()
