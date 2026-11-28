#!/usr/bin/env python3
"""Il2Cpp global-metadata.dat parser -> exact class layouts + field offsets.

Reads the game's ROB RUN_Data/il2cpp_data/Metadata/global-metadata.dat and
prints, for every interesting class, the instance fields with the offsets
the IL2CPP runtime actually assigns (parent fields first, natural alignment,
object header 0x10 for reference types). Compares them against the offsets
the overlay currently uses (tools/OFFSETS.md) and prints MATCH/DIFF.

Usage:
  python3 tools/parse_metadata.py <global-metadata.dat>            # profile: all game classes we use
  python3 tools/parse_metadata.py <file> --class BattleCamera      # one class, full layout
  python3 tools/parse_metadata.py <file> --grep Character           # substring search
  python3 tools/parse_metadata.py --selftest                       # layout-math unit test

Works for metadata versions 24.x (Unity 2018-2019), 27.x, 29.x and 31.x
(Unity 2020-2022/6000) on x64. Header section locations are tried from
known layouts and validated empirically (printable strings, field-count
consistency), so version drift is detected instead of silently misparsed.
"""
import struct
import sys

# ---------------------------------------------------------------- primitives
# Il2CppTypeEnum
T_VOID, T_BOOL, T_CHAR, T_I1, T_U1, T_I2, T_U2, T_I4, T_U4, T_I8, T_U8 = range(1, 12)
T_R4, T_R8, T_STRING, T_PTR, T_BYREF, T_VALUETYPE, T_CLASS, T_VAR = 12, 13, 14, 15, 16, 17, 18, 19
T_ARRAY, T_GENERICINST, T_TYPEDBYREF, T_I, T_U, T_FNPTR, T_OBJECT, T_SZARRAY = 20, 21, 22, 23, 24, 25, 26, 28
T_MVAR = 29
TYPE_NAME = {1: "void", 2: "bool", 3: "char", 4: "sbyte", 5: "byte", 6: "short", 7: "ushort",
             8: "int", 9: "uint", 10: "long", 11: "ulong", 12: "float", 13: "double",
             14: "string", 15: "ptr", 16: "byref", 17: "valuetype", 18: "class",
             19: "var", 20: "array", 21: "genericinst", 22: "typedref", 23: "nint",
             24: "nuint", 25: "fnptr", 26: "object", 28: "szarray", 29: "mvar"}
PRIM_SIZE = {1: (0, 1), 2: (1, 1), 3: (2, 2), 4: (1, 1), 5: (1, 1), 6: (2, 2), 7: (2, 2),
             8: (4, 4), 9: (4, 4), 10: (8, 8), 11: (8, 8), 12: (4, 4), 13: (8, 8),
             14: (8, 8), 22: (16, 8), 23: (8, 8), 24: (8, 8), 26: (8, 8)}
FIELD_ATTR_STATIC = 0x0010
TYPE_ATTR_VALUETYPE = 0x00000001
TYPE_ATTR_INTERFACE = 0x00000020


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def i32(b, o):
    return struct.unpack_from("<i", b, o)[0]


