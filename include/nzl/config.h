// nzl/config.h — build-dependent values, all gated in one place.
// Every value that depends on the game build lives here. Unknowns are
// kUnknown (0) and must be filled from a verified source or left gated:
// the overlay prints a visible message and skips the dependent feature
// instead of reading garbage.
//
// Offsets below were recovered from nzl_overlay.exe disassembly
// (see tools/OFFSETS.md for the per-offset source addresses).
#pragma once
#include <cstdint>

namespace nzl {

// ---- Transport (driver.sys + nzl_overlay.exe) ----
// Shared section size: header 0x454 + 64 KiB bulk buffer.
inline constexpr uint32_t kShmSize      = 0x10454;
inline constexpr uint32_t kShmDataOff   = 0x454;
inline constexpr uint32_t kShmBulkOff   = 0x54;
inline constexpr uint32_t kShmBulkMax   = 64;
inline constexpr uint32_t kShmBulkEntry = 16;
inline constexpr uint32_t kReadMax      = 0x10000;
inline constexpr uint32_t kScanMax      = 0x100;
inline constexpr uint32_t kCmdTimeoutMs = 2000;

// Registry / section names (driver publishes, overlay consumes).
inline constexpr const char* kRegPath     = "SYSTEM\\NaCoreFilter";
inline constexpr const char* kRegKeyMagic = "Key";   // REG_DWORD handshake
inline constexpr const char* kRegKeyShm   = "Shm";   // REG_SZ section suffix
inline constexpr const char* kShmPrefix   = "Global\\";

// ---- Game identity ----
inline constexpr const char* kGameExe    = "ROB RUN.exe";
inline constexpr const char* kGameDll    = "GameAssembly.dll";
inline constexpr int         kSteamAppId = 4262460;

// ---- Il2CppClass RVAs (GameAssembly.dll + RVA -> Il2CppClass*) ----
// Recovered from nzl_overlay.exe main (0x140006e2f..0x140006eac).
// Verify after a game update with tools/dump_klasses.py (see README).
inline constexpr uint64_t kKlassGame               = 0x81b7710;
inline constexpr uint64_t kKlassGameModel          = 0x81b86d8;
inline constexpr uint64_t kKlassBattleModel        = 0x82496e8;
inline constexpr uint64_t kKlassBattleEntities     = 0x8245928;
inline constexpr uint64_t kKlassWorldEntities      = 0x82295c8;
inline constexpr uint64_t kKlassBattleCamera       = 0x823c210;

// Il2CppClass layout used for validation (recovered):
//   klass+0x10 -> const char* name (63 bytes max, strcmp vs expected).
inline constexpr uint32_t kKlassNameOff = 0x10;

// ---- Chain field offsets (object + off -> field) ----
// Recovered from overlay offs[] table (rbp+0x20..) + resolver 0x140009b80.
inline constexpr uint32_t kOffGameGameModel        = 0xd8; // Game.GameModel
inline constexpr uint32_t kOffGameModelBattle      = 0x10; // GameModel._battleModel
inline constexpr uint32_t kOffBattleEntities       = 0x90; // BattleModel.BattleEntitiesModel
inline constexpr uint32_t kOffWorldEntities        = 0x60; // BattleEntitiesModel._worldEntitiesModel
inline constexpr uint32_t kOffBattleCharacters     = 0x18; // WorldEntitiesModel._battleCharacters
inline constexpr uint32_t kOffBattleCamera         = 0x358;// BattleModel.BattleCameraModel
// Scan-validation duplicate (Game+0xd0 also points at a GameModel in the
// original; kept for parity, not required for the resolver path).
inline constexpr uint32_t kOffGameGameModelAlt     = 0xd0;

// ---- Il2Cpp array layout (lists are read as arrays) ----
// Recovered from list reader 0x1400028d0: length at +0x18, data at +0x20.
inline constexpr uint32_t kArrLength = 0x18;
inline constexpr uint32_t kArrData   = 0x20;
inline constexpr uint32_t kArrMax    = 2048; // original clamps to 0x800

// ---- Character fields (BattleCharacter object) ----
// Recovered from collector 0x140004f00 + list reader 0x140002d20:
//   +0x10 Vec3 position (12 B, 0x140003080: lea rcx,[rax+0x10]),
//   +0x38 u32 team/role (bulk, ctx+0x3c -> offs[11]),
//   +0xf0 u8 dead (bulk, ctx+0x44 -> offs[13]).
// ---- rev17: layouts verified against the game's global-metadata.dat
// (Il2Cpp v39, tools/metadata_v39.py, tools/OFFSETS.md). Every constant
// below is a real field offset of a named class - not a probe guess.
inline constexpr uint32_t kOffEntData        = 0x40; // BattleCharacterModel.<Data>
inline constexpr uint32_t kOffEntConfig      = 0x48; // <Config>
inline constexpr uint32_t kOffEntPrivateM    = 0x10; // <PrivateModel>
inline constexpr uint32_t kOffDataCommon     = 0x10; // BattleCharacterData.<CommonData>
inline constexpr uint32_t kOffDataPrivate    = 0x18; // <PrivateData>
inline constexpr uint32_t kOffDataPublic     = 0x20; // <PublicData>
inline constexpr uint32_t kOffPrivDataHealth = 0x24; // BattleCharacterPrivateData.<Health>
inline constexpr uint32_t kOffCommonRole     = 0x10; // BattleCharacterCommonData.<Role> (enum)
inline constexpr uint32_t kOffCommonPos      = 0x14; // <Position> (Vector3, secondary pos)
inline constexpr uint32_t kOffCommonIsDead   = 0xa0; // <IsDead> (secondary)
inline constexpr uint32_t kOffPublicHasArmor = 0x30; // BattleCharacterPublicData.<HasArmor>
inline constexpr uint32_t kOffCfgMaxHealth   = 0x28; // BattleCharacterConfig.<MaxHealth>
inline constexpr uint32_t kOffCfgCritHealth  = 0x2c; // <CriticalHealth>
inline constexpr uint32_t kOffPrivMHealth    = 0x1b0; // <Health> -> HealthModel (secondary src)
inline constexpr uint32_t kOffPrivMArmor     = 0x178; // <Armor> (float durability)
inline constexpr uint32_t kOffHealthCur      = 0x10; // HealthModel._health
inline constexpr uint32_t kOffHealthDead     = 0x14; // HealthModel._isDead
inline constexpr uint32_t kOffHealthMax      = 0x18; // HealthModel._maxAmount

inline constexpr uint32_t kOffCharPos    = 0x10;
inline constexpr uint32_t kOffCharTeam   = 0x38;
inline constexpr uint32_t kOffCharDead   = 0xf0;
// Health/armor/bones sit behind a pointer field in the character
// (char + offs[12], read by 0x140002d20 phase 1). The exact hop was
// not unambiguously recovered, so these stay gated. Recipe:
// tools/OFFSETS.md. Set to verified offsets to enable HP/armor/skeleton.
inline constexpr uint32_t kOffCharStats  = 0; // UNKNOWN -> gated (ptr field)
inline constexpr uint32_t kOffCharHealth = 0; // UNKNOWN -> gated
inline constexpr uint32_t kOffCharArmor  = 0; // UNKNOWN -> gated
inline constexpr uint32_t kOffCharBoneHead = 0; // UNKNOWN -> gated
inline constexpr uint32_t kOffCharBoneChest = 0; // UNKNOWN -> gated
inline constexpr uint32_t kOffCharBonePelvis = 0; // UNKNOWN -> gated

// ---- Camera (BattleCameraModel) ----
// Recovered from main ESP loop (0x1400083af..0x14000854f):
//   +0x10 Vec3 position (12 B, offs[17]),
//   +0x2c Quaternion (16 B, 0x140008416: add rdx,0x2c),
//   +0x3c Vec3 right, +0x48 Vec3 up, +0x54 Vec3 forward (direct basis,
//   offs[18..20], used when basis_quat is off).
inline constexpr uint32_t kOffCamPos    = 0x10;
inline constexpr uint32_t kOffCamQuat   = 0x2c;
inline constexpr uint32_t kOffCamRight  = 0x3c;
inline constexpr uint32_t kOffCamUp     = 0x48;
inline constexpr uint32_t kOffCamFwd    = 0x54;

// ---- Loot / cars ----
// Loot list recovered from 0x140004210: the loot array is read from
// *(WorldEntitiesModel + 0x60) as an Il2Cpp array; each loot entry has
// its position at +0x38 (12 B, 0x140004690: lea rcx,[rax+0x38]) and a
// type/data pointer at +0xc0 (8 B). Cars list offset was not recovered.
inline constexpr uint32_t kOffLootListInWorld = 0x28; // WEM+0x28 -> loot array
// rev10: WEM+0x60 proved to be the CARS list (live harvest returned 17x
// CarModel; their audit string says "carsList+0x60"). LootItemModel sits
// at WEM+0x28 per their LootItemModel probe strings ("WEM+0x28,0x40").
inline constexpr uint32_t kOffLootPos         = 0x38; // loot entry +0x38 -> Vec3
inline constexpr uint32_t kOffLootType        = 0xc0; // loot entry +0xc0 -> u64 type/ptr
inline constexpr uint32_t kOffCarsList        = 0;    // UNKNOWN -> gated

// Sentinel for gated offsets.
inline constexpr uint32_t kUnknown = 0;

} // namespace nzl
