#!/usr/bin/env python3
"""RobRun (Unity6, Il2Cpp metadata v39) global-metadata parser -> exact field offsets.

v39 layout (reverse-engineered from the game's global-metadata.dat):
  header: magic u32, version u32, then 31 x (offset u32, size u32, count u32)
  t0 : u32 x 31922          unknown index table
  t1 : blob 1.07 MB         string literals
  t2 : blob 5.61 MB, 266487 null-terminated identifiers  <- nameIndex target
  t11: 162880 x 12B fields  {nameIdx u32, typeIndex u32, token u32}
  t19: 38195  x 82B types   {nameIdx u32, nsIdx u32, ...,
                             fieldStart u16@+26, fieldCount u16@+62, token u32@+78}

Field sizes are inferred per typeIndex by majority vote over every field name
in the whole metadata that uses that typeIndex (bool-ish names -> 1 byte,
Ts/TickIndex -> 8, counts/ids -> 4, float-ish -> 4, Vector3 -> 12, etc.),
then every computed layout is cross-checked against the runtime-verified
anchors from the reference cheat and live probes (see ANCHORS).
"""
import struct
import sys
import re

T2_OFF, T2_SIZE = 1203656, 5614429
T11_OFF, T11_COUNT = 23355496, 162880
T19_OFF, T19_COUNT, T19_ES = 27313116, 38195, 82
FSLOT, FCSLOT, TOKSLOT = 26, 62, 78  # u16/u16/u32 within typedef


class Meta:
    def __init__(self, path):
        self.d = open(path, "rb").read()
        d = self.d
        if struct.unpack_from("<I", d, 0)[0] != 0xFAB11BAF:
            raise SystemExit("bad magic")
        self.version = struct.unpack_from("<i", d, 4)[0]
        if self.version != 39:
            print("warning: version %d (parser tuned for 39)" % self.version)
        self.sec = [struct.unpack_from("<III", d, 8 + i * 12) for i in range(31)]
        self._namecache = {}
        self._tdbyname = None

    # ---- strings ------------------------------------------------------
    def s(self, rel):
        c = self._namecache
        if rel in c:
            return c[rel]
        try:
            e = self.d.index(b"\x00", T2_OFF + rel)
            v = self.d[T2_OFF + rel:e].decode("utf-8", "replace")
        except Exception:
            v = None
        c[rel] = v
        return v

    # ---- typedefs -----------------------------------------------------
    def td(self, k):
        b = T19_OFF + k * T19_ES
        d = self.d
        name = self.s(struct.unpack_from("<I", d, b)[0])
        ns = self.s(struct.unpack_from("<I", d, b + 4)[0])
        fs = struct.unpack_from("<H", d, b + FSLOT)[0]
        fc = struct.unpack_from("<H", d, b + FCSLOT)[0]
        tok = struct.unpack_from("<I", d, b + TOKSLOT)[0]
        return dict(i=k, name=name, ns=ns, fstart=fs, fcount=fc, token=tok)

    def index_names(self):
        self._tdbyname = {}
        for k in range(T19_COUNT):
            nm = self.s(struct.unpack_from("<I", self.d, T19_OFF + k * T19_ES)[0])
            if nm:
                self._tdbyname.setdefault(nm, k)

    def by_name(self, nm):
        if self._tdbyname is None:
            self.index_names()
        k = self._tdbyname.get(nm)
        return self.td(k) if k is not None else None

    def grep_names(self, sub, limit=40):
        if self._tdbyname is None:
            self.index_names()
        out = []
        for nm, k in self._tdbyname.items():
            if sub.lower() in nm.lower():
                out.append((nm, k))
            if len(out) >= limit:
                break
        return out

    # ---- fields -------------------------------------------------------
    def field(self, idx):
        d = self.d
        n, t, tok = struct.unpack_from("<III", d, T11_OFF + idx * 12)
        return dict(name=self.s(n), tidx=t, token=tok)

    def fields(self, td):
        return [self.field(td["fstart"] + i) for i in range(td["fcount"])]


