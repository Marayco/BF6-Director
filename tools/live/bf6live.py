"""Live client for the BF6 Director plugin pipe.

Talks to a plugin that `bf6d inject` loaded into the game, over one persistent pipe
connection, and adds what the probe commands do not know: the engine's settings groups.

    py -3.12 tools/live/bf6live.py info
    py -3.12 tools/live/bf6live.py settings                  # registered groups and instances
    py -3.12 tools/live/bf6live.py dump SimulationTime
    py -3.12 tools/live/bf6live.py get SimulationTime.TimeScale
    py -3.12 tools/live/bf6live.py set SimulationTime.TimeScale 0.25
    py -3.12 tools/live/bf6live.py raw r exe+0x9856950 16

Options: --pid N (default: the one running bf6.exe), --dump PATH (default: re/settings_dump.txt).

A group is named either the way the game registers it ("SimulationTime", "Render") or by
its class ("SimulationTimeSettings", "GameRenderSettings").

Field names and offsets come from the static dump (tools/research/settings_dump.py); the
instances come from the running game. Everything here is written against build 1.0.387.51411.
"""

from __future__ import annotations

import json
import os
import re
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# Build 1.0.387.51411. The executable has no ASLR, so these are absolute.
SETTINGS_MANAGER_PTR = 0x149856950   # global: pointer to the settings manager
MANAGER_BUCKETS = 0xA8               # manager + 0xA0 is a hash map: +8 buckets, +0x10 count
MANAGER_BUCKET_COUNT = 0xB0
NODE_NAME = 0x00                     # char* group name
NODE_INSTANCE = 0x08                 # settings instance
NODE_NEXT = 0x40
MAX_NODES = 4096
INSTANCE_CLASS_INFO = 0x08           # settings instance: +0 vtable, +8 class info, fields from +0x20

SCALARS = {
    "bool": ("<?", 1),
    "float": ("<f", 4),
    "uint": ("<I", 4),
}


class PluginError(RuntimeError):
    pass


class Plugin:
    """One connection to the plugin's command pipe."""

    def __init__(self, pid: int):
        self.pid = pid
        self._pipe = open(rf"\\.\pipe\bf6director-{pid}", "r+b", buffering=0)

    def close(self) -> None:
        self._pipe.close()

    def __enter__(self) -> "Plugin":
        return self

    def __exit__(self, *exc) -> None:
        self.close()

    def command(self, line: str) -> dict:
        self._pipe.write(line.encode("utf-8") + b"\n")
        data = bytearray()
        while not data.endswith(b"\n"):
            chunk = self._pipe.read(65536)
            if not chunk:
                raise PluginError("pipe closed before the reply ended")
            data += chunk
        reply = json.loads(data.decode("utf-8"))
        if not reply.get("ok"):
            raise PluginError(f"{line.split(' ', 1)[0]}: {reply.get('error', 'failed')}")
        return reply

    # Memory helpers. Addresses are integers or expressions such as "exe+0x1000".
    @staticmethod
    def _addr(address) -> str:
        return address if isinstance(address, str) else f"0x{address:X}"

    def read(self, address, size: int) -> bytes:
        return bytes.fromhex(self.command(f"r {self._addr(address)} {size}")["hex"])

    def write(self, address, data: bytes) -> None:
        self.command(f"w {self._addr(address)} {data.hex()}")

    def u32(self, address) -> int:
        return struct.unpack("<I", self.read(address, 4))[0]

    def u64(self, address) -> int:
        return struct.unpack("<Q", self.read(address, 8))[0]

    def f32(self, address) -> float:
        return struct.unpack("<f", self.read(address, 4))[0]

    def cstr(self, address, limit: int = 256) -> str:
        return self.command(f"str {self._addr(address)} {limit}")["text"]

    def find(self, data: bytes, limit: int = 64, align: int = 1, kind: str = "rw") -> list[int]:
        reply = self.command(f"find {data.hex()} {limit} {align} {kind}")
        return [int(hit, 16) for hit in reply["hits"]]


