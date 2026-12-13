#include "align.h"
#include "gpu/gpu.h"

#include <algorithm>
#include <cmath>
#include <random>

#include "filters.h"
#include "linalg.h"
#include "parallel.h"
#include "stars.h"
#include "stats.h"

namespace vn {

namespace {

std::pair<double, double> voteShift(const Points& pr, const Points& pi, int reach) {
  int nb = 2 * reach;
  std::vector<int> hist(size_t(nb) * nb, 0);
  for (auto& a : pr)
    for (auto& b : pi) {
      double dx = b.first - a.first, dy = b.second - a.second;
      if (std::max(std::fabs(dx), std::fabs(dy)) >= reach) continue;
      int i = int(std::floor(dx + reach)), j = int(std::floor(dy + reach));
      ++hist[size_t(i) * nb + j];
    }
  for (int i = reach - 1; i <= reach; ++i)
    for (int j = reach - 1; j <= reach; ++j) hist[size_t(i) * nb + j] = 0;
  size_t best = size_t(std::max_element(hist.begin(), hist.end()) - hist.begin());
  return {-reach + double(best / nb) + 0.5, -reach + double(best % nb) + 0.5};
}

// img 점 칸 나누기(칸 = 짝 반경): 짝 찾기가 둘레 3×3 칸만 봄(점 전부와 비교하지 않음)
struct PointGrid {
  double cell, x0 = 0, y0 = 0;
  int nx = 0, ny = 0;
  std::vector<int> start, idx;
  PointGrid(const Points& pi, double c) : cell(c) {
    if (pi.empty()) return;
    double x1 = pi[0].first, y1 = pi[0].second;
    x0 = x1, y0 = y1;
    for (auto& p : pi)
      x0 = std::min(x0, p.first), y0 = std::min(y0, p.second), x1 = std::max(x1, p.first), y1 = std::max(y1, p.second);
    nx = int((x1 - x0) / cell) + 1, ny = int((y1 - y0) / cell) + 1;
    start.assign(size_t(nx) * ny + 1, 0);
    std::vector<int> at(pi.size());
    for (size_t j = 0; j < pi.size(); ++j) {
      at[j] = int((pi[j].second - y0) / cell) * nx + int((pi[j].first - x0) / cell);
      ++start[at[j] + 1];
    }
    for (size_t k = 1; k < start.size(); ++k) start[k] += start[k - 1];
    idx.resize(pi.size());
    std::vector<int> fill(start.begin(), start.end() - 1);
    for (size_t j = 0; j < pi.size(); ++j) idx[fill[at[j]]++] = int(j); // 칸 안은 번호 차례
  }
};

// 예측 자리에서 가장 가까운 img 점(같은 거리면 작은 번호 = 전부 비교와 같은 짝)이 radius 안이면 짝
template <class F>
void pairs(const Points& pr, const Points& pi, F predict, double radius, Points& src, Points& dst) {
  src.clear();
  dst.clear();
  PointGrid g(pi, radius);
  for (auto& a : pr) {
    auto p = predict(a.first, a.second);
    if (!(std::isfinite(p.first) && std::isfinite(p.second)) || g.nx == 0) continue;
    double fx = std::floor((p.first - g.x0) / g.cell), fy = std::floor((p.second - g.y0) / g.cell);
    if (fx < -1 || fy < -1 || fx > g.nx || fy > g.ny) continue;
    int cx = int(fx), cy = int(fy);
    double best = INFINITY;
    int bj = -1;
    for (int y = std::max(cy - 1, 0); y <= std::min(cy + 1, g.ny - 1); ++y)
      for (int x = std::max(cx - 1, 0); x <= std::min(cx + 1, g.nx - 1); ++x) {
        int c = y * g.nx + x;
        for (int k = g.start[c]; k < g.start[c + 1]; ++k) {
          int j = g.idx[k];
          double dx = p.first - pi[j].first, dy = p.second - pi[j].second, d = std::sqrt(dx * dx + dy * dy);
          if (d < best || (d == best && j < bj)) best = d, bj = j;
        }
      }
    if (bj >= 0 && best < radius) {
      src.push_back(a);
      dst.push_back(pi[bj]);
    }
  }
}

bool fitAffine(const Points& src, const Points& dst, const std::vector<size_t>& idx, std::array<double, 6>& m) {
  int n = int(idx.size());
  std::vector<double> a(size_t(n) * 3), bx(n), by(n);
  for (int k = 0; k < n; ++k) {
    a[size_t(k) * 3] = src[idx[k]].first;
    a[size_t(k) * 3 + 1] = src[idx[k]].second;
    a[size_t(k) * 3 + 2] = 1;
    bx[k] = dst[idx[k]].first;
    by[k] = dst[idx[k]].second;
  }
  auto x = lstsq(a, bx, n, 3), y = lstsq(a, by, n, 3);
  if (x.empty() || y.empty()) return false;
  m = {x[0], x[1], x[2], y[0], y[1], y[2]};
  return true;
}

// [0, n) 고르기 = libc++ uniform_int_distribution<size_t>(0, n − 1) 과 같은 수(필요한 비트만 남기고 넘치면 다시).
// 표준 분포 함수는 라이브러리마다 수가 달라(MSVC ≠ libc++) 별 짝이 플랫폼마다 달라짐 → libc++ 수를 그대로 직접 만들어
// 어디서나 같게.
static size_t pickIndex(std::mt19937& rng, size_t n) {
  if (n <= 1) return 0;
  int w = 0;
  while ((size_t(1) << w) < n) ++w; // ⌈log2 n⌉ (n < 2³²)
  uint32_t mask = w >= 32 ? 0xffffffffu : (uint32_t(1) << w) - 1;
  for (;;) {
    size_t u = size_t(uint32_t(rng()) & mask);
    if (u < n) return u;
  }
}

// skimage.measure.ransac 과 같은 규칙(3점, 잔차 < thr, 인라이어 수 → 잔차 제곱합, 끝에 인라이어 전부로 다시 맞춤).
// 난수는 mt19937(0) 이라 파이썬과 모델이 같지는 않음 — 비교는 잔차로.
bool ransacAffine(const Points& src, const Points& dst, double thr, std::array<double, 6>& model, int& inliers) {
  size_t n = src.size();
  std::mt19937 rng(0);
  std::vector<char> best;
  long bestN = 0;
  double bestSum = INFINITY;
  for (int trial = 0; trial < AL_RANSAC_TRIALS; ++trial) {
    std::vector<size_t> s;
    while (s.size() < 3) {
      size_t k = pickIndex(rng, n);
      if (std::find(s.begin(), s.end(), k) == s.end()) s.push_back(k);
    }
    std::array<double, 6> m;
    if (!fitAffine(src, dst, s, m)) continue;
    std::vector<char> in(n);
    long cnt = 0;
    double sum = 0;
    for (size_t k = 0; k < n; ++k) {
      double x = src[k].first, y = src[k].second;
      double dx = m[0] * x + m[1] * y + m[2] - dst[k].first, dy = m[3] * x + m[4] * y + m[5] - dst[k].second;
      double r2 = dx * dx + dy * dy;
      sum += r2;
      cnt += (in[k] = std::sqrt(r2) < thr);
    }
    if (cnt > bestN || (cnt == bestN && sum < bestSum)) {
      bestN = cnt;
      bestSum = sum;
      best = in;
      if (bestSum <= 0) break;
    }
  }
  inliers = int(bestN);
  if (bestN == 0) return false;
  std::vector<size_t> idx;
  for (size_t k = 0; k < n; ++k)
    if (best[k]) idx.push_back(k);
  return fitAffine(src, dst, idx, model);
}

std::array<double, AL_CURVE_TERMS> curveTerms(double x, double y, int h, int w) {
  double u = x / w * 2 - 1, v = y / h * 2 - 1;
  const double pu[4] = {1, u, u * u, u * u * u}, pv[4] = {1, v, v * v, v * v * v};
  std::array<double, AL_CURVE_TERMS> t{};
  int k = 0;
  for (int i = 0; i <= AL_CURVE_DEGREE; ++i)
    for (int j = 0; j <= AL_CURVE_DEGREE - i; ++j) t[k++] = pu[i] * pv[j];
  return t;
}

// 곡면 맞추기 rounds 번: 지금 모델로 짝 → 3차 곡면(빗나간 짝 빼며 4번). 짝이 모자라거나 못 풀면 그 앞 모델.
SkyModel curveRounds(const SkyModel& start, const Points& pr, const Points& pi, int h, int w, int rounds) {
  SkyModel cur = start;
  for (int r = 0; r < rounds; ++r) {
    Points src, dst;
    pairs(pr, pi, [&](double x, double y) { return cur.apply(x, y); }, AL_PAIR_RADIUS, src, dst);
    if (int(src.size()) < AL_CURVE_MIN_PAIRS) return cur;
    SkyModel m;
    m.kind = SkyModel::Curved;
    m.h = h;
    m.w = w;
    size_t n = src.size();
    std::vector<std::array<double, AL_CURVE_TERMS>> terms(n);
    for (size_t k = 0; k < n; ++k) terms[k] = curveTerms(src[k].first, src[k].second, h, w);
    std::vector<char> keep(n, 1);
    for (int it = 0; it < AL_CURVE_REFITS; ++it) {
      std::vector<double> a, bx, by;
      for (size_t k = 0; k < n; ++k)
        if (keep[k]) {
          a.insert(a.end(), terms[k].begin(), terms[k].end());
          bx.push_back(dst[k].first - src[k].first);
          by.push_back(dst[k].second - src[k].second);
        }
      int rows = int(bx.size());
      auto cx = lstsq(a, bx, rows, AL_CURVE_TERMS), cy = lstsq(a, by, rows, AL_CURVE_TERMS);
      if (cx.empty() || cy.empty()) return cur;
      std::copy(cx.begin(), cx.end(), m.cx.begin());
      std::copy(cy.begin(), cy.end(), m.cy.begin());
      std::vector<double> err(n);
      for (size_t k = 0; k < n; ++k) {
        auto p = m.apply(src[k].first, src[k].second);
        double dx = p.first - dst[k].first, dy = p.second - dst[k].second;
        err[k] = std::sqrt(dx * dx + dy * dy);
      }
      std::vector<double> tmp = err;
      double lim = AL_CURVE_OUT_K * medianInPlace(tmp) + AL_CURVE_OUT_PX;
      for (size_t k = 0; k < n; ++k) keep[k] = err[k] < lim;
    }
    cur = m;
  }
  return cur;
}

// 잔무늬만(1~3화소 띠): 가장 고운 잡음은 뺌 — 옮긴 장은 보간으로 고운 잡음이 줄어 무늬 없는 땅이 하늘로 읽혔음
Plane detail(const Plane& y) {
  Plane f = gaussian(y, 1.0), g = gaussian(y, AL_DETAIL_SCALE);
  Plane d(y.h, y.w);
  parallelEach(d.size(), [&](size_t i) { d.v[i] = f.v[i] - g.v[i]; });
  return d;
}

Plane blockErr(const Plane& a, const Plane& b) {
  Plane sq(a.h, a.w);
  parallelEach(sq.size(), [&](size_t i) {
    float d = a.v[i] - b.v[i];
    sq.v[i] = d * d;
  });
  Plane e = uniform(sq, AL_MASK_BLOCK);
  int s = AL_MASK_BLOCK / 2, ny = (a.h - s + AL_MASK_BLOCK - 1) / AL_MASK_BLOCK,
      nx = (a.w - s + AL_MASK_BLOCK - 1) / AL_MASK_BLOCK;
  Plane out(std::max(ny, 0), std::max(nx, 0));
  for (int y = 0; y < out.h; ++y)
    for (int x = 0; x < out.w; ++x) out.at(y, x) = e.at(s + y * AL_MASK_BLOCK, s + x * AL_MASK_BLOCK);
  return out;
}

} // namespace

std::pair<double, double> SkyModel::apply(double x, double y) const {
  if (kind == Affine) return {m[0] * x + m[1] * y + m[2], m[3] * x + m[4] * y + m[5]};
  if (kind == Curved) {
    auto t = curveTerms(x, y, h, w);
    double dx = 0, dy = 0;
    for (int k = 0; k < AL_CURVE_TERMS; ++k) {
      dx += t[k] * cx[k];
      dy += t[k] * cy[k];
    }
    return {x + dx, y + dy};
  }
  return {x, y};
}

namespace {

// 대충 짝 → RANSAC → 맞춘 변환으로 좁게 짝 → RANSAC. 짝이 모자라면 앞 단계 것(없으면 None).
SkyModel fitFromGuess(const Points& pr, const Points& pi, std::pair<double, double> guess, double reach) {
  SkyModel model;
  const double radii[2][2] = {{AL_PAIR_RADIUS + 2 + 0.05 * reach, 2 * AL_RANSAC_PX}, {AL_PAIR_RADIUS, AL_RANSAC_PX}};
  for (auto& rt : radii) {
    Points src, dst;
    if (model.kind == SkyModel::None)
      pairs(
          pr, pi, [&](double x, double y) { return std::make_pair(x + guess.first, y + guess.second); }, rt[0], src,
          dst);
    else
      pairs(pr, pi, [&](double x, double y) { return model.apply(x, y); }, rt[0], src, dst);
    if (int(src.size()) < AL_MIN_PAIRS) return model;
    SkyModel found;
    int inl = 0;
    if (!ransacAffine(src, dst, rt[1], found.m, inl) || inl < AL_MIN_PAIRS) return model;
    found.kind = SkyModel::Affine;
    model = found;
  }
  return model;
}

// 아핀이 하늘을 늘이거나 줄이는 정도: 2×2 특이값이 1 에서 가장 먼 차.
double stretch(const SkyModel& a) {
  double e = (a.m[0] + a.m[4]) / 2, f = (a.m[0] - a.m[4]) / 2, g = (a.m[3] + a.m[1]) / 2, h = (a.m[3] - a.m[1]) / 2;
  double q = std::hypot(e, h), r = std::hypot(f, g);
  return std::max(std::fabs(q + r - 1), std::fabs(std::fabs(q - r) - 1));
}

// 하늘을 안 옮김: 땅 밀림이 있으면 제자리 변환(땅은 살림), 없으면 None.
SkyModel stillSky(bool hasGround) { return hasGround ? translation(0, 0) : SkyModel{}; }

struct Candidate {
  SkyModel model;
  Points src, dst;
  double meanY() const {
    double s = 0;
    for (auto& p : src) s += p.second;
    return s / double(src.size());
  }
};

Points without(const Points& all, const Points& used) {
  Points out;
  for (auto& p : all)
    if (std::find(used.begin(), used.end(), p) == used.end()) out.push_back(p);
  return out;
}

double median(std::vector<double> v) { return medianInPlace(v); }

} // namespace

// 투표 → 맞추기 → 맞은 짝 빼고 다시(AL_VOTE_ROUNDS 번): 움직임 후보들(짝이 모자라면 멈춤)
static std::vector<Candidate> voteCandidates(Points pr, Points pi, double reach) {
  std::vector<Candidate> cands;
  for (int round = 0; round < AL_VOTE_ROUNDS; ++round) {
    if (int(pr.size()) < AL_MIN_PAIRS || int(pi.size()) < AL_MIN_PAIRS) break;
    SkyModel m = fitFromGuess(pr, pi, voteShift(pr, pi, int(reach)), reach);
    if (m.kind == SkyModel::None) break;
    Candidate c{m, {}, {}};
    pairs(pr, pi, [&](double x, double y) { return m.apply(x, y); }, AL_PAIR_RADIUS, c.src, c.dst);
    if (int(c.src.size()) < AL_MIN_PAIRS) break;
    pr = without(pr, c.src);
    pi = without(pi, c.dst);
    cands.push_back(std::move(c));
  }
  return cands;
}

// 하늘 후보(sky)보다 확실히 아래(위 10% > 하늘 아래 10%)이고 하늘 변환(r.sky)과 안 맞는 후보 중 짝이 가장 많은 것
// = 카메라가 움직인 땅 → r.hasGround·r.ground
static void findGround(const std::vector<Candidate>& cands, size_t sky, SkyGround& r) {
  std::vector<size_t> order(cands.size());
  for (size_t k = 0; k < order.size(); ++k) order[k] = k;
  std::stable_sort(order.begin(), order.end(),
                   [&](size_t a, size_t b) { return cands[a].src.size() > cands[b].src.size(); });
  auto ys = [](const Points& p) {
    std::vector<double> v;
    for (auto& q : p) v.push_back(q.second);
    return v;
  };
  double skyLow = percentile(ys(cands[sky].src), 90);
  for (size_t k : order) {
    const Candidate& c = cands[k];
    if (k == sky || percentile(ys(c.src), 10) <= skyLow) continue;
    size_t n = c.src.size();
    std::vector<double> dx(n), dy(n), off(n);
    for (size_t i = 0; i < n; ++i) {
      dx[i] = c.dst[i].first - c.src[i].first;
      dy[i] = c.dst[i].second - c.src[i].second;
      auto p = r.sky.apply(c.src[i].first, c.src[i].second);
      off[i] = std::hypot(p.first - c.dst[i].first, p.second - c.dst[i].second);
    }
    if (median(off) <= AL_PAIR_RADIUS) continue;
    double mx = median(dx), my = median(dy);
    if (std::max(std::fabs(mx), std::fabs(my)) >= AL_GROUND_MIN_PX) {
      r.hasGround = true;
      r.ground = {mx, my};
    }
    return;
  }
}

// lab/align.sky_and_ground: 투표 → 맞추기 → 맞은 짝 빼고 다시(AL_VOTE_ROUNDS 번). 첫 후보보다 짝이 많고 위쪽이면 그게
// 하늘. 하늘 짝들보다 확실히 아래(위 10% > 하늘 아래 10%)이고 하늘 변환과 안 맞는 후보 = 카메라가 움직인 땅.
SkyGround skyAndGround(const Plane& refY, const Plane& imgY, double reach, const Points* pRef, const Points* pImg,
                       int rounds, bool findsGround) {
  Points p0 = pRef ? *pRef : starPoints(refY), q0 = pImg ? *pImg : starPoints(imgY);
  SkyGround r;
  if (int(p0.size()) < AL_MIN_PAIRS || int(q0.size()) < AL_MIN_PAIRS) return r;
  std::vector<Candidate> cands = voteCandidates(p0, q0, reach);
  if (cands.empty()) return r;
  size_t sky = 0;
  for (size_t k = 1; k < cands.size(); ++k)
    if (cands[k].src.size() > cands[sky].src.size() && cands[k].meanY() < cands[sky].meanY()) sky = k;
  r.sky = curveRounds(cands[sky].model, p0, q0, refY.h, refY.w, rounds);
  if (findsGround) findGround(cands, sky, r);
  if (stretch(cands[sky].model) > AL_MAX_STRETCH) r.sky = stillSky(r.hasGround);
  return r;
}

SkyModel skyTransform(const Plane& refY, const Plane& imgY, double reach, const Points* pRef, const Points* pImg) {
  return skyAndGround(refY, imgY, reach, pRef, pImg).sky;
}

SkyModel scaled(const SkyModel& m, double g) {
  SkyModel o = m;
  if (m.kind == SkyModel::Affine) {
    o.m = {1 + g * (m.m[0] - 1), g * m.m[1], g * m.m[2], g * m.m[3], 1 + g * (m.m[4] - 1), g * m.m[5]};
  } else if (m.kind == SkyModel::Curved) {
    for (int k = 0; k < AL_CURVE_TERMS; ++k) o.cx[k] = g * m.cx[k], o.cy[k] = g * m.cy[k];
  }
  return o;
}

Points skyGridPoints(const std::vector<StarCand>& c, const Plane& sky, std::pair<double, double> shift, int count) {
  int h = sky.h, w = sky.w, per = std::max(1, count / (AL_GRID_X * AL_GRID_Y));
  std::vector<int> used(AL_GRID_X * AL_GRID_Y, 0);
  std::vector<std::pair<int, int>> got; // (칸, 밝은 순 차례)
  for (int k = 0; k < int(c.size()); ++k) {
    const StarCand& p = c[k];
    int sy = std::clamp(int(std::lround(p.py - shift.second)), 0, h - 1),
        sx = std::clamp(int(std::lround(p.px - shift.first)), 0, w - 1);
    if (!(sky.at(sy, sx) >= AL_SKY_IN)) continue;
    int cell = (p.py * AL_GRID_Y / h) * AL_GRID_X + p.px * AL_GRID_X / w;
    if (used[cell] >= per) continue;
    ++used[cell];
    got.emplace_back(cell, k);
  }
  std::sort(got.begin(), got.end());
  Points out;
  for (auto& g : got) out.emplace_back(c[g.second].x, c[g.second].y);
  return out;
}

// near 를 ratio 배 늘린 움직임(+ dx, dy 비킴)으로 pi 별이 짝지어지는 비율(pr 기준, 파이썬 align.holds)
static double holdShare(const SkyModel& near, double ratio, const Points& pr, const Points& pi, double dx = 0,
                        double dy = 0) {
  SkyModel m = scaled(near, ratio);
  Points src, dst;
  pairs(
      pr, pi,
      [&](double x, double y) {
        auto q = m.apply(x, y);
        return std::make_pair(q.first + dx, q.second + dy);
      },
      AL_PAIR_RADIUS, src, dst);
  return double(src.size()) / double(std::max<size_t>(1, pr.size()));
}

// 내다본 짝 ÷ 우연 짝(파이썬 align.luck_times)
static double luckTimes(const SkyModel& near, double ratio, const Points& pr, const Points& pi) {
  double luck = 1.0 / double(std::max<size_t>(1, pr.size()));
  for (auto o : {std::pair{AL_LUCK_SHIFT, 0.0}, {-AL_LUCK_SHIFT, 0.0}, {0.0, AL_LUCK_SHIFT}, {0.0, -AL_LUCK_SHIFT}})
    luck = std::max(luck, holdShare(near, ratio, pr, pi, o.first, o.second));
  return holdShare(near, ratio, pr, pi) / luck;
}

bool trusted(const SkyModel& near, double ratio, const Points& pr, const Points& pi) {
  return luckTimes(near, ratio, pr, pi) >= AL_LUCK_TIMES;
}

int windowTrusted(const SkyModel& near, int off, const std::vector<int>& offsets, const Points& pr,
                  const std::vector<Points>& pi) {
  double sum = 0;
  int n = 0;
  for (size_t j = 0; j < offsets.size(); ++j) {
    if (offsets[j] == off || std::abs(double(offsets[j]) / off) > AL_WINDOW_LOOK) continue;
    sum += std::log(std::max(luckTimes(near, double(offsets[j]) / off, pr, pi[j]), 1e-3));
    ++n;
  }
  if (n == 0) return -1;
  return std::exp(sum / n) >= AL_WINDOW_LUCK ? 1 : 0;
}

bool plausibleSky(const SkyModel& m, const Plane& sky) {
  std::vector<double> px, py, qx, qy;
  for (int y = 0; y < sky.h; y += AL_SKY_STEP)
    for (int x = 0; x < sky.w; x += AL_SKY_STEP) {
      if (sky.at(y, x) < AL_SKY_IN) continue;
      auto q = m.apply(x, y);
      px.push_back(x), py.push_back(y), qx.push_back(q.first), qy.push_back(q.second);
    }
  int n = int(px.size());
  if (n < AL_VIEW_MIN_PTS) return true;
  double s = 0;
  for (int i = 0; i < n; ++i) s = std::max({s, px[i], py[i]});
  // 원근 변환 8개 값 최소제곱: u(h6 x + h7 y + 1) = h0 x + h1 y + h2, v(…) = h3 x + h4 y + h5 (좌표 ÷ s)
  std::vector<double> a(size_t(2 * n) * 8, 0.0), b(size_t(2 * n));
  for (int i = 0; i < n; ++i) {
    double x = px[i] / s, y = py[i] / s, u = qx[i] / s, v = qy[i] / s;
    double* r = &a[size_t(i) * 8];
    r[0] = x, r[1] = y, r[2] = 1, r[6] = -u * x, r[7] = -u * y;
    double* t = &a[size_t(n + i) * 8];
    t[3] = x, t[4] = y, t[5] = 1, t[6] = -v * x, t[7] = -v * y;
    b[i] = u, b[n + i] = v;
  }
  auto h = lstsq(a, b, 2 * n, 8);
  if (h.empty()) return true;
  std::vector<double> rest(n), move(n);
  for (int i = 0; i < n; ++i) {
    double x = px[i] / s, y = py[i] / s, w = h[6] * x + h[7] * y + 1;
    double fu = (h[0] * x + h[1] * y + h[2]) / w, fv = (h[3] * x + h[4] * y + h[5]) / w;
    rest[i] = std::hypot(fu - qx[i] / s, fv - qy[i] / s) * s;
    move[i] = std::hypot(qx[i] - px[i], qy[i] - py[i]);
  }
  std::sort(rest.begin(), rest.end());
  std::sort(move.begin(), move.end());
  return rest[size_t(0.9 * double(n - 1))] <= std::max(AL_PAIR_RADIUS, AL_VIEW_SHARE * move[n / 2]);
}

double mirrorGap(const SkyModel& plus, const SkyModel& minus, const Plane& sky) {
  std::vector<double> d;
  for (int y = 0; y < sky.h; y += AL_SKY_STEP)
    for (int x = 0; x < sky.w; x += AL_SKY_STEP) {
      if (sky.at(y, x) < AL_SKY_IN) continue;
      auto a = plus.apply(x, y), b = minus.apply(x, y);
      d.push_back(std::hypot(a.first + b.first - 2.0 * x, a.second + b.second - 2.0 * y));
    }
  if (d.empty()) return 0.0;
  std::nth_element(d.begin(), d.begin() + d.size() / 2, d.end());
  return d[d.size() / 2];
}

SkyModel chainSky(const SkyModel& near, double ratio, const Points& pr, const Points& pi, int h, int w) {
  SkyModel start = scaled(near, ratio);
  return curveRounds(start, pr, pi, h, w, AL_CHAIN_ROUNDS);
}

SkyModel translation(double dx, double dy) {
  SkyModel m;
  m.kind = SkyModel::Affine;
  m.m = {1, 0, dx, 0, 1, dy};
  return m;
}

int checkStep(int w) { return std::max(1, int(w / AL_CHECK_W + 0.5)); }

PlaneD shrinkMean(const Plane& y, int k) {
  PlaneD out(y.h / k, y.w / k);
  parallelFor(out.h, [&](int a, int b) {
    for (int oy = a; oy < b; ++oy)
      for (int ox = 0; ox < out.w; ++ox) {
        double sum = 0;
        for (int dy = 0; dy < k; ++dy) {
          const float* row = y.row(oy * k + dy) + ox * k;
          for (int dx = 0; dx < k; ++dx) sum += row[dx];
        }
        out.at(oy, ox) = sum / (k * k);
      }
  });
  return out;
}

SkyModel keepSkySmall(const PlaneD& r, const PlaneD& g, const PlaneD& m, int k, const SkyModel& t, bool hasGround) {
  if (t.kind == SkyModel::None) return t;
  int h = r.h, w = r.w;
  double c = (k - 1) / 2.0;
  std::vector<double> moved(h, 0), still(h, 0); // 줄마다(스레드끼리 안 겹치게) 더한 뒤 합침
  std::vector<char> any(h, 0);
  parallelFor(h, [&](int a, int b) {
    for (int y = a; y < b; ++y)
      for (int x = 0; x < w; ++x) {
        if (!(m.at(y, x) >= AL_SKY_IN)) continue;
        any[y] = 1;
        auto p = t.apply(x * k + c, y * k + c);
        double cy = std::clamp((p.second - c) / k, 0.0, double(h - 1)),
               cx = std::clamp((p.first - c) / k, 0.0, double(w - 1));
        int y0 = int(cy), x0 = int(cx), y1 = std::min(y0 + 1, h - 1), x1 = std::min(x0 + 1, w - 1);
        double ty = cy - y0, tx = cx - x0;
        double v = (1 - ty) * ((1 - tx) * g.at(y0, x0) + tx * g.at(y0, x1)) +
                   ty * ((1 - tx) * g.at(y1, x0) + tx * g.at(y1, x1));
        double dm = r.at(y, x) - v, ds = r.at(y, x) - g.at(y, x);
        moved[y] += dm * dm;
        still[y] += ds * ds;
      }
  });
  if (std::find(any.begin(), any.end(), 1) == any.end()) return t;
  double em = 0, es = 0;
  for (int y = 0; y < h; ++y) {
    em += moved[y];
    es += still[y];
  }
  return em > AL_CHECK_WORSE * AL_CHECK_WORSE * es ? stillSky(hasGround) : t;
}

SkyModel keepSky(const Plane& refY, const Plane& imgY, const SkyModel& t, const Plane& mask, bool hasGround) {
  if (t.kind == SkyModel::None) return t;
  int k = checkStep(refY.w);
  return keepSkySmall(shrinkMean(refY, k), shrinkMean(imgY, k), shrinkMean(mask, k), k, t, hasGround);
}

// 채널 여러 개를 좌표 한 번 계산으로. scipy map_coordinates(order=1, mode="nearest") 와 같은 순서로 더함.
// 출력 [r0, r1) 줄만(원본은 통째로 읽음). 기본은 전체.
// src 가 원본의 [srcOff, srcOff + src.h) 줄만 들고 있을 수도 있음(fullH = 원본 높이, 0 = src 가 통째).
static std::vector<Plane> warpPlanes(const std::vector<const Plane*>& src, const SkyModel& t, int r0 = 0, int r1 = -1,
                                     int fullH = 0, int srcOff = 0) {
  int h = fullH ? fullH : src[0]->h, w = src[0]->w, nc = int(src.size());
  if (r1 < 0) r1 = h;
  std::vector<Plane> out(src.size(), Plane(r1 - r0, w));
  std::vector<const float*> d;
  for (auto* p : src) d.push_back(p->v.data());
  parallelFor(r1 - r0, [&](int a, int b) {
    float v[3];
    for (int y = a + r0; y < b + r0; ++y)
      for (int x = 0; x < w; ++x) {
        if (nc <= 3) {
          sampleAt(d.data(), nc, h, w, srcOff, t.apply(x, y), v);
          for (int c = 0; c < nc; ++c) out[c].v[size_t(y - r0) * w + x] = v[c];
        } else {
          for (int c = 0; c < nc; ++c) {
            sampleAt(&d[c], 1, h, w, srcOff, t.apply(x, y), v);
            out[c].v[size_t(y - r0) * w + x] = v[0];
          }
        }
      }
  });
  return out;
}

Plane warpPlane(const Plane& img, const SkyModel& t) { return std::move(warpPlanes({&img}, t)[0]); }

Image warp(const Image& img, const SkyModel& t) {
  auto v = warpPlanes({&img[0], &img[1], &img[2]}, t);
  return {std::move(v[0]), std::move(v[1]), std::move(v[2])};
}

Plane skyEvidence(const Plane& refY, const Plane& warpedY, const Plane& stillY) {
  Plane r = detail(refY), w = detail(warpedY), s = detail(stillY);
  Plane es = blockErr(r, s), ew = blockErr(r, w);
  Plane out(es.h, es.w);
  parallelEach(out.size(), [&](size_t i) { out.v[i] = std::log(es.v[i] + 1e-12f) - std::log(ew.v[i] + 1e-12f); });
  return out;
}

Plane skyMask(const Plane& ev, int h, int w) {
  Plane g = gaussian(ev, 0.5);
  int rows = ev.h, cols = ev.w;
  std::vector<int> split(cols);
  for (int x = 0; x < cols; ++x) {
    std::vector<double> above(rows + 1, 0.0);
    bool hasGround = false;
    for (int y = 0; y < rows; ++y) {
      float v = std::clamp(g.at(y, x) / float(AL_SURE), -1.f, 1.f);
      if (std::fabs(v) < 1) v = 0;
      hasGround |= v < 0;
      above[y + 1] = above[y] + v;
    }
    double total = above[rows], best = -INFINITY;
    int low = 0, high = 0;
    for (int y = 0; y <= rows; ++y) {
      double score = above[y] - (total - above[y]);
      if (score > best) high = y;
      if (score >= best) best = score, low = y;
    }
    // 같은 점수면 가장 아래 줄(확실한 땅 바로 위), 땅 증거가 하나도 없는 세로줄만 가장 위 줄(마지막 확실한 하늘 바로
    // 아래)
    split[x] = hasGround ? low : high;
  }
  std::vector<int> med(cols);
  for (int x = 0; x < cols; ++x) {
    std::vector<double> win;
    for (int k = -3; k <= 3; ++k) win.push_back(split[edgeIndex(x + k, cols, Edge::Mirror)]);
    med[x] = int(medianInPlace(win));
  }
  Plane full(h, w);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      int by = std::min(y / AL_MASK_BLOCK, rows - 1), bx = std::min(x / AL_MASK_BLOCK, cols - 1);
      full.at(y, x) = by < med[bx] ? 1.f : 0.f;
    }
  Plane out = gaussian(full, AL_MASK_FEATHER);
  for (auto& v : out.v) v = std::clamp(v, 0.f, 1.f);
  return out;
}

