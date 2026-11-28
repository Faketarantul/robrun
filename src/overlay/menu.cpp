// menu.cpp — GDI immediate-mode menu. Visuals mirror the reference
// screenshot: dark purple theme, top tabs, left "Categories" sidebar,
// checkbox lists with color swatches, bottom status bar.
#include "menu.h"
#include <cstdio>
#include <cstring>

namespace nzl {
namespace {

// Palette (0x00BBGGRR).
constexpr COLORREF kBg        = RGB(18, 18, 24);
constexpr COLORREF kTitleBg   = RGB(24, 24, 32);
constexpr COLORREF kSidebarBg = RGB(13, 13, 18);
constexpr COLORREF kBottomBg  = RGB(13, 13, 18);
constexpr COLORREF kAccent    = RGB(139, 92, 246);  // #8b5cf6
constexpr COLORREF kAccent2   = RGB(168, 85, 247);  // #a855f7
constexpr COLORREF kText      = RGB(229, 229, 235);
constexpr COLORREF kDim       = RGB(138, 138, 152);
constexpr COLORREF kSelBg     = RGB(48, 34, 80);
constexpr COLORREF kBoxBg     = RGB(28, 28, 38);
constexpr COLORREF kBorder    = RGB(80, 80, 100);

// Category swatch colors (from the reference screenshot).
const COLORREF kCatColor[11] = {
  RGB(240, 110, 90),  // Weapons  red-orange
  RGB(235, 180, 80),  // Ammo     amber
  RGB(90, 140, 240),  // Armor    blue
  RGB(70, 200, 200),  // Equipment teal
  RGB(70, 190, 150),  // Medicine green-teal
  RGB(235, 150, 70),  // Grenades orange
  RGB(160, 100, 240), // Keys     purple
  RGB(200, 200, 210), // Tools    light gray
  RGB(80, 190, 100),  // Cash     green
  RGB(230, 210, 80),  // Valuables yellow
  RGB(120, 120, 135), // Other    gray
};

const char* kCatNames[11] = {"Weapons", "Ammo", "Armor", "Equipment", "Medicine",
                             "Grenades", "Keys", "Tools", "Cash", "Valuables", "Other"};

// World sidebar categories (screenshot order).
const char* kWorldCats[11] = {"Loot", "Bodybags", "Vehicles", "Alarms", "Cameras",
                              "Cargo", "Containers", "ATMs", "Doors", "Hide Spots",
                              "Money At Fence"};

const char* kTabs[5] = {"Aimbot", "Visuals", "World", "Misc", "Settings"};

// Checkbox / slider / dropdown / button ids.
enum Ck {
  ckAim=0, ckAimVis, ckAimSwitch, ckBoxes, ckSkel, ckHP, ckArmor, ckLabels,
  ckDead, ckTracers, ckTeam, ckVisOnly, ckRadar, ckBasisQ, ckLoot, ckLootName,
  ckLootDist, ckLootVal, ckCars, ckStream, ckFps, ckCat0=21, ckCat10=31,
  ckCursor=32, ckIgnoreKnocked=33, ckIgnoreCiv=34, ckIgnoreClan=35
};
enum Sl { slAimFov=100, slAimSmooth, slMaxDist, slRadarRange, slFov, slFpsLimit };
enum Dd { ddAimKey=200, ddAimBone, ddLootFilter };
enum Bt { btSave=301, btLoad, btReset, btUnload };

void fill(HDC hdc, const RECT& r, COLORREF c) {
  HBRUSH b = CreateSolidBrush(c);
  FillRect(hdc, &r, b);
  DeleteObject(b);
}

void text_at(HDC hdc, int x, int y, const char* s, COLORREF c) {
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, c);
  TextOutA(hdc, x, y, s, (int)std::strlen(s));
}

HFONT& font() {
  static HFONT f = CreateFontW(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                               DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
  return f;
}
HFONT& font_b() {
  static HFONT f = CreateFontW(-16, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0,
                               DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
  return f;
}
HFONT& font_t() {
  static HFONT f = CreateFontW(-17, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0,
                               DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
  return f;
}

const char* aim_key_name(int vk) {
  switch (vk) {
    case 0x02: return "RMB";
    case 0x01: return "LMB";
    case 0x10: return "Shift";
    case 0x11: return "Ctrl";
    case 0x04: return "MMB";
    case 0x05: return "XMB1";
    case 0x06: return "XMB2";
    default:   return "Key";
  }
}
const char* bone_name(int b) {
  switch (b) {
    case 0: return "Head";
    case 1: return "Neck";
    case 2: return "Chest";
    case 3: return "Stomach";
    case 4: return "Nearest";
  }
  return "Head";
}

} // namespace

void Menu::draw_checkbox(HDC hdc, int x, int y, int w, bool on, const char* label,
                         COLORREF swatch, bool has_swatch) {
  RECT box{(LONG)x, (LONG)y, (LONG)x + 16, (LONG)y + 16};
  if (on) {
    fill(hdc, box, kAccent);
    HPEN p = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
    HGDIOBJ old = SelectObject(hdc, p);
    MoveToEx(hdc, x + 3, y + 8, nullptr);
    LineTo(hdc, x + 6, y + 12);
    LineTo(hdc, x + 12, y + 4);
    SelectObject(hdc, old);
    DeleteObject(p);
  } else {
    fill(hdc, box, kBoxBg);
    HPEN p = CreatePen(PS_SOLID, 1, kBorder);
    HGDIOBJ old = SelectObject(hdc, p);
    HGDIOBJ oldb = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, box.left, box.top, box.right, box.bottom);
    SelectObject(hdc, oldb);
    SelectObject(hdc, old);
    DeleteObject(p);
  }
  text_at(hdc, x + 24, y - 1, label, on ? kText : kDim);
  if (has_swatch) {
    int sx = x + w - 44;
    RECT sw{(LONG)sx, (LONG)y + 1, (LONG)sx + 36, (LONG)y + 15};
    HBRUSH b = CreateSolidBrush(swatch);
    HGDIOBJ old = SelectObject(hdc, b);
    HPEN p = CreatePen(PS_SOLID, 1, swatch);
    HGDIOBJ oldp = SelectObject(hdc, p);
    RoundRect(hdc, sw.left, sw.top, sw.right, sw.bottom, 8, 8);
    SelectObject(hdc, oldp);
    SelectObject(hdc, old);
    DeleteObject(p);
    DeleteObject(b);
  }
}

void Menu::draw_slider(HDC hdc, int x, int y, int w, float val, float minv, float maxv,
                       const char* label, char* buf, int bufsz) {
  std::snprintf(buf, bufsz, "%s  %.0f", label, (double)val);
  text_at(hdc, x, y - 1, buf, kText);
  int ty = y + 22;
  RECT track{(LONG)x, (LONG)ty, (LONG)x + w, (LONG)ty + 4};
  fill(hdc, track, kBoxBg);
  float t = (val - minv) / (maxv - minv);
  if (t < 0) t = 0;
  if (t > 1) t = 1;
  RECT f{(LONG)x, (LONG)ty, (LONG)(x + w * t), (LONG)ty + 4};
  fill(hdc, f, kAccent);
  int kx = (int)(x + w * t);
  RECT knob{kx - 6, (LONG)ty - 4, kx + 6, (LONG)ty + 12};
  HBRUSH b = CreateSolidBrush(kAccent2);
  HGDIOBJ old = SelectObject(hdc, b);
  HPEN p = CreatePen(PS_SOLID, 1, kAccent2);
  HGDIOBJ oldp = SelectObject(hdc, p);
  RoundRect(hdc, knob.left, knob.top, knob.right, knob.bottom, 12, 12);
  SelectObject(hdc, oldp);
  SelectObject(hdc, old);
  DeleteObject(p);
  DeleteObject(b);
}

void Menu::draw_button(HDC hdc, int x, int y, int w, int h, const char* label) {
  RECT r{(LONG)x, (LONG)y, (LONG)x + w, (LONG)y + h};
  fill(hdc, r, kBoxBg);
  HPEN p = CreatePen(PS_SOLID, 1, kAccent);
  HGDIOBJ old = SelectObject(hdc, p);
  HGDIOBJ oldb = SelectObject(hdc, GetStockObject(NULL_BRUSH));
  Rectangle(hdc, r.left, r.top, r.right, r.bottom);
  SelectObject(hdc, oldb);
  SelectObject(hdc, old);
  DeleteObject(p);
  SIZE sz{};
  GetTextExtentPoint32A(hdc, label, (int)std::strlen(label), &sz);
  text_at(hdc, x + (w - sz.cx) / 2, y + (h - sz.cy) / 2 - 1, label, kAccent2);
}

void Menu::draw_dropdown(HDC hdc, int x, int y, int w, const char* value) {
  RECT r{(LONG)x, (LONG)y, (LONG)x + w, (LONG)y + 24};
  fill(hdc, r, kBoxBg);
  HPEN p = CreatePen(PS_SOLID, 1, kBorder);
  HGDIOBJ old = SelectObject(hdc, p);
  HGDIOBJ oldb = SelectObject(hdc, GetStockObject(NULL_BRUSH));
  Rectangle(hdc, r.left, r.top, r.right, r.bottom);
  SelectObject(hdc, oldb);
  SelectObject(hdc, old);
  DeleteObject(p);
  text_at(hdc, x + 8, y + 3, value, kText);
  text_at(hdc, x + w - 18, y + 3, "v", kDim);
}

void Menu::render(HDC hdc, Settings& s, int screen_w, int screen_h) {
  hit_count_ = 0;
  int pw = 560, ph = 580;
  int px = (screen_w - pw) / 2, py = (screen_h - ph) / 2;
  panel = {px, py, px + pw, py + ph};
  const int title_h = 44, bottom_h = 30, side_w = 180;
  SelectObject(hdc, font());

  fill(hdc, panel, kBg);
  RECT title{px, py, px + pw, py + title_h};
  fill(hdc, title, kTitleBg);
  RECT bottom{px, py + ph - bottom_h, px + pw, py + ph};
  fill(hdc, bottom, kBottomBg);
  RECT side{px, py + title_h, px + side_w, py + ph - bottom_h};
  fill(hdc, side, kSidebarBg);

  // ---- Title + tabs ----
  SelectObject(hdc, font_t());
  text_at(hdc, px + 14, py + 11, "Rob Run External", kText);
  SelectObject(hdc, font());
  {
    int tx = px + pw - 14;
    for (int i = 4; i >= 0; --i) {
      SIZE sz{};
      GetTextExtentPoint32A(hdc, kTabs[i], (int)std::strlen(kTabs[i]), &sz);
      tx -= sz.cx + 22;
      bool active = ((int)tab == i);
      text_at(hdc, tx, py + 13, kTabs[i], active ? kText : kDim);
      if (active) {
        RECT ul{tx - 2, py + title_h - 4, tx + sz.cx + 2, py + title_h - 2};
        fill(hdc, ul, kAccent2);
      }
      add_hit({tx - 8, py + 6, tx + sz.cx + 8, py + title_h - 4}, 0, i);
    }
  }

  // ---- Sidebar: World categories (always visible, per reference) ----
  SelectObject(hdc, font_b());
  text_at(hdc, px + 16, py + title_h + 12, "Categories", kAccent2);
  SelectObject(hdc, font());
  for (int i = 0; i < 11; ++i) {
    int ry = py + title_h + 44 + i * 34;
    RECT r{px + 4, ry, px + side_w - 4, ry + 30};
    if (tab == Tab::World && category == i) fill(hdc, r, kSelBg);
    text_at(hdc, px + 16, ry + 5, kWorldCats[i],
            (tab == Tab::World && category == i) ? kText : kDim);
    add_hit(r, 1, i);
  }

  // ---- Right panel ----
  int cx = px + side_w + 18, cw = pw - side_w - 36;
  int cy = py + title_h + 14;
  char buf[96];

  auto slider_id = [&](int id, float val, float mn, float mx, const char* label, float* out) {
    RECT hit{cx - 4, cy - 4, cx + cw, cy + 34};
    draw_slider(hdc, cx, cy, cw, val, mn, mx, label, buf, sizeof(buf));
    add_hit(hit, 3, id);
    (void)out;
    cy += 48;
  };

  if (tab == Tab::Aimbot) {
    SelectObject(hdc, font_b());
    text_at(hdc, cx, cy, "Aimbot", kAccent2);
    SelectObject(hdc, font());
    cy += 30;
    draw_checkbox(hdc, cx, cy, cw, s.aim, "Enabled");  add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckAim); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.aim_visible, "Visible Only"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckAimVis); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.aim_target_switch, "Target Switch"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckAimSwitch); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.ignore_knocked, "Ignore Knocked"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckIgnoreKnocked); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.ignore_civilians, "Ignore Civilians (gated)"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckIgnoreCiv); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.ignore_clan, "Ignore Clan (gated)"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckIgnoreClan); cy += 34;
    text_at(hdc, cx, cy, "Aim Key", kDim); cy += 20;
    draw_dropdown(hdc, cx, cy, cw, aim_key_name(s.aim_key));
    add_hit({cx, cy, cx + cw, cy + 24}, 5, ddAimKey); cy += 36;
    text_at(hdc, cx, cy, "Aim Bone", kDim); cy += 20;
    draw_dropdown(hdc, cx, cy, cw, bone_name(s.aim_bone));
    add_hit({cx, cy, cx + cw, cy + 24}, 5, ddAimBone); cy += 40;
    slider_id(slAimFov, s.aim_fov, 20, 500, "Aim FOV", &s.aim_fov);
    slider_id(slAimSmooth, s.aim_smooth, 1, 30, "Aim Smooth", &s.aim_smooth);
    text_at(hdc, cx, cy + 10, "Higher smooth = slower, human-like aim.", kDim);
  } else if (tab == Tab::Visuals) {
    SelectObject(hdc, font_b());
    text_at(hdc, cx, cy, "Visuals", kAccent2);
    SelectObject(hdc, font());
    cy += 30;
    draw_checkbox(hdc, cx, cy, cw, s.boxes, "Boxes");       add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckBoxes); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.skeleton, "Skeleton"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckSkel); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.hp, "HP Bars");        add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckHP); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.armor, "Armor");       add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckArmor); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.labels, "Labels");     add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckLabels); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.team_color, "Team Colors"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckTeam); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.show_dead, "Show Dead"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckDead); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.tracers, "Tracers");   add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckTracers); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.radar, "Radar");       add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckRadar); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.visible_only, "Visible Only"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckVisOnly); cy += 36;
    slider_id(slMaxDist, s.max_dist, 50, 2000, "Max Distance", &s.max_dist);
    slider_id(slRadarRange, s.radar_range, 50, 500, "Radar Range", &s.radar_range);
  } else if (tab == Tab::World) {
    SelectObject(hdc, font_b());
    text_at(hdc, cx, cy, kWorldCats[category], kAccent2);
    SelectObject(hdc, font());
    cy += 30;
    if (category == 0) {
      // Loot panel (reference screenshot layout).
      text_at(hdc, cx, cy, "Enabled", kDim); cy += 22;
      draw_checkbox(hdc, cx, cy, cw, s.loot, "Enabled"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckLoot); cy += 28;
      draw_checkbox(hdc, cx, cy, cw, s.loot_name, "Name"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckLootName); cy += 28;
      draw_checkbox(hdc, cx, cy, cw, s.loot_distance, "Distance"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckLootDist); cy += 28;
      draw_checkbox(hdc, cx, cy, cw, s.loot_value, "Value"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckLootVal); cy += 34;
      text_at(hdc, cx, cy, "Filter By", kDim); cy += 20;
      const char* filt = (s.loot_filter == 0) ? "Category" : kCatNames[s.loot_filter - 1];
      draw_dropdown(hdc, cx, cy, cw, filt);
      add_hit({cx, cy, cx + cw, cy + 24}, 5, ddLootFilter); cy += 36;
      bool* cats[11] = {&s.loot_cats.weapons, &s.loot_cats.ammo, &s.loot_cats.armor,
                        &s.loot_cats.equipment, &s.loot_cats.medicine, &s.loot_cats.grenades,
                        &s.loot_cats.keys, &s.loot_cats.tools, &s.loot_cats.cash,
                        &s.loot_cats.valuables, &s.loot_cats.other};
      for (int i = 0; i < 11; ++i) {
        draw_checkbox(hdc, cx, cy, cw, *cats[i], kCatNames[i], kCatColor[i], true);
        add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckCat0 + i);
        cy += 26;
      }
    } else if (category == 2) {
      // Vehicles.
      text_at(hdc, cx, cy, "Enabled", kDim); cy += 22;
      draw_checkbox(hdc, cx, cy, cw, s.cars, "Enabled"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckCars); cy += 30;
      text_at(hdc, cx, cy, "Draws vehicle positions on the world ESP.", kDim);
    } else {
      text_at(hdc, cx, cy, "Enabled", kDim); cy += 22;
      draw_checkbox(hdc, cx, cy, cw, false, "Enabled"); cy += 30;
      text_at(hdc, cx, cy, "Gated: no verified offset yet for this category.", kDim);
      cy += 22;
      text_at(hdc, cx, cy, "Recipe: tools/OFFSETS.md", kDim);
    }
  } else if (tab == Tab::Misc) {
    SelectObject(hdc, font_b());
    text_at(hdc, cx, cy, "Misc", kAccent2);
    SelectObject(hdc, font());
    cy += 30;
    draw_checkbox(hdc, cx, cy, cw, s.stream_proof, "Stream Proof"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckStream); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.show_fps, "Show FPS"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckFps); cy += 28;
    draw_checkbox(hdc, cx, cy, cw, s.free_cursor, "Free Cursor"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckCursor); cy += 36;
    slider_id(slFpsLimit, (float)s.fps_limit, 30, 240, "FPS Limit", nullptr);
    text_at(hdc, cx, cy + 10, "The overlay closes -> driver unloads automatically.", kDim);
    cy += 30;
    text_at(hdc, cx, cy, "No reboot is needed to test again.", kDim);
  } else { // Settings
    SelectObject(hdc, font_b());
    text_at(hdc, cx, cy, "Settings", kAccent2);
    SelectObject(hdc, font());
    cy += 30;
    draw_checkbox(hdc, cx, cy, cw, s.basis_quat, "Quaternion Basis"); add_hit({cx, cy - 4, cx + cw, cy + 22}, 2, ckBasisQ); cy += 34;
    slider_id(slFov, s.fov, 60, 120, "Game FOV", &s.fov);
    int bw = (cw - 16) / 2;
    draw_button(hdc, cx, cy, bw, 28, "Save");
    add_hit({cx, cy, cx + bw, cy + 28}, 4, btSave);
    draw_button(hdc, cx + bw + 16, cy, bw, 28, "Load");
    add_hit({cx + bw + 16, cy, cx + cw, cy + 28}, 4, btLoad);
    cy += 40;
    draw_button(hdc, cx, cy, bw, 28, "Reset");
    add_hit({cx, cy, cx + bw, cy + 28}, 4, btReset);
    draw_button(hdc, cx + bw + 16, cy, bw, 28, "Unload Driver");
    add_hit({cx + bw + 16, cy, cx + cw, cy + 28}, 4, btUnload);
    cy += 44;
    text_at(hdc, cx, cy, "Unload Driver = stop the kernel transport now", kDim);
    cy += 20;
    text_at(hdc, cx, cy, "(also happens automatically when the overlay closes).", kDim);
  }

  // ---- Bottom bar ----
  SelectObject(hdc, font());
  text_at(hdc, px + 14, py + ph - bottom_h + 6, "Rob Run", kAccent2);
  text_at(hdc, px + pw - 110, py + ph - bottom_h + 6, "Menu: Insert", kDim);
}

