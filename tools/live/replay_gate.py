"""The game's own StateStream replay recorder, switched on at start-up and watched from outside.

The campaign executable holds Frostbite's replay recorder but starts with it off. This tool waits
for bf6.exe to start and, in the new process's memory only (no file is touched), changes the few
bytes that decide it, before the game reads them.

  replay_gate.py watch [--seconds N] [--log FILE] [--mode full|disk0|ram]
      Start this BEFORE the game. Switches the recorder on in every bf6.exe that starts, then
      writes one reading of the recorder every half second to the log until the time is up.
  replay_gate.py state <pid>
      One reading of the recorder, as JSON.
  replay_gate.py record <pid> on|off
      The recorder's own recording flag: off keeps the ring as it is, on records again.

Only for build 1.0.387.51411: every address is checked against the bytes expected there, and a
process whose bytes differ is left alone.
"""
import ctypes
import ctypes.wintypes as wt
import json
import struct
import sys
import time

MODES = {
    # The gate's argument forced, the settings left alone: the small RAM-only recorder. Its 8 MB
    # blocks overflow within a minute and the game crashes (2026-12-14). Kept to show why.
    "ram": [(0x1450EF30E, "44224072", "41B00190")],
    # Replay.Enable and Replay.RamDisk set in the defaults: the full recorder, no file. A world
    # that stands still overflows a block and crashes (2026-12-14).
    "disk0": [(0x1450EF30E, "44224072", "41B00190"),
              (0x1450EF275, "00", "01"),
              (0x1450EF27D, "00", "01")],
    # disk0, with 64 MB blocks instead of 24 MB, and a keyframe that ends after its ticks even
    # while the game clock stands still (jb -> jmp in the recorder's end of tick).
    "full": [(0x1450EF30E, "44224072", "41B00190"),   # and r8b,[rax+0x72] -> mov r8b,1 ; nop
             (0x1450EF275, "00", "01"),               # default of Replay +0x72 (Enable)
             (0x1450EF27D, "00", "01"),               # default of Replay +0x77 (RamDisk)
             (0x1450EF256, "00600000", "00000100"),   # default of Replay +0x5C (block size, KB)
             (0x14512CF1B, "7210", "EB10")],
}
SETTINGS = 0x14A0364A0   # the Replay settings instance; 0 until the gate's function has run
MANAGER = 0x14990AD50    # StateStreamManagerImpl "Render"

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
ntdll = ctypes.WinDLL("ntdll")


class ProcessEntry(ctypes.Structure):
    _fields_ = [("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ProcessID", wt.DWORD),
                ("th32DefaultHeapID", ctypes.c_size_t), ("th32ModuleID", wt.DWORD),
                ("cntThreads", wt.DWORD), ("th32ParentProcessID", wt.DWORD),
                ("pcPriClassBase", wt.LONG), ("dwFlags", wt.DWORD),
                ("szExeFile", ctypes.c_wchar * 260)]


k32.CreateToolhelp32Snapshot.restype = wt.HANDLE
k32.OpenProcess.restype = wt.HANDLE
k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
k32.WriteProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
k32.VirtualProtectEx.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_size_t, wt.DWORD, ctypes.c_void_p]
k32.FlushInstructionCache.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_size_t]
k32.CloseHandle.argtypes = [wt.HANDLE]
k32.Process32FirstW.argtypes = [wt.HANDLE, ctypes.c_void_p]
k32.Process32NextW.argtypes = [wt.HANDLE, ctypes.c_void_p]
k32.GetExitCodeProcess.argtypes = [wt.HANDLE, ctypes.c_void_p]
ntdll.NtSuspendProcess.argtypes = [wt.HANDLE]
ntdll.NtResumeProcess.argtypes = [wt.HANDLE]

ACCESS = 0x0008 | 0x0010 | 0x0020 | 0x0400 | 0x0800 | 0x00100000