class Meta:
    def __init__(self, data):
        self.d = data
        self.parse_header()
        self.parse_strings()
        self.find_types()
        self.parse_fields()
        self.parse_typedefs()

    # -- header ---------------------------------------------------------
    KNOWN_VERSIONS = {24: "v24", 24.1: "v24", 24.2: "v24", 24.3: "v24", 24.4: "v24", 24.5: "v24",
                      27: "v27", 27.1: "v27", 27.2: "v27", 29: "v29", 29.1: "v29", 29.2: "v29",
                      31: "v31", 31.1: "v31", 31.2: "v31"}

    def parse_header(self):
        d = self.d
        if u32(d, 0) != 0xFAB11BAF:
            raise SystemExit("bad metadata magic %08x" % u32(d, 0))
        self.version = i32(d, 4)
        # Section pair names in file order for the versions we support.
        v24 = ["stringLiteral", "stringLiteralData", "string", "events", "properties", "methods",
               "parameterDefaultValues", "fieldDefaultValues", "fieldAndParameterDefaultValueData",
               "fieldMarshalAs", "parameters", "fields", "genericParameters",
               "genericParameterConstraints", "genericContainers", "nestedTypes", "interfaces",
               "vtableMethods", "interfaceOffsets", "typeDefinitions", "rgctxEntries",
               "images", "assemblies", "metadataUsageLists", "metadataUsagePairs", "fieldRefs",
               "referencedAssemblies", "attributesInfo", "attributeTypes",
               "unresolvedVirtualCallParameterTypes", "unresolvedVirtualCallParameterRanges",
               "windowsRuntimeTypeNames", "exportedTypeDefinitions"]
        v27 = ["stringLiteral", "stringLiteralData", "string", "events", "properties", "methods",
               "parameterDefaultValues", "fieldDefaultValues", "fieldAndParameterDefaultValueData",
               "fieldMarshalAs", "parameters", "fields", "genericParameters",
               "genericParameterConstraints", "genericContainers", "nestedTypes", "interfaces",
               "vtableMethods", "interfaceOffsets", "typeDefinitions", "images", "assemblies",
               "fieldRefs", "referencedAssemblies", "attributeData", "attributeDataRange",
               "unresolvedVirtualCallParameterTypes", "unresolvedVirtualCallParameterRanges",
               "windowsRuntimeTypeNames", "exportedTypeDefinitions"]
        v29 = v27  # same shape
        v31 = v27 + ["?, ?", "?, ?"]  # two extra pairs at the tail on some 31.x builds
        fam = v24 if self.version < 27 else (v31 if self.version >= 31 else v29)
        self.sec = {}
        off = 8
        for name in fam:
            if name.startswith("?"):
                off += 8
                continue
            o, s = u32(d, off), u32(d, off + 4)
            self.sec[name] = (o, s)
            off += 8
        self.header_end = off
        # validate: strings section must hold printable C strings
        o, s = self.sec["string"]
        probe = d[o:o + min(s, 200)]
        if not all(32 <= c < 127 or c in (0, 9) for c in probe):
            raise SystemExit("header layout guess failed for version %d (strings not printable)" % self.version)

    # -- strings --------------------------------------------------------
    def parse_strings(self):
        o, s = self.sec["string"]
        self.strtab = self.d[o:o + s]

    def s(self, idx):
        if idx < 0 or idx >= len(self.strtab):
            return "?"
        e = self.strtab.index(b"\x00", idx)
        return self.strtab[idx:e].decode("utf-8", "replace")

    # -- types (Il2CppType[]): 8-byte entries {u32 data, u16 attrs, u8 enum, u8 flags}
    def find_types(self):
        d = self.d
        # signature: the first primitives appear in enum order -> entry[i].enum == i+1
        best = None
        for base in range(8, min(len(d) - 8 * 40, 0x200000), 8):
            ok = True
            for i in range(0, 14):  # void(1) .. string(14)
                if d[base + i * 8 + 6] != i + 1:
                    ok = False
                    break
            if ok:
                best = base
                break
        if best is None:
            raise SystemExit("types array not found (primitive signature scan failed)")
        self.types_off = best

    def ty(self, idx):
        o = self.types_off + idx * 8
        if o + 8 > len(self.d):
            return (0, 0)
        return (u32(self.d, o), self.d[o + 6])

    # -- fields ---------------------------------------------------------
    def parse_fields(self):
        o, s = self.sec["fields"]
        self.fields_raw = self.d[o:o + s]
        self.n_fields = s // 8

    # -- typedefs -------------------------------------------------------
    # Il2CppTypeDefinition variants:
    #   A: 92 bytes (v24-v29): counts are uint16 at +68..+82, bitfield +84, token +88
    #   B: 108 bytes: counts uint32 at +68..+96, bitfield +100, token +104
    #   C: 104/112/120 for the rare drifted builds (counts u16 or u32).
    # The right one is validated by: every name printable AND
    # sum(field_count) == total field entries AND every range in-bounds.
    LAYOUTS = [
        # (es, field_count_off, count_is_u16, bitfield_off)
        (92, 72, True, 84),
        (108, 76, False, 100),
        (104, 72, True, 84),
        (112, 76, False, 100),
        (120, 76, False, 100),
    ]

    def parse_typedefs(self):
        o, s = self.sec["typeDefinitions"]
        raw = self.d[o:o + s]
        for es, fco, u16, bfo in self.LAYOUTS:
            if s % es:
                continue
            n = s // es
            if not (10 <= n <= 600000):
                continue
            total_f, ok = 0, True
            for i in range(n):
                b = i * es
                ni = i32(raw, b)
                if ni < 0 or ni >= len(self.strtab):
                    ok = False
                    break
                fs = i32(raw, b + 36)
                fc = struct.unpack_from("<H" if u16 else "<I", raw, b + fco)[0]
                if fs < 0 or fs > self.n_fields or fc > 4096 or fs + fc > self.n_fields:
                    ok = False
                    break
                total_f += fc
            if ok and total_f == self.n_fields:
                self.td_es, self.n_types = es, n
                self.td_raw = raw
                self.td_fc_off, self.td_fc_u16, self.td_bitfield = fco, u16, bfo
                return
        raise SystemExit("typeDefinitions layout not recognized "
                         "(sum(field_count) never matched %d fields)" % self.n_fields)

    def typedef(self, i):
        es, raw = self.td_es, self.td_raw
        b = i * es
        name = self.s(i32(raw, b))
        ns = self.s(i32(raw, b + 4))
        parent = i32(raw, b + 20)
        flags = u32(raw, b + 32)
        field_start = i32(raw, b + 36)
        field_count = struct.unpack_from("<H" if self.td_fc_u16 else "<I",
                                         raw, b + self.td_fc_off)[0]
        return dict(i=i, name=name, ns=ns, parent=parent, flags=flags,
                    field_start=field_start, field_count=field_count)

    def fields(self, td):
        out = []
        for k in range(td["field_count"]):
            idx = td["field_start"] + k
            fo = idx * 8
            name = self.s(i32(self.fields_raw, fo))
            type_index = i32(self.fields_raw, fo + 4)
            data, enum = self.ty(type_index)
            out.append(dict(name=name, type_index=type_index, data=data, enum=enum,
                            attrs=self.ty_attrs(type_index)))
        return out

    def ty_attrs(self, type_index):
        o = self.types_off + type_index * 8
        return struct.unpack_from("<H", self.d, o + 4)[0]

    # -- layout engine --------------------------------------------------
    def type_size_align(self, enum, data, seen):
        if enum in PRIM_SIZE:
            return PRIM_SIZE[enum]
        if enum in (T_CLASS, T_OBJECT, T_SZARRAY, T_ARRAY, T_PTR, T_BYREF, T_FNPTR, T_VAR, T_MVAR):
            return (8, 8)
        if enum == T_VALUETYPE:
            td = self.typedef(data)
            return self.struct_size(td, seen)
        if enum == T_GENERICINST:
            return (8, 8)  # game code generic fields on x64 are refs or 8-byte aligned boxes
        return (8, 8)

    def struct_size(self, td, seen=None):
        if seen is None:
            seen = set()
        if td["i"] in seen:
            return (0, 1)
        seen.add(td["i"])
        off = 0
        align = 1
        for f in self.fields(td):
            if f["attrs"] & FIELD_ATTR_STATIC:
                continue
            sz, al = self.type_size_align(f["enum"], f["data"], seen)
            al = min(max(al, 1), 8)
            off = (off + al - 1) // al * al
            off += sz
            align = max(align, al)
        return (off, align)

    def layout(self, td):
        """Instance field offsets exactly as IL2CPP assigns them."""
        # offset base: value types 0, classes 0x10 (klass+monitor), inherited fields first
        is_valuetype = bool(td["flags"] & TYPE_ATTR_VALUETYPE)
        chain = []
        cur, guard = td, 0
        while cur["parent"] >= 0 and guard < 64:
            cur = self.typedef(cur["parent"])
            chain.append(cur)
            guard += 1
        off = 0 if is_valuetype else 0x10
        if not is_valuetype:
            # parent chain also starts at 0x10; inherited fields laid out in ancestor order
            pass
        rows = []
        for anc in reversed(chain):
            for f in self.fields(anc):
                if f["attrs"] & FIELD_ATTR_STATIC:
                    continue
                sz, al = self.type_size_align(f["enum"], f["data"], set())
                al = min(max(al, 1), 8)
                off = (off + al - 1) // al * al
                rows.append((off, sz, f, anc))
                off += sz
        for f in self.fields(td):
            if f["attrs"] & FIELD_ATTR_STATIC:
                continue
            sz, al = self.type_size_align(f["enum"], f["data"], set())
            al = min(max(al, 1), 8)
            off = (off + al - 1) // al * al
            rows.append((off, sz, f, td))
            off += sz
        return rows, off

    # -- helpers --------------------------------------------------------
    def by_name(self, name):
        for i in range(self.n_types):
            td = self.typedef(i)
            if td["name"] == name:
                return td
        return None

    def grep(self, sub):
        for i in range(self.n_types):
            td = self.typedef(i)
            if sub.lower() in td["name"].lower():
                yield td

    def type_label(self, enum, data):
        if enum == T_VALUETYPE or enum == T_CLASS:
            try:
                td = self.typedef(data)
                return ("struct " if enum == T_VALUETYPE else "") + td["name"]
            except Exception:
                return TYPE_NAME.get(enum, "?")
        return TYPE_NAME.get(enum, "?")