def find_game_pid(name: str = "bf6.exe") -> int:
    out = subprocess.run(
        ["tasklist", "/FI", f"IMAGENAME eq {name}", "/FO", "CSV", "/NH"],
        capture_output=True, text=True, check=False,
    ).stdout
    pids = [int(row.split('","')[1]) for row in out.splitlines() if row.lower().startswith(f'"{name}"')]
    if not pids:
        raise PluginError(f"{name} is not running")
    if len(pids) > 1:
        raise PluginError(f"more than one {name} is running; pass --pid")
    return pids[0]


# --- static field tables -----------------------------------------------------------------

GROUP_RE = re.compile(r"^\[(?P<name>[^\]]+)\]\s+classinfo=(?P<classinfo>0x[0-9a-f]+).*?size=(?P<size>0x[0-9a-f]+)")
FIELD_RE = re.compile(r"^\s+\+(?P<offset>0x[0-9a-f]+)\s+(?P<type>\S+)\s+(?P<name>\S+)")


def load_field_tables(path: str) -> dict[str, dict]:
    """Parses settings_dump.txt into {group: {"size", "classinfo", "fields": {name: (offset, type)}}}."""
    groups: dict[str, dict] = {}
    current = None
    with open(path, "r", encoding="utf-8") as handle:
        for line in handle:
            group = GROUP_RE.match(line)
            if group:
                current = {"size": int(group["size"], 16), "classinfo": int(group["classinfo"], 16), "fields": {}}
                groups[group["name"]] = current
                continue
            field = FIELD_RE.match(line)
            if field and current is not None:
                current["fields"][field["name"]] = (int(field["offset"], 16), field["type"])
    return groups


# --- the running game's settings manager --------------------------------------------------

def settings_instances(plugin: Plugin) -> dict[str, int]:
    """Walks the settings manager's name map: {group name: instance address}."""
    manager = plugin.u64(SETTINGS_MANAGER_PTR)
    if not manager:
        raise PluginError("the settings manager is not created yet")
    buckets = plugin.u64(manager + MANAGER_BUCKETS)
    count = plugin.u32(manager + MANAGER_BUCKET_COUNT)
    if not buckets or not 0 < count <= 65536:
        raise PluginError(f"unexpected settings map (buckets 0x{buckets:X}, count {count})")
    table = plugin.read(buckets, count * 8)
    result: dict[str, int] = {}
    visited = 0
    for (node,) in struct.iter_unpack("<Q", table):
        while node:
            visited += 1
            if visited > MAX_NODES:
                raise PluginError("settings map walk did not end; layout assumption is wrong")
            raw = plugin.read(node, NODE_NEXT + 8)
            name_ptr, instance = struct.unpack_from("<QQ", raw, NODE_NAME)
            (node,) = struct.unpack_from("<Q", raw, NODE_NEXT)
            if name_ptr:
                result[plugin.cstr(name_ptr)] = instance
    return result


def live_groups(plugin: Plugin, tables: dict[str, dict]) -> dict[str, dict]:
    """The registered groups, each bound to the static field table of its class.

    {registered name: {"instance", "classinfo", "table"}}; "table" is a key of `tables` or
    None. The game registers most groups under a short name ("SimulationTime", "Render")
    while the static tables carry class names ("SimulationTimeSettings",
    "GameRenderSettings"), so the two are joined on the class-info pointer in the instance.
    """
    by_class = {table["classinfo"]: name for name, table in tables.items()}
    groups: dict[str, dict] = {}
    for name, instance in settings_instances(plugin).items():
        classinfo = 0
        if instance:
            try:
                classinfo = plugin.u64(instance + INSTANCE_CLASS_INFO)
            except PluginError:
                classinfo = 0
        groups[name] = {"instance": instance, "classinfo": classinfo, "table": by_class.get(classinfo)}
    return groups


def find_group(tables: dict[str, dict], groups: dict[str, dict], name: str) -> dict:
    """A bound live group, by its registered name or by its class name."""
    group = groups.get(name)
    if group is None:
        group = next((g for g in groups.values() if g["table"] == name), None)
    if group is None:
        raise PluginError(f"{name} has no live instance" if name in tables else f"no field table for {name}")
    if not group["table"]:
        raise PluginError(f"no field table for {name}")
    return group


