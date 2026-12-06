#include "flicker.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

#include "filters.h"
#include "lang.h"
#include "parallel.h"
#include "stats.h"

namespace vn {

namespace {

Series logOf(const Series& s) {
  Series o = s;
  for (auto& v : o.v) v = std::log(std::max(v, 1e-9));
  return o;
}

// 끝은 직선으로 늘려 붙임: 반환 (n + 2·half, C)
Series padLinear(const Series& a, int half) {
  int n = a.t, reach = std::min(half, n - 1), r = std::max(reach, 1);
  Series p(n + 2 * half, a.c);
  for (int j = 0; j < a.c; ++j) {
    double head = (a.at(reach, j) - a.at(0, j)) / r, tail = (a.at(n - 1, j) - a.at(n - 1 - reach, j)) / r;
    for (int k = 0; k < half; ++k) {
      p.at(k, j) = a.at(0, j) - head * double(half - k);
      p.at(n + half + k, j) = a.at(n - 1, j) + tail * double(k + 1);
    }
    for (int i = 0; i < n; ++i) p.at(half + i, j) = a.at(i, j);
  }
  return p;
}

Series windowMean(const Series& x, const Series& weight, int window, const Series* fallback) {
  int half = window / 2, n = x.t;
  Series px = padLinear(x, half), out(n, x.c);
  for (int i = 0; i < n; ++i)
    for (int j = 0; j < x.c; ++j) {
      double num = 0, den = 0;
      for (int k = 0; k < window; ++k) {
        int r = i + k; // 패딩 좌표
        double w = (r < half || r >= half + n) ? 1.0 : weight.at(r - half, j);
        num += px.at(r, j) * w;
        den += w;
      }
      double o = num / std::max(den, 1e-9);
      out.at(i, j) = (fallback && !(den > 0)) ? fallback->at(i, j) : o;
    }
  return out;
}

Series clippedWindowMean(const Series& x, int window, double d) {
  int half = window / 2, n = x.t;
  Series px = padLinear(x, half), out(n, x.c);
  for (int i = 0; i < n; ++i)
    for (int j = 0; j < x.c; ++j) {
      double s = 0;
      for (int k = 0; k < window; ++k) s += std::clamp(px.at(i + k, j) - x.at(i, j), -d, d);
      out.at(i, j) = x.at(i, j) + s / window;
    }
  return out;
}

// +1e-6 을 더해 돌려주고 몇몇 부르는 곳은 다시 뺌: (x + 1e-6) − 1e-6 ≠ x(반올림)라 따로 돌려주게 바꾸면
// 깜빡임 값이 끝자리에서 바뀜(lab/flicker.py 와 같은 식) → 그대로 둠
double madSpread(std::vector<double> v) {
  double m = medianInPlace(v);
  for (auto& x : v) x = std::fabs(x - m);
  return FL_MAD_TO_SIGMA * medianInPlace(v) + 1e-6;
}

struct LineFit {
  double a, res, s0; // dt=0 값, 무게 준 어긋남 RMS, 무게 합
};
// 가중 직선 맞춤(lab/flicker.py _line_fit). side −1 = dt ≤ 0 만, 1 = dt ≥ 0 만, 0 = 전부
LineFit lineFit(const std::vector<double>& w, const std::vector<double>& dt, const std::vector<double>& y, int side) {
  double s0 = 0, s1 = 0, s2 = 0, t0 = 0, t1 = 0;
  for (size_t i = 0; i < w.size(); ++i) {
    if (dt[i] * side < 0) continue;
    s0 += w[i];
    s1 += w[i] * dt[i];
    s2 += w[i] * dt[i] * dt[i];
    t0 += w[i] * y[i];
    t1 += w[i] * dt[i] * y[i];
  }
  double det = s0 * s2 - s1 * s1, s0c = std::max(s0, 1e-12);
  bool ok = det > 1e-6 * s0 * s0;
  double a = ok ? (s2 * t0 - s1 * t1) / std::max(det, 1e-12) : t0 / s0c;
  double b = ok ? (s0 * t1 - s1 * t0) / std::max(det, 1e-12) : 0.0;
  double r2 = 0;
  for (size_t i = 0; i < w.size(); ++i) {
    if (dt[i] * side < 0) continue;
    double e = y[i] - a - b * dt[i];
    r2 += w[i] * e * e;
  }
  return {a, std::sqrt(r2 / s0c), s0};
}

// 칸 (i, j) 의 행·열 범위 (파이썬 i·h//gy)
void cellRange(int i, int n, int g, int& a, int& b) {
  a = int(long(i) * n / g);
  b = int(long(i + 1) * n / g);
}

} // namespace

std::vector<double> level(const PlaneD& y, int gy, int gx, std::vector<double>* halves) {
  std::vector<double> out(size_t(gy) * gx);
  if (halves) halves->assign(out.size(), 0.0);
  for (int i = 0; i < gy; ++i)
    for (int j = 0; j < gx; ++j) {
      int y0, y1, x0, x1;
      cellRange(i, y.h, gy, y0, y1);
      cellRange(j, y.w, gx, x0, x1);
      std::vector<double> cell;
      for (int r = y0; r < y1; ++r) cell.insert(cell.end(), y.row(r) + x0, y.row(r) + x1);
      if (cell.empty()) // 장이 칸 수보다 작으면 빈 칸 → 0 으로 나눠 NaN 이 됐음
        throw std::invalid_argument(vn::tr("깜빡임 칸 재기: ", "Measuring flicker cells: frame ") +
                                    std::to_string(y.h) + "×" + std::to_string(y.w) +
                                    vn::tr(" 장이 칸 ", " is smaller than the cell grid ") + std::to_string(gy) + "×" +
                                    std::to_string(gx) + vn::tr(" 보다 작습니다", ""));
      std::vector<double> sorted = cell;
      std::sort(sorted.begin(), sorted.end());
      double lo = percentileSorted(sorted, FL_LO_PCT), hi = percentileSorted(sorted, FL_HI_PCT), s = 0;
      double sh[2] = {0, 0};
      size_t m = 0, mh[2] = {0, 0}, q = 0;
      for (int r = y0; r < y1; ++r)
        for (int x = x0; x < x1; ++x, ++q) {
          double v = cell[q];
          if (v < lo || v > hi) continue;
          s += v;
          ++m;
          int odd = (r + x) & 1; // 바둑판 두 반(lab/flicker.py cell_noise)
          sh[odd] += v;
          ++mh[odd];
        }
      out[size_t(i) * gx + j] = s / double(m);
      if (halves)
        (*halves)[size_t(i) * gx + j] = std::log(std::max(sh[0] / double(std::max<size_t>(mh[0], 1)), 1e-9)) -
                                        std::log(std::max(sh[1] / double(std::max<size_t>(mh[1], 1)), 1e-9));
    }
  return out;
}

std::vector<double> cellNoise(const Series& halves) {
  std::vector<double> out(halves.c, 0.0);
  if (halves.t < 2) return out;
  for (int j = 0; j < halves.c; ++j) {
    std::vector<double> d(halves.t - 1);
    for (int f = 1; f < halves.t; ++f) d[f - 1] = halves.at(f, j) - halves.at(f - 1, j);
    out[j] = (madSpread(d) - 1e-6) / std::sqrt(FL_HALVES_VAR);
  }
  return out;
}

Series shrink(const Series& cellGains, const std::vector<double>& sigma) {
  const int t = cellGains.t, h = FL_SHRINK_HALF, n = 2 * h + 1;
  Series out(t, cellGains.c);
  for (int j = 0; j < cellGains.c; ++j) {
    std::vector<double> d(t);
    for (int f = 0; f < t; ++f) d[f] = std::log(cellGains.at(f, j));
    double c = FL_SHRINK_C * sigma[j] * sigma[j] + 1e-18;
    for (int f = 0; f < t; ++f) {
      double m = 0; // 앞뒤 h 장 d² 평균, 끝은 끝 장 되풀이(scipy mode nearest)
      for (int k = f - h; k <= f + h; ++k) {
        double v = d[std::clamp(k, 0, t - 1)];
        m += v * v;
      }
      m /= n;
      out.at(f, j) = std::exp(d[f] * m / (m + c));
    }
  }
  return out;
}

Series smoothCurve(const Series& lg, int window) {
  Series ones(lg.t, lg.c, 1.0);
  Series first = windowMean(lg, ones, window, nullptr);
  Series inlier(lg.t, lg.c);
  for (int j = 0; j < lg.c; ++j) {
    std::vector<double> r(lg.t);
    for (int i = 0; i < lg.t; ++i) r[i] = lg.at(i, j) - first.at(i, j);
    double spread = madSpread(r);
    for (int i = 0; i < lg.t; ++i) inlier.at(i, j) = std::fabs(r[i]) <= FL_OUTLIER_K * spread ? 1.0 : 0.0;
  }
  return windowMean(lg, inlier, window, &first);
}

Series gains(const Series& levels, int window, double realChange, double limit) {
  Series lg = logOf(levels), sm = smoothCurve(lg, window), out(lg.t, lg.c);
  Series clipped = limit > 0 ? clippedWindowMean(lg, window, std::log1p(limit)) : Series();
  for (size_t k = 0; k < out.v.size(); ++k) {
    double corr = sm.v[k] - lg.v[k];
    double use = limit > 0 ? clipped.v[k] - lg.v[k] : corr;
    if (realChange >= 0 && std::fabs(corr) > std::log1p(realChange)) use = 0;
    out.v[k] = std::exp(use);
  }
  return out;
}

std::vector<bool> isEvent(const std::vector<double>& g) {
  double spread = madSpread(g);
  std::vector<bool> e(g.size());
  for (size_t i = 0; i < g.size(); ++i) {
    double b = std::fabs(g[i]);
    e[i] = (b > FL_OUTLIER_K * spread && b > std::log(FL_EVENT_MIN)) || b > std::log(FL_EVENT_MAX);
  }
  return e;
}

// 칸 무게 = 1/칸의 시간 출렁임² 으로 무게 준 가운데 값 (파이썬 flicker.global_from_cells)
std::vector<double> globalFromCells(const Series& cells, int window) {
  Series lg = logOf(cells), sm = smoothCurve(lg, window);
  int t = lg.t, c = lg.c;
  std::vector<double> w(c);
  for (int j = 0; j < c; ++j) {
    std::vector<double> col(t);
    for (int i = 0; i < t; ++i) col[i] = sm.at(i, j) - lg.at(i, j);
    double spread = madSpread(col) - 1e-6 + FL_CELL_SPREAD_FLOOR;
    w[j] = 1.0 / (spread * spread);
  }
  std::vector<double> g(t);
  std::vector<int> order(c);
  for (int i = 0; i < t; ++i) {
    for (int j = 0; j < c; ++j) order[j] = j;
    std::sort(order.begin(), order.end(),
              [&](int a, int b) { return sm.at(i, a) - lg.at(i, a) < sm.at(i, b) - lg.at(i, b); });
    double total = 0;
    for (int j : order) total += w[j];
    double cum = 0;
    int k = 0;
    for (; k < c - 1; ++k) {
      cum += w[order[k]];
      if (!(cum < 0.5 * total)) break;
    }
    g[i] = sm.at(i, order[k]) - lg.at(i, order[k]);
  }
  auto ev = isEvent(g);
  for (size_t i = 0; i < g.size(); ++i)
    if (ev[i]) g[i] = 0;
  return g;
}

PlaneD shapeLog(const PlaneD& luma) {
  return mapGrid(gaussian(luma, FL_STRUCT_BLUR), [](double v) { return std::log(std::max(v, 1e-6)); });
}

// 칸마다 (B − A) 의 표준편차 — A = f 장, B = f + d 장
void cellShapeDiff(const PlaneD& a, const PlaneD& b, int gy, int gx, double* out) {
  int h = a.h, w = a.w;
  for (int i = 0; i < gy; ++i)
    for (int j = 0; j < gx; ++j) {
      int y0, y1, x0, x1;
      cellRange(i, h, gy, y0, y1);
      cellRange(j, w, gx, x0, x1);
      double s = 0, s2 = 0;
      long n = long(y1 - y0) * (x1 - x0);
      for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) s += b.at(y, x) - a.at(y, x);
      double mu = s / double(n);
      for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
          double q = b.at(y, x) - a.at(y, x) - mu;
          s2 += q * q;
        }
      out[i * gx + j] = std::sqrt(s2 / double(n));
    }
}

