#include "denoise.h"
#include "parallel.h"

#include <algorithm>
#include <set>

#include "filters.h"
#include "gpu/gpu.h"
#include "pyramid.h"
#include "stars.h"

namespace vn {

static Plane wienerBand(const Plane& band, const Plane& sigma) {
  Plane sq = mapGrid(band, [](float v) { return v * v; });
  Plane energy = uniform(sq, DN_WINDOW);
  Plane out(band.h, band.w);
  parallelEach(out.size(), [&](size_t i) {
    float e = energy.v[i], s = sigma.v[i];
    float gain = std::max(e - s * s, 0.0f) / std::max(e, 1e-12f);
    out.v[i] = band.v[i] * gain;
  });
  return out;
}

static Plane wienerWithPilot(const Plane& band, const Plane& pilot, const Plane& sigma, double edges) {
  Plane energy = mapGrid(pilot, [](float v) { return v * v; });
  Plane signal = uniform(energy, DN_WINDOW);
  if (edges != 0) {
    const int dirs[4][2] = {{0, 1}, {1, 0}, {1, 1}, {1, -1}};
    Plane along = lineMean(energy, DN_LINE, dirs[0][0], dirs[0][1]);
    for (int d = 1; d < 4; ++d) {
      Plane o = lineMean(energy, DN_LINE, dirs[d][0], dirs[d][1]);
      parallelEach(o.size(), [&](size_t i) { along.v[i] = std::max(along.v[i], o.v[i]); });
    }
    float a = float(1 - edges), b = float(edges);
    parallelEach(signal.size(), [&](size_t i) { signal.v[i] = a * signal.v[i] + b * along.v[i]; });
  }
  Plane out(band.h, band.w);
  parallelEach(out.size(), [&](size_t i) {
    float s = signal.v[i], n = sigma.v[i];
    out.v[i] = band.v[i] * (s / std::max(s + n * n, 1e-12f));
  });
  return out;
}

static double sizeMultiplier(int i, int n, const std::array<double, 3>& by) {
  return i == 0 ? by[0] : (i == n - 1 ? by[2] : by[1]);
}

Plane denoisePlane(const Plane& plane, const Plane& luma, const NoiseProfile& profile, double amount,
                   const std::array<double, 3>& bySize, bool twoPass, double sharpen, double edges,
                   const std::vector<Plane>* scaleLv) {
  auto bands = buildPyramid(plane, DN_LEVELS);
  auto guides = gaussianLevels(luma, DN_LEVELS);
  int n = DN_LEVELS - 1;
  double scale = amount * (twoPass ? DN_TWO_PASS_SIGMA_SCALE : 1.0);
  std::vector<Plane> cleaned;
  for (int i = 0; i < n; ++i) {
    float m = float(scale * sizeMultiplier(i, n, bySize));
    Plane s = mapGrid(sigmaMap(profile, i, guides[i]), [m](float v) { return m * v; });
    if (scaleLv) parallelEach(s.size(), [&](size_t q) { s.v[q] *= (*scaleLv)[i].v[q]; });
    Plane c = wienerBand(bands[i], s);
    if (twoPass) c = wienerWithPilot(bands[i], c, s, edges);
    if (sharpen != 0 && i > 0 && i < n - 1) {
      float f = float(1 + sharpen);
      c = mapGrid(c, [f](float v) { return v * f; });
    }
    cleaned.push_back(std::move(c));
  }
  cleaned.push_back(bands.back());
  return collapse(cleaned);
}

std::vector<NoiseProfile> measureYcc(const Image& ycc, int levels) {
  if (gpu::worthIt(ycc[0].size()))
    return measureGpu({&ycc[0], &ycc[1], &ycc[2]}, ycc[0], brightnessEdges(ycc[0]), levels);
  auto guides = gaussianLevels(ycc[0], levels);
  auto edges = brightnessEdges(ycc[0]);
  return {measureWith(ycc[0], guides, edges, levels), measureWith(ycc[1], guides, edges, levels),
          measureWith(ycc[2], guides, edges, levels)};
}

Image denoiseYcc(const Image& ycc, const std::vector<NoiseProfile>& profiles, const DenoiseKnobs& k) {
  if (gpu::enabled() && gpu::denoiseSupported(k)) return gpu::denoiseYcc(ycc, profiles, k);
  const Plane& luma = ycc[0];
  std::vector<Plane> lv;
  if (k.sigmaScale) lv = gaussianLevels(*k.sigmaScale, DN_LEVELS);
  const std::vector<Plane>* sl = k.sigmaScale ? &lv : nullptr;
  Plane y = denoisePlane(luma, luma, profiles[0], k.lumaAmount, k.bySize, k.twoPass, k.sharpen, k.edges, sl);
  float g = float(k.grain);
  parallelEach(y.size(), [&](size_t i) { y.v[i] = y.v[i] + g * (luma.v[i] - y.v[i]); });
  if (k.starKeep != 0) {
    Plane m = starMask(luma);
    float sk = float(k.starKeep);
    parallelEach(y.size(), [&](size_t i) { y.v[i] = y.v[i] + sk * m.v[i] * (luma.v[i] - y.v[i]); });
  }
  Image out{std::move(y), denoisePlane(ycc[1], luma, profiles[1], k.chromaAmount, k.bySize, k.twoPass, 0, k.edges, sl),
            denoisePlane(ycc[2], luma, profiles[2], k.chromaAmount, k.bySize, k.twoPass, 0, k.edges, sl)};
  float a = float(k.amount);
  for (int c = 0; c < 3; ++c)
    parallelEach(out[c].size(), [&](size_t i) { out[c].v[i] = ycc[c].v[i] + a * (out[c].v[i] - ycc[c].v[i]); });
  return out;
}

Image denoiseStrips(const Image& ycc, const std::vector<NoiseProfile>& profiles, const DenoiseKnobs& k, int rows) {
  if (k.starKeep != 0) return denoiseYcc(ycc, profiles, k); // 별 지도는 장 전체 통계 → 통째로
  int h = ycc[0].h, w = ycc[0].w;
  rows = (rows + DN_STRIP_ALIGN - 1) / DN_STRIP_ALIGN * DN_STRIP_ALIGN;
  Image out{Plane(h, w), Plane(h, w), Plane(h, w)};
  for (int a = 0; a < h; a += rows) {
    int b = std::min(h, a + rows), lo = std::max(0, a - DN_STRIP_MARGIN), hi = std::min(h, b + DN_STRIP_MARGIN);
    DenoiseKnobs kk = k;
    Plane sp;
    if (k.sigmaScale) {
      sp = rowsOf(*k.sigmaScale, lo, hi);
      kk.sigmaScale = &sp;
    }
    Image part = denoiseYcc(rowsOf(ycc, lo, hi), profiles, kk);
    gpu::toHost(part); // DeviceOnly 범위의 CUDA 결과는 호스트 값이 없음 → 줄을 옮기기 전에 내림
    for (int c = 0; c < 3; ++c) std::copy(part[c].row(a - lo), part[c].row(b - lo), out[c].row(a));
  }
  return out;
}

static std::vector<float> ramp(int n, int overlap, bool first, bool last) {
  std::vector<float> w(n, 1.f);
  for (int i = 0; i < overlap; ++i) {
    float r = float((i + 0.5) / overlap);
    if (!first) w[i] = r;
    if (!last) w[n - 1 - i] = r;
  }
  return w;
}

static std::vector<int> starts(int n, int tile, int overlap) {
  if (n <= tile) return {0};
  std::set<int> s;
  for (int v = 0; v < n - tile; v += tile - overlap) s.insert(v);
  s.insert(n - tile);
  return {s.begin(), s.end()};
}

Image denoiseTiled(const Image& ycc, const std::vector<NoiseProfile>& profiles, const DenoiseKnobs& k, int tile,
                   int overlap) {
  int h = ycc[0].h, w = ycc[0].w;
  Image out{Plane(h, w), Plane(h, w), Plane(h, w)};
  Plane weight(h, w);
  auto ys = starts(h, tile, overlap), xs = starts(w, tile, overlap);
  for (int y0 : ys)
    for (int x0 : xs) {
      int th = std::min(tile, h - y0), tw = std::min(tile, w - x0);
      Image piece;
      for (int c = 0; c < 3; ++c) {
        piece[c] = Plane(th, tw);
        for (int y = 0; y < th; ++y) std::copy_n(ycc[c].row(y0 + y) + x0, tw, piece[c].row(y));
      }
      DenoiseKnobs kk = k;
      Plane sp;
      if (k.sigmaScale) {
        sp = Plane(th, tw);
        for (int y = 0; y < th; ++y) std::copy_n(k.sigmaScale->row(y0 + y) + x0, tw, sp.row(y));
        kk.sigmaScale = &sp;
      }
      Image d = denoiseYcc(piece, profiles, kk);
      gpu::toHost(d);
      auto wy = ramp(th, overlap, y0 == ys.front(), y0 == ys.back());
      auto wx = ramp(tw, overlap, x0 == xs.front(), x0 == xs.back());
      for (int y = 0; y < th; ++y)
        for (int x = 0; x < tw; ++x) {
          float wt = wy[y] * wx[x];
          for (int c = 0; c < 3; ++c) out[c].at(y0 + y, x0 + x) += d[c].at(y, x) * wt;
          weight.at(y0 + y, x0 + x) += wt;
        }
    }
  for (int c = 0; c < 3; ++c) parallelEach(weight.size(), [&](size_t i) { out[c].v[i] /= weight.v[i]; });
  return out;
}

} // namespace vn
