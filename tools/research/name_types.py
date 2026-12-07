"""name_types.py: name the reflected data types and fields of the BF6 campaign executable.

Written against build 1.0.387.51411. Read-only: it opens the executable file, never the game.

How it names things without the engine's 32-bit name hash:
  * Type GUID = MD5( MD5(lower(module)) || lower(name) ). Every static class, struct, enum,
    function, interface and delegate record keeps its GUID at +0x08 and its module at +0x18, so
    one MD5 proves a candidate name (128 bits, no false positives in practice).
  * Field and enum member names: the 32-bit hash at entry +0x00 depends on the lowercased name
    only (not on the owning class, the field type or the case), so every known (name, hash)
    pair names that field in every class. Known pairs come from the settings name tables, the
    enum name functions, and the record hashes of the types this script names (only if the
    record hash turns out to be the same function; the script checks and says so).

Usage:
  py -3.12 -I name_types.py <exe> <tools/research dir> <out dir>
        [--typemap re/typemap.json] [--extra names.txt]... [--no-tokens] [--check A,B,...]

Outputs in <out dir>:
  type_names.tsv    every static type record: va, kind, module, size, fields, hash, name, source
  field_names.tsv   the field-hash dictionary: hash, name, source
  types.jsonl       one line per class/struct/enum: name, parent, fields with offsets and types
  topics.txt        named types for spawning, levels, animation, appearance, weapons,
                    navigation and timelines
"""
import sys, os, re, json, struct, hashlib, argparse, collections, time
import numpy as np

KIND = {0: 'Void', 1: 'DbObject', 2: 'Struct', 3: 'Class', 4: 'Array', 5: 'FixedArray', 6: 'String', 7: 'CString',
        8: 'Enum', 9: 'FileRef', 10: 'Boolean', 11: 'Int8', 12: 'Uint8', 13: 'Int16', 14: 'Uint16', 15: 'Int32',
        16: 'Uint32', 17: 'Int64', 18: 'Uint64', 19: 'Float32', 20: 'Float64', 21: 'Guid', 22: 'Sha1',
        23: 'ResourceRef', 24: 'Function', 25: 'TypeRef', 26: 'BoxedValueRef', 27: 'Interface', 28: 'Delegate'}

# Frostbite data class names from other titles and from the brief. Only GUID matches count, so a
# wrong guess costs one MD5 per module and nothing else.
BUILTIN = """
Void DbObject Boolean Int8 Uint8 Int16 Uint16 Int32 Uint32 Int64 Uint64 Float32 Float64 Guid SHA1 Sha1 CString String
FileRef ResourceRef TypeRef BoxedValueRef Vec2 Vec3 Vec4 LinearTransform Quat AxisAlignedBox
DataContainer Asset DataBusPeer GameObjectData GameDataContainer EntityData GameEntityData SpatialEntityData
ComponentEntityData GameComponentEntityData ComponentData GameComponentData ControllableEntityData
CharacterEntityData SoldierEntityData VehicleEntityData ChassisComponentData PlayerEntityData
Blueprint ObjectBlueprint PrefabBlueprint SpatialPrefabBlueprint LogicPrefabBlueprint EffectBlueprint
SoldierBlueprint CharacterBlueprint VehicleBlueprint ProjectileBlueprint WeaponBlueprint SoldierWeaponBlueprint
ReferenceObjectData SpatialReferenceObjectData LogicReferenceObjectData LayerReferenceObjectData
SubWorldReferenceObjectData WorldPartReferenceObjectData SpawnReferenceObjectData
CharacterSpawnReferenceObjectData VehicleSpawnReferenceObjectData SoldierSpawnReferenceObjectData
EffectReferenceObjectData PrefabReferenceObjectData AISpawnReferenceObjectData
LevelData SubWorldData WorldPartData LayerData LevelDescriptionAsset LevelDescription LevelReportingAsset
SubWorldInclusion SubWorldInclusionSetting SubWorldInclusionSettings SubLevelData DynamicSubLevelData
SchematicsData EntityBusData EventConnection PropertyConnection LinkConnection EventSpec
InterfaceDescriptorData DynamicEvent DynamicDataContainer DataField
AlternateSpawnEntityData SpawnPointEntityData CharacterSpawnEntityData SoldierSpawnEntityData AISpawnEntityData
SpawnEntityData ObjectSpawnEntityData SpawnerEntityData ObjectSpawnerEntityData PlayerSpawnEntityData
NPCSpawnEntityData AICharacterSpawnEntityData AISpawnerEntityData BotSpawnEntityData CharacterSpawnInfo
UnlockAssetBase UnlockAsset WeaponUnlockAsset SoldierWeaponUnlockAsset VehicleUnlockAsset KitAsset CharacterAsset
CharacterCustomizationAsset CustomizationAsset CustomizationTable CustomizationUnlockParts
VeniceSoldierCustomizationAsset SoldierCustomizationAsset SoldierCustomizationKitAsset AppearanceAsset
AppearanceUnlockAsset CharacterAppearanceAsset SoldierAppearanceAsset BlueprintAndVariationPair ObjectVariation
ObjectVariationAsset MeshVariationDatabase MeshVariationDatabaseEntry MeshAsset SkinnedMeshAsset RigidMeshAsset
CompositeMeshAsset SkeletonAsset SkeletonCollisionData RagdollAsset ClothAsset ClothWrappingAsset
TextureAsset TextureBaseAsset ShaderGraph SurfaceShaderBaseAsset MeshMaterial MaterialGridData
AntPackageAsset AntAsset ClipControllerAsset AnimationAsset ClipAsset BlendSpaceAsset LayerAsset RigAsset
PoseAsset AnimTreeAsset AntRef AntEntityData AnimatableComponentData AntAnimatableComponentData
SoldierAnimationComponentData CharacterAnimationComponentData MotionMachineAsset MotionMachineExternalStateData
PlayMotionMachineExternalStateEntityData SoldierMotionMachineData ExternalStateData
WeaponComponentData SoldierWeaponData SoldierWeaponComponentData WeaponData WeaponFiringData FiringFunctionData
FireLogicData ShotConfigData AmmoConfigData OverHeatData FiringDispersionData WeaponDispersion GunSwayData
WeaponSwayData WeaponModifier WeaponModifierData ZoomLevelData ProjectileEntityData BulletEntityData
MeshProjectileEntityData GhostedProjectileEntityData MissileEntityData GrenadeEntityData ExplosionEntityData
WeaponStateData SoldierWeaponsComponentData WeaponsComponentData WeaponSlotData WeaponAttachmentAsset
WeaponPartAsset AttachmentAsset WeaponCustomizationAsset WeaponSkinAsset
NavigationAsset NavMeshAsset NavMeshData NavigationData NavPowerAsset PathfindingAsset AINavigationAsset
NavigationMeshAsset WaypointsShapeData VectorShapeData SplineData PathData AIPathData CoverData
TimelineData TimelineEntityData TimelineAsset TimelineTrackData TrackData EntityTrackData PropertyTrackData
FloatPropertyTrackData TransformTrackData EventTrackData SequenceData SequenceAsset SequencePlaybackTrackData
CinematicData CinematicAsset ShotData CameraEntityData CameraEntityBaseData CameraData CameraTrackData
CinematicCameraEntityData CinematicCameraData KeyframeData
VisualEnvironmentEntityData VisualEnvironmentComponentData SkyComponentData FogComponentData
TonemapComponentData ColorCorrectionComponentData OutdoorLightComponentData EnlightenComponentData
SunFlareComponentData VignetteComponentData FilmGrainComponentData DofComponentData CameraParamsComponentData
ScreenEffectComponentData DynamicAOComponentData CharacterLightingComponentData PlanarReflectionComponentData
WindComponentData LocatorEntityData StaticModelGroupEntityData StaticModelEntityData TerrainEntityData
HealthComponentData CharacterHealthComponentData SoldierHealthComponentData SoldierBodyComponentData
CharacterPhysicsComponentData CharacterPhysicsData SoldierCameraComponentData AimingSimulationData
SoldierAimingSimulationData SpottingComponentData PlayerData SoldierData CharacterData
ControllableEntityData ControllableBlueprint ControllableSpawnReferenceObjectData BlueprintSpawnReferenceObjectData
AntProjectAsset AntSkeletonAsset AntAnimationSetAsset WeaponAsset CameraComponentData SPAICharacterBlueprint
SPAICharacterEntityData BFSoldierEntityData BFSoldierBlueprint
""".split()

