# Research scripts

Static readers for the campaign executable. They open the file read-only, never start the
game, and write to an output folder you pass in. Use `re/` at the repo root: git ignores it.

Requirements: Python 3.12 with `numpy` and `capstone`.

Every script takes the executable path first and this folder second (so it can import
`common.py`). Run them with `-I` so Python ignores the current directory.

```powershell
$exe = "<path to the campaign bf6.exe>"
py -3.12 -I tools/research/settings_dump.py $exe tools/research re
py -3.12 -I tools/research/typemap.py       $exe tools/research re
py -3.12 -I tools/research/type_keywords.py re/typemap.json
py -3.12 -I tools/research/type_inventory.py re/typemap.json "Cameras,Timeline" 2600 "FreeCamera,ClientSoldierEntity"
py -3.12 -I tools/research/xref_scan.py     $exe tools/research re "FreeCamera,ClientSoldierEntity"
py -3.12 -I tools/research/disasm_func.py   $exe tools/research "0x43c9d0,0x43caf0" 70
```

| Script | Output |
|---|---|
| `settings_dump.py` | `re/settings_dump.txt`: every settings group with field names, offsets and types |
| `typemap.py` | `re/typemap.json`: named runtime type records with module, size, parent and creator functions |
| `type_keywords.py` | Prints type names grouped by filming topic; writes `re/type_names.txt` |
| `type_inventory.py` | Prints the type names of chosen modules and the records of chosen classes |
| `xref_scan.py` | `re/xrefs_strings.json`: functions that reference given strings |
| `disasm_func.py` | Prints the disassembly of the functions containing given RVAs |

## Limits

- Written against build 1.0.387.51411. `typemap.py` hard-codes the RVA of the name-to-GUID
  function (`0x487e810`); another build needs that address found again.
- Field offsets in `settings_dump.txt` are inferred from table order and have not been
  checked against a running game.
- Data classes carry hashed names only, so `typemap.py` names runtime classes (entities,
  components, tracks) and not data classes.
