"""Offline test: only core/handler_gate puts a handler in the chain of vectored handlers.

Windows can send a thread to a vectored handler just as the handler is taken out, and that thread
may run its first instruction only after the plugin is unmapped. So a handler of the plugin's goes
into the chain only through a gate of core/handler_gate (VectoredGate): code in memory that is never
freed, closed and waited on before the plugin goes. Until 2026-12-09 data_watch put its handler in
directly. data_watch lives in src/plugin, which the C++ tests do not link, so this reads every source
file of src instead and fails on a call of AddVectoredExceptionHandler or AddVectoredContinueHandler
anywhere but core/handler_gate.cpp.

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


if __name__ == "__main__":
    test_a_direct_call_is_seen()
    test_only_the_gate_puts_a_handler_in()
    print(f"vectored_handlers_tests: {checks - failures}/{checks} checks passed")
    sys.exit(1 if failures else 0)
