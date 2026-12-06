// 하늘·땅 나누기 (lab/skymap.py): 줄인 크기에서 칸마다 움직임을 재서 이웃끼리 같이 움직이는 칸을 묶음 → 위 무리 = 하늘,
// 아래 무리 = 땅. 작은 칸마다 두 무리 움직임 중 어느 쪽이 더 맞는지 비교해 세로줄마다 경계.
#pragma once
#include <vector>

#include "plane.h"

namespace vn {

constexpr int SM_SMALL_WIDTH = 2048;
constexpr int SM_TILE = 128;
constexpr int SM_STEP = 64;
constexpr double SM_PEAK_MIN = 0.06;
constexpr double SM_LINK = 1.5;
constexpr int SM_MIN_TILES = 8;
constexpr double SM_DIFF = 3.0;
constexpr double SM_STILL = 1.0;

// 가운데 장 Y 와 비교할 장 Y 들 → 0~1 하늘 지도(원래 크기). reach = 별 점으로 찾을 때 최대 밀림(줄인 크기 화소).
Plane skyMap(const Plane& refY, const std::vector<const Plane*>& others, double reach);

} // namespace vn
