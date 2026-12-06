#include "even.h"

#include <algorithm>
#include <cmath>

#include "align.h"
#include "filters.h"
#include "gpu/gpu.h"
#include "parallel.h"

namespace vn {

namespace {

// 줄 [r0, r0 + y.h) 안에 다 드는 칸의 합을 sums 에 더함
void addCellSums(PlaneD& sums, const Plane& y, int r0, int cell) {
  int c0 = (r0 + cell - 1) / cell, c1 = std::min(sums.h, (r0 + y.h) / cell);
  if (c1 <= c0) return;
  parallelFor(c1 - c0, [&](int a, int b) {
    for (int cy = c0 + a; cy < c0 + b; ++cy)
      for (int cx = 0; cx < sums.w; ++cx) {
        double s = 0;
        for (int yy = 0; yy < cell; ++yy) {
          const float* p = y.row(cy * cell + yy - r0) + cx * cell;
          for (int xx = 0; xx < cell; ++xx) s += p[xx];
        }
        sums.at(cy, cx) += s;
      }
  });
}

// numpy linspace(0, n − 1, m) 자리 → (아래 칸, 비율)
void axisMap(int n, int m, int off, int count, std::vector<int>& idx, std::vector<double>& frac) {
  idx.resize(count);
  frac.resize(count);
  double step = m > 1 ? double(n - 1) / (m - 1) : 0;
  for (int k = 0; k < count; ++k) {
    int j = off + k;
    double t = m > 1 && j == m - 1 ? double(n - 1) : j * step;
    idx[k] = std::min(int(t), n - 1);
    frac[k] = t - idx[k];
  }
}

// 격자를 늘린 값 f(줄 k, 칸 x) — 아래·오른쪽 끝은 끝 칸 되풀이(np.pad edge)
template <class F>
void zoomRows(const PlaneD& g, int h, int w, int r0, int rows, F put) {
  std::vector<int> iy, ix;
  std::vector<double> fy, fx;
  axisMap(g.h, h, r0, rows, iy, fy);
  axisMap(g.w, w, 0, w, ix, fx);
  parallelFor(rows, [&](int a, int b) {
    for (int k = a; k < b; ++k) {
      int y0 = iy[k], y1 = std::min(y0 + 1, g.h - 1);
      double ty = fy[k];
      for (int x = 0; x < w; ++x) {
        int x0 = ix[x], x1 = std::min(x0 + 1, g.w - 1);
        double l = g.at(y0, x0) * (1 - ty) + g.at(y1, x0) * ty, r = g.at(y0, x1) * (1 - ty) + g.at(y1, x1) * ty;
        put(k, x, float(l * (1 - fx[x]) + r * fx[x]));
      }
    }
  });
}

} // namespace

PlaneD cellMeans(const Plane& y, int cell) {
  PlaneD g(y.h / cell, y.w / cell);
  addCellSums(g, y, 0, cell);
  double inv = 1.0 / (double(cell) * cell);
  for (auto& v : g.v) v *= inv;
  return g;
}

Plane zoomCells(const PlaneD& g, int h, int w, int r0, int rows) {
  if (rows < 0) rows = h - r0;
  Plane out(rows, w, uninit);
  zoomRows(g, h, w, r0, rows, [&](int k, int x, float v) { out.at(k, x) = v; });
  return out;
}

PlaneD lightGain(const PlaneD& refCells, const PlaneD& nbCells) {
  if (refCells.size() == 0) return {};
  PlaneD a = gaussian(refCells, EV_LIGHT_SMOOTH, Edge::Nearest), b = gaussian(nbCells, EV_LIGHT_SMOOTH, Edge::Nearest);
  for (size_t i = 0; i < a.size(); ++i) a.v[i] = std::clamp(a.v[i] / std::max(b.v[i], 1e-4), EV_LIGHT_LO, EV_LIGHT_HI);
  return a;
}

void applyLight(Image& im, const PlaneD& gain, int h, int w, int r0) {
  if (gain.size() == 0) return;
  gpu::forget(im); // im 이 바로 앞 GPU 결과(이웃 맞추기)면 CUDA 판이 고치기 전 사본을 다음 함수에 빌려 줌
  zoomRows(gain, h, w, r0, im[0].h, [&](int k, int x, float g) {
    for (int c = 0; c < 3; ++c)
      if (im[c].size()) im[c].at(k, x) *= g; // 밝기만 옮긴 이웃(RowSource lumaOnly)은 색 채널이 빔
  });
}

void matchLight(const PlaneD& refCells, Image& other, int cell) {
  if (refCells.size() == 0) return;
  applyLight(other, lightGain(refCells, cellMeans(other[0], cell)), other[0].h, other[0].w);
}

std::vector<PlaneD> lightGainsFrom(const Plane& refY, int n, const RowSource& src, int cell, int chunkRows) {
  PlaneD refCells = cellMeans(refY, cell);
  std::vector<PlaneD> out(n);
  if (refCells.size() == 0) return out;
  int rows = std::max(cell, chunkRows / cell * cell), end = refCells.h * cell;
  double inv = 1.0 / (double(cell) * cell);
  for (int k = 0; k < n; ++k) {
    PlaneD sums(refCells.h, refCells.w);
    // 밝기 칸 합만 씀
    for (int y0 = 0; y0 < end; y0 += rows) addCellSums(sums, src(k, y0, std::min(end, y0 + rows), true)[0], y0, cell);
    for (auto& v : sums.v) v *= inv;
    out[k] = lightGain(refCells, sums);
  }
  return out;
}

void noiseCells(PlaneD& cells, const Plane& refY, const std::vector<const Plane*>& oY, int r0, int a, int b) {
  int c0 = std::max(0, (a + EV_BLOCK - 1) / EV_BLOCK), c1 = std::min(cells.h, (b + EV_BLOCK - 1) / EV_BLOCK);
  c1 = std::min(c1, (r0 + refY.h) / EV_BLOCK);
  c0 = std::max(c0, (r0 + EV_BLOCK - 1) / EV_BLOCK);
  if (c1 <= c0 || oY.empty()) return;
  size_t cnt = oY.size() * EV_BLOCK * EV_BLOCK, kth = size_t(double(cnt) * ST_LOW_Q / 100);
  const double scale = 1.0 / (double(ST_LOW_Q_SCALE) * std::sqrt(2.0));
  int gw = cells.w;
  parallelFor((c1 - c0) * gw, [&](int s, int e) {
    std::vector<float> d(cnt);
    for (int q = s; q < e; ++q) {
      int cy = c0 + q / gw, cx = q % gw;
      size_t j = 0;
      for (const Plane* o : oY)
        for (int yy = 0; yy < EV_BLOCK; ++yy) {
          int y = cy * EV_BLOCK + yy - r0;
          const float *pr = refY.row(y) + cx * EV_BLOCK, *po = o->row(y) + cx * EV_BLOCK;
          for (int xx = 0; xx < EV_BLOCK; ++xx) d[j++] = std::fabs(po[xx] - pr[xx]);
        }
      std::nth_element(d.begin(), d.begin() + kth, d.end());
      cells.at(cy, cx) = d[kth] * scale;
    }
  });
}

} // namespace vn
