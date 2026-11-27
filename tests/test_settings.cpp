#include "nzl/settings.h"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace nzl;

int main() {
  Settings s;
  load_settings("tests/fixture.ini", s);
  assert(s.fov == 90.0f);
  assert(s.max_dist == 500.0f);
  assert(s.boxes == true);
  assert(s.aim == false);
  assert(s.menu_key == 0x2D);
  assert(s.aim_smooth == 5.0f);
  // Iteration-2 fields.
  assert(s.loot_filter == 2);        // fixture sets loot_filter=2
  assert(s.loot_name == true);
  assert(s.loot_distance == true);
  assert(s.loot_value == false);
  assert(s.loot_cats.weapons == true);
  assert(s.loot_cats.other == false); // fixture sets loot_other=0
  assert(s.cars == true);             // fixture sets cars=1
  assert(s.fps_limit == 240);

  // Round trip: save -> load -> identical values.
  const char* tmp = "/tmp/nzl_settings_roundtrip.ini";
  s.aim_fov = 321.0f;
  s.loot_filter = 7;
  s.loot_cats.keys = false;
  s.fps_limit = 100;
  save_settings(tmp, s);
  Settings t;
  load_settings(tmp, t);
  assert(t.aim_fov == 321.0f);
  assert(t.loot_filter == 7);
  assert(t.loot_cats.keys == false);
  assert(t.loot_cats.weapons == true);
  assert(t.fps_limit == 100);
  assert(t.menu_key == s.menu_key);

  std::printf("test_settings OK\n");
  return 0;
}
