# Decompile chosen functions of the campaign executable with Hex-Rays, from an IDA database
# made with auto-analysis off (the project's database is), without a full auto-analysis.
#
#   ida_decompile.py <exe> <this folder> <database copy> <targets.json> <out folder>
#
# targets.json: [{"ea": "0x143CCBB30", "label": "mm_player_play"}, ...]. Writes
# <out>/<start>_<label>.c for each target, <out>/callees/<address>.c for its direct callees (one
# level, each once) and <out>/index.json. The database is opened without saving; still, give it a
# copy, because IDA unpacks a database next to itself while it is open.
#
# With auto-analysis off, add_func() does not disassemble a body, so each function is built by
# hand: its .pdata range becomes instructions (a linear sweep), its separated chunks (.pdata
# entries whose unwind info chains to it) are added as tails, and its callees are rebuilt the same
# way, always: the database holds body-less functions at many addresses. Then a range-limited
# analysis pass gives the stack pointer deltas the decompiler needs. A function with no .pdata
# entry (a leaf) is swept to its first ret.
#
# A function's argument list is the decompiler's guess, and for a callee it can change with what
# was decompiled before it (0x14216CB50 came out with four arguments in one run and two in
# another; it reads two). Confirm arguments and stack details in the disassembly.
#
# Needs IDA Pro 9 with idalib and the ida-domain package. Run it with the Python that has them.
import bisect
import json
import struct
import sys
import time
import traceback
from collections import defaultdict
from pathlib import Path

if len(sys.argv) != 6:
    sys.exit(__doc__ or "usage: ida_decompile.py <exe> <this folder> <database copy> <targets.json> <out folder>")
EXE, TOOLS, DB, TARGETS, OUT = (Path(a) for a in sys.argv[1:6])
sys.path.insert(0, str(TOOLS))
from common import PE  # noqa: E402

# Functions whose stack use defeats the decompiler's call analysis, with a fixed prototype.
# Build 1.0.387.51411: a type-tag dispatcher that writes its fifth argument and tail-jumps.
PROTOTYPES = {
    0x140C479C0: "__int64 __fastcall sub_140C479C0(__int64 a1, __int64 a2, __int64 a3, int a4, char a5);",
}
LARGEST_CALLEE = 0x6000  # bytes; bigger callees are skipped (slow, and rarely what is asked)

