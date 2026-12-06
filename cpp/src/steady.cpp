#include "steady.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "filters.h"
#include "lang.h"
#include "morph.h"
#include "parallel.h"

namespace vn {

// 줄 [a, b) 의 |잔무늬(밝기 − 살짝 흐린 것)의 장끼리 가운데 값| ÷ 그 자리 노이즈(장끼리 흔들린 폭, 상자로 고르게).
// 위아래 SD_STRIP_PAD 줄을 더 읽어 띠 경계에서도 통째 계산과 같은 이웃을 봄(장 경계는 그대로 반사)
static Plane steadyZRows(const std::vector<const Plane*>& ys, int a, int b) {
  int pad = int(4.0 * STAR_SCALE + 0.5) + SD_NOISE_BOX / 2;
  int lo = std::max(0, a - pad), hi = std::min(ys[0]->h, b + pad);
  size_t n = ys.size();
  std::vector<Plane> d(n);
  for (size_t k = 0; k < n; ++k) {
    d[k] = rowsOf(*ys[k], lo, hi);
    Plane g = gaussian(d[k], STAR_SCALE);
    parallelEach(d[k].size(), [&](size_t i) { d[k].v[i] -= g.v[i]; });
  }
  Plane med(hi - lo, ys[0]->w), mad(hi - lo, ys[0]->w);
  parallelEach(med.size(), [&](size_t i) {
    float v[SD_FRAMES];
    for (size_t k = 0; k < n; ++k) v[k] = d[k].v[i];
    std::nth_element(v, v + n / 2, v + n);
    float m = v[n / 2];
    for (size_t k = 0; k < n; ++k) v[k] = std::abs(d[k].v[i] - m);
    std::nth_element(v, v + n / 2, v + n);
    med.v[i] = m;
    mad.v[i] = 1.4826f * v[n / 2];
  });
  Plane sig = uniform(mad, SD_NOISE_BOX);
  Plane z = rowsOf(med, a - lo, b - lo);
  parallelEach(z.size(), [&](size_t i) {
    z.v[i] = std::abs(z.v[i] / std::max(SD_MED_NOISE * sig.v[i + size_t(a - lo) * z.w], 1e-9f));
  });
  return z;
}

// 띠마다 나눠 잼(9.5K 7장 잔무늬를 통째로 들면 3GB 가까이)
static Plane steadyZ(const std::vector<const Plane*>& ys) {
  Plane z(ys[0]->h, ys[0]->w, uninit);
  for (int a = 0; a < z.h; a += SD_STRIP) {
    int b = std::min(z.h, a + SD_STRIP);
    Plane part = steadyZRows(ys, a, b);
    std::copy(part.v.begin(), part.v.end(), z.row(a));
  }
  return z;
}

Mask steadyObjects(const std::vector<const Plane*>& ys) {
  if (ys.size() != size_t(SD_FRAMES))
    throw std::invalid_argument(vn::tr("제자리 물체는 7장으로 찾습니다", "Steady objects need 7 frames"));
  for (const Plane* y : ys)
    if (y->h != ys[0]->h || y->w != ys[0]->w)
      throw std::invalid_argument(vn::tr("장 크기가 서로 다릅니다", "Frame sizes differ"));
  Plane z = steadyZ(ys);
  Mask grow(z.h, z.w);
  parallelEach(z.size(), [&](size_t i) { grow.v[i] = z.v[i] > SD_GROW; });
  std::vector<int> lab = label8(grow);
  int n = lab.empty() ? 0 : *std::max_element(lab.begin(), lab.end());
  std::vector<int> size(n + 1, 0);
  std::vector<float> peak(n + 1, 0.f);
  for (size_t i = 0; i < lab.size(); ++i)
    if (lab[i]) ++size[lab[i]], peak[lab[i]] = std::max(peak[lab[i]], z.v[i]);
  Mask keep(z.h, z.w);
  parallelEach(z.size(), [&](size_t i) {
    int l = lab[i];
    keep.v[i] = l && peak[l] > SD_SEED && size[l] >= SD_AREA;
  });
  return dilateBox(keep, 2 * SD_PAD + 1);
}

SteadyCut carveSky(const Plane& sky, const Mask& steady) {
  if (steady.h != sky.h || steady.w != sky.w)
    throw std::invalid_argument(
        vn::tr("제자리 물체 지도 크기가 하늘 지도와 다릅니다", "Steady mask size differs from the sky mask"));
  SteadyCut c{sky, Mask(sky.h, sky.w)};
  parallelEach(sky.size(), [&](size_t i) {
    if (!steady.v[i]) return;
    c.cut.v[i] = sky.v[i] >= 0.5f;
    c.sky.v[i] = 0.f;
  });
  return c;
}

std::vector<std::pair<int, int>> steadySamples(const Mask& cut) {
  std::vector<std::pair<int, int>> out;
  size_t k = 0;
  for (int y = 0; y < cut.h; ++y)
    for (int x = 0; x < cut.w; ++x)
      if (cut.at(y, x) && k++ % SD_SAMPLE == 0) out.emplace_back(x, y);
  return out;
}

int steadyReach(const std::vector<const SkyModel*>& models, const std::vector<std::pair<int, int>>& samples) {
  if (samples.empty()) return 0;
  double far = 0;
  for (const SkyModel* m : models) {
    if (m->kind == SkyModel::None) continue;
    for (auto [x, y] : samples) {
      auto [px, py] = m->apply(x, y);
      far = std::max(far, std::hypot(px - x, py - y));
    }
  }
  return int(std::ceil(far)) + SD_PAD;
}

Mask steadyZone(const Mask& cut, const Plane& sky, int r) {
  if (r <= 0 || !any(cut)) return Mask(cut.h, cut.w);
  Mask z = dilateBox(cut, 2 * r + 1);
  parallelEach(z.size(), [&](size_t i) { z.v[i] = z.v[i] && (sky.v[i] >= 0.5f || cut.v[i]); });
  return z;
}

} // namespace vn
