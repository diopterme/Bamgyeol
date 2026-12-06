#include "skymap.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <map>
#include <numbers>

#include "align.h"
#include "filters.h"
#include "linalg.h"
#include "parallel.h"
#include "stats.h"

namespace vn {

namespace {

using Cd = std::complex<double>;
constexpr int QUAD[6] = {0, 1, 2, 4, 5, 7}; // curveTerms 중 2차 이하(1, v, v², u, uv, u²)

Plane shrink(const Plane& y, int k) {
  Plane out(y.h / k, y.w / k, uninit);
  parallelFor(out.h, [&](int a, int b) {
    for (int r = a; r < b; ++r)
      for (int c = 0; c < out.w; ++c) {
        double s = 0;
        for (int i = 0; i < k; ++i)
          for (int j = 0; j < k; ++j) s += y.at(r * k + i, c * k + j);
        out.at(r, c) = float(s / (k * k));
      }
  });
  return out;
}

// 줄인 지도 → 원래 크기(쌍선형, 화소 가운데 맞춤)
Plane grow(const Plane& m, int k, int h, int w) {
  struct Tap {
    int i0, i1;
    double f;
  };
  auto axis = [&](int n, int small) {
    std::vector<Tap> t(n);
    for (int i = 0; i < n; ++i) {
      double s = std::clamp((i + 0.5) / k - 0.5, 0.0, double(small - 1));
      int i0 = int(std::floor(s));
      t[i] = {i0, std::min(i0 + 1, small - 1), s - i0};
    }
    return t;
  };
  auto ty = axis(h, m.h), tx = axis(w, m.w);
  Plane out(h, w, uninit);
  parallelFor(h, [&](int a, int b) {
    for (int y = a; y < b; ++y) {
      const Tap& r = ty[y];
      for (int x = 0; x < w; ++x) {
        const Tap& c = tx[x];
        double top = double(m.at(r.i0, c.i0)) * (1 - c.f) + double(m.at(r.i0, c.i1)) * c.f;
        double bot = double(m.at(r.i1, c.i0)) * (1 - c.f) + double(m.at(r.i1, c.i1)) * c.f;
        out.at(y, x) = float(top * (1 - r.f) + bot * r.f);
      }
    }
  });
  return out;
}

// std::complex 곱은 inf·nan 검사 함수(__muldc3)를 불러 느림 — 값은 유한하므로 그냥 곱함
inline Cd mul(Cd a, Cd b) {
  return {a.real() * b.real() - a.imag() * b.imag(), a.real() * b.imag() + a.imag() * b.real()};
}

void fft1(Cd* a, int n, const std::vector<Cd>& tw, bool inv) {
  for (int i = 1, j = 0; i < n; ++i) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(a[i], a[j]);
  }
  for (int len = 2; len <= n; len <<= 1) {
    int step = n / len;
    for (int i = 0; i < n; i += len)
      for (int q = 0; q < len / 2; ++q) {
        Cd w = inv ? std::conj(tw[q * step]) : tw[q * step];
        Cd u = a[i + q], v = mul(a[i + q + len / 2], w);
        a[i + q] = u + v;
        a[i + q + len / 2] = u - v;
      }
  }
}

// n×n 2차원(n = 2의 거듭제곱). 역변환은 numpy 처럼 n² 로 나눔.
void fft2(std::vector<Cd>& a, int n, const std::vector<Cd>& tw, bool inv) {
  std::vector<Cd> col(n);
  for (int r = 0; r < n; ++r) fft1(a.data() + size_t(r) * n, n, tw, inv);
  for (int c = 0; c < n; ++c) {
    for (int r = 0; r < n; ++r) col[r] = a[size_t(r) * n + c];
    fft1(col.data(), n, tw, inv);
    for (int r = 0; r < n; ++r) a[size_t(r) * n + c] = col[r];
  }
  if (inv)
    for (auto& v : a) v /= double(n) * n;
}

struct Shift {
  double dx, dy, peak;
};

// 두 칸 사이 밀림(위상 상관): a 의 점이 b 에서 간 거리
Shift phaseShift(const Plane& ref, const Plane& img, int y0, int x0, const std::vector<double>& win,
                 const std::vector<Cd>& tw) {
  const int n = SM_TILE;
  auto prep = [&](const Plane& p) {
    PlaneD t(n, n, uninit);
    for (int y = 0; y < n; ++y)
      for (int x = 0; x < n; ++x) t.at(y, x) = p.at(y0 + y, x0 + x);
    PlaneD g = gaussian(t, 8.0);
    std::vector<Cd> f(size_t(n) * n);
    for (int y = 0; y < n; ++y)
      for (int x = 0; x < n; ++x) f[size_t(y) * n + x] = (t.at(y, x) - g.at(y, x)) * (win[y] * win[x]);
    fft2(f, n, tw, false);
    return f;
  };
  auto fa = prep(ref), fb = prep(img);
  for (size_t i = 0; i < fa.size(); ++i) {
    Cd c = mul(fa[i], std::conj(fb[i]));
    fa[i] = c / std::max(std::abs(c), 1e-12);
  }
  fft2(fa, n, tw, true);
  size_t arg = 0;
  for (size_t i = 1; i < fa.size(); ++i)
    if (fa[i].real() > fa[arg].real()) arg = i;
  int dy = int(arg / n), dx = int(arg % n);
  if (dy > n / 2) dy -= n;
  if (dx > n / 2) dx -= n;
  return {double(-dx), double(-dy), fa[arg].real()};
}

struct Tiles {
  std::vector<std::pair<double, double>> p, d; // 칸 가운데 (x, y), 움직임 (dx, dy)
  std::vector<std::pair<int, int>> g;          // 격자 (행, 열)
};

Tiles tileMotions(const Plane& ref, const Plane& img) {
  const int n = SM_TILE;
  std::vector<double> win(n);
  for (int i = 0; i < n; ++i) win[i] = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / (n - 1)); // np.hanning
  std::vector<Cd> tw(n / 2);
  for (int i = 0; i < n / 2; ++i) tw[i] = std::polar(1.0, -2 * std::numbers::pi * i / n);
  int ny = ref.h >= n ? (ref.h - n) / SM_STEP + 1 : 0, nx = ref.w >= n ? (ref.w - n) / SM_STEP + 1 : 0;
  std::vector<Shift> all(size_t(ny) * nx);
  parallelFor(int(all.size()), [&](int a, int b) {
    for (int i = a; i < b; ++i) all[i] = phaseShift(ref, img, (i / nx) * SM_STEP, (i % nx) * SM_STEP, win, tw);
  });
  Tiles t;
  for (int i = 0; i < int(all.size()); ++i) {
    if (all[i].peak < SM_PEAK_MIN) continue;
    int iy = i / nx, ix = i % nx;
    t.p.push_back({ix * SM_STEP + n / 2.0, iy * SM_STEP + n / 2.0});
    t.d.push_back({all[i].dx, all[i].dy});
    t.g.push_back({iy, ix});
  }
  return t;
}