std::vector<double> pairShapeDiff(const std::vector<PlaneD>& lumas, int reach, int gy, int gx) {
  int t = int(lumas.size()), nd = 2 * reach + 1, nc = gy * gx;
  std::vector<PlaneD> lg;
  for (auto& l : lumas) lg.push_back(shapeLog(l));
  std::vector<double> out(size_t(t) * nd * nc, std::numeric_limits<double>::infinity());
  for (int di = 0; di < nd; ++di) {
    int d = di - reach, lo = std::max(0, -d), hi = std::min(t, t - d);
    for (int f = lo; f < hi; ++f) cellShapeDiff(lg[f], lg[f + d], gy, gx, &out[(size_t(f) * nd + di) * nc]);
  }
  return out;
}

Series matchedGains(const Series& levels, const std::vector<PlaneD>& lumas, int reach, double realChange, double limit,
                    double cloudEven, int gy, int gx) {
  return matchedGainsFromDiff(levels, pairShapeDiff(lumas, reach, gy, gx), reach, realChange, limit, cloudEven);
}

// matchedGainsFromDiff 의 칸마다 문턱: 모양 차이 문턱(shapeT), 진짜 변화 기준(big), 한 장 제한(lim)
struct CellGates {
  std::vector<double> shapeT, big, lim;
};

