// 별 밝게 (starlight.py), 빛공해 지우기 (gradient.py), 고장 점 (hotpixel.py).
#pragma once
#include <algorithm>
#include <vector>

#include "plane.h"

namespace vn {

constexpr double SL_THRESHOLD = 1.05, SL_RADIUS_PER_WIDTH = 20.0 / 4900, SL_RING_PER_WIDTH = 5.0 / 4096;
inline int ringRadius(int w) { return std::max(3, int(SL_RING_PER_WIDTH * w + 0.5)); }
// 별 바탕용 둘레(starlight.py ring_octants): [0..8] = 여덟 방향의 시작 번호, 그 뒤 (dy, dx) 쌍. GPU 상수로도 씀.
std::vector<float> ringTable(int radius);
Plane starGain(const Image& linRgb, double strength);
// sky 없으면 nullptr. only_stars 면 별 지도(× 하늘)에서만.
Image enhanceStars(const Image& linRgb, const Plane& lumaCode, double strength, bool onlyStars, const Plane* sky);

constexpr int GR_CELLS = 24, GR_DEGREE = 2, GR_ITERS = 5;
constexpr double GR_CLIP_HI = 1.5, GR_CLIP_LO = 3.0;
constexpr float GR_SKY_MIN = 0.95f; // 하늘 지도 평균이 이만큼 넘는 칸만 배경 맞추기에 씀
Plane fitBackground(const Plane& img, const Plane* sky);
Image removeGradient(const Image& linRgb, const Plane* sky, double strength);

constexpr double HP_HOT_K = 8.0, HP_STAR_K = 3.0;
constexpr int HP_BINS = 32;
constexpr size_t HP_MIN_PIX = 500; // 밝기 구간에 이만큼 넘게 있어야 노이즈 곡선에 씀
struct HotResult {
  std::vector<Mask> hot;
  std::vector<int> stars;
};
HotResult findHot(const std::vector<Plane>& planes);
std::vector<Plane> fixHot(const std::vector<Plane>& planes, const std::vector<Mask>& hot);

} // namespace vn