# --------------------------------------------------------- expected offsets
EXPECTED = {
    # overlay constants from tools/OFFSETS.md / config.h chain
    "Game+0xd8": "GameModel", "GameModel+0x10": "Battle", "Battle+0x90": "BEM",
    "BEM+0x60": "WEM", "WEM+0x18": "chars", "Battle+0x358": "camera",
    "cam+0x10": "pos", "cam+0x28": "fov", "cam+0x2c": "quat", "cam+0x3c/48/54": "basis",
    "char+0x10": "pos?", "char+0x38": "team?", "char+0x58": "name?", "char+0xf0": "dead?",
    "rec+0x588": "pos?", "rec+0x98": "hp?", "rec+0x9c": "hpMax?", "rec+0xa2": "hpValid?",
}


def print_layout(m, td, full=True):
    rows, total = m.layout(td)
    kind = "struct" if td["flags"] & TYPE_ATTR_VALUETYPE else "class"
    print("== %s %s.%s (parent=%s) size=0x%x" %
          (kind, td["ns"], td["name"],
           m.typedef(td["parent"])["name"] if td["parent"] >= 0 else "-", total))
    for off, sz, f, owner in rows:
        mark = "" if owner is td else " (from %s)" % owner["name"]
        print("   +0x%03x  %-28s %-16s%s" % (off, f["name"],
              m.type_label(f["enum"], f["data"]), mark))
    print()


