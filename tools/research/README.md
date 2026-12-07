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
| `ida_decompile.py` | Hex-Rays pseudocode of chosen functions and their direct callees, from the IDA database without a full auto-analysis |
| `name_types.py` | Names the data classes, structs, enums and fields by their GUIDs (`MD5(MD5(lower(module)) + lower(name))`): `type_names.tsv`, `types.jsonl`, `field_names.tsv`, `topics.txt` in the folder given. See `docs/research/type-hash.md` |

`name_types.py` takes about 4.5 minutes and 150 MB for a full run, 45 seconds with `--resume`:

```powershell
py -3.12 -I tools/research/name_types.py $exe tools/research re/names --typemap re/typemap.json
py -3.12 -I tools/research/name_types.py $exe tools/research re/names --show SPAICharacterEntityData
```

`ida_decompile.py` needs IDA Pro 9 with idalib and the `ida-domain` package, so run it with the
Python that has them, not `py -3.12 -I`. Give it a copy of the database: it never saves, but IDA
unpacks a database next to itself while it is open.

```powershell
<python with ida-domain> tools/research/ida_decompile.py $exe tools/research <copy of the .i64> targets.json <out folder>
# targets.json: [{"ea": "0x143CCBB30", "label": "mm_player_play"}]
```

## Limits

- Written against build 1.0.387.51411. `typemap.py` hard-codes the RVA of the name-to-GUID
  function (`0x487e810`); another build needs that address found again.
- Field offsets in `settings_dump.txt` are inferred from table order and have not been
  checked against a running game.
- Data classes carry hashed names only, so `typemap.py` names runtime classes (entities,
  components, tracks) and not data classes; `name_types.py` names about a third of the data
  types by their GUIDs, and the 32-bit name hash itself is still unknown.
- `ida_decompile.py` fixes one prototype by address (`0x140C479C0`, a type-tag dispatcher the
  decompiler cannot type on its own); another build needs it found again.
