// main.cpp — NZL Studio overlay v2 (ROB RUN).
//
// Iteration 2: full per-frame game reading (ESP never depends on hovering
// a player), functional ESP/loot/radar/tracers/aim, humanized smooth aim,
// reference-style menu (menu.h), and driver self-unload on exit (cmd 10):
// closing the overlay window unloads the kernel transport — no reboot
// needed to test again.
#include "nzl/config.h"
#include "nzl/memory.h"
#include "nzl/math3d.h"
#include "nzl/settings.h"
#include "nzl/items.h"
#include "menu.h"
#include <windows.h>
#include <mmsystem.h>
#include <tlhelp32.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>
#include <array>

using namespace nzl;

// From memory.cpp (nzl namespace).
namespace nzl {
uint64_t find_game_assembly(IMemory& mem, uint32_t pid);
bool validate_klass(IMemory& mem, uint32_t pid, uint64_t ga, uint64_t rva, const char* name);
}

// ---------------------------------------------------------------- globals
static Menu g_menu;
static Settings g_settings;
static IMemory* g_mem = nullptr;

// ---- persistent log (rev11): every diagnostic line goes to the console
// AND to nzl_log.txt next to the exe (%TEMP% fallback), timestamped and
// flushed immediately so a crash still leaves a usable trail.
static FILE* g_log = nullptr;
static wchar_t g_logPath[MAX_PATH] = {};
static CRITICAL_SECTION g_logCs;
static bool g_logReady = false;
static void log_open() {
  GetModuleFileNameW(nullptr, g_logPath, MAX_PATH);
  wchar_t* slash = wcsrchr(g_logPath, L'\\');
  if (slash) *(slash + 1) = 0;
  swprintf_s(g_logPath + wcslen(g_logPath), MAX_PATH - wcslen(g_logPath),
             L"nzl_log.txt");
  _wfopen_s(&g_log, g_logPath, L"w");
  if (!g_log) {
    wchar_t tmp[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmp);
    swprintf_s(g_logPath, MAX_PATH, L"%snzl_log.txt", tmp);
    _wfopen_s(&g_log, g_logPath, L"w");
  }
  InitializeCriticalSection(&g_logCs);
  g_logReady = true;
  if (g_log) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    std::fprintf(g_log,
                 "==== NZL overlay log %04d-%02d-%02d %02d:%02d:%02d ====\n",
                 st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::fflush(g_log);
  }
}
static void nlog(const char* fmt, ...) {
  char buf[1200];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
  va_end(ap);
  SYSTEMTIME st;
  GetLocalTime(&st);
  char line[1300];
  std::snprintf(line, sizeof(line) - 1, "[%02d:%02d:%02d.%03d] %s",
                st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, buf);
  if (g_logReady) EnterCriticalSection(&g_logCs);
  std::fputs(line, stdout);
  std::fflush(stdout);
  if (g_log) {
    std::fputs(line, g_log);
    std::fflush(g_log);
  }
  if (g_logReady) LeaveCriticalSection(&g_logCs);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_LBUTTONDOWN:
      if (g_menu.open) {
        g_menu.handle_click((int)(short)LOWORD(l), (int)(short)HIWORD(l), g_settings);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
      }
      break;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(h, m, w, l);
}

// rev16: cache the Game instance address across overlay restarts - the
// kernel heap scan takes ~40 s and the pointer rarely changes while the
// game session lives.
static uint64_t read_game_cache() {
  WCHAR tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  WCHAR p[MAX_PATH + 16];
  swprintf_s(p, MAX_PATH + 16, L"%snzl.chain", tmp);
  FILE* f = _wfopen(p, L"r");
  if (!f) return 0;
  unsigned long long g = 0;
  int ok = fwscanf(f, L"%llx", &g) == 1;
  fclose(f);
  return ok ? (uint64_t)g : 0;
}
static void write_game_cache(uint64_t g) {
  WCHAR tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  WCHAR p[MAX_PATH + 16];
  swprintf_s(p, MAX_PATH + 16, L"%snzl.chain", tmp);
  FILE* f = _wfopen(p, L"w");
  if (!f) return;
  fwprintf(f, L"%llx\n", (unsigned long long)g);
  fclose(f);
}
static void del_game_cache() {
  WCHAR tmp[MAX_PATH];
  GetTempPathW(MAX_PATH, tmp);
  WCHAR p[MAX_PATH + 16];
  swprintf_s(p, MAX_PATH + 16, L"%snzl.chain", tmp);
  DeleteFileW(p);
}

static uint32_t find_pid(const wchar_t* exe) {
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE) return 0;
  PROCESSENTRY32W pe{}; pe.dwSize = sizeof(pe);
  uint32_t pid = 0;
  if (Process32FirstW(snap, &pe)) {
    do {
      if (_wcsicmp(pe.szExeFile, exe) == 0) { pid = pe.th32ProcessID; break; }
    } while (Process32NextW(snap, &pe));
  }
  CloseHandle(snap);
  return pid;
}

// ---------------------------------------------------------------- game io
struct Chain {
  uint64_t game=0, game_model=0, battle=0, entities=0, world=0, chars=0, camera=0;
};

static bool read_u64(IMemory& m, uint32_t pid, uint64_t a, uint64_t& v) {
  return m.read(pid, a, &v, 8);
}

static bool resolve_chain(IMemory& m, uint32_t pid, uint64_t game, Chain& c) {
  c.game = game;
  if (!read_u64(m, pid, game + kOffGameGameModel, c.game_model) || !c.game_model) return false;
  if (!read_u64(m, pid, c.game_model + kOffGameModelBattle, c.battle) || !c.battle) return false;
  if (!read_u64(m, pid, c.battle + kOffBattleEntities, c.entities) || !c.entities) return false;
  if (!read_u64(m, pid, c.entities + kOffWorldEntities, c.world) || !c.world) return false;
  if (!read_u64(m, pid, c.world + kOffBattleCharacters, c.chars) || !c.chars) return false;
  if (!read_u64(m, pid, c.battle + kOffBattleCamera, c.camera) || !c.camera) return false;
  return true;
}

struct Camera {
  Vec3 pos{}, right{}, up{}, fwd{};
  Quat q{};
  Vec3 r0{}, r1{}, r2{};
  bool has_quat = false, has_rows = false;
  bool ok = false;
};

// Full camera read per frame: position +0x10 (12 B), quaternion +0x2c
// (16 B), direct basis +0x3c/+0x48/+0x54 (3x12 B) — one bulk call.
static bool read_camera(IMemory& m, uint32_t pid, const Chain& c, Camera& cam,
                        bool use_quat) {
  uint8_t buf[72] = {};
  std::vector<BulkReq> reqs;
  reqs.push_back({c.camera + kOffCamPos, 0, 12});    // pos
  reqs.push_back({c.camera + kOffCamQuat, 16, 16});  // quat
  reqs.push_back({c.camera + kOffCamRight, 32, 12}); // right
  reqs.push_back({c.camera + kOffCamUp, 44, 12});    // up
  reqs.push_back({c.camera + kOffCamFwd, 56, 12});   // fwd
  if (!m.bulk_read(pid, reqs, 68, buf)) return false;

  Vec3 pos, right, up, fwd;
  Quat q{};
  std::memcpy(&pos, buf + 0, 12);
  std::memcpy(&q, buf + 16, 16);
  std::memcpy(&right, buf + 32, 12);
  std::memcpy(&up, buf + 44, 12);
  std::memcpy(&fwd, buf + 56, 12);
  if (!finite(pos)) return false;
  cam.pos = pos;
  cam.q = q;
  cam.r0 = right; cam.r1 = up; cam.r2 = fwd; // raw rows as read

  if (use_quat && finite(q)) {
    float l = quat_len(q);
    if (l > 0.5f && l < 2.0f && quat_to_basis(q, fwd, right, up)) {
      cam.has_quat = true;
      cam.right = right; cam.up = up; cam.fwd = fwd;
      cam.ok = true;
    }
  }
  // Direct basis rows (fallback, or primary when basis_quat off).
  auto okv = [](const Vec3& v) {
    float l = length(v);
    return finite(v) && l > 0.5f && l < 1.5f;
  };
  if (okv(cam.r0) && okv(cam.r1) && okv(cam.r2)) {
    cam.has_rows = true;
    if (!cam.ok) {
      cam.right = cam.r0; cam.up = cam.r1; cam.fwd = cam.r2;
      cam.ok = true;
    }
  }
  return cam.ok;
}

// ---- rev15: camera basis self-calibration -----------------------------
// The rotation is readable as a quaternion (cam+0x2c) or as direct basis
// rows (cam+0x3c/0x48/0x54), and either may be stored row-major or
// column-major. The winning interpretation puts the nearest entity (the
// local player rides 2..16 m from the camera in third person) in the
// bottom-center of the screen and keeps up near world-up. Scored live
// against real entities; sticky so it cannot flap.
static int g_basis_mode = -1;
static bool basis_for_mode(const Camera& raw, int mode, Vec3& right,
                           Vec3& up, Vec3& fwd) {
  Vec3 r{}, u{}, f{};
  if (mode < 2) {
    if (!raw.has_quat) return false;
    if (!quat_to_basis(raw.q, f, r, u)) return false;
  } else {
    if (!raw.has_rows) return false;
    r = raw.r0; u = raw.r1; f = raw.r2;
  }
  if (mode & 1) { // column-major: transpose the rotation matrix
    right = {r.x, u.x, f.x};
    up    = {r.y, u.y, f.y};
    fwd   = {r.z, u.z, f.z};
  } else {
    right = r; up = u; fwd = f;
  }
  return finite(right) && finite(up) && finite(fwd);
}


// Read a list of object refs. Handles all three shapes the game data
// can take, picking the interpretation whose sample pointers look like
// canonical user-mode references:
//   ARRAY: length +0x18, refs inline at +0x20 (Il2Cpp array)
//   LIST:  _items +0x10 -> array, _size +0x18 (Il2Cpp List<T>)
//   VECTOR: begin +0x0, end +0x8 (native std::vector-like)
static bool canonical_ref(uint64_t p) {
  return p > 0x10000ULL && p < 0x800000000000ULL && (p & 7) == 0;
}

// ---- List discovery (self-validating) ---------------------------------
// A real entity list holds refs of one IL2CPP class family: sampled refs
// must resolve to valid, mostly-matching class names. Garbage never
// passes that invariant, so a drifted game update can never again turn
// the pipeline into thousands of junk entries (the old chars:2048 bug).
constexpr uint32_t kListMax = 256; // sane entity cap (lobbies ~50)

struct ListInfo {
  uint64_t data = 0;   // address of the ref slots
  uint32_t count = 0;
  int shape = -1;      // 0 array, 1 List<T>, 2 vector, 3 array-at-*(base)
  uint64_t base = 0;   // object base for the winning shape
  uint32_t field = 0;  // container field offset (0xffffffff = chained ptr)
};

static bool klass_name(IMemory& m, uint32_t pid, uint64_t obj,
                       char* out, uint32_t cap) {
  uint64_t klass = 0, np = 0;
  if (!m.read(pid, obj, &klass, 8) || !klass) return false;
  if (!m.read(pid, klass + kKlassNameOff, &np, 8) || !np) return false;
  if (!m.read(pid, np, out, cap - 1)) return false;
  out[cap - 1] = 0;
  if (!out[0]) return false;
  for (uint32_t i = 0; i < cap - 1 && out[i]; ++i) {
    unsigned char c = (unsigned char)out[i];
    // Printable ASCII only (IL2CPP generic names contain <>, +- too).
    if (c < 33 || c > 126 || c == '"' || c == '\\') return false;
  }
  return true;
}

// Class names reverse-engineered from the reference RobRun.exe
// (tools/RE_ROBRUN.md). Matching one of these strongly suggests a real
// game list - garbage never carries these names.
static bool known_klass(const char* n) {
  static const char* kKnown[] = {
    "Player", "BattleCharacterEntityModel", "PlayerEntityModel",
    "BattleCharacterModel", "BattleEntitiesModel", "IBattleEntitiesModel",
    "GameModel", "GlobalModel", "CharacterTransformModel", "CameraModel",
    "LootEntityModel", "LootNodeEntityModel", "RandomLootEntityModel",
    "StaticLootEntityModel", "VehicleLootEntityModel", "PlayerClientModel",
    "LootItemModel", "ItemModel", "ItemEntityModel", "WorldItemEntityModel",
    "SupplyModel", "CarModel", "VehicleModel", "VehicleEntityModel", 0};
  for (int i = 0; kKnown[i]; ++i)
    if (std::strcmp(n, kKnown[i]) == 0) return true;
  return false;
}

// Item id -> display name from the reference item table (include/nzl/items.h).
static const ItemInfo* find_item(const char* id) {
  if (!id || !id[0]) return nullptr;
  for (int i = 0; i < kItemCount; ++i)
    if (std::strcmp(kItems[i].id, id) == 0) return &kItems[i];
  // Prefix fallback in both directions: ids from the game may be
  // truncated (strings are read at 18 chars) or carry variant suffixes.
  size_t idn = std::strlen(id);
  for (int i = 0; i < kItemCount; ++i) {
    size_t n = std::strlen(kItems[i].id);
    size_t c = n < idn ? n : idn;
    if (c >= 5 && std::strncmp(kItems[i].id, id, c) == 0) return &kItems[i];
  }
  return nullptr;
}

static bool try_shape(IMemory& m, uint32_t pid, uint64_t base, int shape,
                      ListInfo& out) {
  out = ListInfo{};
  out.base = base;
  out.shape = shape;
  out.field = 0xffffffffu;
  if (shape == 0) {        // Il2Cpp array at base: len +0x18, data +0x20
    uint32_t cnt = 0;
    if (!m.read(pid, base + kArrLength, &cnt, 4)) return false;
    out.count = cnt;
    out.data = base + kArrData;
  } else if (shape == 1) { // List<T>: _items +0x10 -> array, _size +0x18
    uint64_t items = 0;
    uint32_t sz = 0;
    if (!m.read(pid, base + 0x10, &items, 8)) return false;
    if (!m.read(pid, base + 0x18, &sz, 4)) return false;
    if (!canonical_ref(items)) return false;
    out.count = sz;
    out.data = items + kArrData;
  } else if (shape == 2) { // native vector: begin +0, end +8
    uint64_t b = 0, e = 0;
    if (!m.read(pid, base, &b, 8)) return false;
    if (!m.read(pid, base + 8, &e, 8)) return false;
    if (!canonical_ref(b) || e <= b || ((e - b) & 7)) return false;
    uint64_t n = (e - b) / 8;
    if (n > kListMax) return false;
    out.count = (uint32_t)n;
    out.data = b;
  } else if (shape == 4) { // Il2Cpp array, classic: len +0x10, data +0x18
    uint32_t cnt = 0;
    if (!m.read(pid, base + 0x10, &cnt, 4)) return false;
    out.count = cnt;
    out.data = base + 0x18;
  } else {                 // *(base) is the array object
    uint64_t inner = 0;
    if (!m.read(pid, base, &inner, 8) || !canonical_ref(inner)) return false;
    uint32_t cnt = 0;
    if (!m.read(pid, inner + kArrLength, &cnt, 4)) return false;
    out.count = cnt;
    out.data = inner + kArrData;
    // keep out.base == base so the remembered shape replays correctly
  }
  return out.count <= kListMax && out.data;
}

