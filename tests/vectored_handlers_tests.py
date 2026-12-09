"""Offline test: only core/handler_gate puts a handler in the chain of vectored handlers.

Windows can send a thread to a vectored handler just as the handler is taken out, and that thread
may run its first instruction only after the plugin is unmapped. So a handler of the plugin's goes
into the chain only through a gate of core/handler_gate (VectoredGate): code in memory that is never
freed, closed and waited on before the plugin goes. Until 2026-12-09 data_watch put its handler in
directly. data_watch lives in src/plugin, which the C++ tests do not link, so this reads every source
file of src instead and fails on a call of AddVectoredExceptionHandler or AddVectoredContinueHandler
anywhere but core/handler_gate.cpp.

A gate that is put in has to come out: a file that keeps a VectoredGate also calls its Uninstall,
which closes it, takes it out of the chain and waits for a call still in the handler. Without it the
gate stays open and in the chain after the plugin is unmapped, and the host's next exception calls
code that is no longer there (nothing but the stand-in loop test's `watch` check saw that before).

    py -3 tests/vectored_handlers_tests.py
"""

from __future__ import annotations

import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCES = {".c", ".cc", ".cpp", ".h", ".hpp", ".inl"}
# The one file allowed to put something in the chain.
GATE = "src/core/handler_gate.cpp"

CALL = re.compile(r"\bAddVectored(?:Exception|Continue)Handler\s*\(")
COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)
# A gate a file keeps: `VectoredGate g_gate;` (static or not, one or several names).
GATE_KEPT = re.compile(r"\bVectoredGate\s+(\w+(?:\s*,\s*\w+)*)\s*;")

checks = 0
failures = 0


def check(name: str, condition) -> None:
    global checks, failures
    checks += 1
    if not condition:
        failures += 1
        print(f"FAIL {name}")


def calls_in(text: str) -> int:
    """Calls that put a handler in the chain, comments left out."""
    return len(CALL.findall(COMMENT.sub("", text)))


def gates_kept(text: str) -> list[str]:
    """The names of the VectoredGates a file keeps, comments left out."""
    names = []
    for found in GATE_KEPT.findall(COMMENT.sub("", text)):
        names += [name.strip() for name in found.split(",")]
    return names


def gates_left_in(text: str) -> list[str]:
    """The gates a file keeps and never takes out (no call of their Uninstall), comments left out."""
    code = COMMENT.sub("", text)
    return [name for name in gates_kept(text)
            if not re.search(rf"\b{re.escape(name)}\s*(?:\.|->)\s*Uninstall\s*\(", code)]


def source_files() -> list[str]:
    found = []
    for folder, _, names in os.walk(os.path.join(ROOT, "src")):
        for name in names:
            if os.path.splitext(name)[1].lower() in SOURCES:
                path = os.path.join(folder, name)
                found.append(os.path.relpath(path, ROOT).replace(os.sep, "/"))
    return sorted(found)


def test_a_direct_call_is_seen() -> None:
    direct = "if (!g_handler) g_handler = AddVectoredExceptionHandler(1, Handler);\n"
    check("a direct call is seen", calls_in(direct) == 1)
    check("a continue handler is seen", calls_in("PVOID h = AddVectoredContinueHandler (0, Last);") == 1)
    check("a gate is not", calls_in("if (!g_gate.Install(&Handler, true)) return false;\n") == 0)
    check("a comment is not", calls_in("// AddVectoredExceptionHandler(1, Handler) put it in directly\n"
                                       "/* AddVectoredExceptionHandler(1, x); */\n") == 0)


def test_only_the_gate_puts_a_handler_in() -> None:
    files = source_files()
    check("the sources are listed", len(files) > 50)
    check("the gate is among them", GATE in files)
    gate_calls = 0
    for name in files:
        with open(os.path.join(ROOT, name), encoding="utf-8", errors="replace") as f:
            found = calls_in(f.read())
        if name == GATE:
            gate_calls = found
        else:
            check(f"{name} puts no handler in the chain itself (core/handler_gate's VectoredGate does)",
                  found == 0)
    check("core/handler_gate puts its gate in the chain", gate_calls == 1)


def test_a_gate_left_in_is_seen() -> None:
    kept = "namespace {\nVectoredGate g_gate;\n}\nvoid Stop() {\n  Apply({}, 4);\n  g_on = false;\n}\n"
    check("a gate kept is found", gates_kept(kept) == ["g_gate"])
    check("a gate never taken out is seen", gates_left_in(kept) == ["g_gate"])
    check("a gate taken out is not", gates_left_in(kept + "void Out() { g_gate.Uninstall(); }\n") == [])
    check("a static gate is found, and taken out is not left in",
          gates_kept("static VectoredGate gate;\n") == ["gate"] and
          gates_left_in("static VectoredGate gate;\nvoid Out() { gate . Uninstall (); }\n") == [])
    check("an Uninstall in a comment does not count",
          gates_left_in(kept + "// g_gate.Uninstall();\n/* g_gate.Uninstall(); */\n") == ["g_gate"])
    check("another gate's Uninstall does not count",
          gates_left_in("VectoredGate g_a, g_b;\nvoid Out() { g_a.Uninstall(); }\n") == ["g_b"])
    check("the class itself is not a gate kept", gates_kept("class VectoredGate {\n public:\n};\n"
                                                            "bool VectoredGate::Make() { return true; }\n") == [])


def test_every_gate_put_in_is_taken_out() -> None:
    files = source_files()
    owners = []
    for name in files:
        with open(os.path.join(ROOT, name), encoding="utf-8", errors="replace") as f:
            text = f.read()
        if not gates_kept(text):
            continue
        owners.append(name)
        for gate in gates_left_in(text):
            check(f"{name} takes its gate {gate} out (its Uninstall), or it stays open and in the chain "
                  f"after the plugin is unmapped", False)
    # fault_skip's and data_watch's gates at least: a scan that finds none has looked at nothing.
    check("the gates the plugin keeps are found",
          "src/core/fault_skip.cpp" in owners and "src/plugin/data_watch.cpp" in owners)


if __name__ == "__main__":
    test_a_direct_call_is_seen()
    test_only_the_gate_puts_a_handler_in()
    test_a_gate_left_in_is_seen()
    test_every_gate_put_in_is_taken_out()
    print(f"vectored_handlers_tests: {checks - failures}/{checks} checks passed")
    sys.exit(1 if failures else 0)
