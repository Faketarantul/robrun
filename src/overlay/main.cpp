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
#include "menu.h"
#include <windows.h>
#include <tlhelp32.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>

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

  if (use_quat && finite(q)) {
    float l = quat_len(q);
    if (l > 0.5f && l < 2.0f && quat_to_basis(q, fwd, right, up)) {
      cam.pos = pos; cam.right = right; cam.up = up; cam.fwd = fwd;
      cam.ok = true;
      return true;
    }
  }
  // Direct basis fallback (or primary when basis_quat off).
  auto okv = [](const Vec3& v) {
    float l = length(v);
    return finite(v) && l > 0.5f && l < 1.5f;
  };
  if (okv(right) && okv(up) && okv(fwd)) {
    cam.pos = pos; cam.right = right; cam.up = up; cam.fwd = fwd;
    cam.ok = true;
    return true;
  }
  return false;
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

static int score_ref_data(IMemory& m, uint32_t pid, uint64_t data, uint32_t count) {
  if (!data || !count) return -1;
  uint64_t sample[4] = {};
  uint32_t n = count < 4 ? count : 4;
  if (!m.read(pid, data, sample, n * 8)) return -1;
  int s = 0;
  for (uint32_t i = 0; i < n; ++i)
    if (canonical_ref(sample[i])) ++s;
  return s;
}

static bool read_ref_list(IMemory& m, uint32_t pid, uint64_t obj,
                          std::vector<uint64_t>& out) {
  out.clear();
  if (!obj) return false;
  uint64_t q10 = 0, q18 = 0;
  m.read(pid, obj + 0x10, &q10, 8);
  m.read(pid, obj + 0x18, &q18, 8);

  // Candidate A: Il2Cpp array at obj (count +0x18, data +0x20).
  uint32_t countA = (uint32_t)q18;
  if (countA > kArrMax) countA = kArrMax;
  uint64_t dataA = obj + kArrData;
  int scoreA = score_ref_data(m, pid, dataA, countA);

  // Candidate B: List<T> at obj (_items +0x10 -> array).
  uint64_t dataB = 0;
  uint32_t countB = 0;
  int scoreB = -1;
  if (canonical_ref(q10)) {
    dataB = q10 + kArrData;
    countB = (uint32_t)q18;
    if (countB > kArrMax) countB = kArrMax;
    scoreB = score_ref_data(m, pid, dataB, countB);
  }

  // Candidate C: native vector (begin +0x0, end +0x8).
  uint64_t dataC = 0;
  uint32_t countC = 0;
  int scoreC = -1;
  {
    uint64_t begin = 0, end = 0;
    m.read(pid, obj, &begin, 8);
    m.read(pid, obj + 8, &end, 8);
    if (canonical_ref(begin) && end > begin && (end - begin) % 8 == 0) {
      uint64_t n = (end - begin) / 8;
      if (n <= kArrMax) {
        dataC = begin;
        countC = (uint32_t)n;
        scoreC = score_ref_data(m, pid, dataC, countC);
      }
    }
  }

  uint64_t data = dataA;
  uint32_t count = countA;
  int best = scoreA;
  if (scoreB > best) { best = scoreB; data = dataB; count = countB; }
  if (scoreC > best) { best = scoreC; data = dataC; count = countC; }
  if (best <= 0) return false; // nothing looks like a ref list

  out.resize(count);
  if (!count) return true;
  size_t got = 0;
  while (got < count) {
    size_t n = (count - got > kShmBulkMax) ? kShmBulkMax : (count - got);
    std::vector<BulkReq> reqs;
    reqs.reserve(n);
    for (size_t i = 0; i < n; ++i)
      reqs.push_back({data + (got + i) * 8, (uint32_t)(i * 8), 8});
    if (!m.bulk_read(pid, reqs, (uint32_t)(n * 8), out.data() + got)) return false;
    got += n;
  }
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
};