// 칸마다: 평소 모양 차이(d=±1 중앙값) → 문턱, 늘 튀는 양(장 사이 차이 MAD/√2) → real_change·한 장 제한 느슨하게
static CellGates cellGates(const Series& lg, const std::vector<double>& sd, int reach, double realChange, double limit,
                           double cloudEven) {
  int t = lg.t, nc = lg.c, nd = 2 * reach + 1;
  double shapeBase = FL_SHAPE_T * (1 + cloudEven / 5);
  std::vector<double> shapeT(nc), big(nc), lim(nc);
  for (int j = 0; j < nc; ++j) {
    std::vector<double> usual(t), d;
    for (int f = 0; f < t; ++f)
      usual[f] = std::min(sd[(size_t(f) * nd + (reach - 1)) * nc + j], sd[(size_t(f) * nd + (reach + 1)) * nc + j]);
    double u = medianInPlace(usual);
    for (int f = 1; f < t; ++f) d.push_back((lg.at(f, j) - lg.at(f - 1, j)) / std::sqrt(2.0));
    double mad = d.empty() ? 0.0 : madSpread(d) - 1e-6, gate = 0.0;
    if (!d.empty()) { // 고른 깜빡임 정도: 튐의 표준편차/MAD (파이썬 cell_spread)
      double mean = 0, var = 0;
      for (double x : d) mean += x;
      mean /= d.size();
      for (double x : d) var += (x - mean) * (x - mean);
      double ratio = std::sqrt(var / d.size()) / std::max(mad, 1e-9);
      gate = std::clamp((FL_TAIL_HI - ratio) / (FL_TAIL_HI - FL_TAIL_LO), 0.0, 1.0);
    }
    u = gate > 0 ? u * gate : 0.0; // 한 장뿐이면 이웃 차이가 무한대 → 0 곱이 NaN 이 됨
    shapeT[j] = std::sqrt(shapeBase * shapeBase + FL_SHAPE_ADAPT * u * FL_SHAPE_ADAPT * u);
    double spread = FL_SPREAD_K * mad * gate;
    big[j] = realChange > 0 ? std::max(std::log1p(realChange), spread) : INFINITY; // 0 = 진짜 변화 기준 끔
    lim[j] = limit > 0 ? std::max(std::log1p(limit), spread) : 0;
  }
  return {std::move(shapeT), std::move(big), std::move(lim)};
}