SUFFIXES = sorted(['EntityData', 'ComponentData', 'ObjectData', 'ReferenceObjectData', 'Data', 'Asset', 'Blueprint',
                   'Entity', 'Component', 'Settings', 'Base', 'Info', 'Desc', 'Params', 'Config', 'Track'],
                  key=len, reverse=True)
STRIP_PREFIX = ('Client', 'Server')
RICH = ('', 'Data', 'EntityData', 'ComponentData', 'Asset', 'Blueprint')
SWAP = ('Data', 'EntityData', 'ComponentData', 'Asset', 'Blueprint', 'ObjectData', 'ReferenceObjectData', 'Settings',
        'Base', 'BaseData', 'EntityBaseData', 'Info', 'Desc', 'Params', 'Config', 'State', 'Type', 'Mode', 'Flags')

TOPICS = {
    'spawning':   ['spawn', 'spawner', 'blueprint', 'referenceobject', 'prefab', 'soldier', 'character', 'kit', 'squad', 'npc'],
    'levels':     ['level', 'subworld', 'sublevel', 'worldpart', 'layer', 'dsub', 'bundle', 'beat', 'mission'],
    'animation':  ['anim', 'animation', 'ant', 'clip', 'motion', 'motionmachine', 'pose', 'skeleton', 'locomotion',
                   'gesture', 'scenario', 'blend', 'ragdoll'],
    'appearance': ['appearance', 'customization', 'mesh', 'skin', 'outfit', 'variation', 'head', 'face', 'cloth',
                   'material', 'body', 'gear'],
    'weapons':    ['weapon', 'firing', 'projectile', 'bullet', 'ammo', 'unlock', 'attachment', 'gun', 'zoom', 'recoil',
                   'magazine', 'scope', 'grenade', 'explosion'],
    'navigation': ['nav', 'navigation', 'navmesh', 'path', 'pathfinding', 'waypoint', 'waypoints', 'cover', 'statenav'],
    'timelines':  ['timeline', 'track', 'sequence', 'cinematic', 'camera', 'shot', 'cutscene', 'keyframe', 'curve'],
}
ASKED = ['SoldierBlueprint', 'CharacterBlueprint', 'ObjectBlueprint', 'PrefabBlueprint', 'VehicleBlueprint', 'LevelData',
         'SubWorldData', 'SubWorldReferenceObjectData', 'LayerReferenceObjectData', 'SpawnReferenceObjectData',
         'CharacterSpawnReferenceObjectData', 'AntPackageAsset', 'ClipControllerAsset', 'UnlockAsset',
         'WeaponUnlockAsset', 'CustomizationAsset', 'AppearanceAsset', 'SoldierEntityData', 'CharacterEntityData',
         'TimelineEntityData', 'CameraEntityData', 'Blueprint', 'EntityData', 'DataContainer', 'Asset']


