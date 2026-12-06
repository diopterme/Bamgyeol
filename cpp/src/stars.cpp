#include "stars.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "filters.h"
#include "gpu/gpu.h"
#include "noise_profile.h"
#include "parallel.h"
#include "stats.h"

namespace vn {

StarZ starZ(const Plane& luma) {
  StarZ r;
  Plane g = gaussian(luma, STAR_SCALE);
  r.detail = Plane(luma.h, luma.w);
  parallelEach(luma.size(), [&](size_t i) { r.detail.v[i] = luma.v[i] - g.v[i]; });
  Plane guide = blur5(luma);
  auto edges = brightnessEdges(guide);
  FastInterp noise(centers(edges), profileBand(r.detail, guide, edges));
  r.z = PlaneD(luma.h, luma.w);
  parallelFor(luma.h, [&](int a, int b) {
    for (size_t i = size_t(a) * luma.w; i < size_t(b) * luma.w; ++i)
      r.z.v[i] = double(r.detail.v[i]) / std::max(noise(guide.v[i]), 1e-12);
  });
  return r;
}

// 후보(3×3 최대 && z > minZ) 자리, 행 우선 순서. GPU 판은 결·안내·칸 통계와 후보 표시를 GPU 에서.
static std::vector<int> candidates(const Plane& luma, double minZ, Plane& detail) {
  std::vector<int> idx;
  if (gpu::worthIt(luma.size())) {
    gpu::StarPrep sp = gpu::starPrep(luma, STAR_SCALE);
    auto edges = brightnessEdges(sp.guide);
    std::vector<float> xp, fp;
    for (double c : centers(edges)) xp.push_back(float(c));
    for (double v : profileFromStats(sp.blocks.sigma, sp.blocks.bright, edges)) fp.push_back(float(v));
    auto flag = gpu::starCandidates(sp, xp, fp, minZ);
    for (size_t i = 0; i < flag.size(); ++i)
      if (flag[i]) idx.push_back(int(i));
    detail = std::move(sp.detail);
    return idx;
  }
  auto s = starZ(luma);
  Plane mx = maximum3(s.detail);
  for (int y = 2; y < luma.h - 2; ++y)
    for (int x = 2; x < luma.w - 2; ++x) {
      size_t i = size_t(y) * luma.w + x;
      if (mx.v[i] == s.detail.v[i] && s.z.v[i] > minZ) idx.push_back(int(i));
    }
  detail = std::move(s.detail);
  return idx;
}

std::vector<StarCand> starCands(const Plane& luma, double minZ) {
  StarZ s;
  std::vector<int> idx = candidates(luma, minZ, s.detail);
  // ponytail: 동률 밝기의 순서는 파이썬(argsort, 안정 아님)과 다를 수 있음 — 상위 count 경계에서만 영향
  std::stable_sort(idx.begin(), idx.end(), [&](int a, int b) { return s.detail.v[a] > s.detail.v[b]; });
  std::vector<StarCand> out(idx.size());
  parallelFor(int(idx.size()), [&](int a, int b) {
    for (int k = a; k < b; ++k) {
      int i = idx[k], y = i / luma.w, x = i % luma.w;
      double sw = 0, sx = 0, sy = 0;
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
          double w = double(std::max(s.detail.at(y + dy, x + dx), 0.f) + 1e-12f);
          sw += w;
          sx += w * dx;
          sy += w * dy;
        }
      out[k] = {x + sx / sw, y + sy / sw, x, y, s.detail.v[i]};
    }
  });
  return out;
}

std::vector<std::pair<double, double>> brightest(const std::vector<StarCand>& c, int count) {
  std::vector<std::pair<double, double>> pts;
  for (int k = 0; k < std::min(count, int(c.size())); ++k) pts.emplace_back(c[k].x, c[k].y);
  return pts;
}

std::vector<std::pair<double, double>> starPoints(const Plane& luma, int count, double minZ) {
  return brightest(starCands(luma, minZ), count);
}

Plane starMask(const Plane& luma) {
  auto s = starZ(luma);
  Plane mx = maximum3(s.detail);
  PlaneD core(luma.h, luma.w);
  for (size_t i = 0; i < luma.size(); ++i)
    if (mx.v[i] == s.detail.v[i] && s.z.v[i] > STAR_Z)
      core.v[i] = std::clamp((s.z.v[i] - STAR_Z) / STAR_Z + 0.5, 0.0, 1.0);
  PlaneD spread = gaussian(maximum3(core), 1.0);
  Plane out(luma.h, luma.w);
  parallelEach(out.size(), [&](size_t i) { out.v[i] = float(std::clamp(spread.v[i] * STAR_MASK_GAIN, 0.0, 1.0)); });
  return out;
}

} // namespace vn
