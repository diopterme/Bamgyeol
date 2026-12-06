#include "extras.h"
#include "lang.h"
#include "parallel.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

#include "filters.h"
#include "linalg.h"
#include "morph.h"
#include "stars.h"
#include "stats.h"

namespace vn {

std::vector<float> ringTable(int radius) {
  std::vector<std::vector<std::pair<int, int>>> oct(8);
  for (int dy = -radius; dy <= radius; ++dy)
    for (int dx = -radius; dx <= radius; ++dx) {
      if (std::max(std::abs(dy), std::abs(dx)) != radius) continue;
      constexpr double pi = std::numbers::pi;
      int o = int(std::floor((std::atan2(double(dy), double(dx)) + pi * 9 / 8) / (pi / 4))) % 8;
      oct[o].emplace_back(dy, dx);
    }
  std::vector<float> t(9, 0.0f);
  for (int o = 0; o < 8; ++o) {
    for (auto [dy, dx] : oct[o]) {
      t.push_back(float(dy));
      t.push_back(float(dx));
    }
    t[o + 1] = t[o] + float(oct[o].size());
  }
  return t;
}

// 바탕 = max(상자 평균, 여덟 방향 둘레 평균 중 가장 밝은 것): 능선 옆 하늘 화소는 하늘 쪽이 밝아 안 키움
Plane starBackground(const Plane& L) {
  int h = L.h, w = L.w;
  int r = std::max(2, int(SL_RADIUS_PER_WIDTH * w));
  Plane m = uniform(L, 2 * r + 1, Edge::Nearest);
  std::vector<float> tab = ringTable(ringRadius(w));
  parallelEach(m.size(), [&](size_t i) {
    int y = int(i / w), x = int(i % w);
    float best = m.v[i];
    for (int o = 0; o < 8; ++o) {
      int k0 = int(tab[o]), k1 = int(tab[o + 1]);
      float s = 0;
      for (int k = k0; k < k1; ++k)
        s += L.at(std::clamp(y + int(tab[9 + 2 * k]), 0, h - 1), std::clamp(x + int(tab[10 + 2 * k]), 0, w - 1));
      best = std::max(best, s / float(k1 - k0));
    }
    m.v[i] = best;
  });
  return m;
}

Plane starGain(const Image& lin, double strength) {
  int h = lin[0].h, w = lin[0].w;
  Plane L(h, w);
  parallelEach(L.size(), [&](size_t i) { L.v[i] = (lin[0].v[i] + lin[1].v[i] + lin[2].v[i]) / 3.0f; });
  Plane m = starBackground(L);
  float s1 = float(strength - 1), th = float(SL_THRESHOLD);
  Plane g(h, w);
  parallelEach(g.size(), [&](size_t i) {
    float ratio = L.v[i] / std::max(m.v[i], 1e-9f);
    g.v[i] = ratio >= th ? 1 + s1 * (ratio - th) / ratio : 1.0f;
  });
  return g;
}

Image enhanceStars(const Image& lin, const Plane& lumaCode, double strength, bool onlyStars, const Plane* sky) {
  Plane g = starGain(lin, strength);
  if (onlyStars) {
    Plane wt = starMask(lumaCode);
    parallelEach(g.size(), [&](size_t i) {
      float ww = sky ? wt.v[i] * sky->v[i] : wt.v[i];
      g.v[i] = 1 + (g.v[i] - 1) * ww;
    });
  }
  Image out;
  for (int c = 0; c < 3; ++c) {
    out[c] = Plane(g.h, g.w);
    parallelEach(g.size(), [&](size_t i) { out[c].v[i] = lin[c].v[i] * g.v[i]; });
  }
  return out;
}

namespace {
std::vector<double> gradTerms(double x, double y) {
  std::vector<double> t;
  for (int i = 0; i <= GR_DEGREE; ++i)
    for (int j = 0; j <= GR_DEGREE - i; ++j) t.push_back(std::pow(x, i) * std::pow(y, j));
  return t;
}
} // namespace

// 다항 바탕 값(gradTerms × coef, 차례로 더함)
static double gradAt(double x, double y, const std::vector<double>& coef) {
  auto t = gradTerms(x, y);
  double p = 0;
  for (size_t q = 0; q < t.size(); ++q) p += t[q] * coef[q];
  return p;
}

// GR_CELLS × GR_CELLS 칸마다 가운데 값(vals)과 칸 가운데 자리(xs·ys, −1~1). 하늘 지도가 있으면 하늘이 모자란 칸은 뺌
static void bgCells(const Plane& img, const Plane* sky, std::vector<double>& xs, std::vector<double>& ys,
                    std::vector<double>& vals) {
  int h = img.h, w = img.w;
  for (int i = 0; i < GR_CELLS; ++i)
    for (int j = 0; j < GR_CELLS; ++j) {
      int r0 = i * h / GR_CELLS, r1 = (i + 1) * h / GR_CELLS, c0 = j * w / GR_CELLS, c1 = (j + 1) * w / GR_CELLS;
      if (sky) {
        double s = 0;
        for (int y = r0; y < r1; ++y)
          for (int x = c0; x < c1; ++x) s += sky->at(y, x);
        if (float(s / (double(r1 - r0) * (c1 - c0))) < GR_SKY_MIN) continue;
      }
      std::vector<float> cell;
      for (int y = r0; y < r1; ++y) cell.insert(cell.end(), img.row(y) + c0, img.row(y) + c1);
      ys.push_back((i + 0.5) / GR_CELLS * 2 - 1);
      xs.push_back((j + 0.5) / GR_CELLS * 2 - 1);
      vals.push_back(medianInPlace(cell));
    }
}

// 칸 값에 다항식 맞추기: 맞춘 뒤 많이 벗어난 칸(별·불빛)은 빼고 다시(GR_ITERS 번)
static std::vector<double> fitBgCoef(const std::vector<double>& xs, const std::vector<double>& ys,
                                     const std::vector<double>& vals) {
  int nt = int(gradTerms(0, 0).size()), n = int(vals.size());
  if (n < 3 * nt)
    throw std::invalid_argument(
        vn::tr("하늘 칸이 너무 적어 바탕을 잴 수 없습니다", "Too few sky cells to measure the background"));
  std::vector<char> keep(n, 1);
  std::vector<double> coef;
  for (int it = 0; it < GR_ITERS; ++it) {
    std::vector<double> a, b;
    for (int k = 0; k < n; ++k)
      if (keep[k]) {
        auto t = gradTerms(xs[k], ys[k]);
        a.insert(a.end(), t.begin(), t.end());
        b.push_back(vals[k]);
      }
    coef = lstsq(a, b, int(b.size()), nt);
    if (coef.empty())
      throw std::invalid_argument(
          vn::tr("하늘 칸이 너무 적어 바탕을 잴 수 없습니다", "Too few sky cells to measure the background"));
    std::vector<double> res(n), kept;
    for (int k = 0; k < n; ++k) {
      res[k] = vals[k] - gradAt(xs[k], ys[k], coef);
      if (keep[k]) kept.push_back(std::fabs(res[k]));
    }
    double s = MAD_TO_SIGMA_D * medianInPlace(kept);
    for (int k = 0; k < n; ++k) keep[k] = res[k] < GR_CLIP_HI * s && res[k] > -GR_CLIP_LO * s;
  }
  return coef;
}

Plane fitBackground(const Plane& img, const Plane* sky) {
  int h = img.h, w = img.w;
  std::vector<double> xs, ys, vals;
  bgCells(img, sky, xs, ys, vals);
  std::vector<double> coef = fitBgCoef(xs, ys, vals);
  Plane bg(h, w);
  auto gxs = linspace(-1, 1, w), gys = linspace(-1, 1, h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) bg.at(y, x) = float(gradAt(gxs[x], gys[y], coef));
  return bg;
}

Image removeGradient(const Image& lin, const Plane* sky, double strength) {
  Image out;
  float st = float(strength);
  for (int c = 0; c < 3; ++c) {
    Plane bg = fitBackground(lin[c], sky);
    double num = 0, den = 0;
    for (size_t i = 0; i < bg.size(); ++i) {
      double s = sky ? sky->v[i] : 1.0;
      num += double(bg.v[i]) * s;
      den += s;
    }
    float ref = float(num / den);
    out[c] = Plane(bg.h, bg.w);
    parallelEach(bg.size(), [&](size_t i) {
      float wgt = sky ? sky->v[i] : 1.0f;
      out[c].v[i] = lin[c].v[i] - st * wgt * (bg.v[i] - ref);
    });
  }
  return out;
}

namespace {
// σ² = a·밝기 + b 를 구간 32개 MAD 로 맞춤 → σ 지도(double)
PlaneD hotNoiseMap(const Plane& p, const Plane& med) {
  std::vector<double> sorted(med.v.begin(), med.v.end());
  std::sort(sorted.begin(), sorted.end());
  std::vector<double> edges(HP_BINS + 1);
  for (int i = 0; i <= HP_BINS; ++i) edges[i] = percentileSorted(sorted, i * (99.9 / HP_BINS));
  std::vector<std::vector<float>> d(HP_BINS);
  std::vector<double> msum(HP_BINS, 0);
  for (size_t i = 0; i < p.size(); ++i) {
    int b = std::clamp(binIndex(med.v[i], edges), 0, HP_BINS - 1);
    d[b].push_back(p.v[i] - med.v[i]);
    msum[b] += med.v[i];
  }
  std::vector<double> xs, ys;
  for (int b = 0; b < HP_BINS; ++b)
    if (d[b].size() > HP_MIN_PIX) {
      xs.push_back(msum[b] / double(d[b].size()));
      float m = medianInPlace(d[b]);
      for (auto& v : d[b]) v = std::fabs(v - m);
      double s = MAD_TO_SIGMA_D * double(medianInPlace(d[b]));
      ys.push_back(s * s);
    }
  std::vector<double> a;
  for (double x : xs) a.insert(a.end(), {x, 1.0});
  auto ab = lstsq(a, ys, int(xs.size()), 2);
  if (ab.empty())
    throw std::invalid_argument(
        vn::tr("고장 점 노이즈를 잴 픽셀이 모자랍니다", "Not enough pixels to measure hot pixel noise"));
  PlaneD out(p.h, p.w);
  parallelEach(p.size(), [&](size_t i) {
    out.v[i] = std::sqrt(std::max(ab[0] * std::max(double(med.v[i]), 0.0) + ab[1], 1e-12));
  });
  return out;
}
} // namespace

HotResult findHot(const std::vector<Plane>& planes) {
  std::vector<PlaneD> z;
  for (auto& p : planes) {
    Plane med = ringMedian(p);
    PlaneD sig = hotNoiseMap(p, med);
    PlaneD zz(p.h, p.w);
    parallelEach(p.size(), [&](size_t i) { zz.v[i] = double(p.v[i] - med.v[i]) / sig.v[i]; });
    z.push_back(std::move(zz));
  }
  std::vector<PlaneD> zmax;
  for (auto& zz : z) zmax.push_back(maximum3(zz));
  HotResult r;
  for (size_t k = 0; k < planes.size(); ++k) {
    Plane rmax = ringMaximum(planes[k]);
    Mask hot(planes[k].h, planes[k].w);
    int stars = 0;
    for (size_t i = 0; i < hot.size(); ++i) {
      bool peak = z[k].v[i] > HP_HOT_K && planes[k].v[i] >= rmax.v[i];
      double others = -INFINITY;
      for (size_t o = 0; o < planes.size(); ++o)
        if (o != k) others = std::max(others, zmax[o].v[i]);
      bool star = others > HP_STAR_K;
      hot.v[i] = peak && !star;
      stars += peak && star;
    }
    r.hot.push_back(std::move(hot));
    r.stars.push_back(stars);
  }
  return r;
}

std::vector<Plane> fixHot(const std::vector<Plane>& planes, const std::vector<Mask>& hot) {
  std::vector<Plane> out;
  for (size_t k = 0; k < planes.size(); ++k) {
    Plane med = ringMedian(planes[k]), p = planes[k];
    parallelEach(p.size(), [&](size_t i) {
      if (hot[k].v[i]) p.v[i] = med.v[i];
    });
    out.push_back(std::move(p));
  }
  return out;
}

} // namespace vn