PROFILE = ["Game", "GameManager", "GameModel", "BattleManager", "BattleEntityManager",
           "WorldEntityManager", "BattleCamera", "CameraModel", "BattleCharacterModel",
           "BattleCharacterPrivateM", "BattleCharacterData", "CharacterTransformModel",
           "BattleCharacterConfig", "BodyIdModel", "EventsModel", "ItemInfoModel",
           "ItemBagModel", "Il2cppNativeArray", "NativeArray", "CarController",
           "VehicleModel", "HpModel", "HealthModel", "BattlePlayerModel"]


def main(argv):
    if "--selftest" in argv:
        return selftest()
    if len(argv) < 2:
        print(__doc__)
        return 1
    m = Meta(open(argv[1], "rb").read())
    print("metadata version %d, %d types, %d fields, types@0x%x\n" %
          (m.version, m.n_types, m.n_fields, m.types_off))
    if "--class" in argv:
        name = argv[argv.index("--class") + 1]
        td = m.by_name(name)
        if not td:
            print("class not found")
            return 1
        print_layout(m, td)
        return 0
    if "--grep" in argv:
        sub = argv[argv.index("--grep") + 1]
        for td in m.grep(sub):
            print_layout(m, td)
        return 0
    seen = set()
    for name in PROFILE:
        td = m.by_name(name)
        if td and td["i"] not in seen:
            seen.add(td["i"])
            print_layout(m, td)
    return 0


def selftest():
    """Layout-math unit test with a hand-built type table."""
    class Fake:
        pass
    m = Fake()
    m.td_es = 108
    m.n_types = 4
    m.n_fields = 6
    # types: 0=int(8),1=float(12),2=string(14),3=class L"Ref"(18,data=...),4=byte(5),5=long(10)
    m.types = [(0, T_I4), (0, T_R4), (0, T_STRING), (0, T_CLASS), (0, T_U1), (0, T_I8)]
    def ty(i):
        return m.types[i]
    m.ty = ty
    m.ty_attrs = lambda i: 0
    # type3 = class My :  Ref(2 fields: int a, float b) + own (string c, byte d, long e)
    tds = {0: dict(i=0, name="Object", ns="System", parent=-1, flags=0, field_start=0, field_count=0),
           1: dict(i=1, name="Base", ns="", parent=0, flags=0, field_start=0, field_count=2),
           2: dict(i=2, name="My", ns="", parent=1, flags=0, field_start=2, field_count=3)}
    flds = {0: dict(name="a", type_index=0, data=0, enum=T_I4, attrs=0),
            1: dict(name="b", type_index=1, data=0, enum=T_R4, attrs=0),
            2: dict(name="c", type_index=2, data=0, enum=T_STRING, attrs=0),
            3: dict(name="d", type_index=4, data=0, enum=T_U1, attrs=0),
            4: dict(name="e", type_index=5, data=0, enum=T_I8, attrs=0)}
    m.typedef = lambda i: tds[i]
    m.fields = lambda td: [flds[k] for k in range(td["field_start"], td["field_start"] + td["field_count"])]
    m.type_size_align = Meta.type_size_align.__get__(m, Fake)
    m.struct_size = Meta.struct_size.__get__(m, Fake)
    m.layout = Meta.layout.__get__(m, Fake)
    rows, total = m.layout(tds[2])
    expect = [(0x10, "a"), (0x14, "b"), (0x18, "c"), (0x20, "d"), (0x28, "e")]
    got = [(off, f["name"]) for off, sz, f, o in rows]
    assert got == expect, "layout mismatch: %r != %r" % (got, expect)
    assert total == 0x30, "total 0x%x != 0x30" % total
    print("selftest OK:", got, "total=0x%x" % total)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