Series matchedGainsFromDiff(const Series& levels, const std::vector<double>& sd, int reach, double realChange,
                            double limit, double cloudEven) {
  Series lg = logOf(levels);
  int t = lg.t, nc = lg.c, nd = 2 * reach + 1;
  CellGates cg = cellGates(lg, sd, reach, realChange, limit, cloudEven);
  Series out(t, nc);
  parallelFor(t, [&](int fa, int fb) {
    std::vector<double> ws, ts, ys;
    for (int f = fa; f < fb; ++f)
      for (int j = 0; j < nc; ++j) {
        ws.clear(), ts.clear(), ys.clear();
        for (int k = std::max(0, f - reach); k < std::min(t, f + reach + 1); ++k) {
          double dt = k - f, y = lg.at(k, j) - lg.at(f, j);
          double q = sd[(size_t(f) * nd + (k - f + reach)) * nc + j] / cg.shapeT[j];
          double w = std::exp(-(q * q));
          if (std::fabs(y) > FL_EVENT_FACTOR * cg.big[j]) w = 0;
          if (limit > 0) y = std::clamp(y, -cg.lim[j], cg.lim[j]);
          ws.push_back(w), ts.push_back(dt), ys.push_back(y);
        }
        LineFit both = lineFit(ws, ts, ys, 0), left = lineFit(ws, ts, ys, -1), right = lineFit(ws, ts, ys, 1);
        double rl = left.s0 > FL_SIDE_MIN_W ? left.res : INFINITY, rr = right.s0 > FL_SIDE_MIN_W ? right.res : INFINITY;
        double q = both.res / std::max(std::min(rl, rr), 1e-12);
        double k = std::clamp((q - FL_SIDE_LO) / (FL_SIDE_HI - FL_SIDE_LO), 0.0, 1.0);
        double a = both.a + k * ((rl <= rr ? left.a : right.a) - both.a);
        out.at(f, j) = std::exp(std::fabs(a) > cg.big[j] ? 0.0 : a);
      }
  });
  return out;
}