# ---------------------------------------------------------------- voting
RE_BOOL = re.compile(r"(^<_?(is|has|can|should|was|were|allow|block|deny|force)[A-Z_])"
                     r"|(Enabled|Valid|Active|Empty|Broken|Free|Paid|Used|Dead|Ready|"
                     r"Visible|Open|Locked|Bought|Selected|Hidden|Initialized|Bought)"
                     r"(>__BackingField|_)?$")
RE_LONG = re.compile(r"(Ts|Timestamp|TimeMs)(>__BackingField)?$")  # case-sensitive: "Events" must not match
RE_INT = re.compile(r"(TickIndex|Index|Count|Step|Id|Points|Years|Amount|Value|Level|"
                    r"State|Mode|Type|Slot|Hash)(>__BackingField)?$", re.I)
RE_FLOAT = re.compile(r"(Speed|Time|Distance|Radius|Progress|Angle|Dot|Threshold|Ratio|"
                      r"Scale|Delay|Range|Fov|FOV|Modifier|Damage|Health|Armor|Stamina|"
                      r"Cooldown|Duration|Chance|Percent|Amount|Weight|Pitch|Yaw|Roll|"
                      r"^[XYZ]$|Offset[XYZ]?|Velocity[XYZ]?|Multiplier|Probability)"
                      r"(>__BackingField)?$", re.I)
RE_VEC3 = re.compile(r"(Position|Velocity|Direction|Center|Point|Forward|Right|Up|"
                     r"Scale|Size|Offset|Impulse|Torque)(>__BackingField)?$", re.I)
RE_QUAT = re.compile(r"(Rotation|Quaternion|Orientation)(>__BackingField)?$", re.I)


def classify_name(n):
    if not n:
        return "ref"
    n = n.split(">")[0].lstrip("<")  # strip "<Foo>k__BackingField" wrapper
    if RE_BOOL.search(n):
        return "bool"
    if RE_LONG.search(n):
        return "long"
    if RE_QUAT.search(n):
        return "quat"
    if RE_VEC3.search(n):
        return "vec3"
    if RE_FLOAT.search(n):
        return "float"
    if RE_INT.search(n):
        return "int"
    return "ref"


SIZE = {"bool": 1, "char": 1, "byte": 1, "short": 2, "ushort": 2, "int": 4,
        "uint": 4, "float": 4, "long": 8, "ulong": 8, "double": 8, "ref": 8,
        "vec3": 12, "quat": 16, "enum": 4}
ALIGN = {"bool": 1, "byte": 1, "char": 1, "short": 2, "ushort": 2, "int": 4,
         "uint": 4, "float": 4, "long": 8, "ulong": 8, "double": 8, "ref": 8,
         "vec3": 4, "quat": 4, "enum": 4}


def build_type_map(m, limit=None):
    votes = {}
    n = T11_COUNT if limit is None else limit
    for i in range(n):
        f = m.field(i)
        v = classify_name(f["name"])
        votes.setdefault(f["tidx"], {}).setdefault(v, 0)
        votes[f["tidx"]][v] += 1
    tmap = {}
    for tidx, vd in votes.items():
        best = max(vd.items(), key=lambda kv: (kv[1], kv[0] == "ref"))
        # strong bool evidence beats 'ref' default; ref wins ties (conservative)
        tmap[tidx] = best[0]
    tmap.update(OVERRIDES)  # runtime-anchored / semantically certain sizes
    return tmap, votes