// 오른쪽·아래 이웃과 움직임이 SM_LINK 안이면 같은 무리. 큰 무리부터(같으면 앞 칸 먼저).
std::vector<std::vector<int>> groups(const Tiles& t) {
  int n = int(t.d.size());
  std::vector<int> parent(n);
  for (int i = 0; i < n; ++i) parent[i] = i;
  std::map<std::pair<int, int>, int> where;
  for (int i = 0; i < n; ++i) where[t.g[i]] = i;
  auto root = [&](int i) {
    while (parent[i] != i) i = parent[i] = parent[parent[i]];
    return i;
  };
  for (int i = 0; i < n; ++i) {
    auto [iy, ix] = t.g[i];
    for (auto nb : {std::pair{iy + 1, ix}, std::pair{iy, ix + 1}}) {
      auto it = where.find(nb);
      if (it == where.end()) continue;
      int j = it->second;
      if (std::hypot(t.d[i].first - t.d[j].first, t.d[i].second - t.d[j].second) < SM_LINK) parent[root(i)] = root(j);
    }
  }
  std::map<int, std::vector<int>> members;
  for (int i = 0; i < n; ++i) members[root(i)].push_back(i);
  std::vector<std::vector<int>> out;
  for (auto& [r, m] : members)
    if (int(m.size()) >= SM_MIN_TILES) out.push_back(std::move(m));
  std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
    return a.size() != b.size() ? a.size() > b.size() : a[0] < b[0];
  });
  return out;
}