def games():
    """The process ids of every bf6.exe."""
    snapshot = k32.CreateToolhelp32Snapshot(2, 0)
    found = []
    entry = ProcessEntry()
    entry.dwSize = ctypes.sizeof(ProcessEntry)
    more = k32.Process32FirstW(snapshot, ctypes.byref(entry))
    while more:
        if entry.szExeFile.lower() == "bf6.exe":
            found.append(entry.th32ProcessID)
        more = k32.Process32NextW(snapshot, ctypes.byref(entry))
    k32.CloseHandle(snapshot)
    return found


def read(handle, address, size):
    buffer = ctypes.create_string_buffer(size)
    got = ctypes.c_size_t()
    if not k32.ReadProcessMemory(handle, address, buffer, size, ctypes.byref(got)) or got.value != size:
        return None
    return buffer.raw


def write_code(handle, address, data):
    old = wt.DWORD()
    if not k32.VirtualProtectEx(handle, address & ~0xFFF, 0x1000, 0x40, ctypes.byref(old)):
        return False
    done = ctypes.c_size_t()
    ok = k32.WriteProcessMemory(handle, address, data, len(data), ctypes.byref(done))
    back = wt.DWORD()
    k32.VirtualProtectEx(handle, address & ~0xFFF, 0x1000, old.value, ctypes.byref(back))
    k32.FlushInstructionCache(handle, address, len(data))
    return bool(ok) and read(handle, address, len(data)) == data


def switch_on(handle, pid, mode):
    """Changes the bytes of a mode in a game that has not reached the gate yet. The process is
    held while it is done. Returns what happened."""
    started = time.perf_counter()
    ntdll.NtSuspendProcess(handle)
    try:
        entry = {"pid": pid, "mode": mode}
        now = []
        for _ in range(200):
            now = [read(handle, at, len(bytes.fromhex(want))) for at, want, _ in MODES[mode]]
            if all(x is not None for x in now):
                break
            time.sleep(0.001)
        settings = read(handle, SETTINGS, 8)
        entry["code"] = [x.hex() if x else None for x in now]
        if any(x != bytes.fromhex(want) for x, (_, want, _) in zip(now, MODES[mode])):
            entry["result"] = "not the expected code; left alone"
        elif settings is None or settings != bytes(8):
            entry["result"] = "too late: the gate has run"
        else:
            good = all(write_code(handle, at, bytes.fromhex(new)) for at, _, new in MODES[mode])
            entry["result"] = "switched on" if good else "write failed"
        entry["ms"] = round((time.perf_counter() - started) * 1000, 2)
        return entry
    finally:
        ntdll.NtResumeProcess(handle)


def database_of(handle):
    """The recorder's database object (0 while there is no recorder)."""
    def q(address):
        raw = read(handle, address, 8)
        return struct.unpack("<Q", raw)[0] if raw else 0
    replay = q(MANAGER + 0x20)
    recorder = q(replay) if replay else 0
    holder = q(recorder + 1280) if recorder else 0
    return (q(holder + 8) if holder else 0), recorder


def reading(handle):
    """One reading of the recorder. Offsets are the database's (see the research note)."""
    def q(address):
        raw = read(handle, address, 8)
        return struct.unpack("<Q", raw)[0] if raw else 0

    def d(address):
        raw = read(handle, address, 4)
        return struct.unpack("<I", raw)[0] if raw else 0

    def f(address):
        raw = read(handle, address, 8)
        return struct.unpack("<d", raw)[0] if raw else 0.0

    db, recorder = database_of(handle)
    if not recorder:
        return {"recorder": False}
    out = {"recorder": True, "streams": d(MANAGER + 0x10A0), "replay_ids": d(recorder + 1552)}
    if not db:
        return out
    flags = read(handle, db + 248, 4) or bytes(4)
    out["in_tick"], out["record_wish"], out["recording"], out["key_asked"] = flags[0], flags[1], flags[2], flags[3]
    out["ticks_per_key"] = d(db + 256)
    out["block_size"] = d(db + 2352)
    out["largest_block"] = d(db + 2356)
    out["largest_tick"] = d(db + 6652)
    out["tick_in_key"] = d(db + 2680)
    out["ring_size"] = q(db + 6152)
    out["ring_at"] = q(db + 6184)
    allocator = q(db + 2368)
    if allocator:
        base, limit, committed, at = struct.unpack("<4Q", read(handle, allocator, 32) or bytes(32))
        out["block_used"] = (at - base) if base <= at <= limit + 0x100000 else -1
    key = q(db + 2672)
    if key:
        out["key_from"], out["key_to"] = round(f(key + 40), 3), round(f(key + 48), 3)
        out["key_ticks"], out["key_records"], out["records_per_tick"] = d(key + 100), d(key + 104), d(key + 108)
    return out