// Score a candidate (data,count) by IL2CPP class-name consistency of the
// sampled refs. Returns -1 when it does not look like a managed list.
static int score_list(IMemory& m, uint32_t pid, const ListInfo& li,
                      char* name_out, uint32_t name_cap) {
  if (li.count < 2 || li.count > kListMax) return -1;
  uint64_t s[4] = {};
  uint32_t n = li.count < 4 ? li.count : 4;
  if (!m.read(pid, li.data, s, n * 8)) return -1;
  char names[4][40] = {};
  int valid = 0;
  for (uint32_t i = 0; i < n; ++i) {
    if (!canonical_ref(s[i])) continue;
    if (klass_name(m, pid, s[i], names[i], 40)) ++valid;
  }
  if (valid < 2) {
    // rev14: reference-binary FIELD signature (nzl_overlay.exe offsets
    // table @0x140006fc7): entry+0x38 = team (small int), +0xf0 = dead
    // flag (0/1 byte), +0x10 = position (vec3 or a pointer). Accepts the
    // real list even when IL2CPP class names do not resolve on the
    // entries (struct arrays / wrapper objects) - which is exactly why
    // tests #7/#8 rejected every shape and ESP found 0 entities.
    int good = 0;
    for (uint32_t i = 0; i < n; ++i) {
      if (!s[i] || !canonical_ref(s[i])) continue;
      uint32_t team = 0xffffffffu;
      uint8_t dead = 0xff;
      if (!m.read(pid, s[i] + kOffCharTeam, &team, 4)) continue;
      if (!m.read(pid, s[i] + kOffCharDead, &dead, 1)) continue;
      if (team >= 64u || dead > 1u) continue;
      uint64_t raw = 0;
      if (!m.read(pid, s[i] + kOffCharPos, &raw, 8)) continue;
      Vec3 p{};
      std::memcpy(&p, &raw, 8);
      Vec3 pz{};
      if (m.read(pid, s[i] + kOffCharPos + 8, &pz, 4)) p.z = pz.x;
      bool ok_pos = finite(p) && p.x > -4000.f && p.x < 4000.f &&
                    p.y > -4000.f && p.y < 4000.f &&
                    p.z > -4000.f && p.z < 4000.f &&
                    !(std::fabs(p.x) < 0.01f && std::fabs(p.y) < 0.01f &&
                      std::fabs(p.z) < 0.01f);
      if (!ok_pos && canonical_ref(raw)) ok_pos = true; // ptr at +0x10
      if (ok_pos) ++good;
    }
    return good >= 2 ? 20 + good * 5 : -1;
  }
  int same = 0;
  for (uint32_t i = 0; i < n; ++i)
    for (uint32_t j = i + 1; j < n; ++j)
      if (names[i][0] && std::strcmp(names[i], names[j]) == 0) ++same;
  if (name_out && name_cap) {
    name_out[0] = 0;
    for (uint32_t i = 0; i < n; ++i)
      if (names[i][0]) {
        std::strncpy(name_out, names[i], name_cap - 1);
        name_out[name_cap - 1] = 0;
        break;
      }
  }
  int known = 0;
  for (uint32_t i = 0; i < n; ++i)
    if (names[i][0] && known_klass(names[i])) ++known;
  return valid * 10 + same * 3 + known * 15;
}

// root1 = the chained pointer; root2 = its container object - the drift
// window search finds the list even if the chained field moved. Covers:
// pointer-to-array/List/vector (0..4) at the pointer or behind one field,
// AND an inline vector stored directly in a container field (reference
// entries walk begin/end in place).
static bool find_entity_list(IMemory& m, uint32_t pid, uint64_t root1,
                             uint64_t root2, ListInfo& out,
                             char* class_out, uint32_t class_cap) {
  int best = -1;
  ListInfo bi{};
  char bname[40] = {};
  int tried = 0;
  int scored = 0;
  auto consider = [&](uint64_t base, uint32_t field) {
    if (!base) return;
    for (int sh = 0; sh < 5; ++sh) {
      if (scored >= 24) return; // rev16: HARD cap - a failed discovery ran away
      if ((scored & 7) == 0) Sleep(0); // rev14: never starve the render thread
      ListInfo li{};
      if (!try_shape(m, pid, base, sh, li)) continue;
      ++tried;
      char nm[40] = {};
      ++scored;
      int sc = score_list(m, pid, li, nm, 40);
      if (sc > best) {
        best = sc;
        bi = li;
        bi.field = field;
        std::memcpy(bname, nm, sizeof(bname));
      } else if (sc < 0 && !bname[0]) {
        std::memcpy(bname, nm, sizeof(bname)); // rejected candidate, for the log
      }
    }
  };
  if (root1) {
    consider(root1, 0xffffffffu);
    // The chained pointer may be a wrapper object holding the list in a
    // field (reference: entry+0x30 -> entity, list behind +0x10/+0x60).
    if (best < 30) {
      for (uint64_t off = 0; off <= 0x60; off += 8) {
        uint64_t p = 0;
        if (!m.read(pid, root1 + off, &p, 8)) continue;
        if (canonical_ref(p)) consider(p, 0x80000000u | (uint32_t)off);
        if (best >= 30) break;
      }
    }
  }
  if (best < 30 && root2) {
    int walk = 0;
    for (uint64_t off = 0; off <= 0x80; off += 8) {
      if ((++walk & 7) == 0) Sleep(1); // rev16: real yield - discovery was starving the frame
      uint64_t p = 0;
      if (!m.read(pid, root2 + off, &p, 8)) continue;
      if (canonical_ref(p)) consider(p, (uint32_t)off);
      // Inline structure at the field itself (std::vector begin/end).
      if (best < 30) consider(root2 + off, 0x40000000u | (uint32_t)off);
      if (best >= 30) break;
    }
  }
  // Throttled diagnostics: one line per 5 s so a still-broken discovery
  // reports its best candidate instead of silently returning nothing.
  {
    static ULONGLONG t_diag = 0;
    ULONGLONG now = GetTickCount64();
    if (now - t_diag > 5000) {
      t_diag = now;
      if (best >= 20)
        nlog("[NZL] discovery: list OK shape=%d count=%u klass=%s score=%d field=%#x\n",
                    bi.shape, bi.count, bname, best, bi.field);
      else
        nlog("[NZL] discovery: no list (tried %d shapes, best score %d, klass=%s)\n",
                    tried, best, bname);
    }
  }
  if (best < 20) return false;
  out = bi;
  if (class_out && class_cap) {
    std::strncpy(class_out, bname, class_cap - 1);
    class_out[class_cap - 1] = 0;
  }
  return true;
}

struct ListCache {
  ListInfo li{};
  char klass[40] = {};
  std::vector<uint64_t> refs;
  ULONGLONG t_refresh = 0;
  ULONGLONG t_fail = 0;   // failed-discovery backoff anchor
  bool ok = false;
};

// Refresh cached refs at most every `ms` (immediately when invalid).
// A FAILED discovery backs off for kFailBackoffMs so a missing list can
// never turn into a per-frame full scan (rev6's 8-second menu freeze).
constexpr ULONGLONG kFailBackoffMs = 300000; // rev16: a heavy failed scan every 30 s starved the frame
static bool refresh_list(IMemory& m, uint32_t pid, uint64_t root1,
                         uint64_t root2, ListCache& c, ULONGLONG now,
                         ULONGLONG ms) {
  if (c.ok && now - c.t_refresh < ms) return true;
  if (!c.ok && c.t_fail && now - c.t_fail < kFailBackoffMs) return false;
  ListInfo li{};
  bool got = false;
  if (c.li.shape >= 0) { // fast path: remembered shape/base
    ListInfo t{};
    if (try_shape(m, pid, c.li.base, c.li.shape, t) &&
        score_list(m, pid, t, nullptr, 0) >= 20) {
      li = t;
      got = true;
    }
  }
  if (!got) got = find_entity_list(m, pid, root1, root2, li, c.klass, 40);
  if (!got) {
    c.ok = false;
    // rev12: NEVER clear refs here - a failed shape scan must not wipe a
    // working harvested set (that forced a re-harvest every 2 s).
    c.t_fail = now;
    return false;
  }
  c.li = li;
  c.refs.assign(li.count, 0);
  size_t g = 0;
  while (g < li.count) {
    size_t n = (li.count - g > kShmBulkMax) ? kShmBulkMax : (li.count - g);
    std::vector<BulkReq> reqs;
    reqs.reserve(n);
    for (size_t i = 0; i < n; ++i)
      reqs.push_back({li.data + (g + i) * 8, (uint32_t)(i * 8), 8});
    if (!m.bulk_read(pid, reqs, (uint32_t)(n * 8), c.refs.data() + g)) {
      c.ok = false;
      c.refs.clear();
      return false;
    }
    g += n;
  }
  c.ok = true;
  c.t_refresh = now;
  return true;
}

// ---- managed strings + field self-discovery ----------------------------
// Il2Cpp String: klass 8, monitor 8, int32 length +0x10, chars +0x14.
static bool il2cpp_str_ok(const char* s, uint32_t len, bool name_like) {
  if (!len || len > 32) return false;
  for (uint32_t i = 0; i < len; ++i) {
    unsigned char c = (unsigned char)s[i];
    if (c < 32 || c > 126) return false;
  }
  if (name_like) {
    char f = s[0];
    if (!((f >= 'A' && f <= 'Z') || (f >= 'a' && f <= 'z') || f == '_'))
      return false;
    for (uint32_t i = 0; i < len; ++i) {
      char c = s[i];
      if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-' || c == ' '))
        return false;
    }
  }
  return true;
}

// Read len + up to 32 chars of a managed string in one bulk pair.
static bool read_str_slot(IMemory& m, uint32_t pid, uint64_t obj,
                          char* out, uint32_t cap, bool name_like) {
  uint8_t buf[40] = {};
  std::vector<BulkReq> reqs;
  reqs.push_back({obj + 0x10, 0, 4});   // length
  reqs.push_back({obj + 0x14, 4, 36});  // up to 18 wchars
  if (!m.bulk_read(pid, reqs, 40, buf)) return false;
  uint32_t len = 0;
  std::memcpy(&len, buf, 4);
  if (!len || len > 32) return false;
  uint32_t n = len > 18 ? 18 : len;
  if (n >= cap) n = cap - 1;
  for (uint32_t i = 0; i < n; ++i) {
    uint16_t wc = 0;
    std::memcpy(&wc, buf + 4 + i * 2, 2);
    if (wc > 126) return false;
    out[i] = (char)wc;
  }
  out[n] = 0;
  return il2cpp_str_ok(out, n, name_like);
}

// Known loot type ids from the game's own item table (verified against
// the reference tool's config) -> used both to ANCHOR the type field
// discovery and to map categories.
static const char* kLootIdHints[] = {
  "ring", "phone", "watch", "wallet", "camera", "lighter", "cigar",
  "necklace", "earrings", "perfume", "poker", "roulette", "lottery",
  "drug", "painkiller", "vial", "alcohol", "antique", "figurine",
  "headphone", "console", "toaster", "cube", "belt", "garbage",
  "gunpowder", "weapon", "car", "lockpick", "package", "afak", 0};

static int loot_category_of(const char* s) {
  if (!s || !s[0]) return -1;
  auto has = [&](const char* k) { return std::strstr(s, k) != nullptr; };
  if (has("camera")) return 5;          // Cameras
  if (has("car") || has("trunk")) return 2;   // Vehicles
  if (has("bag") || has("bodybag")) return 1; // BodyBags
  if (has("alarm")) return 3;           // Alarms
  if (has("cargo")) return 4;           // Cargo
  if (has("box") || has("case") || has("container") || has("package"))
    return 6;                           // Containers
  if (has("atm") || has("cash") || has("money") || has("chip") ||
      has("lottery") || has("wallet"))
    return 10;                          // Money At Fence
  if (has("door")) return 7;            // Doors
  if (has("weapon") || has("gun") || has("ammo") || has("carbine") ||
      has("gunpowder") || has("dp9"))
    return 0;                           // generic Loot bucket
  return 0;
}

// Field self-discovery: scan the entity object for a managed-string field
// whose value DIFFERS per entity (that is a player name) and for the loot
// type-id string anchored on the known item-id vocabulary. Offsets are
// proven at runtime, never guessed.
// Live camera state, written by the render loop each frame, used by the
// background probes (position validation) and loot distance.
static Vec3 g_camPos;
static volatile LONG g_camOk = 0;

struct FieldProbe {
  int name_off = -1;   // entity name string ptr offset
  int type_off = -1;   // loot type string ptr offset
  int pos_off = -1;    // entity position path: first offset
  int pos_deref = -1;  // -1 = direct Vector3; >=0: deref level 1 offset
  int pos_deref2 = -1; // >=0: deref level 2 offset (ptr->ptr->vec3)
  int name_tries = 0;
  int type_tries = 0;
  int pos_tries = 0;
};