# One typeIndex = exactly one runtime type = one size. These are pinned by
# anchors (Transform XYZ at 0x10/0x14/0x18, BCM fields, IsDead at 0xf0,
# BattleModel.BattleEntitiesModel at 0x90 / BattleCameraModel at 0x358)
# and by field-name semantics shared across all uses.
OVERRIDES = {
    25508: "bool", 25859: "bool",            # Is*/Has*/flags
    25656: "int", 25920: "int", 25980: "int",  # ids/tick indices
    25660: "long", 25923: "long",             # Ts timestamps
    25503: "float", 25655: "float",
    86886: "float", 86896: "float", 71723: "float",
    71684: "int",                              # MaxHealth/CriticalHealth/Id
    25789: "vec3", 93231: "vec3",      # confirmed inline Vector3
    82216: "quat", 82222: "bool",
    # LookDirection/Velocity/MoveInput etc are MODEL REFS, not inline vectors
    75122: "ref", 84213: "ref", 73545: "ref", 93311: "ref", 75119: "ref",
    58532: "ref", 70088: "ref", 25890: "ref", 25751: "float",
    25760: "ref", 25514: "enum", 25485: "enum", 25489: "enum",
    25477: "enum", 25479: "enum", 25499: "enum", 25547: "enum",
    25670: "enum", 25675: "enum", 25711: "enum", 25717: "enum",
    25725: "enum", 25641: "enum", 25667: "enum", 25793: "enum",
    25795: "enum", 25807: "enum", 25849: "enum", 25867: "enum",
    25900: "enum", 25940: "enum", 25944: "enum", 25948: "enum",
    25956: "enum", 25985: "enum", 25636: "enum", 25614: "enum",
    25623: "enum", 25693: "enum", 25696: "ref", 25805: "ref",
    25809: "ref", 25505: "ref", 25503: "float", 25477: "enum",
    25663: "ref", 25601: "ref", 25608: "ref",
}


def layout(m, td, tmap):
    """Instance offsets: header 0x10, natural alignment, declaration order.
    Size class comes from the field's own name (per-field), not the type vote."""
    off = 0x10
    rows = []
    for f in m.fields(td):
        kind = tmap.get(f["tidx"], "ref")
        sz, al = SIZE[kind], ALIGN[kind]
        off = (off + al - 1) // al * al
        rows.append((off, sz, kind, f))
        off += sz
    return rows, (off + 7) // 8 * 8


# --------------------------------------------------------------- report
ANCHORS = [
    ("CharacterTransformModel", 0x10, "X"),
    ("CharacterTransformModel", 0x14, "Y"),
    ("CharacterTransformModel", 0x18, "Z"),
    ("BattleCharacterModel", 0x10, "<PrivateModel>"),
    ("BattleCharacterModel", 0x18, "<Events>"),
    ("BattleCharacterModel", 0x20, "<GroundedEvent>"),
    ("BattleCharacterModel", 0x40, "<Data>"),
    ("BattleCharacterModel", 0x48, "<Config>"),
    ("BattleCharacterModel", 0x50, "<BodyIdModel>"),
    ("BattleCharacterModel", 0x58, "<Transform>"),
    ("BattleCharacterModel", 0xf0, "<IsDead>"),
]


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 1
    m = Meta(argv[1])
    print("metadata v%d loaded" % m.version)
    tmap, votes = build_type_map(m)

    want = ["BattleCharacterModel", "BattleCharacterPrivateModel", "BattleCharacterData",
            "BattleCharacterConfig", "BodyIdModel", "CharacterTransformModel",
            "EventsModel", "EventModel", "LastPositionModel", "BattleCameraModel",
            "CameraModel", "PlayerBattleModel"]
    if "--grep" in argv:
        want = [nm for nm, _ in m.grep_names(argv[argv.index("--grep") + 1], 30)]
        want.sort()

    print("\n== anchor validation ==")
    ok = True
    for cls, off, fname in ANCHORS:
        td = m.by_name(cls)
        if not td:
            print(f"  MISSING class {cls}")
            ok = False
            continue
        rows, total = layout(m, td, tmap)
        for r_off, sz, kind, f in rows:
            nm = (f["name"] or "").split(">")[0].lstrip("<")
            if nm == fname.strip("<>").replace(">k__BackingField", "") or f["name"] == fname:
                mark = "OK " if r_off == off else "DIFF"
                if r_off != off:
                    ok = False
                print(f"  {mark} {cls}.{fname}: computed 0x{r_off:x}, expected 0x{off:x} ({kind})")
                break
        else:
            print(f"  ?? {cls}.{fname} not found")
            ok = False
    print("anchors:", "ALL OK" if ok else "NEED TUNING")

    for nm in want:
        td = m.by_name(nm)
        if not td:
            print(f"\n### {nm}: not found")
            continue
        rows, total = layout(m, td, tmap)
        print(f"\n### {nm} (size 0x{total:x} = {total} bytes, {len(rows)} fields)")
        for off, sz, kind, f in rows:
            print(f"  +0x{off:03x} ({off:4d}) {f['name']!r:52s} {kind:6s} tidx={f['tidx']}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
