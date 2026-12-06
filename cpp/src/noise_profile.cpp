#include "noise_profile.h"

#include <cmath>

#include "gpu/gpu.h"
#include "parallel.h"
#include "pyramid.h"
#include "stats.h"

namespace vn {

std::vector<double> brightnessEdges(const Plane& guide, int nBins) {
  std::vector<float> v(guide.v.begin(), guide.v.end());
  auto p = percentiles(v, {0.5, 99.5});
  return linspace(p[0], p[1] + 1e-6, nBins + 1);
}

// 8×8 칸마다 σ(1.4826·MAD) 와 안내판 평균 밝기. 나머지 행·열은 버림.
static void blockStats(const Plane& band, const Plane& guide, std::vector<float>& sigma, std::vector<double>& bright) {
  if (gpu::worthIt(band.size())) return gpu::blockStats(band, guide, sigma, bright);
  int bh = band.h / NP_BLOCK, bw = band.w / NP_BLOCK;
  sigma.assign(size_t(bh) * bw, 0.f);
  bright.assign(size_t(bh) * bw, 0.0);
  parallelFor(bh, [&](int a, int b) {
    static_assert(NP_BLOCK * NP_BLOCK == 64, "median64Lanes 는 8×8 칸 전용");
    std::vector<std::vector<float>> lanes(64, std::vector<float>(bw));
    std::vector<float> med(bw), mad(bw);
    for (int by = a; by < b; ++by) {
      for (int bx = 0; bx < bw; ++bx) {
        double s = 0;
        int k = 0;
        for (int dy = 0; dy < NP_BLOCK; ++dy) {
          const float* br = band.row(by * NP_BLOCK + dy) + bx * NP_BLOCK;
          const float* gr = guide.row(by * NP_BLOCK + dy) + bx * NP_BLOCK;
          for (int dx = 0; dx < NP_BLOCK; ++dx, ++k) {
            lanes[k][bx] = br[dx];
            s += gr[dx];
          }
        }
        bright[size_t(by) * bw + bx] = double(float(s / (NP_BLOCK * NP_BLOCK)));
      }
      median64Lanes(lanes, bw, med.data(), mad.data());
      for (int bx = 0; bx < bw; ++bx) sigma[size_t(by) * bw + bx] = MAD_TO_SIGMA * mad[bx];
    }
  });
}

// 칸 통계 → 밝기 구간마다 평평한 칸(하위 NP_FLAT_PERCENTILE %) σ
std::vector<double> profileFromStats(const std::vector<float>& sigma, const std::vector<double>& bright,
                                     const std::vector<double>& edges) {
  int nb = int(edges.size()) - 1;
  std::vector<std::vector<double>> groups(nb);
  for (size_t i = 0; i < sigma.size(); ++i) {
    int b = binIndex(bright[i], edges);
    if (b >= 0 && b < nb) groups[b].push_back(sigma[i]);
  }
  std::vector<double> out(nb, NAN);
  for (int b = 0; b < nb; ++b)
    if (int(groups[b].size()) >= NP_MIN_BLOCKS)
      out[b] = double(float(percentileInPlace(groups[b], NP_FLAT_PERCENTILE))) * NP_CALIB;
  return fillGaps(out);
}

std::vector<uint8_t> flatBlocks(const Plane& luma, int& bh, int& bw) {
  auto edges = brightnessEdges(luma);
  std::vector<float> sigma;
  std::vector<double> bright;
  blockStats(buildPyramid(luma, 2)[0], gaussianLevels(luma, 2)[0], sigma, bright);
  bh = luma.h / NP_BLOCK, bw = luma.w / NP_BLOCK;
  int nb = int(edges.size()) - 1;
  std::vector<int> bin(sigma.size());
  std::vector<std::vector<double>> groups(nb);
  for (size_t i = 0; i < sigma.size(); ++i) {
    bin[i] = binIndex(bright[i], edges);
    if (bin[i] >= 0 && bin[i] < nb) groups[bin[i]].push_back(sigma[i]);
  }
  std::vector<double> top(nb, -1); // 구간마다 이 σ 이하 = 잼(profileFromStats 와 같은 값)
  for (int b = 0; b < nb; ++b)
    if (int(groups[b].size()) >= NP_MIN_BLOCKS)
      top[b] = double(float(percentileInPlace(groups[b], NP_FLAT_PERCENTILE)));
  std::vector<uint8_t> out(sigma.size(), 0);
  for (size_t i = 0; i < sigma.size(); ++i)
    if (bin[i] >= 0 && bin[i] < nb && top[bin[i]] >= 0 && sigma[i] <= top[bin[i]]) out[i] = 1;
  return out;
}

std::vector<double> profileBand(const Plane& band, const Plane& guide, const std::vector<double>& edges) {
  std::vector<float> sigma;
  std::vector<double> bright;
  blockStats(band, guide, sigma, bright);
  return profileFromStats(sigma, bright, edges);
}

// 대역 표들 → 굵은 대역 상한까지 적용한 기록
static NoiseProfile fromRows(const std::vector<double>& edges, std::vector<std::vector<double>> rows) {
  NoiseProfile p;
  p.edges = edges;
  for (size_t i = 0; i < rows.size(); ++i) {
    auto& row = rows[i];
    if (int(i) >= NP_COARSE_FROM)
      for (size_t k = 0; k < row.size(); ++k) row[k] = std::min(row[k], p.sigma.back()[k] * NP_COARSE_RATIO);
    p.sigma.push_back(std::move(row));
  }
  return p;
}

// GPU 판: 채널마다 피라미드·칸 통계를 한 번에 GPU 에서
std::vector<NoiseProfile> measureGpu(const std::vector<const Plane*>& channels, const Plane& luma,
                                     const std::vector<double>& edges, int levels) {
  auto st = gpu::profileStats(channels, luma, levels);
  std::vector<NoiseProfile> out;
  for (auto& bands : st) {
    std::vector<std::vector<double>> rows;
    for (auto& b : bands) rows.push_back(profileFromStats(b.sigma, b.bright, edges));
    out.push_back(fromRows(edges, std::move(rows)));
  }
  return out;
}

NoiseProfile measure(const Plane& channel, const Plane& luma, int levels, const std::vector<double>* edges) {
  if (gpu::worthIt(channel.size()))
    return measureGpu({&channel}, luma, edges ? *edges : brightnessEdges(luma), levels)[0];
  return measureWith(channel, gaussianLevels(luma, levels), edges ? *edges : brightnessEdges(luma), levels);
}

NoiseProfile measureWith(const Plane& channel, const std::vector<Plane>& guides, const std::vector<double>& edges,
                         int levels) {
  auto bands = buildPyramid(channel, levels);
  std::vector<std::vector<double>> rows;
  for (int i = 0; i < levels - 1; ++i) rows.push_back(profileBand(bands[i], guides[i], edges));
  return fromRows(edges, std::move(rows));
}

Plane sigmaMap(const NoiseProfile& p, int band, const Plane& guide) {
  FastInterp f(centers(p.edges), p.sigma[band]);
  Plane out(guide.h, guide.w);
  parallelFor(guide.h, [&](int a, int b) {
    for (size_t i = size_t(a) * guide.w; i < size_t(b) * guide.w; ++i) out.v[i] = float(f(guide.v[i]));
  });
  return out;
}

} // namespace vn