static void probe_fields(IMemory& m, uint32_t pid,
                         const std::vector<uint64_t>& ents,
                         const std::vector<uint64_t>& loot,
                         FieldProbe& fp) {
  // POS v4 (rev13): SPREAD-SCAN over position paths. The transport race
  // is fixed (memory.cpp), so one generous scan is affordable. A real
  // position field spreads the entities across the map with 1..4 of them
  // near the camera; garbage is constant (spread ~0) or out of bounds.
  // Paths, most likely first per the RobRun RE (record pos +0x588):
  //   ptr(+A) -> ptr(+B) -> vec3(+C), ptr(+A) -> vec3(+B), vec3(+A).
  // Full per-candidate table (plaus/tot, spread, near) goes to the log.
  // POS (rev15): offsets come from the REFERENCE BINARY (nzl_overlay.exe:
  // collector 0x140002d20 reads pos as *(entity+OFF1)+0x10 - one deref,
  // then +0x10). Cheap live verifier picks the correct interpretation:
  // the reference family ptr(+X) -> vec3(+0x10) for X in the pointer
  // fields, plus direct +0x10 and the transform-model variants. No
  // scanning - the old scan starved the render (6 fps, tests #8).
  if (fp.pos_off < 0 && fp.pos_tries < 3 && ents.size() >= 2) {
    if (!InterlockedCompareExchange(&g_camOk, 0, 0)) {
      static ULONGLONG t_wait = 0;
      ULONGLONG nw = GetTickCount64();
      if (nw - t_wait > 10000) {
        t_wait = nw;
        nlog("[NZL] pos verify WAITING: camera not ready\n");
      }
    } else {
      ++fp.pos_tries;
      Vec3 cam = g_camPos;
      const uint32_t o0[] = { 0x10u, 0x10u, 0x58u, 0x58u,
                              0x10u, 0x18u, 0x20u, 0x28u,
                              0x30u, 0x38u, 0x40u, 0x48u, 0x50u,
                              0x588u, 0x20u, 0x58u };
      const int d1[] = { -1, 0x38, 0x10, 0x38,
                         0x10, 0x10, 0x10, 0x10,
                         0x10, 0x10, 0x10, 0x10, 0x10,
                         -1, 0x588, 0x588 };
      const int NC = (int)(sizeof(o0) / sizeof(o0[0]));
      std::vector<int> plaus(NC), tots(NC), nears(NC);
      std::vector<float> mnx(NC, 1e9f), mny(NC, 1e9f), mnz(NC, 1e9f);
      std::vector<float> mxx(NC, -1e9f), mxy(NC, -1e9f), mxz(NC, -1e9f);
      size_t nent = ents.size() < 8 ? ents.size() : 8;
      for (size_t e = 0; e < nent; ++e) {
        for (int c = 0; c < NC; ++c) {
          Vec3 v{}; bool ok = false;
          if (d1[c] < 0) {
            ok = m.read(pid, ents[e] + o0[c], &v, 12);
          } else {
            uint64_t p = 0;
            ok = m.read(pid, ents[e] + o0[c], &p, 8) && canonical_ref(p) &&
                 m.read(pid, p + (uint64_t)d1[c], &v, 12);
          }
          if (!ok || !finite(v)) continue;
          ++tots[c];
          if (v.x < -4000.f || v.x > 4000.f || v.y < -4000.f || v.y > 4000.f ||
              v.z < -4000.f || v.z > 4000.f) continue;
          ++plaus[c];
          if (v.x < mnx[c]) mnx[c] = v.x;
          if (v.y < mny[c]) mny[c] = v.y;
          if (v.z < mnz[c]) mnz[c] = v.z;
          if (v.x > mxx[c]) mxx[c] = v.x;
          if (v.y > mxy[c]) mxy[c] = v.y;
          if (v.z > mxz[c]) mxz[c] = v.z;
          if (length(sub(v, cam)) < 150.0f) ++nears[c];
        }
      }
      auto spread_of = [&](int c) {
        if (!tots[c]) return 0.0f; // rev16: empty candidate showed garbage spread
        return length(Vec3{mxx[c] - mnx[c], mxy[c] - mny[c], mxz[c] - mnz[c]});
      };
      {
        char cline[1400];
        int cp = 0;
        cline[0] = 0;
        for (int c = 0; c < NC && cp < 1250; ++c)
          cp += std::snprintf(cline + cp, sizeof(cline) - cp,
                              " +%x%s%x:%d/%d,s%.0f,n%d", o0[c],
                              d1[c] < 0 ? "(dir)" : "->+", d1[c] < 0 ? 0 : d1[c],
                              plaus[c], tots[c], (double)spread_of(c), nears[c]);
        nlog("[NZL] pos verify try %d cam=(%.0f,%.0f,%.0f)%s\n", fp.pos_tries,
             (double)cam.x, (double)cam.y, (double)cam.z, cline);
      }
      // Selection: >=2 plausible reads, real spread (map-scale field) or
      // everyone clustered around the camera (match spawn). Near is a soft
      // tiebreak only - when the camera reads near the world origin the
      // garbage zeroes also look "near".
      int best_c = -1;
      float best_score = -1;
      for (int c = 0; c < NC; ++c) {
        if (plaus[c] < 2 || tots[c] < 2) continue;
        float sp = spread_of(c);
        bool clustered = sp < 30.0f && nears[c] >= (int)nent - 1 && nears[c] >= 2;
        if (sp < 30.0f && !clustered) continue;
        // The reference family (deref -> +0x10) is the prior favourite.
        float refbonus = (d1[c] == 0x10) ? 8.0f : 0.0f;
        float sc = (float)plaus[c] * 10.0f + (sp >= 30.0f ? 60.0f : 20.0f) +
                   (float)nears[c] * 3.0f + refbonus;
        if (sc > best_score) { best_score = sc; best_c = c; }
      }
      if (best_c >= 0) {
        fp.pos_off = (int)o0[best_c];
        fp.pos_deref = d1[best_c];
        fp.pos_deref2 = -1;
        nlog("[NZL] pos path = +%#x%s%+#x (spread %.0f, %d near)\n",
             (unsigned)fp.pos_off, d1[best_c] < 0 ? " direct" : "->",
             d1[best_c] < 0 ? 0 : d1[best_c], (double)spread_of(best_c),
             nears[best_c]);
      } else if (fp.pos_tries >= 3) {
        fp.pos_off = (int)kOffCharPos;
        fp.pos_deref = -1;
        fp.pos_deref2 = -1;
        nlog("[NZL] pos verify inconclusive - reference default +0x10 direct\n");
      }
    }
  }

  // NAME: same-offset strings on >=2 entities, differing contents.
  // rev12: bulk-prefilter the pointer fields (a plain read costs ~75 ms on
  // this transport), then probe a capped number of strings per attempt.
  if (fp.name_off < 0 && fp.name_tries < 4 && ents.size() >= 2) {
    ++fp.name_tries;
    const uint64_t kOff0 = 0x18;
    const int NOFF = 63; // 0x18 .. 0x1f8
    uint64_t ptrs[2][64] = {};
    {
      std::vector<BulkReq> reqs;
      reqs.reserve(2 * NOFF);
      for (int e = 0; e < 2; ++e)
        for (int o = 0; o < NOFF; ++o)
          reqs.push_back({ents[e] + kOff0 + (uint64_t)o * 8,
                          (uint32_t)((e * NOFF + o) * 8), 8});
      for (size_t g = 0; g < reqs.size(); g += 64) {
        size_t n = reqs.size() - g > 64 ? 64 : reqs.size() - g;
        std::vector<BulkReq> part(reqs.begin() + g, reqs.begin() + g + n);
        m.bulk_read(pid, part, (uint32_t)(reqs.size() * 8), ptrs);
      }
    }
    int str_reads = 0;
    for (int o = 0; o < NOFF && fp.name_off < 0; ++o) {
      uint64_t p0 = ptrs[0][o], pe = ptrs[1][o];
      if (!canonical_ref(p0) || !canonical_ref(pe)) continue;
      if (str_reads > 24) break;
      char s0[24] = {}, s1[24] = {};
      str_reads += 2;
      if (!read_str_slot(m, pid, p0, s0, 24, true)) continue;
      if (!read_str_slot(m, pid, pe, s1, 24, true)) continue;
      if (s0[0] && s1[0] && std::strcmp(s0, s1) != 0) {
        fp.name_off = (int)(kOff0 + (uint64_t)o * 8);
        nlog("[NZL] name field @+%#x (e.g. \"%s\" / \"%s\")\n",
             (unsigned)fp.name_off, s0, s1);
      }
    }
    if (fp.name_off < 0 && fp.name_tries >= 4)
      nlog("[NZL] name field not found (labels stay nameless).\n");
  }
  // LOOT TYPE: a string field holding a known item-id-like token.
  // rev12: bulk-prefilter + capped string reads (same as the name probe).
  if (fp.type_off < 0 && fp.type_tries < 4 && !loot.empty()) {
    ++fp.type_tries;
    const uint64_t kOff0 = 0x18;
    const int NOFF = 63;
    uint64_t ptrs[64] = {};
    {
      std::vector<BulkReq> reqs;
      reqs.reserve(NOFF);
      for (int o = 0; o < NOFF; ++o)
        reqs.push_back({loot[0] + kOff0 + (uint64_t)o * 8, (uint32_t)(o * 8), 8});
      for (size_t g = 0; g < reqs.size(); g += 64) {
        size_t n = reqs.size() - g > 64 ? 64 : reqs.size() - g;
        std::vector<BulkReq> part(reqs.begin() + g, reqs.begin() + g + n);
        m.bulk_read(pid, part, (uint32_t)(reqs.size() * 8), ptrs);
      }
    }
    int str_reads = 0;
    for (int o = 0; o < NOFF && fp.type_off < 0; ++o) {
      uint64_t p0 = ptrs[o];
      if (!canonical_ref(p0)) continue;
      if (str_reads > 24) break;
      ++str_reads;
      char s0[24] = {};
      if (!read_str_slot(m, pid, p0, s0, 24, false)) continue;
      for (int h = 0; kLootIdHints[h]; ++h) {
        if (std::strstr(s0, kLootIdHints[h]) == s0) {
          fp.type_off = (int)(kOff0 + (uint64_t)o * 8);
          nlog("[NZL] loot type field @+%#x (e.g. \"%s\")\n",
               (unsigned)fp.type_off, s0);
          break;
        }
      }
    }
    if (fp.type_off < 0 && fp.type_tries >= 4)
      nlog("[NZL] loot type string not found (falls back to id).\n");
  }
}

// The reference walk shows entity lists of WRAPPER entries (entry+0x30 ->
// BattleCharacterEntityModel). Resolution order: the documented +0x30
// inner object first, then any entity-looking inner (Entity/Player/
// Character in the class name - their walk generalized), then the entry
// itself, then a loose known-class scan when the outer class is unknown.
static bool entity_klass(const char* n) {
  return std::strstr(n, "Entity") || std::strstr(n, "Player") ||
         std::strstr(n, "Character");
}

static int probe_entity_inner(IMemory& m, uint32_t pid,
                              const std::vector<uint64_t>& refs) {
  if (refs.size() < 2) return -1;
  char outer[40] = {};
  bool outer_known = klass_name(m, pid, refs[0], outer, 40) && known_klass(outer);
  {
    static ULONGLONG t_db = 0;
    ULONGLONG now = GetTickCount64();
    if (now - t_db > 5000) {
      t_db = now;
      // Fieldmap of the first entry: klass name behind every 8-byte field.
      // This is the evidence trail for wrapper layouts.
      char fmap[400];
      int p = 0;
      fmap[0] = 0;
      for (uint64_t off = 0x10; off <= 0x58; off += 8) {
        uint64_t q = 0;
        char kn[24] = {};
        m.read(pid, refs[0] + off, &q, 8);
        bool okk = canonical_ref(q) && klass_name(m, pid, q, kn, 24);
        p += std::snprintf(fmap + p, sizeof(fmap) - p, " +%llx=%s",
                           (unsigned long long)off, okk ? kn : "-");
      }
      nlog("[NZL] ents: %zu refs, klass=%s fieldmap:%s\n",
           refs.size(), outer_known ? outer : "?", fmap);
      // Fieldmaps one level deeper (private model / transform model):
      // shows where the position record hides.
      for (uint64_t lvl : {0x10ull, 0x58ull}) {
        uint64_t inner = 0;
        if (!m.read(pid, refs[0] + lvl, &inner, 8) || !canonical_ref(inner)) continue;
        char ik[28] = {};
        klass_name(m, pid, inner, ik, 28);
        char fm2[300];
        int q = 0;
        fm2[0] = 0;
        for (uint64_t off = 0x10; off <= 0x48; off += 8) {
          uint64_t r = 0;
          char kn2[24] = {};
          m.read(pid, inner + off, &r, 8);
          bool ok2 = canonical_ref(r) && klass_name(m, pid, r, kn2, 24);
          q += std::snprintf(fm2 + q, sizeof(fm2) - q, " +%llx=%s",
                             (unsigned long long)off, ok2 ? kn2 : "-");
        }
        nlog("[NZL] ents +0x%llx -> %s fieldmap:%s\n",
             (unsigned long long)lvl, ik[0] ? ik : "?", fm2);
      }
    }
  }
  // (1) documented entry+0x30 -> entity object; EventModel (decoy seen in
  //     test #5) does not match entity_klass and is ignored.
  {
    uint64_t p0 = 0, p1 = 0;
    if (m.read(pid, refs[0] + 0x30, &p0, 8) && canonical_ref(p0) &&
        m.read(pid, refs[1] + 0x30, &p1, 8) && canonical_ref(p1)) {
      char a[40] = {}, b[40] = {};
      if (klass_name(m, pid, p0, a, 40) && klass_name(m, pid, p1, b, 40) &&
          std::strcmp(a, b) == 0 && entity_klass(a)) {
        nlog("[NZL] entity wrapper: +0x30 -> %s\n", a);
        return 0x30;
      }
    }
  }
  // (2) scan for an "Entity"-named inner object (their BattleCharacterEntity
  //     Model walk generalized). Strict: only "Entity" so a known outer
  //     entry never gets remapped onto an arbitrary related object.
  for (uint64_t off = 0x08; off <= 0x60; off += 8) {
    uint64_t p0 = 0, p1 = 0;
    if (!m.read(pid, refs[0] + off, &p0, 8) || !canonical_ref(p0)) continue;
    if (!m.read(pid, refs[1] + off, &p1, 8) || !canonical_ref(p1)) continue;
    char a[40] = {}, b[40] = {};
    if (!klass_name(m, pid, p0, a, 40) || !klass_name(m, pid, p1, b, 40)) continue;
    if (std::strcmp(a, b) == 0 && std::strstr(a, "Entity")) {
      nlog("[NZL] entity wrapper: inner object at +0x%llx (klass=%s)\n",
           (unsigned long long)off, a);
      return (int)off;
    }
  }
  // (3) the entries themselves are the entity objects
  if (outer_known) return 0;
  // (4) loose scan only when the outer class is unknown
  for (uint64_t off = 0x08; off <= 0x60; off += 8) {
    uint64_t p0 = 0, p1 = 0;
    if (!m.read(pid, refs[0] + off, &p0, 8) || !canonical_ref(p0)) continue;
    if (!m.read(pid, refs[1] + off, &p1, 8) || !canonical_ref(p1)) continue;
    char a[40] = {}, b[40] = {};
    if (!klass_name(m, pid, p0, a, 40) || !klass_name(m, pid, p1, b, 40)) continue;
    if (std::strcmp(a, b) == 0 && known_klass(a)) {
      nlog("[NZL] entity wrapper: inner object at +0x%llx (klass=%s)\n",
           (unsigned long long)off, a);
      return (int)off;
    }
  }
  return -1;
}

static void remap_entities(IMemory& m, uint32_t pid, int inner_off,
                           std::vector<uint64_t>& refs) {
  if (inner_off <= 0) return;
  for (size_t i = 0; i < refs.size(); ++i) {
    uint64_t p = 0;
    if (m.read(pid, refs[i] + (uint64_t)inner_off, &p, 8) && canonical_ref(p))
      refs[i] = p;
    else
      refs[i] = 0;
  }
}

