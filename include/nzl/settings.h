// nzl/settings.h — overlay settings (nzl_settings.ini compatible).
#pragma once
#include <string>

namespace nzl {

// Loot categories (World tab). Colors match the reference menu.
struct LootCats {
  bool weapons = true, ammo = true, armor = true, equipment = true;
  bool medicine = true, grenades = true, keys = true, tools = true;
  bool cash = true, valuables = true, other = true;
};

struct Settings {
  // Aimbot
  bool aim = false;
  int aim_key = 0x02;      // VK_RBUTTON
  int aim_bone = 0;        // 0 Head, 1 Neck, 2 Chest, 3 Stomach, 4 Nearest
  float aim_fov = 120.0f;  // pixels
  float aim_smooth = 5.0f; // higher = smoother/slower
  bool aim_visible = false;
  bool aim_target_switch = true;
  // Target filters (reference: Ignore knocked / civilians / clan member).
  bool ignore_knocked = true;
  bool ignore_civilians = false; // gated: needs role field (tools/OFFSETS.md)
  bool ignore_clan = false;      // gated: needs clan tag field

  // Visuals
  bool boxes = true;
  bool skeleton = false;
  bool hp = false;
  bool armor = false;
  bool labels = true;
  bool show_dead = false;
  bool tracers = false;
  bool radar = false;
  float radar_range = 150.0f;
  float max_dist = 500.0f;
  float fov = 90.0f;
  bool basis_quat = true;
  bool visible_only = false;
  bool team_color = true;

  // World (loot)
  bool loot = false;
  bool loot_name = true;
  bool loot_distance = true;
  bool loot_value = false;
  int loot_filter = 0; // 0 = "Category" (all), 1..11 = single category
  LootCats loot_cats;
  bool cars = false;

  // Misc
  int menu_key = 0x2D;     // VK_INSERT
  bool stream_proof = false;
  bool show_fps = false;
  int fps_limit = 144;
  bool free_cursor = true; // release the game's mouse clip every frame
};

void load_settings(const std::string& path, Settings& s);
void save_settings(const std::string& path, const Settings& s);

} // namespace nzl