std::pair<double, double> median(const Tiles& t, const std::vector<int>& g) {
  std::vector<double> x, y;
  for (int i : g) x.push_back(t.d[i].first), y.push_back(t.d[i].second);
  return {medianInPlace(x), medianInPlace(y)};
}

SkyModel fitQuad(const Tiles& t, const std::vector<int>& g, int h, int w) {
  SkyModel m;
  m.kind = SkyModel::Curved;
  m.h = h;
  m.w = w;
  int rows = int(g.size()), cols = 6;
  std::vector<double> a, bx, by;
  for (int i : g) {
    // curveTerms 는 align.cpp 안쪽이라 같은 항을 여기서 다시 셈(u, v = −1~1)
    double u = t.p[i].first / w * 2 - 1, v = t.p[i].second / h * 2 - 1;
    for (double c : {1.0, v, v * v, u, u * v, u * u}) a.push_back(c);
    bx.push_back(t.d[i].first);
    by.push_back(t.d[i].second);
  }
  auto cx = lstsq(a, bx, rows, cols), cy = lstsq(a, by, rows, cols);
  if (cx.empty() || cy.empty()) { // 칸들이 한 줄로만 늘어선 무리: 곡면을 못 정함 → 통째 밀림
    double sx = 0, sy = 0;
    for (int i : g) sx += t.d[i].first, sy += t.d[i].second;
    m.cx[0] = sx / rows;
    m.cy[0] = sy / rows;
    return m;
  }
  for (int k = 0; k < cols; ++k) m.cx[QUAD[k]] = cx[k], m.cy[QUAD[k]] = cy[k];
  return m;
}

struct Motions {
  bool ok = false;
  SkyModel sky, ground;
  bool hasGround = false;
};

Motions twoMotions(const Plane& ref, const Plane& img) {
  Tiles t = tileMotions(ref, img);
  auto gs = groups(t);
  Motions out;
  if (gs.empty()) return out;
  const std::vector<int>* first = &gs[0];
  const std::vector<int>* other = nullptr;
  auto mf = median(t, *first);
  for (size_t k = 1; k < gs.size() && !other; ++k) {
    auto mg = median(t, gs[k]);
    if (std::hypot(mg.first - mf.first, mg.second - mf.second) > SM_DIFF) other = &gs[k];
  }
  if (!other) {
    if (std::max(std::fabs(mf.first), std::fabs(mf.second)) < SM_STILL) return out;
    out.ok = true;
    out.sky = fitQuad(t, *first, ref.h, ref.w); // 움직이는 무리 하나 = 하늘, 땅은 가만
    return out;
  }
  auto meanY = [&](const std::vector<int>& g) {
    double s = 0;
    for (int i : g) s += t.p[i].second;
    return s / g.size();
  };
  if (meanY(*other) < meanY(*first)) std::swap(first, other);
  out.ok = true;
  out.sky = fitQuad(t, *first, ref.h, ref.w);
  out.ground = fitQuad(t, *other, ref.h, ref.w);
  out.hasGround = true;
  return out;
}

} // namespace

Plane skyMap(const Plane& refY, const std::vector<const Plane*>& others, double reach) {
  int k = std::max(1, int(std::nearbyint(double(refY.w) / SM_SMALL_WIDTH)));
  Plane ref = shrink(refY, k), ev;
  for (const Plane* o : others) {
    Plane img = shrink(*o, k);
    Motions mo = twoMotions(ref, img);
    if (!mo.ok) { // 별이 적어 칸 무늬로 하늘 무리가 안 잡힘 → 별 점으로 하늘 움직임
      SkyGround sg = skyAndGround(ref, img, reach);
      if (sg.sky.kind == SkyModel::None) continue;
      mo.sky = sg.sky;
      mo.hasGround = sg.hasGround;
      if (sg.hasGround) mo.ground = translation(sg.ground.first, sg.ground.second);
    }
    Plane e = skyEvidence(ref, warpPlane(img, mo.sky), mo.hasGround ? warpPlane(img, mo.ground) : img);
    if (ev.size() == 0) {
      ev = std::move(e);
    } else {
      for (size_t i = 0; i < ev.size(); ++i) ev.v[i] += e.v[i];
    }
  }
  if (ev.size() == 0) return Plane(refY.h, refY.w);
  return grow(skyMask(ev, ref.h, ref.w), k, refY.h, refY.w);
}

} // namespace vn