// ---- rev16: architecture dumper ---------------------------------------
// Writes nzl_dump.txt next to nzl_log.txt ONCE per attach: raw hexdumps
// of the camera object, the chars array header + data, and the first
// entities (qwords + float views of every interesting region). This is
// the "read the game and look at its architecture" tool - the dump makes
// the real field layout visible instead of guessed.
static void write_dump(IMemory& m, uint32_t pid, const Chain& c,
                       const std::vector<uint64_t>& refs) {
  WCHAR p[MAX_PATH];
  std::wcscpy(p, g_logPath);
  size_t n = std::wcslen(p);
  // rev18: was p+n-12 -> overwrote the backslash and the dump landed in
  // the PARENT folder as e.g. "robrunhanzl_dump.txt". "nzl_log.txt" is 11 wchars.
  if (n >= 11) std::wcscpy(p + n - 11, L"nzl_dump.txt");
  else return;
  FILE* f = _wfopen(p, L"w");
  if (!f) return;
  auto hexline = [&](const char* tag, uint64_t base, const uint8_t* b, uint32_t n_) {
    std::fprintf(f, "%s @0x%llx:", tag, (unsigned long long)base);
    for (uint32_t i = 0; i < n_ && i < 128; i += 8) {
      uint64_t q = 0;
      std::memcpy(&q, b + i, 8);
      std::fprintf(f, " %04x=%016llx", i, (unsigned long long)q);
    }
    std::fprintf(f, "\n");
  };
  auto flo = [&](const char* tag, uint64_t base, const uint8_t* b, uint32_t n_) {
    std::fprintf(f, "%s @0x%llx:", tag, (unsigned long long)base);
    for (uint32_t i = 0; i + 4 <= n_ && i < 128; i += 4) {
      float v = 0;
      std::memcpy(&v, b + i, 4);
      if (v > -1e6f && v < 1e6f && (v == 0 || std::fabs(v) > 1e-6f))
        std::fprintf(f, " %04x=%.2f", i, (double)v);
    }
    std::fprintf(f, "\n");
  };
  std::fprintf(f, "NZL architecture dump\n");
  std::fprintf(f, "chain: Game=0x%llx GM=0x%llx BM=0x%llx BEM=0x%llx WEM=0x%llx "
                  "cam=0x%llx chars=0x%llx\n",
               (unsigned long long)c.game, (unsigned long long)c.game_model,
               (unsigned long long)c.battle, (unsigned long long)c.entities,
               (unsigned long long)c.world, (unsigned long long)c.camera,
               (unsigned long long)c.chars);
  uint8_t buf[256] = {};
  // Camera object 0x00..0x80
  if (c.camera && m.read(pid, c.camera, buf, 0x80)) {
    hexline("cam.qw", c.camera, buf, 0x80);
    flo("cam.fl", c.camera, buf, 0x80);
  }
  // Chars array header + the first 0x100 data bytes (struct pattern).
  if (c.chars && m.read(pid, c.chars, buf, 0x40)) {
    hexline("chars.qw", c.chars, buf, 0x40);
  }
  {
    uint8_t data[0x120] = {};
    if (c.chars && m.read(pid, c.chars + 0x20, data, 0x120)) {
      hexline("chars.data", c.chars + 0x20, data, 0x120);
    }
  }
  // First 2 entities: klass + region hexdumps/floats.
  for (int e = 0; e < 2 && e < (int)refs.size(); ++e) {
    uint64_t r = refs[e];
    char kn[40] = {};
    klass_name(m, pid, r, kn, 40);
    std::fprintf(f, "ent%d 0x%llx klass=%s\n", e, (unsigned long long)r, kn);
    struct Reg { uint64_t off; uint32_t len; const char* tag; };
    const Reg regs[] = {
      {0x0000, 0x60, "ent.head"}, {0x0088, 0x28, "ent.hp"},
      {0x0440, 0x30, "ent.rig"},  {0x0560, 0x58, "ent.rec"},
    };
    for (auto& rg : regs) {
      uint8_t b[0x60] = {};
      if (m.read(pid, r + rg.off, b, rg.len)) {
        hexline(rg.tag, r + rg.off, b, rg.len);
        flo(rg.tag, r + rg.off, b, rg.len);
      }
    }
  }
  std::fclose(f);
  nlog("[NZL] dump written: nzl_dump.txt\n");
}

// ---- rev15: reference-binary EXACT list walk --------------------------
// nzl_overlay.exe list reader 0x1400028d0 walks chain.chars as an ARRAY
// OF STRUCTS (not a pointer array):
//   count  = qword at arr+0x18 (the reference caps it at 0x800)
//   entry  = arr + 0x20 + i * stride
//   filter = int32 at entry+0x20 must be >= 0
//   entity = qword at entry+0x30 - the object the field offsets
//            (pos/team/dead/name) apply to.
// The element size (stride) is derived live: the winning stride is the
// one where the most sampled entries pass the filter + canonical-pointer
// signature. This replaces blind discovery for the entity list.
// rev18: metadata-EXACT Dictionary walk (global-metadata.dat, tools/OFFSETS.md).
// chain.chars is a Dictionary<K,V>: _buckets +0x10, _entries +0x18, _count u32 +0x20.
// The entries Il2Cpp array: max_length +0x18, data +0x20, Entry stride 0x18
// { i32 hashCode +0 (>=0 live, -1 freed), i32 next +4, key u64 +8, value u64 +0x10 }.
// rev15-17 passed the DICT OBJECT itself as the array (stride scan over GC heap
// garbage) - that produced 300 phantom "ents" and zero real ones. Now we deref
// _entries first and validate the layout against live objects before use.
static bool reference_walk(IMemory& m, uint32_t pid, uint64_t dict,
                           std::vector<uint64_t>& out, uint32_t* stride_out) {
  auto finite_pos = [](const float* p) {
    return p[0] == p[0] && p[1] == p[1] && p[2] == p[2] &&
           (std::fabs(p[0]) > 0.005f || std::fabs(p[1]) > 0.005f ||
            std::fabs(p[2]) > 0.005f);
  };
  uint64_t arr = 0, t = 0;
  if (m.read(pid, dict + 0x18, &t, 8) && canonical_ref(t)) arr = t;      // _entries
  if (!arr && m.read(pid, dict + 0x10, &t, 8) && canonical_ref(t)) arr = t;
  if (!arr) return false;
  uint64_t cap = 0;
  if (!m.read(pid, arr + kArrLength, &cap, 8)) return false;             // max_length
  if (cap < 2 || cap > 0x40000) return false;
  uint32_t live = 0;
  if (!m.read(pid, dict + 0x20, &live, 4) || live < 2 || live > cap)
    live = (uint32_t)cap;
  uint32_t cnt = (live > 0x800) ? 0x800 : live;
  struct Lay { uint32_t stride, poff; };
  static const Lay kLays[] = {{0x18, 0x10}, {0x20, 0x18}, {0x18, 0x18}, {0x20, 0x10}};
  uint32_t ns = cnt < 12 ? cnt : 12;
  Lay best{0, 0};
  int best_v = -1;
  for (const Lay& L : kLays) {
    uint8_t buf[12 * 24] = {};
    std::vector<BulkReq> reqs;
    reqs.reserve(ns);
    for (uint32_t i = 0; i < ns; ++i)
      reqs.push_back({arr + kArrData + (uint64_t)i * L.stride,
                      (uint32_t)(i * 24), 24});
    if (!m.bulk_read(pid, reqs, ns * 24, buf)) continue;
    uint64_t cand[12] = {};
    int hits = 0;
    for (uint32_t i = 0; i < ns; ++i) {
      int32_t flt = 0;
      uint64_t ent = 0;
      std::memcpy(&flt, buf + i * 24, 4);
      std::memcpy(&ent, buf + i * 24 + L.poff, 8);
      if (flt >= 0 && canonical_ref(ent) && !(ent & 7)) cand[hits++] = ent;
    }
    if (hits < 2) continue;
    // validate: entity +0x58 -> Transform -> +0x10 must be a finite vec3
    uint8_t b1[12 * 8] = {}, b2[12 * 12] = {};
    std::vector<BulkReq> r1, r2;
    int nv = hits > 12 ? 12 : hits;
    for (int i = 0; i < nv; ++i)
      r1.push_back({cand[i] + 0x58, (uint32_t)(i * 8), 8});
    if (!m.bulk_read(pid, r1, (uint32_t)(nv * 8), b1)) continue;
    int valid = 0;
    for (int i = 0; i < nv; ++i) {
      uint64_t tr = 0;
      std::memcpy(&tr, b1 + i * 8, 8);
      if (!canonical_ref(tr)) continue;
      r2.push_back({tr + 0x10, (uint32_t)(i * 12), 12});
      uint8_t tmp[12];
      float pos[3];
      if (m.read(pid, tr + 0x10, tmp, 12)) {
        std::memcpy(pos, tmp, 12);
        if (finite_pos(pos)) ++valid;
      }
    }
    (void)b2;
    if (valid > best_v) { best_v = valid; best = L; }
  }
  if (best_v < 2 || best.stride == 0) return false;
  out.clear();
  out.reserve(cnt);
  uint32_t i = 0;
  while (i < cnt) {
    uint32_t n = (cnt - i > 16) ? 16 : (cnt - i);
    uint8_t buf[16 * 24] = {};
    std::vector<BulkReq> reqs;
    reqs.reserve(n);
    for (uint32_t k = 0; k < n; ++k)
      reqs.push_back({arr + kArrData + (uint64_t)(i + k) * best.stride,
                      (uint32_t)(k * 24), 24});
    if (!m.bulk_read(pid, reqs, n * 24, buf)) break;
    for (uint32_t k = 0; k < n; ++k) {
      int32_t flt = 0;
      uint64_t ent = 0;
      std::memcpy(&flt, buf + k * 24, 4);
      std::memcpy(&ent, buf + k * 24 + best.poff, 8);
      if (flt >= 0 && canonical_ref(ent) && !(ent & 7)) out.push_back(ent);
    }
    i += n;
  }
  if (out.size() < 2) return false;
  if (stride_out) *stride_out = best.stride;
  return true;
}

// ---- last-resort ref harvest -----------------------------------------
// Collects same-class IL2CPP object refs out of the container's array
// blobs. Covers Dictionary<T,V> (their audit validates one), unknown
// list layouts and inline struct arrays where shape-based discovery
// cannot win. Uses a klass->name cache so candidate checks stay cheap.
static bool harvest_refs(IMemory& m, uint32_t pid, uint64_t root1, uint64_t root2,
                         std::vector<uint64_t>& out, bool loot_mode = false) {
  struct KC { uint64_t klass; char name[40]; };
  std::vector<KC> kcache;
  auto name_of = [&](uint64_t obj, char* out_name) -> bool {
    uint64_t k = 0;
    if (!m.read(pid, obj, &k, 8) || !k) return false;
    for (auto& c : kcache)
      if (c.klass == k) {
        if (!c.name[0]) return false;
        std::memcpy(out_name, c.name, 40);
        return true;
      }
    char nm[40] = {};
    if (!klass_name(m, pid, obj, nm, 40)) {
      if (kcache.size() < 64) kcache.push_back({k, {}});
      return false;
    }
    if (kcache.size() < 64) kcache.push_back({k, {}});
    std::memcpy(kcache.back().name, nm, 40);
    std::memcpy(out_name, nm, 40);
    return true;
  };

  std::vector<uint64_t> best;
  char bestklass[40] = {};
  auto eat_blob = [&](uint64_t data, uint32_t bytes) {
    if (!canonical_ref(data) || bytes < 16 || bytes > 12288) return;
    std::vector<uint8_t> buf(bytes);
    if (!m.read(pid, data, buf.data(), bytes)) return;
    for (int base_off : {0, 16}) {
      std::vector<uint64_t> grp;
      char kn[40] = {};
      int checks = 0;
      for (uint32_t o = (uint32_t)base_off; o + 8 <= bytes; o += 8) {
        uint64_t cand = 0;
        std::memcpy(&cand, buf.data() + o, 8);
        if (!canonical_ref(cand)) continue;
        bool dup = false;
        for (uint64_t x : grp) if (x == cand) { dup = true; break; }
        if (dup) continue;
        if (++checks > 32) break;
        char nm[40] = {};
        if (!name_of(cand, nm)) continue;
        if (loot_mode) {
          // Loot harvest must not collect cars/characters (their classes
          // matched first in rev9 and poisoned the loot ESP).
          if (!std::strstr(nm, "Loot") && !std::strstr(nm, "Item") &&
              !std::strstr(nm, "Supply") && !std::strstr(nm, "Pickup"))
            continue;
        }
        if (!kn[0]) std::memcpy(kn, nm, 40);
        else if (std::strcmp(kn, nm) != 0) continue;
        grp.push_back(cand);
        if (grp.size() >= kListMax) break;
      }
      if (grp.size() > best.size()) {
        best = std::move(grp);
        std::memcpy(bestklass, kn, 40);
      }
    }
  };
  auto probe_obj = [&](uint64_t obj) {
    if (!canonical_ref(obj)) return;
    uint32_t cnt = 0;
    if (m.read(pid, obj + 0x18, &cnt, 4) && cnt >= 2 && cnt <= 512)
      eat_blob(obj + 0x20, cnt * 32 + 64);
    if (m.read(pid, obj + 0x10, &cnt, 4) && cnt >= 2 && cnt <= 512)
      eat_blob(obj + 0x18, cnt * 32 + 64);
    for (uint64_t off : {0x10ull, 0x18ull, 0x28ull}) {
      uint64_t inner = 0;
      if (!m.read(pid, obj + off, &inner, 8) || !canonical_ref(inner)) continue;
      if (m.read(pid, inner + 0x18, &cnt, 4) && cnt >= 2 && cnt <= 512)
        eat_blob(inner + 0x20, cnt * 32 + 64);
    }
  };
  probe_obj(root1);
  probe_obj(root2);
  if (best.size() < 2 && root2) {
    for (uint64_t off = 0; off <= 0x180; off += 8) {
      uint64_t p = 0;
      if (!m.read(pid, root2 + off, &p, 8)) continue;
      probe_obj(p);
      if (best.size() >= 4) break;
    }
  }
  if (best.size() < 2) return false;
  out = std::move(best);
  nlog("[NZL] harvest: %zu refs klass=%s\n", out.size(), bestklass);
  return true;
}

struct Entity {
  uint64_t addr = 0;
  Vec3 pos{};
  uint32_t team = 0;
  bool dead = false;
  float dist = 0;
  Vec2 screen{};
  bool onscreen = false;
  char name[24] = {};
  // rev17 (metadata-verified): hp/armor/role
  float hp = 0, hpMax = 0;
  bool hasArmor = false;
  uint32_t role = 0xFFFFFFFF;
};