bool Menu::handle_click(int x, int y, Settings& s) {
  if (!open || !PtInRect(&panel, {x, y})) return false;
  for (int i = 0; i < hit_count_; ++i) {
    if (!PtInRect(&hits_[i].r, {x, y})) continue;
    int id = hits_[i].id;
    switch (hits_[i].kind) {
      case 0: tab = (Tab)id; return true;
      case 1: category = id; tab = Tab::World; return true;
      case 2: {
        bool* p = nullptr;
        switch (id) {
          case ckAim: p = &s.aim; break;
          case ckAimVis: p = &s.aim_visible; break;
          case ckAimSwitch: p = &s.aim_target_switch; break;
          case ckBoxes: p = &s.boxes; break;
          case ckSkel: p = &s.skeleton; break;
          case ckHP: p = &s.hp; break;
          case ckArmor: p = &s.armor; break;
          case ckLabels: p = &s.labels; break;
          case ckDead: p = &s.show_dead; break;
          case ckTracers: p = &s.tracers; break;
          case ckTeam: p = &s.team_color; break;
          case ckVisOnly: p = &s.visible_only; break;
          case ckRadar: p = &s.radar; break;
          case ckBasisQ: p = &s.basis_quat; break;
          case ckLoot: p = &s.loot; break;
          case ckLootName: p = &s.loot_name; break;
          case ckLootDist: p = &s.loot_distance; break;
          case ckLootVal: p = &s.loot_value; break;
          case ckCars: p = &s.cars; break;
          case ckStream: p = &s.stream_proof; break;
          case ckFps: p = &s.show_fps; break;
          case ckCursor: p = &s.free_cursor; break;
          case ckIgnoreKnocked: p = &s.ignore_knocked; break;
          case ckIgnoreCiv: p = &s.ignore_civilians; break;
          case ckIgnoreClan: p = &s.ignore_clan; break;
          default:
            if (id >= ckCat0 && id <= ckCat0 + 10) {
              bool* cats[11] = {&s.loot_cats.weapons, &s.loot_cats.ammo, &s.loot_cats.armor,
                                &s.loot_cats.equipment, &s.loot_cats.medicine, &s.loot_cats.grenades,
                                &s.loot_cats.keys, &s.loot_cats.tools, &s.loot_cats.cash,
                                &s.loot_cats.valuables, &s.loot_cats.other};
              p = cats[id - ckCat0];
            }
            break;
        }
        if (p) *p = !*p;
        return true;
      }
      case 3: {
        float t = (float)(x - hits_[i].r.left - 4) /
                  (float)(hits_[i].r.right - hits_[i].r.left - 4);
        if (t < 0) t = 0;
        if (t > 1) t = 1;
        switch (id) {
          case slAimFov: s.aim_fov = 20 + t * 480; break;
          case slAimSmooth: s.aim_smooth = 1 + t * 29; break;
          case slMaxDist: s.max_dist = 50 + t * 1950; break;
          case slRadarRange: s.radar_range = 50 + t * 450; break;
          case slFov: s.fov = 60 + t * 60; break;
          case slFpsLimit: s.fps_limit = (int)(30 + t * 210); break;
        }
        return true;
      }
      case 4:
        pending_action = id - btSave + 1; // 1 save,2 load,3 reset,4 unload
        return true;
      case 5:
        switch (id) {
          case ddAimKey: {
            const int keys[] = {0x02, 0x01, 0x10, 0x11, 0x04, 0x05, 0x06};
            int n = (int)(sizeof(keys) / sizeof(keys[0]));
            for (int k = 0; k < n; ++k)
              if (keys[k] == s.aim_key) { s.aim_key = keys[(k + 1) % n]; break; }
            break;
          }
          case ddAimBone: s.aim_bone = (s.aim_bone + 1) % 5; break;
          case ddLootFilter: s.loot_filter = (s.loot_filter + 1) % 12; break;
        }
        return true;
    }
    return true;
  }
  return true; // inside panel but not on a control: consume anyway
}

} // namespace nzl