// Per-char fields via bulk batches (pos 12 B @+0x10, team 4 B @+0x38,
// dead 1 B @+0xf0). 64 entries / 3 per char = 21 chars per round trip.
static void read_entities(IMemory& m, uint32_t pid, const std::vector<uint64_t>& chars,
                          const Camera& cam, const Settings& s,
                          std::vector<Entity>& out) {
  out.clear();
  out.reserve(chars.size());
  size_t i = 0;
  while (i < chars.size()) {
    size_t n = (chars.size() - i > 21) ? 21 : (chars.size() - i);
    uint8_t buf[21 * 17] = {};
    std::vector<BulkReq> reqs;
    reqs.reserve(n * 3);
    for (size_t k = 0; k < n; ++k) {
      uint64_t ch = chars[i + k];
      if (!ch) continue;
      reqs.push_back({ch + kOffCharPos, (uint32_t)(k * 17), 12});
      reqs.push_back({ch + kOffCharTeam, (uint32_t)(k * 17 + 12), 4});
      reqs.push_back({ch + kOffCharDead, (uint32_t)(k * 17 + 16), 1});
    }
    if (!reqs.empty() && m.bulk_read(pid, reqs, (uint32_t)(n * 17), buf)) {
      for (size_t k = 0; k < n; ++k) {
        Entity e;
        e.addr = chars[i + k];
        if (!e.addr) continue;
        std::memcpy(&e.pos, buf + k * 17, 12);
        if (!finite(e.pos)) continue;
        std::memcpy(&e.team, buf + k * 17 + 12, 4);
        e.dead = buf[k * 17 + 16] != 0;
        // NOTE: dead is never dropped - if the offset drifts, dropping
        // would erase everyone. Dead players are drawn dimmed instead.
        e.dist = length(sub(e.pos, cam.pos));
        if (e.dist > s.max_dist) continue;
        out.push_back(e);
      }
    }
    i += n;
  }
}

struct LootItem {
  Vec3 pos{};
  uint32_t type = 0;
  float dist = 0;
  Vec2 screen{};
  bool onscreen = false;
  int category = -1; // -1 = mapping gated
};