// rev17: fill hp/armor/role using the class layouts from
// global-metadata.dat (see include/nzl/config.h). Three bulk rounds per
// batch of entities; every value is sanity-checked - on any doubt the
// field stays 0 and simply is not drawn.
static void enrich_entities(IMemory& m, uint32_t pid, std::vector<Entity>& out) {
  // rev18: throttle to ~1 Hz (was every read cycle) and keep each bulk
  // request list <= 64 entries (driver scatter limit). The old 21-entity
  // batches pushed up to 105 reqs and stalled the shared driver channel.
  static ULONGLONG tEnrich = 0;
  static unsigned enrichCalls = 0, enrichHp = 0, enrichAr = 0, enrichRole = 0;
  ULONGLONG nowE = GetTickCount64();
  if (tEnrich && nowE - tEnrich < 1000) return;
  tEnrich = nowE;
  auto sane_hp = [](float cur, float mx) {
    return mx > 0.5f && mx < 1.0e6f && cur > -2.0f && cur < mx * 3.0f + 64.0f;
  };
  auto f32v = [](const uint8_t* p) { float v; std::memcpy(&v, p, 4); return v; };
  auto u32v = [](const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; };
  enrichHp = enrichAr = enrichRole = 0;
  size_t i = 0;
  while (i < out.size()) {
    size_t n = (out.size() - i > 12) ? 12 : (out.size() - i);
    uint64_t dataP[12] = {}, cfgP[12] = {}, pmP[12] = {};
    // round 1: Data / Config / PrivateModel pointers
    {
      std::vector<BulkReq> r;
      r.reserve(n * 3);
      for (size_t k = 0; k < n; ++k) {
        r.push_back({out[i + k].addr + kOffEntData, (uint32_t)(k * 24), 8});
        r.push_back({out[i + k].addr + kOffEntConfig, (uint32_t)(k * 24 + 8), 8});
        r.push_back({out[i + k].addr + kOffEntPrivateM, (uint32_t)(k * 24 + 16), 8});
      }
      uint8_t b[12 * 24] = {};
      if (!m.bulk_read(pid, r, (uint32_t)(n * 24), b)) { i += n; continue; }
      for (size_t k = 0; k < n; ++k) {
        std::memcpy(&dataP[k], b + k * 24, 8);
        std::memcpy(&cfgP[k], b + k * 24 + 8, 8);
        std::memcpy(&pmP[k], b + k * 24 + 16, 8);
      }
    }
    uint64_t privDataP[12] = {}, commonP[12] = {}, healthM[12] = {};
    uint32_t maxCfg[12] = {};
    float armorPm[12] = {};
    // round 2: PrivateData ptr, CommonData ptr, MaxHealth, Armor, HealthModel ptr
    {
      std::vector<BulkReq> r;
      r.reserve(n * 5);
      for (size_t k = 0; k < n; ++k) {
        if (canonical_ref(dataP[k])) {
          r.push_back({dataP[k] + kOffDataPrivate, (uint32_t)(k * 40), 8});
          r.push_back({dataP[k] + kOffDataCommon, (uint32_t)(k * 40 + 8), 8});
        }
        if (canonical_ref(cfgP[k]))
          r.push_back({cfgP[k] + kOffCfgMaxHealth, (uint32_t)(k * 40 + 16), 4});
        if (canonical_ref(pmP[k])) {
          r.push_back({pmP[k] + kOffPrivMArmor, (uint32_t)(k * 40 + 20), 4});
          r.push_back({pmP[k] + kOffPrivMHealth, (uint32_t)(k * 40 + 24), 8});
        }
      }
      uint8_t b[12 * 40] = {};
      if (r.empty() || !m.bulk_read(pid, r, (uint32_t)(n * 40), b)) { i += n; continue; }
      for (size_t k = 0; k < n; ++k) {
        std::memcpy(&privDataP[k], b + k * 40, 8);
        std::memcpy(&commonP[k], b + k * 40 + 8, 8);
        std::memcpy(&maxCfg[k], b + k * 40 + 16, 4);
        std::memcpy(&armorPm[k], b + k * 40 + 20, 4);
        std::memcpy(&healthM[k], b + k * 40 + 24, 8);
      }
    }
    // round 3: Health value, Role, HealthModel cur/max, CommonData.IsDead
    {
      std::vector<BulkReq> r;
      r.reserve(n * 5);
      for (size_t k = 0; k < n; ++k) {
        if (canonical_ref(privDataP[k]))
          r.push_back({privDataP[k] + kOffPrivDataHealth, (uint32_t)(k * 24), 4});
        if (canonical_ref(commonP[k])) {
          r.push_back({commonP[k] + kOffCommonRole, (uint32_t)(k * 24 + 4), 4});
          r.push_back({commonP[k] + kOffCommonIsDead, (uint32_t)(k * 24 + 8), 1});
        }
        if (canonical_ref(healthM[k])) {
          r.push_back({healthM[k] + kOffHealthCur, (uint32_t)(k * 24 + 12), 4});
          r.push_back({healthM[k] + kOffHealthMax, (uint32_t)(k * 24 + 16), 4});
        }
      }
      uint8_t b[12 * 24] = {};
      if (r.empty() || !m.bulk_read(pid, r, (uint32_t)(n * 24), b)) { i += n; continue; }
      for (size_t k = 0; k < n; ++k) {
        Entity& e = out[i + k];
        float hmCur = f32v(b + k * 24 + 12);
        float hmMax = f32v(b + k * 24 + 16);
        float cur = 0, mx = 0;
        if (canonical_ref(healthM[k]) && sane_hp(hmCur, hmMax)) {
          cur = hmCur; mx = hmMax;                 // HealthModel: authoritative
        } else {
          uint32_t rawH = u32v(b + k * 24);        // PrivateData.Health: int or float
          uint32_t rawM = maxCfg[k];
          float fh = f32v(b + k * 24), fm = f32v((const uint8_t*)&maxCfg[k]);
          if (sane_hp(fh, fm)) { cur = fh; mx = fm; }
          else if (rawH <= rawM + 64 && rawM > 0 && rawM < 1000000) {
            cur = (float)rawH; mx = (float)rawM;   // plain integers
          }  // else: leave hp 0 (not drawn)
        }
        if (mx > 0) { e.hp = cur; e.hpMax = mx; ++enrichHp; }
        if (canonical_ref(pmP[k])) {
          float ar = armorPm[k];
          if (ar == ar && ar > 0.01f && ar < 100000.0f) { e.hasArmor = true; ++enrichAr; }
        }
        if (canonical_ref(commonP[k])) {
          uint32_t role = u32v(b + k * 24 + 4);
          if (role < 64) { e.role = role; ++enrichRole; }
          if (b[k * 24 + 8]) e.dead = true;        // secondary dead confirm
        }
      }
    }
    i += n;
  }
  if ((++enrichCalls % 10) == 1)
    nlog("[NZL] enrich: %u hp, %u armor, %u role (of %zu ents)\n",
         enrichHp, enrichAr, enrichRole, out.size());
}

static void calibrate_basis(const Camera& raw, const std::vector<Entity>& ents,
                            int W, int H) {
  // The local player rides 2..16 m from the camera in third person, but
  // another player can stand closer - score the three nearest entities.
  const Entity* pool[64] = {};
  int np = 0;
  for (auto& e : ents) {
    if (!e.addr || e.dist > 16.0f) continue;
    if (np < 64) pool[np++] = &e;
  }
  const Entity* near3[3] = {};
  for (int k = 0; k < 3; ++k) {
    const Entity* b = nullptr;
    int bi = -1;
    for (int i = 0; i < np; ++i)
      if (pool[i] && (!b || pool[i]->dist < b->dist)) { b = pool[i]; bi = i; }
    near3[k] = b;
    if (bi >= 0) pool[bi] = nullptr;
  }
  if (!near3[0]) return;
  int cur = g_basis_mode;
  int best = cur < 0 ? 0 : cur;
  float best_sc = -1e9f, cur_sc = -1e9f;
  for (int mode = 0; mode < 4; ++mode) {
    Vec3 r{}, u{}, f{};
    if (!basis_for_mode(raw, mode, r, u, f)) continue;
    float sc = 0.0f;
    if (u.y > 0.5f) sc += 1.0f; // gravity sanity (level camera)
    float s2best = 0.0f;
    for (int k = 0; k < 3; ++k) {
      if (!near3[k]) continue;
      Vec2 sp{};
      if (!w2s(near3[k]->pos, raw.pos, f, r, u, g_settings.fov, W, H, sp))
        continue;
      bool bottom = sp.x > 0.30f * W && sp.x < 0.70f * W &&
                    sp.y > 0.50f * H && sp.y < 1.02f * H;
      if (bottom) {
        float s2 = 3.0f - std::fabs(sp.x - 0.5f * W) / (0.2f * W);
        if (s2 > s2best) s2best = s2;
      }
    }
    sc += s2best;
    if (cur == mode) cur_sc = sc;
    if (sc > best_sc) { best_sc = sc; best = mode; }
  }
  if (cur < 0) {
    if (best_sc >= 3.0f) {
      g_basis_mode = best;
      nlog("[NZL] basis mode = %d (%s %s)\n", best, best < 2 ? "quat" : "rows",
           (best & 1) ? "transposed" : "asis");
    }
  } else if (cur_sc < 1.0f && best_sc >= 3.5f && best != cur) {
    g_basis_mode = best;
    nlog("[NZL] basis mode -> %d (recalibrated)\n", best);
  }
}

// Per-char fields via bulk batches (pos 12 B @+0x10, team 4 B @+0x38,
// dead 1 B @+0xf0). 64 entries / 3 per char = 21 chars per round trip.
static void read_entities(IMemory& m, uint32_t pid, const std::vector<uint64_t>& chars,
                          const Camera& cam, const Settings& s,
                          const std::vector<std::array<char, 24>>* names,
                          const FieldProbe& fp,
                          std::vector<Entity>& out) {
  out.clear();
  out.reserve(chars.size());
  // Dynamic probed offsets win; static config offsets are the fallback.
  const uint64_t pos_off = fp.pos_off >= 0 ? (uint64_t)fp.pos_off : kOffCharPos;
  const int pos_deref = fp.pos_deref;
  size_t i = 0;
  while (i < chars.size()) {
    size_t n = (chars.size() - i > 21) ? 21 : (chars.size() - i);
    uint8_t buf[21 * 17] = {};
    uint8_t have[21] = {};
    std::vector<BulkReq> reqs;
    reqs.reserve(n * 3);
    // Indirect position (rev11): pos vec3 lives inside a child object.
    uint64_t inner[21] = {};
    if (pos_deref >= 0) {
      std::vector<BulkReq> pre;
      pre.reserve(n);
      for (size_t k = 0; k < n; ++k)
        if (chars[i + k]) pre.push_back({chars[i + k] + pos_off, (uint32_t)(k * 8), 8});
      if (!pre.empty()) m.bulk_read(pid, pre, (uint32_t)(n * 8), inner);
    }
    for (size_t k = 0; k < n; ++k) {
      uint64_t ch = chars[i + k];
      if (!ch) continue;
      uint64_t pos_addr = ch + pos_off;
      if (pos_deref >= 0) {
        if (!canonical_ref(inner[k])) continue;
        uint64_t a2 = inner[k] + (uint64_t)pos_deref;
        if (fp.pos_deref2 >= 0) {
          uint64_t inner2 = 0;
          if (!m.read(pid, a2, &inner2, 8) || !canonical_ref(inner2)) continue;
          pos_addr = inner2 + (uint64_t)fp.pos_deref2;
        } else {
          pos_addr = a2;
        }
      }
      have[k] = 1;
      reqs.push_back({pos_addr, (uint32_t)(k * 17), 12});
      reqs.push_back({ch + kOffCharTeam, (uint32_t)(k * 17 + 12), 4});
      reqs.push_back({ch + kOffCharDead, (uint32_t)(k * 17 + 16), 1});
    }
    if (!reqs.empty() && m.bulk_read(pid, reqs, (uint32_t)(n * 17), buf)) {
      for (size_t k = 0; k < n; ++k) {
        Entity e;
        e.addr = chars[i + k];
        if (!e.addr || !have[k]) continue;
        std::memcpy(&e.pos, buf + k * 17, 12);
        if (!finite(e.pos)) continue;
        // Empty slots: exact-zero misses denormals from pointer bytes.
        if (std::fabs(e.pos.x) < 0.01f && std::fabs(e.pos.y) < 0.01f &&
            std::fabs(e.pos.z) < 0.01f) continue;
        std::memcpy(&e.team, buf + k * 17 + 12, 4);
        e.dead = buf[k * 17 + 16] != 0;
        // NOTE: dead is never dropped - if the offset drifts, dropping
        // would erase everyone. Dead players are drawn dimmed instead.
        if (names && i + k < names->size())
          std::memcpy(e.name, (*names)[i + k].data(), sizeof(e.name));
        e.dist = length(sub(e.pos, cam.pos));
        if (e.dist > s.max_dist) continue;
        out.push_back(e);
      }
    }
    i += n;
  }
  enrich_entities(m, pid, out); // rev17: hp/armor/role (metadata layouts)
}

struct LootItem {
  Vec3 pos{};
  uint32_t type = 0;
  uint64_t type_ptr = 0;
  float dist = 0;
  Vec2 screen{};
  bool onscreen = false;
  int category = 0;
  char name[40] = {};
};

// Read up to 18 chars of many managed strings in bulk (2 slots per
// string, 26 strings per round trip).
static void read_str_batch(IMemory& m, uint32_t pid,
                           const std::vector<uint64_t>& ptrs,
                           std::vector<std::array<char, 24>>& out) {
  out.assign(ptrs.size(), {});
  size_t i = 0;
  while (i < ptrs.size()) {
    size_t n = (ptrs.size() - i > 26) ? 26 : (ptrs.size() - i);
    uint8_t buf[26 * 40] = {};
    std::vector<BulkReq> reqs;
    reqs.reserve(n * 2);
    for (size_t k = 0; k < n; ++k) {
      if (!ptrs[i + k]) continue;
      reqs.push_back({ptrs[i + k] + 0x10, (uint32_t)(k * 40), 4});
      reqs.push_back({ptrs[i + k] + 0x14, (uint32_t)(k * 40 + 4), 36});
    }
    if (!reqs.empty() && m.bulk_read(pid, reqs, (uint32_t)(n * 40), buf)) {
      for (size_t k = 0; k < n; ++k) {
        uint32_t len = 0;
        std::memcpy(&len, buf + k * 40, 4);
        char* dst = out[i + k].data();
        if (!len || len > 32) continue;
        uint32_t cn = len > 18 ? 18 : len;
        bool ok = true;
        for (uint32_t w = 0; w < cn; ++w) {
          uint16_t wc = 0;
          std::memcpy(&wc, buf + k * 40 + 4 + w * 2, 2);
          if (wc < 32 || wc > 126) { ok = false; break; }
          dst[w] = (char)wc;
        }
        if (!ok) dst[0] = 0;
      }
    }
    i += n;
  }
}

// Player names: cached, refreshed at a slow cadence (names never move).
static void refresh_names(IMemory& m, uint32_t pid,
                          const std::vector<uint64_t>& refs, FieldProbe& fp,
                          std::vector<std::array<char, 24>>& names,
                          ULONGLONG now, ULONGLONG ms) {
  static ULONGLONG t_last = 0;
  if (refs.empty()) return;
  if (t_last && now - t_last < ms) return;
  t_last = now;
  probe_fields(m, pid, refs, {}, fp); // attempts spread over the cadence
  if (fp.name_off < 0) return;
  std::vector<uint64_t> ptrs(refs.size(), 0);
  size_t i = 0;
  while (i < refs.size()) {
    size_t n = (refs.size() - i > kShmBulkMax) ? kShmBulkMax : (refs.size() - i);
    std::vector<BulkReq> reqs;
    reqs.reserve(n);
    for (size_t k = 0; k < n; ++k)
      reqs.push_back({refs[i + k] + (uint64_t)fp.name_off, (uint32_t)(k * 8), 8});
    if (!m.bulk_read(pid, reqs, (uint32_t)(n * 8), ptrs.data() + i)) return;
    i += n;
  }
  read_str_batch(m, pid, ptrs, names);
}