std::vector<Plane> withoutPassing(const std::vector<Plane>& lumas) {
  int t = int(lumas.size());
  if (t < 3) return lumas;
  std::vector<const float*> p;
  for (auto& l : lumas) p.push_back(l.v.data());
  std::vector<Plane> out(t);
  parallelFor(t, [&](int f0, int f1) {
    for (int f = f0; f < f1; ++f) out[f] = withoutPassingAt(p, lumas[0].h, lumas[0].w, f);
  });
  return out;
}

// withoutPassingAt 의 화소마다 로그 값: 앞뒤 장 가운데 값(med)·흔들림(spread), f 장 − 가운데 값(r)
struct PassStats {
  std::vector<double> med, spread, r;
};

static PassStats passStats(const std::vector<const float*>& lumas, int f, size_t n) {
  int t = int(lumas.size());
  auto lg = [&](int k, size_t q) { return std::log(std::max(double(lumas[k][q]), 1e-7)); };
  // ponytail: 앞뒤 장 로그를 장마다 다시 계산(장당 약 5n 번), 분석 시간의 작은 몫
  PassStats ps{std::vector<double>(n), std::vector<double>(n), std::vector<double>(n)};
  std::vector<int> ks;
  for (int k = f - FL_PASS_REACH; k <= f + FL_PASS_REACH; ++k)
    if (k != f && k >= 0 && k < t) ks.push_back(k);
  double v[2 * FL_PASS_REACH];
  int m = int(ks.size());
  for (size_t q = 0; q < n; ++q) {
    for (int i = 0; i < m; ++i) v[i] = lg(ks[i], q);
    std::sort(v, v + m);
    ps.med[q] = m % 2 ? v[m / 2] : (v[m / 2 - 1] + v[m / 2]) / 2;
    for (int i = 0; i < m; ++i) v[i] = std::fabs(v[i] - ps.med[q]); // 그 화소의 앞뒤 장 흔들림(반짝이는 별·어두운 땅)
    std::sort(v, v + m);
    ps.spread[q] = FL_MAD_TO_SIGMA * (m % 2 ? v[m / 2] : (v[m / 2 - 1] + v[m / 2]) / 2);
    ps.r[q] = lg(f, q) - ps.med[q];
  }
  return ps;
}

// 칸(FL_PASS_TILE)마다 r 의 가운데 값(base)·퍼짐으로 지나가는 것(hot) 표시. 하나라도 있으면 true
static bool markPassing(const PassStats& ps, int h, int w, std::vector<unsigned char>& hot, std::vector<double>& base) {
  const int T = FL_PASS_TILE;
  const double minStep = std::log(FL_PASS_MIN);
  const std::vector<double>& r = ps.r;
  std::vector<double> tile;
  bool any = false;
  for (int y0 = 0; y0 < h; y0 += T)
    for (int x0 = 0; x0 < w; x0 += T) {
      int y1 = std::min(h, y0 + T), x1 = std::min(w, x0 + T);
      tile.clear();
      for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) tile.push_back(r[size_t(y) * w + x]);
      double c = medianInPlace(tile);
      tile.clear();
      for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) tile.push_back(std::fabs(r[size_t(y) * w + x] - c));
      double s = FL_MAD_TO_SIGMA * medianInPlace(tile);
      for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
          size_t q = size_t(y) * w + x;
          hot[q] = r[q] - c > std::max(FL_PASS_Z * std::max(s, ps.spread[q]), minStep);
          base[q] = c;
          any |= hot[q] != 0;
        }
    }
  return any;
}

// hot 을 둘레 FL_PASS_GROW 화소까지 넓힘
static std::vector<unsigned char> grownPassing(const std::vector<unsigned char>& hot, int h, int w) {
  const int G = FL_PASS_GROW;
  std::vector<unsigned char> grown(hot.size());
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      bool g = false;
      for (int yy = std::max(0, y - G); yy <= std::min(h - 1, y + G) && !g; ++yy)
        for (int xx = std::max(0, x - G); xx <= std::min(w - 1, x + G) && !g; ++xx) g = hot[size_t(yy) * w + xx];
      grown[size_t(y) * w + x] = g;
    }
  return grown;
}

