#include "nzl/math3d.h"
#include <cmath>

namespace nzl {

bool quat_to_basis(const Quat& q, Vec3& fwd, Vec3& right, Vec3& up) {
  float len = quat_len(q);
  if (!std::isfinite(len) || len < 1e-6f) return false;
  float x = q.x / len, y = q.y / len, z = q.z / len, w = q.w / len;
  // Rotation matrix from unit quaternion (row-major basis vectors).
  right = {1 - 2*(y*y + z*z), 2*(x*y + z*w),     2*(x*z - y*w)};
  up    = {2*(x*y - z*w),     1 - 2*(x*x + z*z), 2*(y*z + x*w)};
  fwd   = {2*(x*z + y*w),     2*(y*z - x*w),     1 - 2*(x*x + y*y)};
  return finite(fwd) && finite(right) && finite(up);
}

bool w2s(const Vec3& world, const Vec3& cam_pos,
         const Vec3& fwd, const Vec3& right, const Vec3& up,
         float fov_deg, int screen_w, int screen_h, Vec2& out) {
  Vec3 d = sub(world, cam_pos);
  float z = d.x*fwd.x + d.y*fwd.y + d.z*fwd.z;
  if (!std::isfinite(z) || z < 0.1f) return false; // behind / too close
  float x = d.x*right.x + d.y*right.y + d.z*right.z;
  float y = d.x*up.x + d.y*up.y + d.z*up.z;
  float tan_half = std::tan(fov_deg * 0.5f * 3.141592653589793f / 180.0f);
  if (!std::isfinite(tan_half) || tan_half < 1e-6f) return false;
  float aspect = (float)screen_w / (float)screen_h;
  float ndc_x = (x / z) / (tan_half * aspect);
  float ndc_y = (y / z) / tan_half;
  if (!std::isfinite(ndc_x) || !std::isfinite(ndc_y)) return false;
  out.x = (ndc_x * 0.5f + 0.5f) * (float)screen_w;
  out.y = (0.5f - ndc_y * 0.5f) * (float)screen_h;
  return true;
}

} // namespace nzl