// Loot: positions are static on the ground, so the whole list is
// refreshed at a slow cadence and only re-projected per frame.
static void refresh_loot(IMemory& m, uint32_t pid, const Chain& c,
                         const Camera& cam, const Settings& s, FieldProbe& fp,
                         ListCache& cache, std::vector<LootItem>& out,
                         ULONGLONG now, ULONGLONG ms) {
  uint64_t arr = 0;
  if (!read_u64(m, pid, c.world + kOffLootListInWorld, arr)) arr = 0;
  if (!refresh_list(m, pid, arr, c.world, cache, now, ms)) {
    // Fallback harvest for unknown loot list layouts (Dictionary etc.).
    // rev12: throttled to 5 s - it is RTT-heavy.
    static ULONGLONG t_lh = 0;
    if (now - t_lh < 5000) {
      if (cache.refs.empty()) out.clear();
      return;
    }
    t_lh = now;
    std::vector<uint64_t> hv;
    if (harvest_refs(m, pid, arr, c.world, hv, true)) {
      cache.refs.swap(hv);
      cache.ok = true;
      cache.li.shape = -1;
    } else {
      if (cache.refs.empty()) out.clear();
      return;
    }
  }
  probe_fields(m, pid, {}, cache.refs, fp);
  out.clear();
  out.reserve(cache.refs.size());
  // Item data: pos + type per item, 2 slots each.
  size_t i = 0;
  while (i < cache.refs.size()) {
    size_t n = (cache.refs.size() - i > 26) ? 26 : (cache.refs.size() - i);
    uint8_t buf[26 * 20] = {};
    std::vector<BulkReq> reqs;
    reqs.reserve(n * 2);
    for (size_t k = 0; k < n; ++k) {
      uint64_t it = cache.refs[i + k];
      if (!it) continue;
      reqs.push_back({it + kOffLootPos, (uint32_t)(k * 20), 12});
      if (fp.type_off >= 0)
        reqs.push_back({it + (uint64_t)fp.type_off, (uint32_t)(k * 20 + 12), 8});
      else
        reqs.push_back({it + kOffLootType, (uint32_t)(k * 20 + 12), 8});
    }
    if (!reqs.empty() && m.bulk_read(pid, reqs, (uint32_t)(n * 20), buf)) {
      for (size_t k = 0; k < n; ++k) {
        LootItem li;
        std::memcpy(&li.pos, buf + k * 20, 12);
        uint64_t ty = 0;
        std::memcpy(&ty, buf + k * 20 + 12, 8);
        if (fp.type_off >= 0) {
          li.type_ptr = ty; // managed string ptr, resolved below
        } else {
          li.type = (uint32_t)ty;
          li.category = 0;
        }
        if (!finite(li.pos)) continue;
        li.dist = length(sub(li.pos, cam.pos));
        if (cam.ok && li.dist > s.max_dist) continue;
        out.push_back(li);
      }
    }
    i += n;
  }
  if (fp.type_off >= 0 && !out.empty()) {
    std::vector<uint64_t> ptrs(out.size());
    for (size_t k = 0; k < out.size(); ++k) ptrs[k] = out[k].type_ptr;
    std::vector<std::array<char, 24>> strs;
    read_str_batch(m, pid, ptrs, strs);
    for (size_t k = 0; k < out.size(); ++k) {
      const char* id = strs[k].data();
      if (!id[0]) continue;
      // Reference item table: exact display names (tools/RE_ROBRUN.md #9).
      const ItemInfo* info = find_item(id);
      if (info) {
        std::strncpy(out[k].name, info->name, sizeof(out[k].name) - 1);
        out[k].name[sizeof(out[k].name) - 1] = 0;
        switch (info->cat) {
          case ItemCat_Cameras:  out[k].category = 4; break; // kWorldCats Cameras
          case ItemCat_Trunks:   out[k].category = 2; break; // Vehicles
          case ItemCat_Cargo:    out[k].category = 5; break; // Cargo
          case ItemCat_Bushes:   out[k].category = 9; break; // Hide Spots
          case ItemCat_Alarms:   out[k].category = 3; break; // Alarms
          default: out[k].category = loot_category_of(id); break;
        }
      } else {
        std::strncpy(out[k].name, id, sizeof(out[k].name) - 1);
        out[k].name[sizeof(out[k].name) - 1] = 0;
        out[k].category = loot_category_of(out[k].name);
      }
    }
  }
}

// ---------------------------------------------------------------- painting
struct Pal { COLORREF enemy, team, dead, loot, text; };

static void draw_text(HDC hdc, int x, int y, COLORREF c, const char* fmt, ...) {
  char buf[128];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, c);
  TextOutA(hdc, x, y, buf, (int)std::strlen(buf));
}

// Target-bone heights above the position anchor (meters). Matches the
// reference hitbox selector: Head / Neck / Chest / Stomach / Nearest.
static float bone_height(int bone) {
  switch (bone) {
    case 0:  return 1.75f;  // Head
    case 1:  return 1.55f;  // Neck
    case 2:  return 1.35f;  // Chest
    case 3:  return 1.10f;  // Stomach
    default: return 0.95f;  // Pelvis
  }
}
static Vec3 bone_offset(int bone) { return {0, bone_height(bone), 0}; }

// Humanized smooth aim: exponential approach + distance-scaled speed +
// sub-pixel creep so it always reaches the target. This is the standard
// "smooth aim" behavior of public cheats.
static void do_aim(const Settings& s, const Camera& cam, const std::vector<Entity>& ents,
                   int W, int H, uint64_t& sticky) {
  // Keep sticky target while it is valid.
  const Entity* target = nullptr;
  if (!s.aim_target_switch && sticky) {
    for (auto& e : ents)
      if (e.addr == sticky && e.onscreen &&
          (!e.dead || !s.ignore_knocked)) { target = &e; break; }
  }
  if (!target) {
    float best = s.aim_fov;
    for (auto& e : ents) {
      if (!e.onscreen) continue;
      if (e.dead && s.ignore_knocked) continue; // target filter: knocked
      // ignore_civilians / ignore_clan: gated (needs role/clan fields,
      // see tools/OFFSETS.md) - switches persist but do not filter yet.
      float dx = e.screen.x - W / 2.0f, dy = e.screen.y - H / 2.0f;
      float d = std::sqrt(dx * dx + dy * dy);
      if (d < best) { best = d; target = &e; }
    }
    sticky = target ? target->addr : 0;
  }
  if (!target) return;

  // Aim at the selected target point. "Nearest" = the body point closest
  // to the crosshair (reference: Ближайшая).
  int bone = s.aim_bone;
  if (bone == 4) {
    float bestD = 1e12f;
    for (int b = 0; b < 4; ++b) {
      Vec2 tp{};
      if (!w2s(add(target->pos, bone_offset(b)), cam.pos, cam.fwd, cam.right,
               cam.up, s.fov, W, H, tp)) continue;
      float ddx = tp.x - W / 2.0f, ddy = tp.y - H / 2.0f;
      float d = ddx * ddx + ddy * ddy;
      if (d < bestD) { bestD = d; bone = b; }
    }
  }
  Vec3 aimWorld = add(target->pos, bone_offset(bone));
  Vec2 ap{};
  if (!w2s(aimWorld, cam.pos, cam.fwd, cam.right, cam.up, s.fov, W, H, ap)) return;

  float dx = ap.x - W / 2.0f;
  float dy = ap.y - H / 2.0f;
  float dist = std::sqrt(dx * dx + dy * dy);
  if (dist < 1.0f) return; // on target

  // smooth: fraction of remaining distance per tick (higher = slower).
  float sm = s.aim_smooth < 1.0f ? 1.0f : s.aim_smooth;
  float frac = 1.0f / sm;
  // Humanize: slower when far (start), slower when very close (settle).
  float near_ease = dist < 40.0f ? (dist / 40.0f) : 1.0f;
  float far_ease = dist > s.aim_fov * 0.6f ? 0.75f : 1.0f;
  float step = frac * (0.30f + 0.70f * near_ease) * far_ease;

  float mx = dx * step, my = dy * step;
  // Sub-pixel creep: never stall before reaching the target.
  if (std::fabs(mx) < 0.5f && std::fabs(my) < 0.5f) {
    mx = (dx > 0 ? 0.55f : -0.55f);
    my = (dy > 0 ? 0.55f : -0.55f);
    if (dist < 1.5f) { mx *= 0.3f; my *= 0.3f; }
  }
  INPUT in{};
  in.type = INPUT_MOUSE;
  in.mi.dx = (LONG)std::lround(mx);
  in.mi.dy = (LONG)std::lround(my);
  in.mi.dwFlags = MOUSEEVENTF_MOVE;
  SendInput(1, &in, sizeof(in));
}

// ---------------------------------------------------------------- attach
static bool g_chain_ok = false;

// rev14 (test #8): the menu is an overlay over the game - the cursor
// must stay INSIDE the game window while it is open. Without a clip the
// mouse flies off to the second monitor and the game is unplayable.
static HWND g_gameWin = 0;
static LONG g_gameWinArea = 0;
static BOOL CALLBACK enum_game_win(HWND h, LPARAM lp) {
  DWORD wpid = 0;
  GetWindowThreadProcessId(h, &wpid);
  if (wpid != (DWORD)lp || !IsWindowVisible(h)) return TRUE;
  RECT rc{};
  GetClientRect(h, &rc);
  LONG a = (rc.right - rc.left) * (rc.bottom - rc.top);
  if (a > g_gameWinArea) { g_gameWinArea = a; g_gameWin = h; }
  return TRUE;
}
static void clip_cursor_to_game() {
  static uint32_t tpid = 0;
  uint32_t pid = find_pid(L"ROB RUN.exe");
  if (!pid) return;
  if (pid != tpid || !IsWindow(g_gameWin)) {
    tpid = pid;
    g_gameWin = 0;
    g_gameWinArea = 0;
    EnumWindows(enum_game_win, (LPARAM)pid);
  }
  if (!g_gameWin) return;
  RECT rc{};
  GetClientRect(g_gameWin, &rc);
  POINT tl{rc.left, rc.top}, br{rc.right, rc.bottom};
  ClientToScreen(g_gameWin, &tl);
  ClientToScreen(g_gameWin, &br);
  RECT clip{tl.x, tl.y, br.x, br.y};
  ClipCursor(&clip);
}

// Full kernel heap scan for the Game instance (validated by klass
// headers on every chain hop). Pages the scan until found, the heap is
// exhausted, or `stop` is raised. Used at attach AND to reconnect after
// loading screens (lobby<->match) recreate the object graph.
static uint64_t find_game(IMemory& mem, uint32_t pid, const uint64_t* kp,
                          volatile LONG* stop = nullptr) {
  uint64_t resume = 0;
  while (true) {
    if (stop && InterlockedCompareExchange(stop, 0, 0)) return 0;
    std::vector<uint64_t> cands;
    if (!mem.scan(pid, kp[0], resume, 0x100, cands)) return 0;
    for (uint64_t cand : cands) {
      Chain c;
      if (!resolve_chain(mem, pid, cand, c)) continue;
      uint64_t h = 0;
      if (!read_u64(mem, pid, c.game_model, h) || h != kp[1]) continue;
      if (!read_u64(mem, pid, c.battle, h) || h != kp[2]) continue;
      if (!read_u64(mem, pid, c.entities, h) || h != kp[3]) continue;
      if (!read_u64(mem, pid, c.world, h) || h != kp[4]) continue;
      if (!read_u64(mem, pid, c.camera, h) || h != kp[5]) continue;
      return cand;
    }
    if (!resume) return 0;
  }
}

// Background data thread: ALL game discovery runs OFF the render loop —
// chain resolve, list discovery, field probes, names, loot. The render
// thread only reads a snapshot and does camera + entity bulk reads, so
// the menu stays instant even while discovery is scanning (rev6 fix).
static struct ScanState {
  IMemory* mem = nullptr;
  uint32_t pid = 0;
  uint64_t kp[6] = {};
  volatile LONG64 found = 0; // Game instance, 0 = rescan needed
  volatile LONG stop = 0;
  volatile LONG stage = 2;   // attach progress for the diag line
} g_scan;

struct Snapshot {
  Chain chain{};
  bool chain_ok = false;
  std::vector<uint64_t> chars;
  std::vector<std::array<char, 24>> names;
  std::vector<LootItem> loot;
  FieldProbe fp{};
};
static CRITICAL_SECTION g_snapCs;
static Snapshot g_snap;

