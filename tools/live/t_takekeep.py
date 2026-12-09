"""Live check (k8, 2026-12-08): while a take is recorded the keeper holds the actors on their marks (before,
the level's Player state took them to the person, ~136 m, until the flight came back). Records a take of
SECONDS for no actor, reading each actor's client soldier (+0x1420) every 0.1 s, then stops and undoes it.
t_takekeep.py <pid> [seconds]"""
import math, os, struct, sys, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bf6live import Plugin  # noqa: E402

PID = int(sys.argv[1])
SECONDS = float(sys.argv[2]) if len(sys.argv) > 2 else 6.0
p = Plugin(PID)
actors = p.command("actor list").get("actors", [])
if not actors:
    print("no actors")
    sys.exit(1)
marks = {a["item"]: (int(a["id"], 16), a["x"], a["z"]) for a in actors}
before = p.command("stage state")
p.command("record start")
t0 = time.time()
worst = {item: 0.0 for item in marks}
n = 0
while time.time() - t0 < SECONDS:
    for item, (client, mx, mz) in marks.items():
        x, _, z = struct.unpack("<3f", p.read(client + 0x1420, 12))
        worst[item] = max(worst[item], math.hypot(x - mx, z - mz))
    n += 1
    time.sleep(0.1)
state = p.command("record state")
p.command("record stop")
time.sleep(2)
after = p.command("stage state")
undo = p.command("ui run undo")
print(f"{n} readings over {SECONDS} s; recording read {state.get('samples')} views, {state.get('body')} of his soldier")
for item, far in worst.items():
    print(f"actor {item}: at most {far:.3f} m off his mark")
print(f"keeper: moves +{after['moves'] - before['moves']}, releases +{after['releases'] - before['releases']}")
ok = all(far < 0.4 for far in worst.values())
print("PASS the actors stay on their marks while a take is recorded" if ok else "FAIL an actor left his mark")
