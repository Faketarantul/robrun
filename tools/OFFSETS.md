# Global-metadata extraction — VERIFIED offset tables (rev17)

Source: the game's **`global-metadata.dat`** (34,498,620 B, Il2Cpp **v39**), obtained from
`Faketarantul/robrun3.22` on GitHub (byte-identical to the Dropbox `/robrun/global-metadata.dat`).
Parser: `tools/metadata_v39.py` (v39 header, TYPEDEFS table t19 = 82 B/entry, FIELDS t11 =
12 B/entry, name pool t2). Layout engine: `0x10` object header + declaration order + natural
alignment, per-typeIndex consistent sizes. **All anchors validated (11/11 OK)** — Transform
X/Y/Z at 0x10/0x14/0x18, BattleCharacterModel fields at 0x10..0x58, `<IsDead>` at 0xf0,
BattleModel.BattleEntitiesModel at 0x90 / BattleCameraModel at 0x358 (both match the
reference binary's offset table exactly).

Anchor validation (runtime-confirmed offsets vs computed): **ALL OK**.

## Root chain (both metadata and reference binary agree)

```
GameAssembly static game singleton            (runtime-resolved, cached %TEMP%\nzl.chain)
  +0xd8 -> GameModel        (runtime slot; metadata label cosmetic)
  +0x10 -> BattleModel      (BattleModel)
  +0x90 -> BattleEntitiesModel
  +0x60 -> WorldEntitiesModel
  +0x18 -> Dictionary<EntityId, BattleCharacterModel> _battleCharacters
             entries array: stride 0x18 { i32 hashCode @+0 (>=0 live / -1 removed),
             i32 next @+4, key @+8, ptr value u64 @+0x10 }
  +0x358 (BattleModel) -> BattleCameraModel-object:
             Position vec3 @0x10, Orientation quat @0x1c, LookAtCameraOrientation quat @0x2c,
             Forward vec3 @0x3c, Right vec3 @0x48, Up vec3 @0x54   (= reference camera layout)
```

WEM lists (validated in test #10): `+0x28` loot items, `+0x60` cars, `+0x238` AirdropLootItems,
`+0x250` LootableObjectsContainers, `+0x280` MineZones.

## BattleCharacterModel (the ESP entity) — size 0x5a8 region

| field | class | offset | type | note |
|---|---|---|---|---|
| PrivateModel | BattleCharacterModel | +0x10 | ref | |
| Events | BattleCharacterModel | +0x18 | ref | EventModel |
| IsDead | BattleCharacterModel | **+0xf0** | bool | == reference `dead` offset ✓ |
| Data | BattleCharacterModel | **+0x40** | ref | BattleCharacterData |
| Config | BattleCharacterModel | **+0x48** | ref | BattleCharacterConfig |
| BodyIdModel | BattleCharacterModel | +0x50 | ref | |
| Transform | BattleCharacterModel | **+0x58** | ref | CharacterTransformModel |
| Position | CharacterTransformModel | **+0x10** | vec3 | == reference `pos` offset ✓ |
| X/Y/Z | CharacterTransformModel | 0x10/0x14/0x18 | float | |
| Rotation | CharacterTransformModel | +0x2c | quat | |

## BattleCharacterData — size 0x28

| field | offset | type |
|---|---|---|
| CommonData | **+0x10** | ref (BattleCharacterCommonData) |
| PrivateData | **+0x18** | ref (BattleCharacterPrivateData) |
| PublicData | **+0x20** | ref (BattleCharacterPublicData) |

## BattleCharacterCommonData — size 0x1a8

| field | offset | type | note |
|---|---|---|---|
| Role | **+0x10** | enum (int) | team/role id |
| Position | +0x14 | vec3 | secondary position |
| LookDirection | +0x20 | vec3 | |
| IsDead | +0xa0 | bool | secondary dead flag |
| VehicleEntityId | +0xa8 | int | |
| VehicleSeatSlot | +0xac | enum | |

## BattleCharacterPrivateData — size 0x198 (HP source!)

| field | offset | type | note |
|---|---|---|---|
| EquipSlotsDelays | +0x18 | ref | |
| EquipIntentionAfterEquipDelay | +0x20 | float | |
| **Health** | **+0x24** | 4 B | current HP (int or float — dual-interpretation in code) |
| DamageData | +0x30 | ref | |
| AimState | +0x70 | enum | |
| AimMode | +0x74 | enum | |
| SelectedQuickSlot | +0x80 | ref | |
| TargetAiming | +0xa8 | bool | |
| LastDamagerId | +0xa0 | long | |

## BattleCharacterPublicData — size 0x40

| field | offset | type |
|---|---|---|
| ShotPosition | +0x10 | vec3 |
| ShotDirection | +0x1c | vec3 |
| ShotWeapon | +0x28 | ref |
| **HasArmor** | **+0x30** | bool |
| VehicleType | +0x34 | enum |
| MeleeAttackSurfaceHit | +0x38 | enum |

## BattleCharacterConfig — size 0xb8

| field | offset | type |
|---|---|---|
| MaxHealth | **+0x28** | 4 B |
| CriticalHealth | **+0x2c** | 4 B |
| Tags | +0x68 | ref |
| VoiceSet | +0x70 | ref |
| SkeletonPreset | +0x8c | enum |
| HandsAnimationControllerType | +0x98 | enum |

## HealthModel (BattleCharacterPrivateModel.<Health> @ PrivateModel+0x1b0) — size 0x20

| field | offset | type |
|---|---|---|
| _health | +0x10 | 4 B | current |
| _isDead | +0x14 | bool |
| _maxAmount | +0x18 | 4 B | maximum |
| _criticalHealth | +0x1c | 4 B |

Other PrivateModel fields: `<Armor>` +0x178 (float durability), `<SelectedQuickSlot>` +0x190,
`<Magazine>` +0x198, `<Inventory>` +0x150, `<CameraModel>` +0x2b8,
`<CharacterController>` +0x2c0, `<Stamina>` +0x2d0.

## BattleModel — size 0x658 (201 fields)

| field | offset | note |
|---|---|---|
| BattleEntitiesModel | **+0x90** | chain ✓ (matches reference 0x90) |
| PlayerBattleModel | +0x4a0 | |
| WorldEntitiesModel | +0x518 | |
| BattleCameraModel | **+0x358** | chain ✓ (matches reference 0x358) |

## WorldEntitiesModel — size 0x8b8 (281 fields)

| field | offset | note |
|---|---|---|
| _battleCharacters | **+0x18** | Dictionary -> ESP entities ✓ |
| AliveCharactersContainer | +0x20 | |
| InteractableObjects | +0x28 | (reference loot list slot) |
| AirdropLootItems | +0x238 | |
| LootableObjectsContainers | +0x250 | |
| MineZones | +0x280 | |

## BattleCameraModel — size 0x68

Position +0x14, Orientation +0x20 (quat), LookAtCameraOrientation +0x30 (quat),
Forward +0x40, Right +0x4c, Up +0x58, DistanceToFollowTarget +0x64.
NOTE: the object the reference reads (pos @0x10 / basis @0x3c/0x48/0x54) is the
sibling view-class (fields `<Position>` @0x10, `<Orientation>` @0x1c,
`<LookAtCameraOrientation>` @0x2c, `<Forward>` @0x3c, `<Right>` @0x48) — both layouts
carry the same semantics; the runtime basis calibration picks the right mode.

## Type-size key (validated)

bool=1, char/byte=1, short/ushort=2, int/uint/float/enum=4, long/ulong/double=8,
Vector3=12, Quaternion=16, class/interface refs=8. Il2Cpp object header = 0x10.
Field name wrappers `<X>k__BackingField` == property backing field X.

## Reference-binary cross-check (all agree)

`nzl_overlay.exe` collector offsets: team+0x38(=Id)/name+0x58(=Transform!)/dead+0xf0 ✓,
pos+0x10 ✓, camera pos+0x10/basis+0x3c/+0x48/+0x54 ✓, chain GM+0x10/BM+0x90/BEM+0x60/WEM+0x18 ✓.

## Still open (low priority)

- ESP name string: `PlayerBattleData.<CopName>/<KillerName>` (string) exist; the exact
  nickname field in the per-entity chain not yet pinned (current code keeps the runtime
  string probe, which works).
- `GameModel` root class name: runtime slot 0xd8 confirmed by two independent chains; the
  metadata `GameModel` name is reused by a system class — cosmetic only.
- Skeleton bones: `SkeletonModel` (Data+0x30) has `Bones`, `BoneNames`, `Rig` — usable for
  real bone ESP later.