static DWORD WINAPI DataThreadProc(LPVOID) {
  IMemory& mem = *g_scan.mem;
  const uint32_t pid = g_scan.pid;

  // -- attach: GameAssembly -> klass RVAs -> Game instance --
  while (!InterlockedCompareExchange(&g_scan.stop, 0, 0)) {
    uint64_t ga = find_game_assembly(mem, pid);
    if (ga) {
      struct K { uint64_t rva; const char* name; };
      const K klasses[] = {
        {kKlassGame, "Game"}, {kKlassGameModel, "GameModel"},
        {kKlassBattleModel, "BattleModel"},
        {kKlassBattleEntities, "BattleEntitiesModel"},
        {kKlassWorldEntities, "WorldEntitiesModel"},
        {kKlassBattleCamera, "BattleCameraModel"},
      };
      InterlockedExchange(&g_scan.stage, 3);
      bool all = true;
      for (int i = 0; i < 6; ++i) {
        // IL2CPP metadata can lag behind the module load - poll, don't fail.
        int tries = 0;
        while (!validate_klass(mem, pid, ga, klasses[i].rva, klasses[i].name)) {
          if (InterlockedCompareExchange(&g_scan.stop, 0, 0)) return 0;
          if (!find_pid(L"ROB RUN.exe")) return 0;
          if (++tries > 30) { all = false; break; }
          Sleep(250);
        }
        if (!all) break;
        mem.read(pid, ga + klasses[i].rva, &g_scan.kp[i], 8);
      }
      if (all) {
        nlog("[NZL] classes OK (background attach).\n");
        break;
      }
    }
    if (!InterlockedCompareExchange(&g_scan.stop, 0, 0))
      nlog("[NZL] waiting for GameAssembly.dll...\n");
    Sleep(400);
  }
  if (InterlockedCompareExchange(&g_scan.stop, 0, 0)) return 0;
  InterlockedExchange(&g_scan.stage, 4);

  ListCache charsCache, lootCache;
  FieldProbe fp;
  std::vector<std::array<char, 24>> entNames;
  std::vector<LootItem> lootItems;
  Chain chain{};
  bool chain_ok = false;
  ULONGLONG tResolve = 0, tChainFail = 0;
  int innerOff = -2;        // wrapper-entry drill: -2 unknown, -1 direct
  ULONGLONG tInnerProbe = 0, tHarvest = 0, tRediscover = 0;

  while (!InterlockedCompareExchange(&g_scan.stop, 0, 0)) {
    LONG64 g = InterlockedCompareExchange64(&g_scan.found, 0, 0);
    if (!g) {
      // rev16: cached instance first (instant attach on overlay restart)
      uint64_t cg = read_game_cache();
      if (cg) {
        Chain tc{};
        if (resolve_chain(mem, pid, cg, tc)) {
          g = (LONG64)cg;
          InterlockedExchange64(&g_scan.found, g);
          nlog("[NZL] Game=0x%llx (cached session)\n", (unsigned long long)cg);
        } else {
          del_game_cache();
          nlog("[NZL] cached Game stale - scanning\n");
        }
      }
    }
    if (!g) {
      InterlockedExchange(&g_scan.stage, 4);
      uint64_t gg = find_game(mem, pid, g_scan.kp, &g_scan.stop);
      if (gg) {
        g = gg; // must adopt it: resolve_chain below uses g
        InterlockedExchange64(&g_scan.found, (LONG64)gg);
        write_game_cache(gg);
        nlog("[NZL] Game=0x%llx (kernel scan)\n", (unsigned long long)gg);
      } else {
        static unsigned scanTries = 0;
        if ((++scanTries % 10) == 1)
          nlog("[NZL] kernel scan: no Game yet (attempt %u)\n", scanTries);
        Sleep(500);
        continue;
      }
    }
    ULONGLONG now = GetTickCount64();
    if (now - tResolve > 400) {
      tResolve = now;
      bool was_ok = chain_ok;
      chain_ok = resolve_chain(mem, pid, (uint64_t)g, chain);
      if (chain_ok != was_ok) {
        if (chain_ok)
          nlog("[NZL] chain OK: GM=0x%llx BM=0x%llx BEM=0x%llx WEM=0x%llx "
               "cam=0x%llx chars=0x%llx\n",
               (unsigned long long)chain.game_model, (unsigned long long)chain.battle,
               (unsigned long long)chain.entities, (unsigned long long)chain.world,
               (unsigned long long)chain.camera, (unsigned long long)chain.chars);
        else
          nlog("[NZL] chain LOST - re-resolving\n");
      }
      if (chain_ok) {
        tChainFail = now;
        InterlockedExchange(&g_scan.stage, 5);
      } else if (now - tChainFail > 3000) {
        InterlockedExchange64(&g_scan.found, 0); // session gone: rescan
        tChainFail = now;
      }
    }
    if (chain_ok) {
      // rev12: shape discovery is RTT-heavy; once refs exist (harvest or
      // found) only re-discover every 2 minutes. The harvest keeps the set.
      if (chain.chars && (charsCache.refs.empty() || now - tRediscover > 120000)) {
        tRediscover = now;
        // rev15: reference-binary EXACT walk first (array of structs,
        // entry+0x30 -> entity). Blind discovery is only the fallback.
        std::vector<uint64_t> rw;
        uint32_t stride = 0;
        if (reference_walk(mem, pid, chain.chars, rw, &stride)) {
          nlog("[NZL] reference walk: %zu ents, stride 0x%x\n", rw.size(), stride);
          charsCache.refs.swap(rw);
          innerOff = -3; // already the real entity objects - never remap
        } else {
          nlog("[NZL] reference walk FAILED - discovery fallback\n");
          refresh_list(mem, pid, chain.chars, chain.world, charsCache, now, 350);
        }
      } else if (!chain.chars) {
        charsCache.ok = false;
      }
      if (charsCache.refs.empty() && now - tHarvest > 2000) {
        // Fallback: harvest entity refs out of the container blobs
        // (Dictionary / unknown list layouts). Throttled to 2 s and only
        // while no refs are known, so a working set stays stable.
        tHarvest = now;
        std::vector<uint64_t> hv;
        if (harvest_refs(mem, pid, chain.chars, chain.world, hv)) {
          charsCache.refs.swap(hv);
          innerOff = -2;
        }
      }
      charsCache.ok = !charsCache.refs.empty();
      static bool dumped = false;
      if (charsCache.ok && !dumped && chain.camera) {
        dumped = true;
        write_dump(mem, pid, chain, charsCache.refs);
      }
      if (charsCache.ok) {
        // Wrapper entries: resolve to the real entity objects once.
        if (innerOff == -2 ||
            (innerOff < 0 && innerOff != -3 && now - tInnerProbe > 30000)) {
          innerOff = probe_entity_inner(mem, pid, charsCache.refs);
          tInnerProbe = now;
        }
        remap_entities(mem, pid, innerOff, charsCache.refs);
        refresh_names(mem, pid, charsCache.refs, fp, entNames, now, 2000);
      }
      if (g_settings.loot) {
        Camera lc{};
        lc.pos = g_camPos;
        lc.ok = InterlockedCompareExchange(&g_camOk, 0, 0) != 0;
        refresh_loot(mem, pid, chain, lc, g_settings, fp, lootCache,
                     lootItems, now, 700);
      } else if (!lootItems.empty()) {
        lootItems.clear();
      }
    } else {
      charsCache.ok = false;
    }

    EnterCriticalSection(&g_snapCs);
    g_snap.chain = chain;
    g_snap.chain_ok = chain_ok;
    g_snap.chars = charsCache.refs;
    g_snap.names = entNames;
    g_snap.loot = lootItems;
    g_snap.fp = fp;
    LeaveCriticalSection(&g_snapCs);
    Sleep(120);
  }
  return 0;
}

// Transport diagnostics: when the driver is invisible, say exactly WHY
// (registry missing / which init step failed / section unopenable /
// handshake failing) instead of a generic "waiting for driver".
static void print_transport_diag() {
  HKEY h = NULL;
  LSTATUS r = RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\NaCoreFilter", 0, KEY_READ, &h);
  if (r != ERROR_SUCCESS) {
    nlog("[NZL] diag: registry key missing (normal after first attach; "
                "cache fallback used) or driver init never published (err=%lu)\n",
                (unsigned long)r);
    return;
  }
  DWORD st = 0, sz = 4;
  LSTATUS rs = RegQueryValueExW(h, L"InitStatus", NULL, NULL, (BYTE*)&st, &sz);
  WCHAR shm[64] = {0};
  DWORD ssz = sizeof(shm);
  RegQueryValueExW(h, L"Shm", NULL, NULL, (BYTE*)shm, &ssz);
  RegCloseKey(h);
  if (rs == ERROR_SUCCESS)
    nlog("[NZL] diag: driver InitStatus=%ld (5=ready, -2=SD, -3=section, -4=map)\n",
                (long)st);
  else
    nlog("[NZL] diag: registry key exists but no InitStatus (old driver build)\n");
  if (shm[0]) {
    WCHAR full[80];
    swprintf_s(full, L"Global\\%s", shm);
    HANDLE hm = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, full);
    if (!hm) {
      nlog("[NZL] diag: section not openable, GetLastError=%lu\n",
                  (unsigned long)GetLastError());
    } else {
      CloseHandle(hm);
      nlog("[NZL] diag: section OK - transport handshake/probe failing\n");
    }
  }
}

