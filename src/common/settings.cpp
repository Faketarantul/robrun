#include "nzl/settings.h"
#include <cstdio>
#include <cstring>

namespace nzl {
namespace {
bool parse_line(const char* line, Settings& s) {
  char key[64] = {0};
  double v = 0;
  if (std::sscanf(line, "%63[^=]=%lf", key, &v) != 2) return false;
  float f = (float)v;
  bool b = v != 0;
  if (!std::strcmp(key, "fov")) s.fov = f;
  else if (!std::strcmp(key, "max_dist")) s.max_dist = f;
  else if (!std::strcmp(key, "radar_range")) s.radar_range = f;
  else if (!std::strcmp(key, "aim_fov")) s.aim_fov = f;
  else if (!std::strcmp(key, "aim_smooth")) s.aim_smooth = f;
  else if (!std::strcmp(key, "show_dead")) s.show_dead = b;
  else if (!std::strcmp(key, "boxes")) s.boxes = b;
  else if (!std::strcmp(key, "skeleton")) s.skeleton = b;
  else if (!std::strcmp(key, "labels")) s.labels = b;
  else if (!std::strcmp(key, "hp")) s.hp = b;
  else if (!std::strcmp(key, "armor")) s.armor = b;
  else if (!std::strcmp(key, "roles")) s.team_color = b;
  else if (!std::strcmp(key, "loot")) s.loot = b;
  else if (!std::strcmp(key, "loot_name")) s.loot_name = b;
  else if (!std::strcmp(key, "loot_distance")) s.loot_distance = b;
  else if (!std::strcmp(key, "loot_value")) s.loot_value = b;
  else if (!std::strcmp(key, "loot_filter")) s.loot_filter = (int)v;
  else if (!std::strcmp(key, "cars")) s.cars = b;
  else if (!std::strcmp(key, "radar")) s.radar = b;
  else if (!std::strcmp(key, "tracers")) s.tracers = b;
  else if (!std::strcmp(key, "aim")) s.aim = b;
  else if (!std::strcmp(key, "aim_visible")) s.aim_visible = b;
  else if (!std::strcmp(key, "aim_target_switch")) s.aim_target_switch = b;
  else if (!std::strcmp(key, "basis_quat")) s.basis_quat = b;
  else if (!std::strcmp(key, "visible_only")) s.visible_only = b;
  else if (!std::strcmp(key, "team_color")) s.team_color = b;
  else if (!std::strcmp(key, "stream_proof")) s.stream_proof = b;
  else if (!std::strcmp(key, "show_fps")) s.show_fps = b;
  else if (!std::strcmp(key, "free_cursor")) s.free_cursor = b;
  else if (!std::strcmp(key, "aim_bone")) s.aim_bone = (int)v;
  else if (!std::strcmp(key, "ignore_knocked")) s.ignore_knocked = b;
  else if (!std::strcmp(key, "ignore_civilians")) s.ignore_civilians = b;
  else if (!std::strcmp(key, "ignore_clan")) s.ignore_clan = b;
  else if (!std::strcmp(key, "aim_key")) s.aim_key = (int)v;
  else if (!std::strcmp(key, "menu_key")) s.menu_key = (int)v;
  else if (!std::strcmp(key, "fps_limit")) s.fps_limit = (int)v;
  else if (!std::strcmp(key, "loot_weapons")) s.loot_cats.weapons = b;
  else if (!std::strcmp(key, "loot_ammo")) s.loot_cats.ammo = b;
  else if (!std::strcmp(key, "loot_armor")) s.loot_cats.armor = b;
  else if (!std::strcmp(key, "loot_equipment")) s.loot_cats.equipment = b;
  else if (!std::strcmp(key, "loot_medicine")) s.loot_cats.medicine = b;
  else if (!std::strcmp(key, "loot_grenades")) s.loot_cats.grenades = b;
  else if (!std::strcmp(key, "loot_keys")) s.loot_cats.keys = b;
  else if (!std::strcmp(key, "loot_tools")) s.loot_cats.tools = b;
  else if (!std::strcmp(key, "loot_cash")) s.loot_cats.cash = b;
  else if (!std::strcmp(key, "loot_valuables")) s.loot_cats.valuables = b;
  else if (!std::strcmp(key, "loot_other")) s.loot_cats.other = b;
  else return false;
  return true;
}
} // namespace

void load_settings(const std::string& path, Settings& s) {
  FILE* f = std::fopen(path.c_str(), "r");
  if (!f) return;
  char line[128];
  while (std::fgets(line, sizeof(line), f)) parse_line(line, s);
  std::fclose(f);
}

void save_settings(const std::string& path, const Settings& s) {
  FILE* f = std::fopen(path.c_str(), "w");
  if (!f) return;
  std::fprintf(f, "fov=%.1f\nmax_dist=%.1f\nradar_range=%.1f\naim_fov=%.1f\naim_smooth=%.1f\n",
               s.fov, s.max_dist, s.radar_range, s.aim_fov, s.aim_smooth);
  std::fprintf(f,
    "show_dead=%d\nboxes=%d\nskeleton=%d\nlabels=%d\nhp=%d\narmor=%d\nroles=%d\n"
    "loot=%d\nloot_name=%d\nloot_distance=%d\nloot_value=%d\nloot_filter=%d\ncars=%d\nradar=%d\n"
    "tracers=%d\naim=%d\naim_visible=%d\naim_target_switch=%d\nbasis_quat=%d\n"
    "visible_only=%d\nteam_color=%d\nstream_proof=%d\nshow_fps=%d\n"
    "aim_bone=%d\naim_key=%d\nmenu_key=%d\nfps_limit=%d\nfree_cursor=%d\n",
    (int)s.show_dead, (int)s.boxes, (int)s.skeleton, (int)s.labels, (int)s.hp,
    (int)s.armor, (int)s.team_color, (int)s.loot, (int)s.loot_name,
    (int)s.loot_distance, (int)s.loot_value, s.loot_filter, (int)s.cars, (int)s.radar,
    (int)s.tracers, (int)s.aim, (int)s.aim_visible, (int)s.aim_target_switch,
    (int)s.basis_quat, (int)s.visible_only, (int)s.team_color,
    (int)s.stream_proof, (int)s.show_fps, s.aim_bone, s.aim_key, s.menu_key,
    s.fps_limit, (int)s.free_cursor);
  std::fprintf(f, "ignore_knocked=%d\nignore_civilians=%d\nignore_clan=%d\n",
    (int)s.ignore_knocked, (int)s.ignore_civilians, (int)s.ignore_clan);
  std::fprintf(f,
    "loot_weapons=%d\nloot_ammo=%d\nloot_armor=%d\nloot_equipment=%d\n"
    "loot_medicine=%d\nloot_grenades=%d\nloot_keys=%d\nloot_tools=%d\n"
    "loot_cash=%d\nloot_valuables=%d\nloot_other=%d\n",
    (int)s.loot_cats.weapons, (int)s.loot_cats.ammo, (int)s.loot_cats.armor,
    (int)s.loot_cats.equipment, (int)s.loot_cats.medicine,
    (int)s.loot_cats.grenades, (int)s.loot_cats.keys, (int)s.loot_cats.tools,
    (int)s.loot_cats.cash, (int)s.loot_cats.valuables, (int)s.loot_cats.other);
  std::fclose(f);
}

} // namespace nzl
