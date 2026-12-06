"""Gate 1: does the running game match what static analysis predicted?

Read-only unless --timescale is given. Checks, in order:

  1. the plugin answers and reports the supported build
  2. the settings manager exists and its name map can be walked
  3. most live settings instances carry a class-info pointer the static dump predicts
     (the game registers groups under short names, so they are matched by that pointer)
  4. SimulationTimeSettings holds plausible values (TimeScale 1.0 in an unmodified game)

    py -3.12 tools/live/gate1.py [--pid N] [--timescale 0.25]

Exit code 0 when every check passes.
"""

from __future__ import annotations

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bf6live  # noqa: E402


def main(argv: list[str]) -> int:
    pid = None
    timescale = None
    args = list(argv)
    while args:
        option = args.pop(0)
        if option == "--pid" and args:
            pid = int(args.pop(0))
        elif option == "--timescale" and args:
            timescale = float(args.pop(0))
        else:
            print(__doc__)
            return 2

    results: list[tuple[bool, str]] = []

    def record(ok: bool, text: str) -> bool:
        results.append((ok, text))
        print(("PASS " if ok else "FAIL ") + text)
        return ok

    dump_path = os.path.join(bf6live.ROOT, "re", "settings_dump.txt")
    try:
        with bf6live.Plugin(pid or bf6live.find_game_pid()) as game:
            info = game.command("info")
            record(bool(info.get("supported")), f"supported build ({info.get('build')}), base {info.get('base')}")

            tables = bf6live.load_field_tables(dump_path) if os.path.exists(dump_path) else {}
            try:
                groups = bf6live.live_groups(game, tables)
            except bf6live.PluginError as error:
                record(False, f"settings manager walk: {error}")
                groups = {}
            if groups:
                record(len(groups) >= 20, f"settings map walked: {len(groups)} groups registered")

            if not tables:
                print("SKIP class-info and field checks: re/settings_dump.txt is missing")
            elif groups:
                # The static dump predicts a class-info address for every settings class. A
                # live instance that carries one of those addresses confirms both the map
                # layout and the instance layout for that class.
                bound = sorted(name for name, group in groups.items() if group["table"])
                unbound = sorted(name for name, group in groups.items() if not group["table"])
                record(len(bound) * 2 >= len(groups),
                       f"{len(bound)} of {len(groups)} live groups carry a class-info pointer from the static dump")
                if unbound:
                    print(f"     without a table ({len(unbound)}): {', '.join(unbound[:14])}")

                try:
                    sim = bf6live.find_group(tables, groups, "SimulationTimeSettings")
                except bf6live.PluginError as error:
                    sim = None
                    record(False, f"SimulationTimeSettings: {error}")
                if sim:
                    base = sim["instance"]
                    fields = tables[sim["table"]]["fields"]
                    values = {name: bf6live.read_field(game, base + offset, kind)
                              for name, (offset, kind) in fields.items()}
                    for name, value in sorted(values.items()):
                        print(f"     SimulationTimeSettings.{name} = {value}")
                    scale = values.get("TimeScale")
                    record(isinstance(scale, float) and 0.0 < scale <= 4.0, f"TimeScale is plausible ({scale})")
                    if timescale is not None:
                        address = base + fields["TimeScale"][0]
                        bf6live.write_field(game, address, "float", repr(timescale))
                        after = bf6live.read_field(game, address, "float")
                        record(abs(after - timescale) < 1e-6, f"TimeScale written: {scale} -> {after}")
    except (bf6live.PluginError, OSError) as error:
        record(False, f"plugin connection: {error}")

    failed = sum(1 for ok, _ in results if not ok)
    print(f"{'PASS' if not failed else 'FAIL'} gate1 ({len(results) - failed} of {len(results)} checks passed)")
    return 0 if not failed else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