pe = PE(str(EXE))
BASE = pe.base
_, vs_p, ro_p, _ = pe.secs[".pdata"]
entries = sorted(struct.unpack_from("<III", pe.m, ro_p + i * 12) for i in range(vs_p // 12))
starts = [e[0] for e in entries]


def unwind_parent(unwind_rva):
    """The RUNTIME_FUNCTION a chained unwind record points back to, or None."""
    off = pe.va2off(BASE + unwind_rva)
    if off is None or not (pe.m[off] >> 3) & 0x4:  # UNW_FLAG_CHAININFO
        return None
    n = pe.m[off + 2]
    n += n & 1
    return struct.unpack_from("<III", pe.m, off + 4 + 2 * n)


def root_of(entry):
    b, e, u = entry
    for _ in range(16):
        parent = unwind_parent(u)
        if not parent:
            break
        b, e, u = parent
    return b, e


chunks = defaultdict(list)
for ent in entries:
    if unwind_parent(ent[2]):
        rb, re_ = root_of(ent)
        if (rb, re_) != (ent[0], ent[1]):
            chunks[rb].append((ent[0], ent[1]))


def entry_at(rva):
    i = bisect.bisect_right(starts, rva) - 1
    if i < 0 or not (entries[i][0] <= rva < entries[i][1]):
        return None
    return entries[i]


from ida_domain import Database  # noqa: E402
from ida_domain.database import IdaCommandOptions  # noqa: E402
import ida_auto  # noqa: E402
import ida_bytes  # noqa: E402
import ida_funcs  # noqa: E402
import ida_hexrays  # noqa: E402
import ida_idaapi  # noqa: E402
import ida_ua  # noqa: E402
import idautils  # noqa: E402
import idc  # noqa: E402


def sweep(start, end):
    ea = start
    while ea < end:
        flags = ida_bytes.get_flags(ea)
        n = ida_bytes.get_item_size(ea) if ida_bytes.is_code(flags) else ida_ua.create_insn(ea)
        ea += n if n > 0 else 1


def sweep_to_ret(start, limit=0x2000):
    ea = start
    while ea < start + limit:
        flags = ida_bytes.get_flags(ea)
        n = ida_bytes.get_item_size(ea) if ida_bytes.is_code(flags) else ida_ua.create_insn(ea)
        if n <= 0:
            break
        insn = ida_ua.insn_t()
        ida_ua.decode_insn(insn, ea)
        ea += n
        if insn.get_canon_mnem() in ("retn", "ret") or (insn.get_canon_mnem() == "jmp" and insn.Op1.type != ida_ua.o_near):
            break
    return ea


def make_function(start_ea, with_tails=True):
    """(Re)create the function that starts at start_ea, with its body as code. Returns (func, how)."""
    ent = entry_at(start_ea - BASE)
    if ent is None:
        end = sweep_to_ret(start_ea)
        f = ida_funcs.get_func(start_ea)
        if f:
            ida_funcs.del_func(f.start_ea)
        ida_funcs.add_func(start_ea, ida_idaapi.BADADDR)
        return ida_funcs.get_func(start_ea), f"no pdata, swept to {end:#x}"
    b, e = root_of(ent)
    start, end = BASE + b, BASE + e
    sweep(start, end)
    f = ida_funcs.get_func(start)
    if f:
        ida_funcs.del_func(f.start_ea)
    ida_funcs.add_func(start, end)
    f = ida_funcs.get_func(start)
    tails = 0
    if f and with_tails:
        for cb, ce in chunks.get(b, []):
            sweep(BASE + cb, BASE + ce)
            other = ida_funcs.get_func(BASE + cb)
            if other and other.start_ea != start:
                ida_funcs.del_func(other.start_ea)
            if ida_funcs.append_func_tail(f, BASE + cb, BASE + ce):
                tails += 1
    return f, f"{tails} tails"


def callees(f):
    out = set()
    for item in idautils.FuncItems(f.start_ea):
        insn = ida_ua.insn_t()
        if ida_ua.decode_insn(insn, item) and insn.get_canon_mnem() in ("call", "jmp") and insn.Op1.type == ida_ua.o_near:
            t = insn.Op1.addr
            if pe.lo <= t < pe.hi and not (f.start_ea <= t < f.end_ea):
                out.add(t)
    return out


def analyse(f):
    """Range-limited analysis (stack pointer deltas) over the main range and every tail."""
    ranges = [(f.start_ea, f.end_ea)] + [(f.tails[i].start_ea, f.tails[i].end_ea) for i in range(f.tailqty)]
    ida_auto.enable_auto(True)
    for s, e in ranges:
        ida_auto.plan_and_wait(s, e, True)
    ida_auto.enable_auto(False)


def decompile(ea):
    hf = ida_hexrays.hexrays_failure_t()
    cf = ida_hexrays.decompile(ea, hf)
    if cf:
        return str(cf), True
    return f"// decompile failed: code {hf.code} at {hf.errea:#x}: {hf.str}", False


OUT.mkdir(parents=True, exist_ok=True)
(OUT / "callees").mkdir(exist_ok=True)
targets = json.loads(TARGETS.read_text())
done_callees = set()
index = []
t0 = time.time()
with Database.open(str(DB), IdaCommandOptions(auto_analysis=False), save_on_close=False):
    if not ida_hexrays.init_hexrays_plugin():
        sys.exit("Hex-Rays is not available")
    for ea, proto in PROTOTYPES.items():
        make_function(ea)
        idc.SetType(ea, proto)
    for item in targets:
        ea = int(item["ea"], 16)
        label = item["label"]
        rec = {"label": label, "asked": f"{ea:#x}"}
        try:
            ent = entry_at(ea - BASE)
            start = BASE + root_of(ent)[0] if ent else ea
            f, how = make_function(start)
            if not f:
                raise RuntimeError("no function")
            calls = sorted(callees(f))
            for t in calls:
                try:
                    make_function(t, with_tails=False)
                except Exception:
                    pass
            f = ida_funcs.get_func(start)
            analyse(f)
            f = ida_funcs.get_func(start)
            text, ok = decompile(f.start_ea)
            rec.update(start=f"{f.start_ea:#x}", end=f"{f.end_ea:#x}", build=how, status="ok" if ok else "failed")
            made = 0
            for t in calls:
                if t in done_callees:
                    continue
                done_callees.add(t)
                try:
                    make_function(t, with_tails=True)
                except Exception:
                    continue
                g = ida_funcs.get_func(t)
                if not g or g.end_ea - g.start_ea > LARGEST_CALLEE:
                    continue
                analyse(g)
                body, _ = decompile(t)
                (OUT / "callees" / f"{t:x}.c").write_text(f"// callee of {label}\n{body}", encoding="utf-8")
                made += 1
            rec["callees"] = made
        except Exception as ex:  # keep going: one failure must not lose the rest
            text = f"// decompile failed: {ex}\n// {traceback.format_exc()}"
            rec["status"] = f"failed: {ex}"
        name = f"{int(rec.get('start', item['ea']), 16):x}_{label}.c"
        header = f"// {label}: asked {rec['asked']}, function {rec.get('start')}..{rec.get('end')} ({rec.get('build')})\n"
        (OUT / name).write_text(header + text, encoding="utf-8")
        rec["file"] = name
        index.append(rec)
        print(f"{label}: {rec['status']}", flush=True)
(OUT / "index.json").write_text(json.dumps(index, indent=1))
print(f"done in {time.time() - t0:.0f} s", flush=True)