Image alignSkyGround(const Image& img, const SkyModel& t, const Plane& mask, const std::pair<double, double>* ground,
                     const Plane* sharp) {
  if (t.kind == SkyModel::None) return img;
  return alignSkyGroundRows(img, t, mask, ground, 0, img[0].h, sharp);
}

Image alignSkyGroundRows(const Image& img, const SkyModel& t, const Plane& mask,
                         const std::pair<double, double>* ground, int r0, int r1, const Plane* sharp, bool lumaOnly) {
  if (t.kind == SkyModel::None) return rowsOf(img, r0, r1);
  return alignRowsFrom(img, img[0].h, 0, t, mask, ground, r0, r1, sharp, lumaOnly);
}

Plane sharpMap(const std::vector<StarCand>& c, int h, int w) {
  Plane m(h, w);
  for (auto& p : c) m.at(p.py, p.px) = 1.f;
  Plane g = gaussian(maximum3(maximum3(m)), 1.0);
  for (auto& v : g.v) v = std::clamp(v, 0.f, 1.f);
  return g;
}

// 출력 [r0, r1) 줄이 읽는 원본 줄 [s0, s1) (쌍선형 = 아래 줄까지, 별 둘레 3차 = 위아래 한 줄씩 더).
static void sourceRows(const SkyModel& m, int h, int w, int r0, int r1, int& s0, int& s1) {
  int n = r1 - r0;
  std::vector<double> lo(n, INFINITY), hi(n, -INFINITY); // 줄마다(스레드끼리 안 겹치게)
  parallelFor(n, [&](int a, int b) {
    for (int i = a; i < b; ++i)
      for (int x = 0; x < w; ++x) {
        double cy = std::clamp(m.apply(x, r0 + i).second, 0.0, double(h - 1));
        lo[i] = std::min(lo[i], cy);
        hi[i] = std::max(hi[i], cy);
      }
  });
  s0 = std::min(s0, std::max(int(*std::min_element(lo.begin(), lo.end())) - 1, 0));
  s1 = std::max(s1, std::min(int(*std::max_element(hi.begin(), hi.end())) + 3, h));
}

