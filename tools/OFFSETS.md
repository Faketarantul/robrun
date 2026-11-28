# Offset recipes (values in include/nzl/config.h)

Status after iteration 2. Provenance references are addresses in the
annotated disassembly of the original overlay (`/tmp/overlay_ann.txt`,
regenerate: see README "Recovery").

## Recovered (verified in original disassembly)

| Value | Offset | Source |
|---|---|---|
| Game.GameModel | `Game+0xd8` | resolver 0x140009b80, offs[1] |
| GameModel._battleModel | `+0x10` | offs[3] |
| BattleModel.BattleEntitiesModel | `+0x90` | offs[4] |
| BattleEntitiesModel._worldEntitiesModel | `+0x60` | offs[5] |
| WorldEntitiesModel._battleCharacters | `+0x18` | offs[7] |
| BattleModel.BattleCameraModel | `+0x358` | offs[6] |
| Il2Cpp array length/data | `+0x18` / `+0x20` | list reader 0x1400028d0 |
| BattleCharacter.position | `+0x10` Vec3 | collector 0x140002d20 stage 2 (0x140003080: `lea rcx,[rax+0x10]`) |
| BattleCharacter.team | `+0x38` u32 | bulk read, ctx+0x3c (offs[11]) |
| BattleCharacter.dead | `+0xf0` u8 | bulk read, ctx+0x44 (offs[13]) |
| BattleCameraModel.position | `+0x10` Vec3 | 0x140009240 reads (ctx+0x64 = offs[15..17] = 0x10/0x14/0x18 x,y,z) |
| BattleCameraModel.rotation | `+0x2c` Quaternion (16 B) | 0x140008416 `add rdx,0x2c` + basis builder 0x1400024f0 |
| BattleCameraModel right/up/fwd | `+0x3c/+0x48/+0x54` Vec3 | offs[19..21], direct basis (when `basis_quat=0`) |
| Loot array | `WorldEntitiesModel+0x60` | loot collector 0x140004210: `[ctx+0x90]+0x60` |
| Loot item position | `+0x38` Vec3 | 0x140004690 `lea rcx,[rax+0x38]` |
| Loot item type/ptr | `+0xc0` u64 | bulk read of 8 B at `item+0xc0` in 0x140004210 |

These are in `include/nzl/config.h` and used directly by the overlay.

## rev14 corroboration (offsets table @0x140006fc7)

The full offsets table init (`mov dword [rbp+0x20..0x70], IMM` in
`nzl_overlay.exe` main) confirms every value above: `0xd8, 0xd0, 0x10,
0x90, 0x60, 0x358, 0x18, 0x18, 0x20, 0x18, 0x38(team), 0x58(name),
0xf0(dead), 0x10(pos), 0x14, 0x18, 0x10, 0x3c/0x48/0x54 (cam basis)`.
Tests #7/#8 found 0 entities NOT because the offsets were wrong but
because discovery's `score_list` demanded resolvable IL2CPP class names
on the list entries and rejected the real list. rev14 adds a
reference-binary FIELD-signature fallback (team<64, dead<=1, pos vec3
or ptr at +0x10) so the known-layout list is accepted directly.

## Still gated (config.h = 0, feature skipped with a visible message)

### kOffCharStats / kOffCharHealth / kOffCharArmor — HP + armor ESP
The collector's phase 1 (0x140002d20) bulk-reads 16 B at
`char + offs[12]` (0x48) and `char + offs[13]` (0x54) — likely a stats
pointer and a name pointer. Health/armor live behind one more hop.
Recipe:
1. Dump `dump.cs` with Il2CppDumper (`tools/dump_klasses.py` prints
   field tables from script.json).
2. In `BattleCharacter`, find `health`/`maxHealth`/`armor` fields and
   note the owning object (e.g. `CharacterStats`).
3. Set `kOffCharStats` = pointer field on BattleCharacter,
   `kOffCharHealth`/`kOffCharArmor` = fields on the stats object.
4. Wire the reads in `read_entities()` (src/overlay/main.cpp): add bulk
   entries for the stats pointer, then a second pass for hp/armor.

### kOffCharBone* — skeleton ESP + real aim bones
Bone transforms are a Transform hierarchy (Il2Cpp does not expose them
as plain floats). Recipe:
1. In dump.cs find `BattleCharacter` bone/transform fields
   (`head`, `chest`, `pelvis`, or `Animator.GetBoneTransform`).
2. Either read the Transform matrix (Unity `Transform` internal:
   `TransformAccessArray` / `localToWorldMatrix` via
   `Transform + 0x10 -> TransformData -> 0x38`), or compute bones as
   fixed offsets from position (current approximation: head +1.75 m,
   chest +1.30 m, pelvis +0.95 m — see `bone_offset()`).
3. Fill `kOffCharBoneHead/Chest/Pelvis` and extend the skeleton draw.

### kOffCarsList — vehicles ESP
The loot collector 0x140004210 handles the loot array; cars are a
separate list off WorldEntitiesModel (the original had a Cars ESP
toggle). Recipe: dump.cs → `WorldEntitiesModel` fields → the
vehicle/car list; set `kOffCarsList` and mirror `read_loot()`.

### Loot type → category table + value
The 11 loot categories (Weapons..Other) need a mapping from the loot
type word (`item+0xc0`) to a category, and a value field for the Value
label. Recipe: dump.cs → the loot item class (`item+0xc0` points at a
type object or enum) → table of type ids; implement
`loot_category_of(type)` in src/overlay/main.cpp and set
`kOffLootValue` if there is a price field.

## Re-verifying after a game update
1. Re-run Il2CppDumper; diff klass RVAs + field offsets against this
   table (`tools/dump_klasses.py` automates the field dump).
2. If RVAs moved, update `kKlass*`; the kernel scan validates class
   names at runtime and refuses to attach on mismatch.
