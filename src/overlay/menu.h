// menu.h — GDI immediate-mode menu (dark theme, purple accent).
// Layout mirrors the reference: title bar with tabs, left category
// sidebar, checkbox list with color swatches, bottom status bar.
#pragma once
#include <windows.h>
#include "nzl/settings.h"

namespace nzl {

enum class Tab { Aimbot, Visuals, World, Misc, Settings };

class Menu {
 public:
  bool open = false;
  Tab tab = Tab::World;
  int category = 0; // World sidebar selection (0 = Loot)

  // Panel geometry (computed in render).
  RECT panel{};

  // Draw the menu. Returns true if a click was consumed this frame is
  // handled separately via handle_click().
  void render(HDC hdc, Settings& s, int screen_w, int screen_h);

  // Hit-test a mouse click (screen coords). Toggles settings / tabs.
  // Returns true if the click landed inside the panel.
  bool handle_click(int x, int y, Settings& s);

  // True if (x,y) is inside the panel (for cursor feedback).
  bool contains(int x, int y) const { return PtInRect(&panel, {x, y}) != 0; }

 private:
  void draw_checkbox(HDC hdc, int x, int y, int w, bool on, const char* label,
                     COLORREF swatch = 0, bool has_swatch = false);
  void draw_slider(HDC hdc, int x, int y, int w, float val, float minv, float maxv,
                   const char* label, char* buf, int bufsz);
  void draw_button(HDC hdc, int x, int y, int w, int h, const char* label);
  void draw_dropdown(HDC hdc, int x, int y, int w, const char* value);

  // Hit regions recorded during render.
  struct Hit { RECT r; int kind; int id; }; // kind: 0 tab,1 category,2 check,3 slider,4 button,5 dropdown
  Hit hits_[256];
  int hit_count_ = 0;
  void add_hit(RECT r, int kind, int id) {
    if (hit_count_ < 256) hits_[hit_count_++] = {r, kind, id};
  }

  // Slider value applied directly on click (see handle_click).
  // Pending action (button id) consumed by main loop.
 public:
  int pending_action = 0; // 1=save,2=load,3=reset,4=unload driver
};

} // namespace nzl