Image alignSkyGroundRowsFrom(const std::function<Image(int, int)>& source, int h, int w, const SkyModel& t,
                             const Plane& mask, const std::pair<double, double>* ground, int r0, int r1,
                             const Plane* sharp, bool lumaOnly) {
  if (t.kind == SkyModel::None) return source(r0, r1);
  int s0 = r0, s1 = r1;
  sourceRows(t, h, w, r0, r1, s0, s1);
  if (ground) sourceRows(translation(ground->first, ground->second), h, w, r0, r1, s0, s1);
  return alignRowsFrom(source(s0, s1), h, s0, t, mask, ground, r0, r1, sharp, lumaOnly);
}

// img = 원본 [srcOff, srcOff + img.h) 줄
Image alignRowsFrom(const Image& img, int fullH, int srcOff, const SkyModel& t, const Plane& mask,
                    const std::pair<double, double>* ground, int r0, int r1, const Plane* sharp, bool lumaOnly) {
  if (gpu::enabled()) return gpu::alignRows(img, fullH, srcOff, t, mask, ground, r0, r1, nullptr, 0, sharp, lumaOnly);
  // 섞기 m·하늘 + (1−m)·땅 을 점마다 바로: 지도가 1(하늘)·0(땅)인 곳은 한쪽만 계산(다른 쪽 무게 0).
  // 0 의 부호까지 같게 하려고, 고른 쪽 값이 0 이면 두 쪽 다 계산해 원래 식대로.
  int w = img[0].w;
  const float* d[3] = {img[0].v.data(), img[1].v.data(), img[2].v.data()};
  SkyModel gm = ground ? translation(ground->first, ground->second) : SkyModel{};
  Image out{Plane(r1 - r0, w), Plane(r1 - r0, w), Plane(r1 - r0, w)};
  parallelFor(r1 - r0, [&](int a, int b) {
    float sv[3], gv[3];
    for (int y = a + r0; y < b + r0; ++y)
      for (int x = 0; x < w; ++x) {
        size_t o = size_t(y - r0) * w + x;
        float m = mask.v[size_t(y) * mask.w + x];
        auto still = [&] {
          if (ground) {
            sampleAt(d, 3, fullH, w, srcOff, gm.apply(x, y), gv);
          } else {
            size_t i = size_t(y - srcOff) * w + x;
            for (int c = 0; c < 3; ++c) gv[c] = d[c][i];
          }
        };
        bool sky = m != 0.f, grd = m != 1.f;
        if (sky) {
          auto p = t.apply(x, y);
          sampleAt(d, 3, fullH, w, srcOff, p, sv);
          float k = sharp ? sharp->v[size_t(y) * w + x] : 0.f;
          if (k > AL_SHARP_MIN) {
            float cv[3];
            sampleCubic(d, 3, fullH, w, srcOff, p, cv);
            for (int c = 0; c < 3; ++c) sv[c] += k * (cv[c] - sv[c]);
          }
        }
        if (grd) still();
        if (!grd && (sv[0] == 0.f || sv[1] == 0.f || sv[2] == 0.f)) still(), grd = true;
        if (!sky && (gv[0] == 0.f || gv[1] == 0.f || gv[2] == 0.f))
          sampleAt(d, 3, fullH, w, srcOff, t.apply(x, y), sv), sky = true;
        for (int c = 0; c < 3; ++c) out[c].v[o] = sky && grd ? m * sv[c] + (1 - m) * gv[c] : sky ? sv[c] : gv[c];
      }
  });
  return out;
}

} // namespace vn