// ---------------------------------------------------------------- main
int main() {
  // 1 ms system timer granularity: the driver worker polls at 0.5 ms and
  // kernel waits quantise to the clock tick (15.6 ms by default). This
  // alone drops one round-trip from ~15 ms to ~1 ms.
  timeBeginPeriod(1);
  log_open();
  wchar_t logTxt[MAX_PATH + 40];
  swprintf_s(logTxt, L"[NZL] log file: %s\n", g_logPath);
  WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), logTxt, (DWORD)wcslen(logTxt), nullptr, nullptr);
  nlog("[NZL Studio overlay v2] INSERT=menu, END=exit, hold aim_key to aim.\n");
  nlog("[NZL] auto-attach: waits for driver + game, reconnects across loading screens.\n");

  // Declared before the first goto (C++ goto cannot bypass inits).
  HANDLE hScan = nullptr;
  WNDCLASSW wc{};
  HWND hwnd = nullptr;

  // -- 1. game process (NZL-Launch.ps1 starts it, or start it yourself) --
  uint32_t pid = 0;
  for (;;) {
    pid = find_pid(L"ROB RUN.exe");
    if (pid) break;
    nlog("[NZL] waiting for ROB RUN.exe (start the game or run NZL-Launch.ps1)...\n");
    Sleep(500);
  }
  nlog("[NZL] game pid=%lu\n", (unsigned long)pid);

  // -- 2. driver transport (NZL-LoadDriver.ps1 loads it) --
  for (;;) {
    if (!g_mem) g_mem = make_driver_memory();
    if (g_mem) {
      QueryResult probe{};
      if (g_mem->query_vm(pid, 0x10000, probe)) break;
      nlog("[NZL] transport mapped but handshake failed - retrying...\n");
      delete g_mem;
      g_mem = nullptr;
    } else {
      print_transport_diag();
    }
    nlog("[NZL] waiting for driver (run NZL-LoadDriver.ps1 as admin)...\n");
    Sleep(500);
  }
  IMemory& mem = *g_mem;
  nlog("[NZL] transport OK. Finding GameAssembly...\n");

  // -- 3..5 (GameAssembly, klass RVAs, Game instance) now run on the
  // background data thread: the window + menu appear IMMEDIATELY and
  // discovery can never block the render loop (rev6's 8s freeze fix).
  if (kOffCharStats == kUnknown)
    nlog("[NZL] HP/armor/role offsets: metadata-verified (global-metadata.dat).\n");
  if (kOffCarsList == kUnknown)
    nlog("[NZL] GATED: cars list offset - see tools/OFFSETS.md.\n");

  load_settings("nzl_settings.ini", g_settings);

  // --- Overlay window: transparent (colorkey black), click-through
  // while the menu is closed, topmost, no activation steal.
  wc = {};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"WindowsShellHost";
  wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
  RegisterClassW(&wc);
  hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE,
                         L"WindowsShellHost", L"Windows Shell Host", WS_POPUP,
                         0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                         nullptr, nullptr, wc.hInstance, nullptr);
  if (!hwnd) { nlog("[NZL] overlay window failed.\n"); goto fail; }
  SetLayeredWindowAttributes(hwnd, RGB(0, 0, 0), 0, LWA_COLORKEY);
  ShowWindow(hwnd, SW_SHOW);

  // Start the background data thread (attach + discovery + refresh).
  InitializeCriticalSection(&g_snapCs);
  g_scan.mem = &mem;
  g_scan.pid = pid;
  hScan = CreateThread(nullptr, 0, DataThreadProc, nullptr, 0, nullptr);

  {
    bool prevMenuKey = false;
    uint64_t sticky = 0;
    ULONGLONG tLastAlive = GetTickCount64();
    ULONGLONG tLastFps = GetTickCount64();
    int fps = 0, fpsShown = 0;

    HDC screenDc = GetDC(hwnd);
    HDC memDc = CreateCompatibleDC(screenDc);
    int SW = GetSystemMetrics(SM_CXSCREEN), SH = GetSystemMetrics(SM_CYSCREEN);
    HBITMAP bmp = CreateCompatibleBitmap(screenDc, SW, SH);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    HFONT font = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(memDc, font);

    bool running = true;
    while (running) {
      ULONGLONG tFrame = GetTickCount64();
      MSG msg{};
      while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) { running = false; break; }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
      if (!running) break;
      if (GetAsyncKeyState(VK_END) & 1) break;

      bool mk = (GetAsyncKeyState(g_settings.menu_key) & 1) != 0;
      if (mk != prevMenuKey && mk) {
        g_menu.open = !g_menu.open;
        // Menu open -> accept clicks; closed -> click-through.
        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (g_menu.open) ex &= ~WS_EX_TRANSPARENT;
        else ex |= WS_EX_TRANSPARENT;
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
        if (g_menu.open) clip_cursor_to_game(); // keep the mouse inside the game (rev14)
      }
      prevMenuKey = mk;

      // Cursor policy (rev14): menu open -> the mouse is CLIPPED to the
      // game window (an overlay menu needs the cursor, but it must never
      // escape to another monitor - test #8). free_cursor (explicit
      // setting) still releases the clip when the menu is closed.
      if (g_menu.open) clip_cursor_to_game();
      else if (g_settings.free_cursor) ClipCursor(nullptr);

      // Game liveness: exit (and unload driver) when ROB RUN closes.
      if (tFrame - tLastAlive > 2000) {
        tLastAlive = tFrame;
        if (!find_pid(L"ROB RUN.exe")) {
          nlog("[NZL] game exited — closing overlay.\n");
          del_game_cache(); // rev16: the instance dies with the session
          break;
        }
        if (g_settings.stream_proof)
          SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
        else
          SetWindowDisplayAffinity(hwnd, WDA_NONE);
      }

      // ---- Per-frame reading: camera + entity snapshot ONLY (<=4 driver
      // calls). Discovery/probes/names/loot run on the background data
      // thread and publish a snapshot - the render loop never blocks.
      Chain chain{};
      std::vector<uint64_t> charsRefs;
      std::vector<std::array<char, 24>> nameSnap;
      std::vector<LootItem> lootItems;
      FieldProbe fpSnap{};
      EnterCriticalSection(&g_snapCs);
      chain = g_snap.chain;
      g_chain_ok = g_snap.chain_ok;
      charsRefs = g_snap.chars;
      nameSnap = g_snap.names;
      lootItems = g_snap.loot;
      fpSnap = g_snap.fp;
      LeaveCriticalSection(&g_snapCs);

      static ULONGLONG acc_read = 0, acc_paint = 0;
      static int acc_frames = 0;
      ULONGLONG t_s0 = GetTickCount64();
      Camera cam{};
      if (g_chain_ok && chain.camera) {
        read_camera(mem, pid, chain, cam, g_settings.basis_quat);
        g_camPos = cam.pos;
        InterlockedExchange(&g_camOk, cam.ok ? 1 : 0);
      }

      std::vector<Entity> ents;
      if (cam.ok && !charsRefs.empty())
        read_entities(mem, pid, charsRefs, cam, g_settings, &nameSnap, fpSnap, ents);

      // rev15: calibrate the camera basis BEFORE projecting - the local
      // player (nearest entity) must land bottom-center in third person.
      if (cam.ok && !ents.empty()) {
        calibrate_basis(cam, ents, SW, SH);
        Vec3 br{}, bu{}, bf{};
        if (g_basis_mode >= 0 && basis_for_mode(cam, g_basis_mode, br, bu, bf)) {
          cam.right = br; cam.up = bu; cam.fwd = bf;
        }
      }

      // Project everything to screen (independent of any hover/aim state).
      if (cam.ok) {
        for (auto& e : ents) {
          e.onscreen = w2s(e.pos, cam.pos, cam.fwd, cam.right, cam.up,
                           g_settings.fov, SW, SH, e.screen);
        }
        for (auto& li : lootItems) {
          li.dist = length(sub(li.pos, cam.pos));
          li.onscreen = w2s(li.pos, cam.pos, cam.fwd, cam.right, cam.up,
                            g_settings.fov, SW, SH, li.screen);
        }
      }
      ULONGLONG t_s1 = GetTickCount64();
      acc_read += (t_s1 - t_s0);

      // rev11: persistent status line every 10 s - the log always shows
      // what each stage produced, without guessing.
      {
        static ULONGLONG t_stat = 0;
        if (tFrame - t_stat > 10000) {
          t_stat = tFrame;
          int onscr = 0;
          for (auto& e : ents) if (e.onscreen) ++onscr;
          int lon = 0;
          for (auto& li : lootItems) if (li.onscreen) ++lon;
          char samp[80] = "none";
          if (!ents.empty())
            std::snprintf(samp, sizeof(samp), "(%.0f,%.0f,%.0f) d=%.0f",
                          (double)ents[0].pos.x, (double)ents[0].pos.y,
                          (double)ents[0].pos.z, (double)ents[0].dist);
          nlog("[NZL] status: chain:%d cam:%d refs:%zu ents:%zu onscreen:%d "
               "loot:%zu onscreen:%d pos_off:%#x deref:%d deref2:%d name_off:%#x first:%s "
               "| frame: read %.1fms draw %.1fms n=%d\n",
               g_chain_ok ? 1 : 0, cam.ok ? 1 : 0, charsRefs.size(), ents.size(),
               onscr, lootItems.size(), lon, (unsigned)fpSnap.pos_off,
               fpSnap.pos_deref, fpSnap.pos_deref2, (unsigned)fpSnap.name_off, samp,
               acc_frames ? (double)acc_read / acc_frames : 0.0,
               acc_frames ? (double)acc_paint / acc_frames : 0.0, acc_frames);
          acc_read = acc_paint = 0;
          acc_frames = 0;
        }
      }

      // ---- Paint ----
      RECT rc{0, 0, SW, SH};
      HBRUSH bg = CreateSolidBrush(RGB(0, 0, 0));
      FillRect(memDc, &rc, bg);
      DeleteObject(bg);

      Pal pal{RGB(255, 80, 80), RGB(90, 200, 255), RGB(140, 140, 150),
              RGB(230, 210, 80), RGB(220, 220, 230)};

      if (cam.ok) {
        for (auto& e : ents) {
          if (!e.onscreen) continue;
          Vec3 head = add(e.pos, bone_offset(0));
          Vec2 hp{};
          if (!w2s(head, cam.pos, cam.fwd, cam.right, cam.up, g_settings.fov, SW, SH, hp))
            continue;
          COLORREF col = (e.dead && !g_settings.show_dead) ? pal.dead
                      : (g_settings.team_color ? (e.team ? pal.team : pal.enemy) : pal.enemy);
          HPEN pen = CreatePen(PS_SOLID, e.dead ? 1 : 2, col);
          HGDIOBJ oldPen = SelectObject(memDc, pen);
          HGDIOBJ oldBr = SelectObject(memDc, GetStockObject(NULL_BRUSH));

          float h = e.screen.y - hp.y;
          float w = h * 0.45f;
          if (g_settings.boxes && h > 4)
            Rectangle(memDc, (int)(e.screen.x - w), (int)hp.y,
                      (int)(e.screen.x + w), (int)e.screen.y);
          if (g_settings.hp && e.hpMax > 0 && h > 6) {
            // rev17: HP bar under the box (real values from HealthModel)
            float frac = e.hp / e.hpMax;
            if (frac < 0) frac = 0;
            if (frac > 1) frac = 1;
            int bw = (int)(w * 2);
            HBRUSH hb = CreateSolidBrush(frac > 0.5f ? RGB(60, 200, 60)
                        : frac > 0.2f ? RGB(210, 190, 40) : RGB(200, 50, 40));
            RECT rc{ (int)(e.screen.x - w), (int)e.screen.y + 3,
                     (int)(e.screen.x - w) + (int)(bw * frac), (int)e.screen.y + 7 };
            FillRect(memDc, &rc, hb);
            DeleteObject(hb);
            HPEN bg = CreatePen(PS_SOLID, 1, RGB(20, 20, 20));
            HGDIOBJ op2 = SelectObject(memDc, bg);
            HGDIOBJ ob2 = SelectObject(memDc, GetStockObject(NULL_BRUSH));
            Rectangle(memDc, (int)(e.screen.x - w), (int)e.screen.y + 3,
                      (int)(e.screen.x - w) + bw, (int)e.screen.y + 7);
            SelectObject(memDc, ob2);
            SelectObject(memDc, op2);
            DeleteObject(bg);
          }
          if (g_settings.tracers) {
            MoveToEx(memDc, SW / 2, SH - 1, nullptr);
            LineTo(memDc, (int)e.screen.x, (int)e.screen.y);
          }
          if (g_settings.skeleton) {
            // Bones gated: head->pelvis line only (estimate) until dumped.
            Vec3 pelvis = add(e.pos, bone_offset(2));
            Vec2 pp{};
            if (w2s(pelvis, cam.pos, cam.fwd, cam.right, cam.up, g_settings.fov, SW, SH, pp)) {
              MoveToEx(memDc, (int)hp.x, (int)hp.y, nullptr);
              LineTo(memDc, (int)pp.x, (int)pp.y);
            }
          }
          SelectObject(memDc, oldBr);
          SelectObject(memDc, oldPen);
          DeleteObject(pen);

          if (g_settings.labels) {
            char buf[96];
            int n = 0;
            if (e.name[0])
              n = std::snprintf(buf, sizeof(buf), "%s", e.name);
            else
              n = std::snprintf(buf, sizeof(buf), "#%u", e.team);
            if (g_settings.hp && e.hpMax > 0)
              n += std::snprintf(buf + n, sizeof(buf) - n, " %d/%d", (int)e.hp, (int)e.hpMax);
            if (g_settings.armor && e.hasArmor) n += std::snprintf(buf + n, sizeof(buf) - n, " AR");
            std::snprintf(buf + n, sizeof(buf) - n, " %.0fm", (double)e.dist);
            draw_text(memDc, (int)e.screen.x + (int)w + 4, (int)hp.y, col, "%s", buf);
          }
        }

        // Loot ESP.
        if (g_settings.loot) {
          for (auto& li : lootItems) {
            if (!li.onscreen || li.dist > g_settings.max_dist) continue;
            if (g_settings.loot_filter != 0 &&
                li.category != g_settings.loot_filter - 1)
              continue; // category filter (0 = show all)
            HPEN pen = CreatePen(PS_SOLID, 1, pal.loot);
            HGDIOBJ oldPen = SelectObject(memDc, pen);
            HGDIOBJ oldBr = SelectObject(memDc, GetStockObject(NULL_BRUSH));
            Rectangle(memDc, (int)li.screen.x - 3, (int)li.screen.y - 3,
                      (int)li.screen.x + 3, (int)li.screen.y + 3);
            SelectObject(memDc, oldBr);
            SelectObject(memDc, oldPen);
            DeleteObject(pen);
            if (g_settings.loot_name || g_settings.loot_distance || g_settings.loot_value) {
              char buf[64];
              int n = 0;
              buf[0] = 0;
              if (g_settings.loot_name) {
                if (li.name[0])
                  n = std::snprintf(buf, sizeof(buf), "%s", li.name);
                else
                  n = std::snprintf(buf, sizeof(buf), "Loot#%u", li.type);
              }
              if (g_settings.loot_value) n += std::snprintf(buf + n, sizeof(buf) - n, " ?");
              if (g_settings.loot_distance)
                std::snprintf(buf + n, sizeof(buf) - n, " %.0fm", (double)li.dist);
              draw_text(memDc, (int)li.screen.x + 5, (int)li.screen.y - 7, pal.loot, "%s", buf);
            }
          }
        }
      } else {
        draw_text(memDc, 12, 40, RGB(255, 160, 120),
                  g_chain_ok ? "[NZL] camera read failed - projection paused"
                             : "[NZL] reconnecting to game session (loading screen)... ESP will return");
      }

      // Radar (top-right).
      if (g_settings.radar && cam.ok) {
        int rw = 180, rh = 180, rx0 = SW - rw - 16, ry0 = 16;
        RECT rp{rx0, ry0, rx0 + rw, ry0 + rh};
        HBRUSH rb = CreateSolidBrush(RGB(12, 12, 18));
        FillRect(memDc, &rp, rb);
        DeleteObject(rb);
        HPEN rp2 = CreatePen(PS_SOLID, 1, RGB(139, 92, 246));
        HGDIOBJ oldPen = SelectObject(memDc, rp2);
        HGDIOBJ oldBr = SelectObject(memDc, GetStockObject(NULL_BRUSH));
        Rectangle(memDc, rp.left, rp.top, rp.right, rp.bottom);
        SelectObject(memDc, oldBr);
        SelectObject(memDc, oldPen);
        DeleteObject(rp2);
        float yaw = std::atan2(cam.fwd.x, cam.fwd.z);
        float cy = std::cos(yaw), sy = std::sin(yaw);
        float scale = (rw / 2.0f - 8) / (g_settings.radar_range > 1 ? g_settings.radar_range : 1);
        int cxr = rx0 + rw / 2, cyr = ry0 + rh / 2;
        for (auto& e : ents) {
          if (e.dead) continue;
          float dx = e.pos.x - cam.pos.x, dz = e.pos.z - cam.pos.z;
          float rxp = cy * dx - sy * dz;
          float ryp = sy * dx + cy * dz;
          int px = cxr + (int)(rxp * scale);
          int py = cyr - (int)(ryp * scale);
          if (px < rx0 + 2 || px > rx0 + rw - 2 || py < ry0 + 2 || py > ry0 + rh - 2) continue;
          COLORREF c = g_settings.team_color ? (e.team ? pal.team : pal.enemy) : pal.enemy;
          HBRUSH db = CreateSolidBrush(c);
          HBRUSH ob = (HBRUSH)SelectObject(memDc, db);
          HPEN dp = CreatePen(PS_SOLID, 1, c);
          HGDIOBJ op = SelectObject(memDc, dp);
          Ellipse(memDc, px - 3, py - 3, px + 4, py + 4); // player dot
          SelectObject(memDc, op);
          SelectObject(memDc, ob);
          DeleteObject(dp);
          DeleteObject(db);
        }
        // rev16: center dot = ME. Forward is up (radar rotates with the
        // view) - no arrow, just the marker circle.
        {
          HBRUSH mb = CreateSolidBrush(RGB(230, 210, 80));
          HBRUSH ob = (HBRUSH)SelectObject(memDc, mb);
          HPEN mp = CreatePen(PS_SOLID, 1, RGB(230, 210, 80));
          HGDIOBJ op = SelectObject(memDc, mp);
          Ellipse(memDc, cxr - 4, cyr - 4, cxr + 5, cyr + 5);
          SelectObject(memDc, op);
          SelectObject(memDc, ob);
          DeleteObject(mp);
          DeleteObject(mb);
        }
      }

      // Aim FOV circle.
      if (g_settings.aim && cam.ok) {
        HPEN fp = CreatePen(PS_SOLID, 1, RGB(139, 92, 246));
        HGDIOBJ oldPen = SelectObject(memDc, fp);
        HGDIOBJ oldBr = SelectObject(memDc, GetStockObject(NULL_BRUSH));
        int r = (int)g_settings.aim_fov;
        Ellipse(memDc, SW / 2 - r, SH / 2 - r, SW / 2 + r, SH / 2 + r);
        SelectObject(memDc, oldBr);
        SelectObject(memDc, oldPen);
        DeleteObject(fp);
      }

      // Watermark / status.
      draw_text(memDc, 12, SH - 46, RGB(168, 85, 247), "Rob Run");
      if (g_menu.open) {
        draw_text(memDc, 12, 12, RGB(168, 85, 247), "NZL Studio v2");
      } else {
        draw_text(memDc, 12, 12, RGB(140, 140, 160), "Menu: Insert   Exit: End");
      }
      if (g_settings.show_fps) {
        fps++;
        if (tFrame - tLastFps >= 1000) {
          fpsShown = fps; fps = 0; tLastFps = tFrame;
        }
        draw_text(memDc, 12, 48, RGB(140, 140, 160), "%d fps (%zu players)", fpsShown, ents.size());
      }
      // Always-on pipeline diagnostics: if ESP is empty this line shows
      // exactly which stage broke (chain/camera/char list/projection).
      {
        size_t on = 0;
        for (auto& e : ents) if (e.onscreen) ++on;
        draw_text(memDc, 12, 30, RGB(120, 220, 120),
                  "diag chain:%d cam:%d chars:%zu ents:%zu onscreen:%zu loot:%zu stage:%d",
                  (int)g_chain_ok, (int)cam.ok, charsRefs.size(),
                  ents.size(), on, lootItems.size(),
                  (int)InterlockedCompareExchange(&g_scan.stage, 0, 0));
      }

      // Menu.
      if (g_menu.open) g_menu.render(memDc, g_settings, SW, SH);

      BitBlt(screenDc, 0, 0, SW, SH, memDc, 0, 0, SRCCOPY);
      ULONGLONG t_s2 = GetTickCount64();
      acc_paint += (t_s2 - t_s1);
      ++acc_frames;

      // Menu actions.
      if (g_menu.pending_action) {
        switch (g_menu.pending_action) {
          case 1: save_settings("nzl_settings.ini", g_settings);
                  nlog("[NZL] settings saved.\n"); break;
          case 2: load_settings("nzl_settings.ini", g_settings);
                  nlog("[NZL] settings loaded.\n"); break;
          case 3: g_settings = Settings{};
                  nlog("[NZL] settings reset.\n"); break;
          case 4: nlog("[NZL] driver unload requested from menu.\n");
                  running = false; break;
        }
        g_menu.pending_action = 0;
      }

      // ---- Smooth aim ----
      if (g_settings.aim && cam.ok && (GetAsyncKeyState(g_settings.aim_key) & 0x8000))
        do_aim(g_settings, cam, ents, SW, SH, sticky);
      else if (!(GetAsyncKeyState(g_settings.aim_key) & 0x8000))
        sticky = 0;

      // Frame pacing.
      ULONGLONG dt = GetTickCount64() - tFrame;
      int budget = g_settings.fps_limit > 0 ? (1000 / g_settings.fps_limit) : 8;
      if ((int)dt < budget) Sleep(budget - (int)dt);
      else Sleep(1);
    }

    SelectObject(memDc, oldFont);
    DeleteObject(font);
    SelectObject(memDc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(memDc);
    ReleaseDC(hwnd, screenDc);
    DestroyWindow(hwnd);
  }

  // Stop the data thread BEFORE tearing the transport down.
  InterlockedExchange(&g_scan.stop, 1);
  if (hScan) {
    WaitForSingleObject(hScan, 15000);
    CloseHandle(hScan);
  }
  DeleteCriticalSection(&g_snapCs);

  save_settings("nzl_settings.ini", g_settings);
  // Driver tears itself down (cmd 10): worker stops, section + registry
  // key deleted. Next run maps a fresh driver without a reboot.
  nlog("[NZL] unloading driver (cmd 10)...\n");
  mem.shutdown();
  delete g_mem; g_mem = nullptr;
  nlog("[NZL] overlay closed, driver unloaded. Safe to retest without reboot.\n");
  timeEndPeriod(1);
  return 0;

fail:
  if (g_mem) { delete g_mem; g_mem = nullptr; }
  timeEndPeriod(1);
  return 5;
}
