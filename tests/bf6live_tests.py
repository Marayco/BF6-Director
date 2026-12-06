"""Offline tests for tools/live/bf6live.py.

The settings-manager walk and the field tables are checked against a synthetic memory image
laid out the way the executable's code reads it. This proves the client follows that layout;
it does not prove the layout matches a running game.

    py -3.12 tests/bf6live_tests.py
"""

from __future__ import annotations

import os
import struct
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools", "live"))
import bf6live  # noqa: E402

checks = 0
failures = 0


def check(name: str, condition) -> None:
    global checks, failures
    checks += 1
    if not condition:
        failures += 1
        print(f"FAIL {name}")


class FakePlugin:
    """Sparse little-endian memory with the same helpers the real client offers."""

    def __init__(self):
        self.memory: dict[int, int] = {}

    def poke(self, address: int, data: bytes) -> None:
        for i, byte in enumerate(data):
            self.memory[address + i] = byte

    def read(self, address, size: int) -> bytes:
        if any(address + i not in self.memory for i in range(size)):
            raise bf6live.PluginError("r: memory not readable")
        return bytes(self.memory[address + i] for i in range(size))

    def write(self, address, data: bytes) -> None:
        self.read(address, len(data))  # must already be mapped
        self.poke(address, data)

    def u32(self, address) -> int:
        return struct.unpack("<I", self.read(address, 4))[0]

    def u64(self, address) -> int:
        return struct.unpack("<Q", self.read(address, 8))[0]

    def cstr(self, address, limit: int = 256) -> str:
        out = bytearray()
        while len(out) < limit and self.memory.get(address + len(out), 0):
            out.append(self.memory[address + len(out)])
        return out.decode("latin1")


def build_manager(groups: dict[str, int], bucket_count: int = 4) -> FakePlugin:
    """Lays out a settings manager whose name map holds `groups` (name -> instance)."""
    plugin = FakePlugin()
    manager = 0x20000000
    buckets = 0x20010000
    plugin.poke(bf6live.SETTINGS_MANAGER_PTR, struct.pack("<Q", manager))
    plugin.poke(manager, bytes(0x160))
    plugin.poke(manager + bf6live.MANAGER_BUCKETS, struct.pack("<Q", buckets))
    plugin.poke(manager + bf6live.MANAGER_BUCKET_COUNT, struct.pack("<I", bucket_count))
    heads = [0] * bucket_count
    node = 0x20020000
    text = 0x20030000
    for index, (name, instance) in enumerate(groups.items()):
        bucket = index % bucket_count          # several groups share a bucket: chains get walked
        raw = bytearray(0x48)
        struct.pack_into("<QQ", raw, 0x00, text, instance)
        struct.pack_into("<Q", raw, 0x40, heads[bucket])
        plugin.poke(node, bytes(raw))
        plugin.poke(text, name.encode("latin1") + b"\0")
        heads[bucket] = node
        node += 0x48
        text += 0x40
    plugin.poke(buckets, struct.pack(f"<{bucket_count + 1}Q", *heads, 0))
    return plugin


DUMP = """
[SimulationTimeSettings]  classinfo=0x149381d80 infodata=0x14ac80080 size=0x40 fields=3 namehash=0xe27d9e14
  +0x003d bool       ForceUseSleepTimer   (idx 5, hash 0xc394e13f)
  +0x0020 float      TimeScale   (idx 6, hash 0x691d9180)
  +0x0030 uint       DebugFrameDelayMs   (idx 7, hash 0xd1c821f9)

[AmdAntiLagSettings]  classinfo=0x14967d820 infodata=0x14ab845d0 size=0x28 fields=1 namehash=0xa53d1e5e
  +0x0024 t_67d7d8   AntiLagMode   (idx 0, hash 0x76eac4fe)
"""


def load_tables() -> dict:
    with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False, encoding="utf-8") as handle:
        handle.write(DUMP)
        path = handle.name
    try:
        return bf6live.load_field_tables(path)
    finally:
        os.unlink(path)


def test_field_tables() -> None:
    tables = load_tables()
    check("two groups parsed", set(tables) == {"SimulationTimeSettings", "AmdAntiLagSettings"})
    sim = tables["SimulationTimeSettings"]
    check("group size parsed", sim["size"] == 0x40 and sim["classinfo"] == 0x149381D80)
    check("float field", sim["fields"]["TimeScale"] == (0x20, "float"))
    check("bool field", sim["fields"]["ForceUseSleepTimer"] == (0x3D, "bool"))
    check("unknown type kept by name", tables["AmdAntiLagSettings"]["fields"]["AntiLagMode"] == (0x24, "t_67d7d8"))


def test_walk_finds_every_group() -> None:
    groups = {f"Group{i}Settings": 0x30000000 + i * 0x100 for i in range(9)}
    found = bf6live.settings_instances(build_manager(groups, bucket_count=4))
    check("walk returns every chained node", found == groups)


def test_walk_rejects_a_missing_manager() -> None:
    plugin = FakePlugin()
    plugin.poke(bf6live.SETTINGS_MANAGER_PTR, struct.pack("<Q", 0))
    try:
        bf6live.settings_instances(plugin)
        check("null manager raises", False)
    except bf6live.PluginError as error:
        check("null manager raises", "not created" in str(error))