static void read_loot(IMemory& m, uint32_t pid, const Chain& c, const Camera& cam,
                      const Settings& s, std::vector<LootItem>& out) {
  out.clear();
  uint64_t arr = 0;
  if (!read_u64(m, pid, c.world + kOffLootListInWorld, arr) || !arr) return;
  std::vector<uint64_t> items;
  if (!read_ref_list(m, pid, arr, items)) return;
  size_t i = 0;
  while (i < items.size()) {
    size_t n = (items.size() - i > 32) ? 32 : (items.size() - i);
    uint8_t buf[32 * 20] = {};
    std::vector<BulkReq> reqs;
    reqs.reserve(n * 2);
    for (size_t k = 0; k < n; ++k) {
      uint64_t it = items[i + k];
      if (!it) continue;
      reqs.push_back({it + kOffLootPos, (uint32_t)(k * 20), 12});
      reqs.push_back({it + kOffLootType, (uint32_t)(k * 20 + 12), 8});
    }
    if (!reqs.empty() && m.bulk_read(pid, reqs, (uint32_t)(n * 20), buf)) {
      for (size_t k = 0; k < n; ++k) {
        LootItem li;
        std::memcpy(&li.pos, buf + k * 20, 12);
        uint64_t ty = 0;
        std::memcpy(&ty, buf + k * 20 + 12, 8);
        li.type = (uint32_t)ty;
        if (!finite(li.pos)) continue;
        li.dist = length(sub(li.pos, cam.pos));
        if (li.dist > s.max_dist) continue;
        // Category mapping gated (type table unknown) -> category = -1.
        li.category = -1;
        out.push_back(li);
      }
    }
    i += n;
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

// Bone offsets are ESTIMATES (bone offsets gated): char pos is the
// feet/pelvis anchor; head ~ +1.75 m. Replace when bones are dumped.
static Vec3 bone_offset(int bone) {
  switch (bone) {
    case 0:  return {0, 1.75f, 0};  // Head
    case 1:  return {0, 1.30f, 0};  // Chest
    default: return {0, 0.95f, 0};  // Pelvis
  }
}

// Humanized smooth aim: exponential approach + distance-scaled speed +
// sub-pixel creep so it always reaches the target. This is the standard
// "smooth aim" behavior of public cheats.
static void do_aim(const Settings& s, const Camera& cam, const std::vector<Entity>& ents,
                   int W, int H, uint64_t& sticky) {
  // Keep sticky target while it is valid.
  const Entity* target = nullptr;
  if (!s.aim_target_switch && sticky) {
    for (auto& e : ents)
      if (e.addr == sticky && e.onscreen && !e.dead) { target = &e; break; }
  }
  if (!target) {
    float best = s.aim_fov;
    for (auto& e : ents) {
      if (!e.onscreen || e.dead) continue;
      float dx = e.screen.x - W / 2.0f, dy = e.screen.y - H / 2.0f;
      float d = std::sqrt(dx * dx + dy * dy);
      if (d < best) { best = d; target = &e; }
    }
    sticky = target ? target->addr : 0;
  }
  if (!target) return;

  // Aim at the selected bone (estimated height).
  Vec3 aimWorld = add(target->pos, bone_offset(s.aim_bone));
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

// Background scanner: heap re-scans run OFF the render loop so a
// loading screen can never freeze the menu or input.
static struct ScanState {
  IMemory* mem = nullptr;
  uint32_t pid = 0;
  uint64_t kp[6] = {};
  volatile LONG64 found = 0; // set by scanner, consumed by the loop
  volatile LONG stop = 0;
} g_scan;

static DWORD WINAPI ScanThreadProc(LPVOID) {
  while (!InterlockedCompareExchange(&g_scan.stop, 0, 0)) {
    if (InterlockedCompareExchange64(&g_scan.found, 0, 0) == 0) {
      uint64_t g = find_game(*g_scan.mem, g_scan.pid, g_scan.kp, &g_scan.stop);
      if (g) {
        InterlockedExchange64(&g_scan.found, (LONG64)g);
      } else {
        Sleep(1500);
      }
    } else {
      Sleep(500);
    }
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
    std::printf("[NZL] diag: registry key missing - driver init never published (err=%lu)\n",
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
    std::printf("[NZL] diag: driver InitStatus=%ld (5=ready, -2=SD, -3=section, -4=map)\n",
                (long)st);
  else
    std::printf("[NZL] diag: registry key exists but no InitStatus (old driver build)\n");
  if (shm[0]) {
    WCHAR full[80];
    swprintf_s(full, L"Global\\%s", shm);
    HANDLE hm = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, full);
    if (!hm) {
      std::printf("[NZL] diag: section not openable, GetLastError=%lu\n",
                  (unsigned long)GetLastError());
    } else {
      CloseHandle(hm);
      std::printf("[NZL] diag: section OK - transport handshake/probe failing\n");
    }
  }
}

// ---------------------------------------------------------------- main
int main() {
  std::printf("[NZL Studio overlay v2] INSERT=menu, END=exit, hold aim_key to aim.\n");
  std::printf("[NZL] auto-attach: waits for driver + game, reconnects across loading screens.\n");

  // Declared before the first goto (C++ goto cannot bypass inits).
  uint64_t klassPtr[6] = {0};
  uint64_t game = 0;
  HANDLE hScan = nullptr;
  WNDCLASSW wc{};
  HWND hwnd = nullptr;

  // -- 1. game process (NZL-Launch.ps1 starts it, or start it yourself) --
  uint32_t pid = 0;
  for (;;) {
    pid = find_pid(L"ROB RUN.exe");
    if (pid) break;
    std::printf("[NZL] waiting for ROB RUN.exe (start the game or run NZL-Launch.ps1)...\n");
    Sleep(2000);
  }
  std::printf("[NZL] game pid=%lu\n", (unsigned long)pid);

  // -- 2. driver transport (NZL-LoadDriver.ps1 loads it) --
  for (;;) {
    if (!g_mem) g_mem = make_driver_memory();
    if (g_mem) {
      QueryResult probe{};
      if (g_mem->query_vm(pid, 0x10000, probe)) break;
      std::printf("[NZL] transport mapped but handshake failed - retrying...\n");
      delete g_mem;
      g_mem = nullptr;
    } else {
      print_transport_diag();
    }
    std::printf("[NZL] waiting for driver (run NZL-LoadDriver.ps1 as admin)...\n");
    Sleep(2000);
  }
  IMemory& mem = *g_mem;
  std::printf("[NZL] transport OK. Finding GameAssembly...\n");

  // -- 3. GameAssembly module --
  uint64_t ga = 0;
  while (!(ga = find_game_assembly(mem, pid))) {
    std::printf("[NZL] waiting for GameAssembly.dll...\n");
    Sleep(2000);
  }

  // -- 4. klass RVAs (build fingerprint; hard-fail only on mismatch) --
  {
    struct K { uint64_t rva; const char* name; };
    const K klasses[] = {
      {kKlassGame, "Game"}, {kKlassGameModel, "GameModel"},
      {kKlassBattleModel, "BattleModel"}, {kKlassBattleEntities, "BattleEntitiesModel"},
      {kKlassWorldEntities, "WorldEntitiesModel"}, {kKlassBattleCamera, "BattleCameraModel"},
    };
    for (int i = 0; i < 6; ++i) {
      bool ok = false;
      for (int tries = 0; tries < 15; ++tries) {
        if (validate_klass(mem, pid, ga, klasses[i].rva, klasses[i].name)) { ok = true; break; }
        Sleep(1000);
      }
      if (!ok) {
        std::printf("[NZL] klass %s validation FAILED - game build changed? See tools/OFFSETS.md.\n",
                    klasses[i].name);
        goto fail;
      }
      mem.read(pid, ga + klasses[i].rva, &klassPtr[i], 8);
    }
  }
  std::printf("[NZL] classes OK.\n");

  // -- 5. Game instance (appears in lobby/match) --
  for (;;) {
    game = find_game(mem, pid, klassPtr);
    if (game) break;
    std::printf("[NZL] waiting for game session (enter lobby or match)...\n");
    Sleep(1500);
  }
  std::printf("[NZL] Game=0x%llx (kernel scan)\n", (unsigned long long)game);

  std::printf("[NZL] chain OK.\n");
  if (kOffCharStats == kUnknown)
    std::printf("[NZL] GATED: HP/armor/skeleton (no verified offsets) — see tools/OFFSETS.md.\n");
  if (kOffCarsList == kUnknown)
    std::printf("[NZL] GATED: cars list offset — see tools/OFFSETS.md.\n");
  std::printf("[NZL] GATED: loot category mapping (type table) — all loot shows as Other.\n");

  load_settings("nzl_settings.ini", g_settings);

  // --- Overlay window: transparent (colorkey black), click-through
  // while the menu is closed, topmost, no activation steal.
  wc = {};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"NZLStudioOverlay";
  wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
  RegisterClassW(&wc);
  hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE,
                         L"NZLStudioOverlay", L"NZL Studio", WS_POPUP,
                         0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                         nullptr, nullptr, wc.hInstance, nullptr);
  if (!hwnd) { std::printf("[NZL] overlay window failed.\n"); goto fail; }
  SetLayeredWindowAttributes(hwnd, RGB(0, 0, 0), 0, LWA_COLORKEY);
  ShowWindow(hwnd, SW_SHOW);

  // Start the background scanner (idles while the chain is healthy).
  g_scan.mem = &mem;
  g_scan.pid = pid;
  std::memcpy(g_scan.kp, klassPtr, sizeof(g_scan.kp));
  InterlockedExchange64(&g_scan.found, (LONG64)game);
  hScan = CreateThread(nullptr, 0, ScanThreadProc, nullptr, 0, nullptr);

  {
    bool prevMenuKey = false;
    uint64_t sticky = 0;
    ULONGLONG tLastAlive = GetTickCount64();
    ULONGLONG tLastFps = GetTickCount64();
    int fps = 0, fpsShown = 0;
    bool warnedLootFilter = false;

    HDC screenDc = GetDC(hwnd);
    HDC memDc = CreateCompatibleDC(screenDc);
    int SW = GetSystemMetrics(SM_CXSCREEN), SH = GetSystemMetrics(SM_CYSCREEN);
    HBITMAP bmp = CreateCompatibleBitmap(screenDc, SW, SH);
    HGDIOBJ oldBmp = SelectObject(memDc, bmp);

    HFONT font = CreateFontW(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(memDc, font);

    Chain chain{};
    resolve_chain(mem, pid, game, chain);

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
      }
      prevMenuKey = mk;

      // Game liveness: exit (and unload driver) when ROB RUN closes.
      if (tFrame - tLastAlive > 2000) {
        tLastAlive = tFrame;
        if (!find_pid(L"ROB RUN.exe")) {
          std::printf("[NZL] game exited — closing overlay.\n");
          break;
        }
        if (g_settings.stream_proof)
          SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
        else
          SetWindowDisplayAffinity(hwnd, WDA_NONE);
      }

      // ---- Full per-frame reading (never hover-dependent) ----
      if (resolve_chain(mem, pid, game, chain)) {
        g_chain_ok = true;
      } else {
        // Loading screens (lobby<->match) tear the object graph down and
        // rebuild it. The background scanner re-finds the Game instance;
        // this loop only adopts its result - never blocks, so the menu
        // and input stay instant and no restart is ever needed.
        g_chain_ok = false;
        LONG64 g2 = InterlockedCompareExchange64(&g_scan.found, 0, 0);
        if (g2) {
          game = (uint64_t)g2;
          InterlockedExchange64(&g_scan.found, 0); // scanner idles again
          if (resolve_chain(mem, pid, game, chain)) {
            g_chain_ok = true;
            std::printf("[NZL] re-attached to Game=0x%llx\n", (unsigned long long)game);
          }
        }
      }

      Camera cam{};
      read_camera(mem, pid, chain, cam, g_settings.basis_quat);

      std::vector<uint64_t> chars;
      if (chain.chars) read_ref_list(mem, pid, chain.chars, chars);

      std::vector<Entity> ents;
      if (cam.ok && !chars.empty())
        read_entities(mem, pid, chars, cam, g_settings, ents);

      std::vector<LootItem> loot;
      if (g_settings.loot && cam.ok)
        read_loot(mem, pid, chain, cam, g_settings, loot);

      // Project everything to screen (independent of any hover/aim state).
      if (cam.ok) {
        for (auto& e : ents) {
          e.onscreen = w2s(e.pos, cam.pos, cam.fwd, cam.right, cam.up,
                           g_settings.fov, SW, SH, e.screen);
        }
        for (auto& li : loot) {
          li.onscreen = w2s(li.pos, cam.pos, cam.fwd, cam.right, cam.up,
                            g_settings.fov, SW, SH, li.screen);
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
            int n = std::snprintf(buf, sizeof(buf), "#%u", e.team);
            if (g_settings.hp) n += std::snprintf(buf + n, sizeof(buf) - n, " HP?");
            if (g_settings.armor) n += std::snprintf(buf + n, sizeof(buf) - n, " AR?");
            std::snprintf(buf + n, sizeof(buf) - n, " %.0fm", (double)e.dist);
            draw_text(memDc, (int)e.screen.x + (int)w + 4, (int)hp.y, col, "%s", buf);
          }
        }

        // Loot ESP.
        if (g_settings.loot) {
          if (g_settings.loot_filter != 0 && !warnedLootFilter) {
            std::printf("[NZL] GATED: loot category filter active but the type->category "
                        "table is unknown — nothing is shown. See tools/OFFSETS.md.\n");
            warnedLootFilter = true;
          }
          bool showAny = (g_settings.loot_filter == 0);
          for (auto& li : loot) {
            if (!li.onscreen) continue;
            if (!showAny) continue; // mapping gated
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
              if (g_settings.loot_name) n = std::snprintf(buf, sizeof(buf), "Loot");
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
          RECT d{px - 2, py - 2, px + 3, py + 3};
          FillRect(memDc, &d, db);
          DeleteObject(db);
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
                  "diag chain:%d cam:%d chars:%zu ents:%zu onscreen:%zu",
                  (int)g_chain_ok, (int)cam.ok, chars.size(), ents.size(), on);
      }

      // Menu.
      if (g_menu.open) g_menu.render(memDc, g_settings, SW, SH);

      BitBlt(screenDc, 0, 0, SW, SH, memDc, 0, 0, SRCCOPY);

      // Menu actions.
      if (g_menu.pending_action) {
        switch (g_menu.pending_action) {
          case 1: save_settings("nzl_settings.ini", g_settings);
                  std::printf("[NZL] settings saved.\n"); break;
          case 2: load_settings("nzl_settings.ini", g_settings);
                  std::printf("[NZL] settings loaded.\n"); break;
          case 3: g_settings = Settings{};
                  std::printf("[NZL] settings reset.\n"); break;
          case 4: std::printf("[NZL] driver unload requested from menu.\n");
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

  // Stop the scanner BEFORE tearing the transport down.
  InterlockedExchange(&g_scan.stop, 1);
  if (hScan) {
    WaitForSingleObject(hScan, 15000);
    CloseHandle(hScan);
  }

  save_settings("nzl_settings.ini", g_settings);
  // Driver tears itself down (cmd 10): worker stops, section + registry
  // key deleted. Next run maps a fresh driver without a reboot.
  std::printf("[NZL] unloading driver (cmd 10)...\n");
  mem.shutdown();
  delete g_mem; g_mem = nullptr;
  std::printf("[NZL] overlay closed, driver unloaded. Safe to retest without reboot.\n");
  return 0;

fail:
  if (g_mem) { delete g_mem; g_mem = nullptr; }
  return 5;
}