def resolve_field(tables: dict[str, dict], groups: dict[str, dict], dotted: str):
    name, _, field = dotted.partition(".")
    if not field:
        raise PluginError("expected Group.Field")
    group = find_group(tables, groups, name)
    fields = tables[group["table"]]["fields"]
    if field not in fields:
        raise PluginError(f"{name} has no field {field}")
    offset, type_name = fields[field]
    return group["instance"] + offset, type_name


def read_field(plugin: Plugin, address: int, type_name: str):
    if type_name in SCALARS:
        fmt, size = SCALARS[type_name]
        return struct.unpack(fmt, plugin.read(address, size))[0]
    return "0x" + plugin.read(address, 8).hex()  # unknown type: show the raw bytes


def write_field(plugin: Plugin, address: int, type_name: str, text: str) -> None:
    if type_name == "bool":
        if text.lower() not in ("0", "1", "true", "false"):
            raise PluginError("bool takes 0, 1, true or false")
        plugin.write(address, struct.pack("<?", text.lower() in ("1", "true")))
    elif type_name == "float":
        plugin.write(address, struct.pack("<f", float(text)))
    elif type_name == "uint":
        plugin.write(address, struct.pack("<I", int(text, 0)))
    else:
        raise PluginError(f"cannot write a field of type {type_name}; use raw w")


# --- command line --------------------------------------------------------------------------

def main(argv: list[str]) -> int:
    args = list(argv)
    pid = None
    dump_path = os.path.join(ROOT, "re", "settings_dump.txt")
    while args and args[0].startswith("--"):
        option = args.pop(0)
        if option == "--pid" and args:
            pid = int(args.pop(0))
        elif option == "--dump" and args:
            dump_path = args.pop(0)
        else:
            print(f"unknown option {option}", file=sys.stderr)
            return 2
    if not args:
        print(__doc__)
        return 2
    verb, rest = args[0], args[1:]

    try:
        with Plugin(pid or find_game_pid()) as plugin:
            if verb == "raw":
                print(json.dumps(plugin.command(" ".join(rest))))
            elif verb == "info":
                print(json.dumps(plugin.command("info"), indent=2))
            elif verb == "settings":
                tables = load_field_tables(dump_path) if os.path.exists(dump_path) else {}
                for name, group in sorted(live_groups(plugin, tables).items()):
                    table = group["table"]
                    known = f"{table}, {len(tables[table]['fields'])} fields" if table else "no field table"
                    print(f"0x{group['instance']:012X}  {name}  ({known})")
            elif verb == "dump" and len(rest) == 1:
                tables = load_field_tables(dump_path)
                group = find_group(tables, live_groups(plugin, tables), rest[0])
                fields = tables[group["table"]]["fields"]
                for field, (offset, type_name) in sorted(fields.items(), key=lambda kv: kv[1][0]):
                    value = read_field(plugin, group["instance"] + offset, type_name)
                    print(f"+0x{offset:04X} {type_name:10s} {field} = {value}")
            elif verb == "get" and len(rest) == 1:
                tables = load_field_tables(dump_path)
                address, type_name = resolve_field(tables, live_groups(plugin, tables), rest[0])
                print(json.dumps({"field": rest[0], "address": f"0x{address:X}", "type": type_name,
                                  "value": read_field(plugin, address, type_name)}))
            elif verb == "set" and len(rest) == 2:
                tables = load_field_tables(dump_path)
                address, type_name = resolve_field(tables, live_groups(plugin, tables), rest[0])
                before = read_field(plugin, address, type_name)
                write_field(plugin, address, type_name, rest[1])
                print(json.dumps({"field": rest[0], "address": f"0x{address:X}", "type": type_name,
                                  "before": before, "after": read_field(plugin, address, type_name)}))
            else:
                print(__doc__)
                return 2
    except (PluginError, OSError, KeyError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