Plane withoutPassingAt(const std::vector<const float*>& lumas, int h, int w, int f) {
  int t = int(lumas.size());
  const size_t n = size_t(h) * w;
  Plane out(h, w, uninit);
  std::copy_n(lumas[f], n, out.v.data());
  if (t < 3) return out;
  PassStats ps = passStats(lumas, f, n);
  std::vector<unsigned char> hot(n);
  std::vector<double> base(n);
  if (!markPassing(ps, h, w, hot, base)) return out;
  std::vector<unsigned char> grown = grownPassing(hot, h, w);
  for (size_t q = 0; q < n; ++q)
    if (grown[q]) out.v[q] = float(std::exp(ps.med[q] + base[q]));
  return out;
}

Series fineResidual(const Series& d, const std::vector<double>& sigma, const std::vector<double>& sd, int reach) {
  const int t = d.t, nc = d.c, nd = 2 * reach + 1, hs = FL_SHRINK_HALF;
  Series out(t, nc);
  auto sdAt = [&](int f, int off, int j) { return sd[(size_t(f) * nd + (off + reach)) * nc + j]; };
  // 앞뒤 reach 장 가운데 값(끝은 끝 장 되풀이 = scipy median_filter mode nearest)
  auto medianT = [&](const std::vector<double>& u, int f) {
    std::vector<double> win;
    for (int q = f - reach; q <= f + reach; ++q) win.push_back(u[std::clamp(q, 0, t - 1)]);
    std::nth_element(win.begin(), win.begin() + reach, win.end());
    return win[reach];
  };
  for (int j = 0; j < nc; ++j) {
    std::vector<double> u1(t), u2(t);
    for (int f = 0; f < t; ++f) {
      double a = std::min(sdAt(f, -1, j), sdAt(f, 1, j)), b = std::min(sdAt(f, -2, j), sdAt(f, 2, j));
      u1[f] = std::isfinite(a) ? a * a : 0.0;
      u2[f] = std::isfinite(b) ? b * b : 0.0;
    }
    const double n2 = sigma[j] * sigma[j];
    for (int f = 0; f < t; ++f) {
      double m = 0;
      for (int q = f - hs; q <= f + hs; ++q) {
        double v = d.at(std::clamp(q, 0, t - 1), j);
        m += v * v;
      }
      m /= 2 * hs + 1;
      double sig = std::max(m - n2, 0.0);
      double v = d.at(f, j) * sig / (sig + n2 + 1e-18);
      double m1 = medianT(u1, f), m2 = medianT(u2, f);
      double phi = std::clamp(std::max(m2 - m1, 0.0) / FL_FINE_GATE_DIV / std::max(m1, 1e-18), 0.0, 1.0);
      out.at(f, j) = v * std::pow(1 - phi, FL_FINE_GATE);
    }
  }
  return out;
}

Plane gainMap(const std::vector<double>& cells, int gy, int gx, int h, int w, int r0, int r1) {
  if (r1 < 0) r1 = h;
  std::vector<double> lc(cells.size());
  for (size_t i = 0; i < cells.size(); ++i) lc[i] = std::log(cells[i]);
  auto coord = [](int i, int n, int g) { return std::clamp((i + 0.5) * g / n - 0.5, 0.0, double(g - 1)); };
  Plane out(r1 - r0, w);
  parallelFor(r1 - r0, [&](int a, int b) {
    for (int y = r0 + a; y < r0 + b; ++y) {
      double cy = coord(y, h, gy);
      int y0 = int(std::floor(cy)), y1 = std::min(y0 + 1, gy - 1);
      double fy = cy - y0;
      for (int x = 0; x < w; ++x) {
        double cx = coord(x, w, gx);
        int x0 = int(std::floor(cx)), x1 = std::min(x0 + 1, gx - 1);
        double fx = cx - x0;
        double v = (1 - fy) * ((1 - fx) * lc[y0 * gx + x0] + fx * lc[y0 * gx + x1]) +
                   fy * ((1 - fx) * lc[y1 * gx + x0] + fx * lc[y1 * gx + x1]);
        out.at(y - r0, x) = float(v);
      }
    }
  });
  return out;
}

} // namespace vn