def test_walk_rejects_an_implausible_map() -> None:
    plugin = build_manager({"A": 1})
    plugin.poke(0x20000000 + bf6live.MANAGER_BUCKET_COUNT, struct.pack("<I", 0x7FFFFFFF))
    try:
        bf6live.settings_instances(plugin)
        check("absurd bucket count raises", False)
    except bf6live.PluginError as error:
        check("absurd bucket count raises", "unexpected settings map" in str(error))


def test_walk_stops_on_a_cycle() -> None:
    plugin = build_manager({"A": 1}, bucket_count=1)
    node = 0x20020000
    plugin.poke(node + bf6live.NODE_NEXT, struct.pack("<Q", node))  # node points at itself
    try:
        bf6live.settings_instances(plugin)
        check("cyclic chain raises instead of hanging", False)
    except bf6live.PluginError as error:
        check("cyclic chain raises instead of hanging", "did not end" in str(error))


def test_groups_bind_to_tables_by_class_info() -> None:
    # The running game registers this group as "SimulationTime"; the static table carries
    # the class name. What ties them together is the class-info pointer in the instance.
    instance = 0x30000000
    mystery = 0x30001000
    plugin = build_manager({"SimulationTime": instance, "Mystery": mystery, "Empty": 0})
    plugin.poke(instance, bytes(0x40))
    plugin.poke(instance + 0x08, struct.pack("<Q", 0x149381D80))
    plugin.poke(mystery, bytes(0x40))
    plugin.poke(mystery + 0x08, struct.pack("<Q", 0x140000001))
    tables = load_tables()
    groups = bf6live.live_groups(plugin, tables)

    check("a live group is bound to the table of its class",
          groups["SimulationTime"] == {"instance": instance, "classinfo": 0x149381D80,
                                       "table": "SimulationTimeSettings"})
    check("a class without a table stays unbound", groups["Mystery"]["table"] is None)
    check("a group without an instance stays unbound", groups["Empty"]["table"] is None)

    by_live = bf6live.resolve_field(tables, groups, "SimulationTime.TimeScale")
    by_class = bf6live.resolve_field(tables, groups, "SimulationTimeSettings.TimeScale")
    check("a field resolves by the registered name", by_live == (instance + 0x20, "float"))
    check("a field resolves by the class name", by_class == (instance + 0x20, "float"))
    try:
        bf6live.resolve_field(tables, groups, "Mystery.Anything")
        check("an unbound group is rejected", False)
    except bf6live.PluginError as error:
        check("an unbound group is rejected", "no field table" in str(error))


def test_get_and_set_fields() -> None:
    instance = 0x30000000
    plugin = build_manager({"SimulationTimeSettings": instance})
    plugin.poke(instance, bytes(0x40))
    plugin.poke(instance + 0x08, struct.pack("<Q", 0x149381D80))
    plugin.poke(instance + 0x20, struct.pack("<f", 1.0))
    tables = load_tables()
    instances = bf6live.live_groups(plugin, tables)

    address, type_name = bf6live.resolve_field(tables, instances, "SimulationTimeSettings.TimeScale")
    check("field resolves to instance + offset", address == instance + 0x20 and type_name == "float")
    check("float reads back", bf6live.read_field(plugin, address, type_name) == 1.0)
    bf6live.write_field(plugin, address, type_name, "0.25")
    check("float write lands", plugin.read(instance + 0x20, 4) == struct.pack("<f", 0.25))

    address, type_name = bf6live.resolve_field(tables, instances, "SimulationTimeSettings.ForceUseSleepTimer")
    bf6live.write_field(plugin, address, type_name, "true")
    check("bool write is one byte", plugin.read(instance + 0x3C, 3) == b"\x00\x01\x00")

    address, type_name = bf6live.resolve_field(tables, instances, "SimulationTimeSettings.DebugFrameDelayMs")
    bf6live.write_field(plugin, address, type_name, "0x10")
    check("uint accepts hex", bf6live.read_field(plugin, address, type_name) == 16)

    for bad, why in (("SimulationTimeSettings", "expected Group.Field"),
                     ("NoSuchSettings.X", "no field table"),
                     ("SimulationTimeSettings.Nope", "has no field"),
                     ("AmdAntiLagSettings.AntiLagMode", "no live instance")):
        try:
            bf6live.resolve_field(tables, instances, bad)
            check(f"{bad} is rejected", False)
        except bf6live.PluginError as error:
            check(f"{bad} is rejected", why in str(error))

    try:
        bf6live.write_field(plugin, instance + 0x24, "t_67d7d8", "1")
        check("unknown type is not written", False)
    except bf6live.PluginError:
        check("unknown type is not written", True)
    try:
        bf6live.write_field(plugin, instance + 0x3D, "bool", "maybe")
        check("bad bool text is rejected", False)
    except bf6live.PluginError:
        check("bad bool text is rejected", plugin.read(instance + 0x3D, 1) == b"\x01")


if __name__ == "__main__":
    test_field_tables()
    test_walk_finds_every_group()
    test_walk_rejects_a_missing_manager()
    test_walk_rejects_an_implausible_map()
    test_walk_stops_on_a_cycle()
    test_groups_bind_to_tables_by_class_info()
    test_get_and_set_fields()
    if failures:
        print(f"FAIL bf6live_tests ({failures} of {checks} checks failed)")
        sys.exit(1)
    print(f"PASS bf6live_tests ({checks} checks)")
