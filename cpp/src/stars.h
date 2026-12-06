// 별(작은 밝은 점) 찾기 (lab/stars.py).
#pragma once
#include <utility>
#include <vector>

#include "plane.h"

namespace vn {

constexpr double STAR_Z = 4.0;
constexpr double STAR_SCALE = 1.5;
constexpr double STAR_MASK_GAIN = 2.5;

struct StarZ {
  PlaneD z;
  Plane detail;
};

StarZ starZ(const Plane& luma);
// 별 후보(3×3 최대 && z > minZ) 전부: 밝은 순(같은 밝기는 행 우선), (x, y) = 3×3 무게중심, (px, py) = 화소, v = 결 값.
struct StarCand {
  double x, y;
  int px, py;
  float v;
};
std::vector<StarCand> starCands(const Plane& luma, double minZ = STAR_Z * 1.5);
std::vector<std::pair<double, double>> brightest(const std::vector<StarCand>& c, int count = 400);
// 밝은 순 최대 count 개, (x, y) 3×3 무게중심.
std::vector<std::pair<double, double>> starPoints(const Plane& luma, int count = 400, double minZ = STAR_Z * 1.5);
Plane starMask(const Plane& luma);

} // namespace vn
