#include "nzl/math3d.h"
#include <cassert>
#include <cmath>
#include <cstdio>

using namespace nzl;

static bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a-b) < eps; }

int main() {
  // Identity quaternion -> basis is identity.
  Quat q{0,0,0,1};
  Vec3 fwd, right, up;
  assert(quat_to_basis(q, fwd, right, up));
  assert(near(fwd.z, 1) && near(right.x, 1) && near(up.y, 1));
  assert(near(fwd.x, 0) && near(right.y, 0) && near(up.z, 0));

  // Degenerate quat rejected.
  Quat bad{0,0,0,0};
  assert(!quat_to_basis(bad, fwd, right, up));

  // W2S: point in front of camera at origin, fwd=+Z.
  Vec3 cam{0,0,0};
  Vec2 out{};
  assert(w2s({0,0,10}, cam, fwd, right, up, 90.0f, 1920, 1080, out));
  assert(near(out.x, 960, 1.0f) && near(out.y, 540, 1.0f));

  // Behind camera rejected.
  assert(!w2s({0,0,-10}, cam, fwd, right, up, 90.0f, 1920, 1080, out));

  // Off-axis point shifts right.
  assert(w2s({5,0,10}, cam, fwd, right, up, 90.0f, 1920, 1080, out));
  assert(out.x > 960);

  // add/sub round trip (add is used for bone-offset aim points).
  Vec3 a{1,2,3}, b{0.5f,-1,4};
  Vec3 s2 = add(a, b);
  assert(near(s2.x, 1.5f) && near(s2.y, 1) && near(s2.z, 7));
  Vec3 d = sub(s2, b);
  assert(near(d.x, a.x) && near(d.y, a.y) && near(d.z, a.z));

  std::printf("test_math3d OK\n");
  return 0;
}
