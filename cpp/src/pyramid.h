// 5탭 라플라시안 피라미드 (lab/pyramid.py).
#pragma once
#include <vector>

#include "plane.h"

namespace vn {

Plane down(const Plane& x);
Plane up(const Plane& x, int h, int w);
std::vector<Plane> buildPyramid(const Plane& x, int levels); // [대역0(가장 고움) … 저주파]
std::vector<Plane> gaussianLevels(const Plane& x, int levels);
Plane collapse(const std::vector<Plane>& bands);

} // namespace vn