def watch(seconds, path, mode):
    started = time.perf_counter()

    def log(entry):
        entry["at"] = round(time.perf_counter() - started, 3)
        with open(path, "a", encoding="utf-8") as out:
            out.write(json.dumps(entry) + "\n")

    seen = set(games())
    log({"watching": True, "mode": mode, "already_running": sorted(seen)})
    handles = {}
    first = started
    last = 0.0
    while time.perf_counter() - started < seconds:
        for pid in games():
            if pid in seen:
                continue
            seen.add(pid)
            handle = k32.OpenProcess(ACCESS, False, pid)
            if not handle:
                log({"pid": pid, "result": "open failed", "error": ctypes.get_last_error()})
                continue
            entry = switch_on(handle, pid, mode)
            log(entry)
            print(json.dumps(entry), flush=True)
            if not handles:
                first = time.perf_counter()
            handles[pid] = handle
        now = time.perf_counter()
        if handles and now - last >= 0.5:
            last = now
            for pid, handle in list(handles.items()):
                code = wt.DWORD()
                k32.GetExitCodeProcess(handle, ctypes.byref(code))
                if code.value != 259:
                    log({"pid": pid, "exited": hex(code.value)})
                    k32.CloseHandle(handle)
                    del handles[pid]
                    continue
                sample = reading(handle)
                sample["pid"] = pid
                log(sample)
        # The game hands over to a second process a few seconds in: stay quick until that is past.
        time.sleep(0.002 if (not handles or time.perf_counter() - first < 40) else 0.05)
    log({"watching": False})


def open_game(pid):
    handle = k32.OpenProcess(ACCESS, False, pid)
    if not handle:
        raise SystemExit("could not open process %d (error %d)" % (pid, ctypes.get_last_error()))
    return handle


def option(args, name, default):
    if name in args:
        at = args.index(name)
        value = args[at + 1]
        del args[at:at + 2]
        return value
    return default


def main(argv):
    args = list(argv[1:])
    if not args:
        print(__doc__)
        return 2
    verb = args.pop(0)
    if verb == "watch":
        seconds = float(option(args, "--seconds", "600"))
        path = option(args, "--log", "replay-gate.log")
        mode = option(args, "--mode", "full")
        if mode not in MODES:
            raise SystemExit("mode is one of: " + ", ".join(MODES))
        watch(seconds, path, mode)
        return 0
    if verb == "state" and args:
        handle = open_game(int(args[0]))
        print(json.dumps(reading(handle)))
        return 0
    if verb == "record" and len(args) == 2 and args[1] in ("on", "off"):
        handle = open_game(int(args[0]))
        db, _ = database_of(handle)
        if not db:
            raise SystemExit("this game has no recorder (it was started without the watch)")
        data = bytes([1 if args[1] == "on" else 0])
        done = ctypes.c_size_t()
        if not k32.WriteProcessMemory(handle, db + 249, data, 1, ctypes.byref(done)):
            raise SystemExit("write failed (error %d)" % ctypes.get_last_error())
        time.sleep(1.0)
        print(json.dumps(reading(handle)))
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