def camel_words(name):
    return [w.lower() for w in re.findall(r'[A-Z]+(?=[A-Z][a-z])|[A-Z]?[a-z0-9]+|[A-Z]+', name)]


def stems(n):
    out = {n}
    for p in STRIP_PREFIX:
        if n.startswith(p) and len(n) > len(p) + 2 and n[len(p)].isupper():
            out.add(n[len(p):])
    for s in list(out):
        for suf in SUFFIXES:
            if s.endswith(suf) and len(s) > len(suf) + 2:
                out.add(s[:-len(suf)])
                break
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('exe')
    ap.add_argument('tools')
    ap.add_argument('out')
    ap.add_argument('--typemap', help='re/typemap.json from typemap.py (names the runtime classes as well)')
    ap.add_argument('--extra', action='append', default=[], help='file with one candidate name per line; repeatable')
    ap.add_argument('--no-tokens', action='store_true', help='skip the identifier strings of the executable (faster)')
    ap.add_argument('--check', help='comma-separated names: print the record each one names, then stop')
    ap.add_argument('--no-vocab', action='store_true', help='skip the per-module vocabulary rounds')
    ap.add_argument('--show', help='name or record va: print its fields and its parents'' fields from <out>/types.jsonl, then stop')
    ap.add_argument('--resume', action='store_true', help='reuse the names in <out>/type_names.tsv instead of the slow rounds')
    a = ap.parse_args()
    if a.show:
        show(os.path.join(a.out, 'types.jsonl'), a.show)
        return
    sys.path.insert(0, a.tools)
    from common import PE
    T = time.time()

    def log(*x):
        print(f"[{time.time() - T:5.0f}s]", *x, flush=True)

    pe = PE(a.exe)
    m = pe.m
    B = pe.base

    def span(sec):
        va, vs, ro, rs = pe.secs[sec]
        return B + va, B + va + rs, ro

    T0, T1, tro = span('typeinfo')
    F0, F1, fro = span('fieldinf')
    D0, D1, dro = span('.data')
    R0, R1, rro = span('.rdata')

    def q_at(v):
        if T0 <= v < T1: return struct.unpack_from('<Q', m, tro + v - T0)[0]
        if D0 <= v < D1: return struct.unpack_from('<Q', m, dro + v - D0)[0]
        return pe.q(v)

    # ---- 1. static type records: targets of pointers into typeinfo whose +0x18 is a module object
    ptrs = set()
    for sec in ('.data', 'typeinfo', 'fieldinf', '.rdata'):
        va, vs, ro, rs = pe.secs[sec]
        q = np.frombuffer(m, dtype='<u8', count=rs // 8, offset=ro)
        ptrs.update(np.unique(q[(q >= T0) & (q < T1)]).tolist())
        del q
    modc = {}

    def modname(p):
        if p not in modc:
            r = None
            if D0 <= p < D1:
                sp = q_at(p)
                if sp and R0 <= sp < R1:
                    r = pe.cstr(sp)
            modc[p] = r
        return modc[p]

    R = {}
    for v in sorted(ptrs):
        if v % 8 or v + 0x68 > T1:
            continue
        o = tro + v - T0
        h, fl, sz = struct.unpack_from('<IHH', m, o)
        mod = modname(struct.unpack_from('<Q', m, o + 0x18)[0])
        if mod is None:
            continue
        al, nf = struct.unpack_from('<HH', m, o + 0x28)
        p30, p38, p40 = struct.unpack_from('<QQQ', m, o + 0x30)
        p60 = struct.unpack_from('<Q', m, o + 0x60)[0]
        R[v] = dict(va=v, hash=h, flags=fl, cat=(fl >> 5) & 31, size=sz, guid=bytes(m[o + 8:o + 24]), module=mod,
                    align=al, nf=nf, p30=p30, p38=p38, p40=p40, p60=p60)
    log(f"static type records {len(R)}:",
        ', '.join(f"{KIND.get(k, k)} {c}" for k, c in sorted(collections.Counter(r['cat'] for r in R.values()).items())))

    # ClassInfo objects: the one .data object whose first qword is the record (live data objects keep it at +0x08)
    va_, vs_, ro_, rs_ = pe.secs['.data']
    Qd = np.frombuffer(m, dtype='<u8', count=rs_ // 8, offset=ro_)
    classinfo = {}
    for i in np.nonzero(np.isin(Qd, np.array(sorted(R), dtype=np.uint64)))[0].tolist():
        classinfo.setdefault(int(Qd[i]), D0 + i * 8)
    del Qd

    runtime = {}
    if a.typemap and os.path.exists(a.typemap):
        for t in json.load(open(a.typemap)):
            if not t['name'].startswith('?'):
                # typemap.py lists each runtime class twice: the class record and its array record
                arr = (t.get('flags', 0) >> 5) & 31 == 4
                runtime[int(t['record'], 16)] = (t['name'] + ('[]' if arr else ''), t['module'])
        log(f"runtime classes from typemap {len(set(n for n, _ in runtime.values() if not n.endswith('[]')))}")

    def rec_of(p):
        """Type pointer (record, or ClassInfo object in .data) -> record va, or None."""
        if not p:
            return None
        if p in R or p in runtime:
            return p
        if D0 <= p < D1:
            x = q_at(p)
            if x in R or x in runtime:
                return x
        return None

    def entries(arr, n):
        if not (F0 <= arr < F1) or n <= 0 or n > 4000:
            return []
        o = fro + arr - F0
        return [struct.unpack_from('<IIQQ', m, o + k * 0x18) for k in range(n)]

    def field_array(r):
        if r['cat'] == 3: return entries(r['p38'], r['nf'])
        if r['cat'] == 2: return entries(r['p60'], r['nf'])
        if r['cat'] == 8: return entries(r['p30'], r['nf'])
        return []

    # ---- 2. GUID oracle
    Z = bytes(16)
    guid2rec = {r['guid']: v for v, r in R.items() if r['guid'] != Z}
    modules = sorted(set(r['module'] for r in R.values() if r['guid'] != Z))
    mpre = [(mod, hashlib.md5(hashlib.md5(mod.lower().encode()).digest())) for mod in modules]
    mpre_by = dict(mpre)
    names = {}       # record va -> (name, source)
    tested = set()

    def test_all(cands, source):
        found = 0
        g2r = guid2rec
        for c in cands:
            b = c.lower().encode('latin1', 'ignore')
            if not b or b in tested:
                continue
            tested.add(b)
            for mod, p in mpre:
                h = p.copy()
                h.update(b)
                va = g2r.get(h.digest())
                if va is not None and va not in names:
                    names[va] = (c, source)
                    found += 1
        return found

    def test_in(c, mod, source):
        p = mpre_by.get(mod)
        if p is None:
            return None
        h = p.copy()
        h.update(c.lower().encode('latin1', 'ignore'))
        va = guid2rec.get(h.digest())
        if va is not None and va not in names:
            names[va] = (c, source)
        return va

    if a.check:
        for c in a.check.split(','):
            hits = []
            for mod, p in mpre:
                h = p.copy()
                h.update(c.strip().lower().encode())
                va = guid2rec.get(h.digest())
                if va is not None:
                    r = R[va]
                    hits.append(f"{va:#x} {KIND.get(r['cat'], r['cat'])} module={mod} size={r['size']:#x} fields={r['nf']} hash={r['hash']:#010x}")
            print(f"{c.strip()}: " + ('; '.join(hits) if hits else 'no record'))
        return

    # ---- 3. known (name, field hash) pairs
    pairs = collections.defaultdict(set)    # hash -> names
    psrc = {}
    def add_pair(name, h, src):
        if name and name not in pairs[h]:
            pairs[h].add(name)
            psrc.setdefault((h, name), src)

    # 3a. settings name tables: {char* name, 0, ClassInfo object, index} in .data
    va, vs, ro, rs = pe.secs['.data']
    Q = np.frombuffer(m, dtype='<u8', count=rs // 8, offset=ro)
    n = len(Q) - 3
    sel = np.nonzero((Q[1:n + 1] == 0) & (Q[0:n] >= R0) & (Q[0:n] < R1) & (Q[2:n + 2] >= D0) & (Q[2:n + 2] < D1) & (Q[3:n + 3] < 4096))[0]
    tables = collections.defaultdict(dict)
    for i in sel.tolist():
        s = pe.cstr(int(Q[i]))
        if s and (s[0].isalpha() or s[0] == '_'):
            tables[int(Q[i + 2])].setdefault(int(Q[i + 3]), s)
    del Q
    nset = 0
    for owner, idx in tables.items():
        rv = rec_of(owner)
        if rv is None or rv not in R or R[rv]['cat'] != 3:
            continue
        for k, (h, fl, offv, tp) in enumerate(field_array(R[rv])):
            if k in idx:
                add_pair(idx[k], h, 'settings'); nset += 1
    log(f"settings field names {nset}")

    # 3b. enum member names: run each enum's name function (record +0x40) for every member value
    run = make_interpreter(pe)
    enum_members = {}
    nmem = nnamed = 0
    for v, r in R.items():
        if r['cat'] != 8:
            continue
        fn = r['p40']
        mem = []
        for h, fl, q8, val in field_array(r):
            sp = run(fn, val) if fn else None
            s = pe.cstr(sp, 300) if sp else None
            if s == 'InvalidEnumValue':
                s = None
            mem.append((h, val, s))
            nmem += 1
            if s:
                nnamed += 1
                add_pair(s, h, 'enum')
        enum_members[v] = mem
    log(f"enum members {nmem}, named by the name functions {nnamed}")

    # ---- 4. type names
    # 4a. enums from their member prefixes (one MD5 per guess, in the enum's own module)
    for v, mem in enum_members.items():
        cs = []
        for h, val, s in mem:
            if not s:
                continue
            parts = s.split('_')
            for k in range(1, len(parts)):
                cs.append('_'.join(parts[:k]))
            if s.endswith('Count'):
                cs.append(s[:-5])
        for c in dict.fromkeys(cs):
            if test_in(c, R[v]['module'], 'enum-prefix') == v:
                break
    log(f"named after enum prefixes {len(names)}")
    prev = os.path.join(a.out, 'type_names.tsv')
    if a.resume and os.path.exists(prev):
        for line in open(prev, encoding='utf8').read().splitlines()[1:]:
            c = line.split('\t')
            if len(c) >= 8 and c[6] and int(c[0], 16) in R and int(c[0], 16) not in names:
                names[int(c[0], 16)] = (c[6], c[7])
        log(f"resumed {len(names)} names from {prev}")
    else:
        bulk_rounds(a, pe, runtime, pairs, names, test_all, log)
    context_rounds(R, names, pairs, runtime, rec_of, field_array, test_in, Z, log)

    # ---- 5. does the record name hash use the field hash function?
    same = diff = 0
    name2h = {}
    for h, ns in pairs.items():
        for nm in ns:
            name2h.setdefault(nm.lower(), set()).add(h)
    ex_same, ex_diff = [], []
    for v, (nm, src) in names.items():
        hs = name2h.get(nm.lower())
        if hs:
            if R[v]['hash'] in hs:
                same += 1; ex_same.append(nm)
            else:
                diff += 1; ex_diff.append(nm)
    log(f"record hash vs field hash for the same name: equal {same}, different {diff}"
        + (f" (e.g. equal {ex_same[:3]}, different {ex_diff[:3]})" if same or diff else ''))
    if same and not diff:
        for v, (nm, src) in names.items():
            add_pair(nm, R[v]['hash'], 'type-name')
        for v, (nm, mod) in runtime.items():
            h = struct.unpack_from('<I', m, tro + v - T0)[0] if T0 <= v < T1 else 0
            if h and not nm.endswith('[]'):
                add_pair(nm, h, 'runtime-type-name')
        # and the other way: records whose hash is a known name, proven by the GUID
        k = 0
        for v, r in R.items():
            if v not in names and r['hash'] in pairs:
                for nm in pairs[r['hash']]:
                    if test_in(nm, r['module'], 'hash+guid') == v:
                        k += 1
                        break
        log(f"records named through the hash dictionary {k}")
        context_rounds(R, names, pairs, runtime, rec_of, field_array, test_in, Z, log)
        if not a.no_vocab:
            vocab_rounds(R, names, pairs, field_array, test_in, Z, log, top=40)
            context_rounds(R, names, pairs, runtime, rec_of, field_array, test_in, Z, log)
        for v, (nm, src) in names.items():
            add_pair(nm, R[v]['hash'], 'type-name')
    write_outputs(a, pe, R, names, pairs, psrc, runtime, enum_members, rec_of, field_array, Z, log, classinfo)


def bulk_rounds(a, pe, runtime, pairs, names, test_all, log):
    m = pe.m
    # 4b. built-in list, the brief's names and their variants
    cands = []
    for b in BUILTIN + ASKED:
        cands.append(b)
        for s in stems(b):
            cands.extend(s + x for x in RICH)
    log(f"built-in list: +{test_all(cands, 'builtin')}")
    # 4c. runtime class names and their data-class forms
    if runtime:
        cands = []
        for nm in dict.fromkeys(n for n, _ in runtime.values() if not n.endswith('[]')):
            cands.append(nm)
            for s in stems(nm):
                cands.extend(s + x for x in RICH)
        log(f"runtime names: {len(cands)} candidates, +{test_all(cands, 'runtime-variant')}")
    # 4d. identifier strings of the executable
    if not a.no_tokens:
        toks = collections.OrderedDict()
        for sec in ('.rdata', '.data'):
            va, vs, ro, rs = pe.secs[sec]
            CH = 8 << 20
            for c0 in range(0, rs, CH):
                for t in re.findall(rb'[A-Za-z_][A-Za-z0-9_]{3,100}', m[ro + c0: ro + min(rs, c0 + CH + 256)]):
                    toks[t] = None
        cands = []
        for t in toks:
            s = t.decode('latin1')
            cands.append(s)
            if s[0].isupper() and not s.endswith('Data'):
                cands.append(s + 'Data')
        log(f"identifier strings: {len(toks)} tokens, {len(cands)} candidates, +{test_all(cands, 'string')}")
    # 4e. known field and member names used as type names
    log(f"field names as type names: +{test_all(sorted(set(n for ns in pairs.values() for n in ns)), 'field-name')}")
    # 4f. extra lists
    for path in a.extra:
        cs = [l.strip() for l in open(path, encoding='utf8', errors='ignore') if l.strip()]
        log(f"extra {os.path.basename(path)}: +{test_all(cs, 'extra')}")
    # 4g. second round: suffix swaps on what was found
    for rnd in range(2):
        cands = []
        for v, (nm, src) in list(names.items()):
            for s in stems(nm):
                cands.extend(s + x for x in SWAP)
        f = test_all(cands, 'swap')
        log(f"suffix swaps round {rnd + 1}: +{f}")
        if not f:
            break


CTX_SUF = ('', 'Data', 'Type', 'Mode', 'Kind', 'Enum', 'Flags', 'State', 'Info', 'Settings', 'Params', 'Config',
           'Desc', 'Entry', 'Asset', 'Blueprint', 'Base', 'Def', 'Definition', 'Properties', 'Options', 'Parameters',
           'Setup', 'Reference', 'Ref', 'Handle', 'Id', 'List', 'Set', 'Group', 'Item', 'EntityData', 'ComponentData',
           'Template', 'Payload', 'Values', 'Value', 'Container', 'Collection', 'Map', 'Pair', 'Range', 'Curve')


def words_of(name):
    return re.findall(r'[A-Z]+(?=[A-Z][a-z])|[A-Z]?[a-z0-9]+|[A-Z]+|_', name)


def singulars(f):
    out = set()
    if f.endswith('ies'): out.add(f[:-3] + 'y')
    if f.endswith('es'): out.add(f[:-2])
    if f.endswith('s'): out.add(f[:-1])
    return out


def context_rounds(R, names, pairs, runtime, rec_of, field_array, test_in, Z, log):
    """Guess an unnamed type from the fields that use it (field name, owner name) and from its named children,
    testing each guess in the type's own module only (one MD5 per guess)."""
    refs = collections.defaultdict(list)
    parent = {}
    for v, r in R.items():
        if r['cat'] == 3:
            p = rec_of(r['p30'])
            if p in R:
                parent[v] = p
        if r['cat'] not in (2, 3):
            continue
        for h, ffl, offv, tp in field_array(r):
            t = rec_of(tp)
            plural = False
            if t in R and R[t]['cat'] == 4:
                t = rec_of(R[t]['p30'])
                plural = True
            if t in R and R[t]['guid'] != Z:
                refs[t].append((v, h, plural))
    for rnd in range(6):
        before = len(names)
        for t, lst in refs.items():
            if t in names:
                continue
            mod = R[t]['module']
            cs = []
            for o, h, plural in lst:
                on = names.get(o, (None,))[0]
                for fname in pairs.get(h, ()):
                    bases = {fname}
                    if plural:
                        bases |= singulars(fname)
                    if on:
                        pre = stems(on) | {on}
                        for p in pre:
                            bases |= {p + b for b in list(bases)}
                            w = words_of(p)
                            if len(w) > 1:
                                bases |= {w[0] + b for b in list(bases)}
                    for b in bases:
                        cs.extend(b + s for s in CTX_SUF)
            for c in dict.fromkeys(cs):
                if test_in(c, mod, 'context') == t:
                    break
        # parents of named classes: runs of words of the child's name
        for c, p in parent.items():
            if p in names or c not in names or R[p]['guid'] == Z:
                continue
            w = words_of(names[c][0])
            subs = {''.join(w[i:j]) for i in range(len(w)) for j in range(i + 1, len(w) + 1)}
            for sname in subs:
                for s in ('', 'Base', 'Data', 'BaseData', 'EntityData', 'ComponentData', 'Asset'):
                    test_in(sname + s, R[p]['module'], 'parent-of')
        log(f"context round {rnd + 1}: +{len(names) - before}")
        if len(names) == before:
            break


VOCAB_TAILS = ('', 'Data', 'Asset', 'EntityData', 'ComponentData', 'Settings', 'Info', 'Type', 'Mode', 'State',
               'Config', 'Params', 'Desc', 'Base', 'BaseData', 'Provider', 'Entity', 'Component', 'Blueprint', 'Event',
               'Message', 'Function', 'Action', 'Condition', 'Node', 'Layer', 'Track')


def vocab_rounds(R, names, pairs, field_array, test_in, Z, log, top=100, rounds=2):
    """Per module: runs of 1-3 words from the module's named types and field names, and pairs of its most common
    words, each with a common tail. One MD5 per guess per module, checked against every record of that module."""
    for rnd in range(rounds):
        before = len(names)
        runs = collections.defaultdict(set)
        freq = collections.defaultdict(collections.Counter)
        for v, r in R.items():
            if r['guid'] == Z:
                continue
            mod = r['module']
            texts = []
            if v in names:
                texts.append(names[v][0])
            if r['cat'] in (2, 3):
                for h, ffl, offv, tp in field_array(r):
                    texts.extend(pairs.get(h, ()))
            for t in texts:
                w = [x for x in words_of(t) if x != '_']
                for x in w:
                    freq[mod][x[:1].upper() + x[1:]] += 1
                for i in range(len(w)):
                    for j in range(i + 1, min(len(w), i + 3) + 1):
                        runs[mod].add(''.join(w[i:j]))
        open_mods = set(R[v]['module'] for v in R if R[v]['guid'] != Z and v not in names and R[v]['cat'] in (2, 3, 8))
        for mod in sorted(open_mods):
            base = set(runs[mod])
            common = [w for w, c in freq[mod].most_common(top)]
            base |= {x + y for x in common for y in common if x != y}
            for b in base:
                for t in VOCAB_TAILS:
                    test_in(b + t, mod, 'module-vocab')
        log(f"module vocabulary round {rnd + 1}: +{len(names) - before}")
        if len(names) == before:
            break


def write_outputs(a, pe, R, names, pairs, psrc, runtime, enum_members, rec_of, field_array, Z, log, classinfo):
    # ---- 6. arrays: element name + []
    def tname(p):
        rv = rec_of(p)
        if rv is None:
            return f"?{p:#x}" if p else None
        if rv in runtime:
            return runtime[rv][0]
        r = R[rv]
        if r['cat'] == 4:
            return (tname(r['p30']) or '?') + '[]'
        if rv in names:
            return names[rv][0]
        if r['cat'] in (2, 3, 8, 24, 27, 28):
            return f"?{rv:#x}"
        return KIND.get(r['cat'], f"cat{r['cat']}")

    def disp(h):
        if h not in pairs:
            return None
        seen = {}
        for nm in sorted(pairs[h], key=lambda x: (x.lower(), x)):
            seen.setdefault(nm.lower(), nm)
        return '|'.join(seen.values())

    # ---- 7. outputs
    os.makedirs(a.out, exist_ok=True)
    with open(os.path.join(a.out, 'type_names.tsv'), 'w', encoding='utf8') as f:
        f.write('va\tkind\tmodule\tsize\tfields\thash\tname\tsource\tclassinfo\n')
        for v in sorted(R):
            r = R[v]
            if r['cat'] == 4:
                continue
            nm, src = names.get(v, ('', ''))
            ci = classinfo.get(v)
            f.write(f"{v:#x}\t{KIND.get(r['cat'], r['cat'])}\t{r['module']}\t{r['size']:#x}\t{r['nf']}\t{r['hash']:#010x}\t{nm}\t{src}\t{(hex(ci) if ci else '')}\n")
    with open(os.path.join(a.out, 'field_names.tsv'), 'w', encoding='utf8') as f:
        f.write('hash\tname\tsource\n')
        for h in sorted(pairs):
            for nm in sorted(pairs[h]):
                f.write(f"{h:#010x}\t{nm}\t{psrc[(h, nm)]}\n")
    tot_f = named_f = 0
    with open(os.path.join(a.out, 'types.jsonl'), 'w', encoding='utf8') as f:
        for v in sorted(R):
            r = R[v]
            if r['cat'] not in (2, 3, 8):
                continue
            fl = []
            if r['cat'] == 8:
                for h, val, s in enum_members.get(v, []):
                    nm = s or disp(h)
                    fl.append(dict(name=nm, hash=f"{h:#010x}", value=val))
                    tot_f += 1; named_f += bool(nm)
            else:
                for h, ffl, offv, tp in field_array(r):
                    nm = disp(h)
                    fl.append(dict(name=nm, hash=f"{h:#010x}", offset=f"{offv:#x}", flags=f"{ffl:#x}", type=tname(tp)))
                    tot_f += 1; named_f += bool(nm)
            f.write(json.dumps(dict(va=f"{v:#x}", classinfo=hex(classinfo.get(v, 0)), kind=KIND.get(r['cat']), name=names.get(v, (None,))[0],
                                    module=r['module'], size=f"{r['size']:#x}", hash=f"{r['hash']:#010x}",
                                    parent=tname(r['p30']) if r['cat'] == 3 else None, fields=fl)) + '\n')
    log(f"fields and enum members named {named_f} of {tot_f}")

    nz = [v for v, r in R.items() if r['guid'] != Z]
    by = collections.Counter(R[v]['cat'] for v in names)
    al = collections.Counter(R[v]['cat'] for v in nz)
    print('named types by kind: ' + ', '.join(f"{KIND.get(k, k)} {by.get(k, 0)}/{c}" for k, c in sorted(al.items())))
    print('by source: ' + ', '.join(f"{k} {c}" for k, c in collections.Counter(s for _, s in names.values()).most_common()))
    with open(os.path.join(a.out, 'topics.txt'), 'w', encoding='utf8') as f:
        f.write('# asked-for names\n')
        lower = {nm.lower(): v for v, (nm, s) in names.items()}
        for nm in ASKED:
            v = lower.get(nm.lower())
            f.write(f"{nm}\t" + (f"{v:#x}\tclassinfo {hex(classinfo.get(v, 0))}\t{KIND.get(R[v]['cat'])}\t{R[v]['module']}\tsize {R[v]['size']:#x}\tfields {R[v]['nf']}" if v else 'no record with this name in this build') + '\n')
        for topic, keys in TOPICS.items():
            rows = []
            for v, (nm, s) in names.items():
                r = R[v]
                if r['cat'] not in (2, 3, 8):
                    continue
                w = camel_words(nm)
                if any(k in w or (len(k) >= 5 and k in nm.lower()) for k in keys):
                    rows.append((nm, v, r))
            f.write(f"\n# {topic}: {len(rows)}\n")
            for nm, v, r in sorted(rows, key=lambda x: (x[2]['cat'], x[0].lower())):
                f.write(f"{nm}\t{v:#x}\tclassinfo {hex(classinfo.get(v, 0))}\t{KIND.get(r['cat'])}\t{r['module']}\tsize {r['size']:#x}\tfields {r['nf']}\n")
    log('done')


def show(path, key):
    rows = [json.loads(l) for l in open(path, encoding='utf8')]
    byva = {r['va']: r for r in rows}
    byname = {r['name'].lower(): r for r in rows if r['name']}
    r = byva.get(key.lower()) or byname.get(key.lower())
    if not r:
        print(f"{key}: not in {path}")
        return
    seen = set()
    while r and r['va'] not in seen:
        seen.add(r['va'])
        print(f"{r['name'] or '?'}  record {r['va']}  classinfo {r['classinfo']}  {r['kind']}  module {r['module']}  size {r['size']}  hash {r['hash']}")
        fl = r['fields']
        if r['kind'] != 'Enum':
            fl = sorted(fl, key=lambda f: int(f['offset'], 16))
        for f in fl:
            where = f"+{f['offset']}" if 'offset' in f else f"= {f['value']}"
            print(f"   {where:>8}  {str(f['name'] or '?' + f['hash']):42s} {f.get('type') or ''}")
        p = r.get('parent')
        r = None
        if p:
            r = byname.get(p.lower()) or byva.get(p.lstrip('?'))


def make_interpreter(pe):
    """A tiny x86-64 interpreter for the per-enum name functions (value in ecx -> char* in rax)."""
    import capstone
    from capstone import x86 as X
    m = pe.m
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
    md.detail = True
    M32 = 0xffffffff
    M64 = (1 << 64) - 1
    cache = {}
    R64 = {}
    for r64, aliases in (('rax', ('rax', 'eax', 'ax', 'al')), ('rcx', ('rcx', 'ecx', 'cx', 'cl')), ('rdx', ('rdx', 'edx', 'dx', 'dl')),
                         ('rbx', ('rbx', 'ebx', 'bx', 'bl')), ('rsi', ('rsi', 'esi', 'si', 'sil')), ('rdi', ('rdi', 'edi', 'di', 'dil')),
                         ('r8', ('r8', 'r8d', 'r8w', 'r8b')), ('r9', ('r9', 'r9d', 'r9w', 'r9b')),
                         ('r10', ('r10', 'r10d', 'r10w', 'r10b')), ('r11', ('r11', 'r11d', 'r11w', 'r11b'))):
        for k, al in enumerate(aliases):
            R64[al] = (r64, (64, 32, 16, 8)[k])

    def ins_at(a):
        if a in cache:
            return cache[a]
        o = pe.va2off(a)
        if o is None:
            return None
        for i in md.disasm(bytes(m[o:o + 16]), a):
            cache[a] = i
            return i
        return None

    def run(fn, val, maxsteps=600):
        regs = {k: 0 for k in ('rax', 'rcx', 'rdx', 'rbx', 'rsi', 'rdi', 'r8', 'r9', 'r10', 'r11')}
        regs['rcx'] = val & M32
        flags = ('logic', 1, 0, 0, 32)
        pc = fn
        for _ in range(maxsteps):
            i = ins_at(pc)
            if i is None:
                return None
            mn = i.mnemonic
            ops = i.operands
            nxt = pc + i.size

            def rget(op):
                r, w = R64[i.reg_name(op.reg)]
                return regs[r] & ((1 << w) - 1), w

            def rset(op, v):
                r, w = R64[i.reg_name(op.reg)]
                if w == 32: regs[r] = v & M32
                elif w == 64: regs[r] = v & M64
                else: regs[r] = (regs[r] & ~((1 << w) - 1)) | (v & ((1 << w) - 1))

            def addr_of(op):
                mem = op.mem
                if mem.base == X.X86_REG_RIP: base = nxt
                else: base = regs[R64[i.reg_name(mem.base)][0]] if mem.base else 0
                idx = regs[R64[i.reg_name(mem.index)][0]] if mem.index else 0
                return (base + idx * mem.scale + mem.disp) & M64

            def get(op):
                if op.type == X.X86_OP_IMM: return op.imm & M64, op.size * 8
                if op.type == X.X86_OP_REG: return rget(op)
                ad = addr_of(op)
                o = pe.va2off(ad)
                if o is None: raise ValueError
                return int.from_bytes(m[o:o + op.size], 'little'), op.size * 8

            def cond(cc):
                k, r, x, y, w = flags
                top = 1 << (w - 1)
                mask = (1 << w) - 1
                zf = r == 0
                sf = bool(r & top)
                if k == 'sub': cf = x < y; of = bool(((x ^ y) & (x ^ r)) & top)
                elif k == 'add': cf = (x + y) > mask; of = bool((~(x ^ y) & (x ^ r)) & top)
                else: cf = False; of = False
                return {'e': zf, 'z': zf, 'ne': not zf, 'nz': not zf, 'a': not cf and not zf, 'ae': not cf, 'nb': not cf,
                        'b': cf, 'c': cf, 'be': cf or zf, 'g': not zf and sf == of, 'ge': sf == of, 'l': sf != of,
                        'le': zf or sf != of, 's': sf, 'ns': not sf}[cc]
            try:
                if mn == 'ret': return regs['rax']
                if mn == 'lea': rset(ops[0], addr_of(ops[1])); pc = nxt; continue
                if mn in ('mov', 'movzx'): v, w = get(ops[1]); rset(ops[0], v); pc = nxt; continue
                if mn in ('movsxd', 'movsx'):
                    v, w = get(ops[1])
                    if v >> (w - 1) & 1: v -= 1 << w
                    rset(ops[0], v & M64); pc = nxt; continue
                if mn in ('test', 'cmp', 'sub', 'add', 'and', 'xor', 'or', 'dec', 'inc'):
                    x, w = get(ops[0])
                    mask = (1 << w) - 1
                    y = get(ops[1])[0] & mask if len(ops) > 1 else 1
                    if mn == 'test': r = x & y; flags = ('logic', r, x, y, w)
                    elif mn == 'cmp': r = (x - y) & mask; flags = ('sub', r, x, y, w)
                    elif mn in ('sub', 'dec'): r = (x - y) & mask; rset(ops[0], r); flags = ('sub', r, x, y, w)
                    elif mn in ('add', 'inc'): r = (x + y) & mask; rset(ops[0], r); flags = ('add', r, x, y, w)
                    elif mn == 'and': r = x & y; rset(ops[0], r); flags = ('logic', r, x, y, w)
                    elif mn == 'or': r = x | y; rset(ops[0], r); flags = ('logic', r, x, y, w)
                    else: r = x ^ y; rset(ops[0], r); flags = ('logic', r, x, y, w)
                    pc = nxt; continue
                if mn.startswith('cmov'):
                    if cond(mn[4:]): v, w = get(ops[1]); rset(ops[0], v)
                    pc = nxt; continue
                if mn == 'jmp':
                    pc = ops[0].imm if ops[0].type == X.X86_OP_IMM else get(ops[0])[0]
                    continue
                if mn.startswith('j'):
                    pc = ops[0].imm if cond(mn[1:]) else nxt; continue
                if mn == 'nop': pc = nxt; continue
                return None
            except (ValueError, KeyError):
                return None
        return None
    return run


if __name__ == '__main__':
    main()
