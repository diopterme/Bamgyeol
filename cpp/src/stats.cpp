#include "stats.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "parallel.h"

namespace vn {

namespace {

// 큰 배열의 순위 고르기를 여러 스레드로(값은 nth_element 와 정확히 같음): 값의 위 16비트로 칸 세기 →
// 고를 순위가 든 칸만 모아 그 안에서 nth_element. 배열 순서는 안 바꿈.
constexpr size_t RANK_PAR_MIN = size_t(1) << 18;
constexpr int RANK_BITS = 16;

inline uint32_t sortKey(float f) {
  if (f == 0) f = 0; // −0 과 +0 을 같은 칸으로(nth_element 에서도 같은 값)
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return (u & 0x80000000u) ? ~u : u | 0x80000000u;
}
inline uint32_t sortKey(double d) {
  if (d == 0) d = 0;
  uint64_t u;
  std::memcpy(&u, &d, 8);
  u = (u & 0x8000000000000000ull) ? ~u : u | 0x8000000000000000ull;
  return uint32_t(u >> 32);
}

bool rankParallel(size_t n) { return n >= RANK_PAR_MIN && threadCount() > 1; }

// ks = 오름차순 순위들 → 그 순위의 값들
template <class T>
std::vector<T> rankValues(const std::vector<T>& v, const std::vector<size_t>& ks) {
  constexpr int NB = 1 << RANK_BITS, SH = 32 - RANK_BITS;
  size_t n = v.size();
  int t = std::min(threadCount(), 64);
  std::vector<std::vector<uint32_t>> hist(t, std::vector<uint32_t>(NB, 0));
  parallelFor(t, [&](int a, int b) {
    for (int i = a; i < b; ++i) {
      size_t s = n * i / t, e = n * (i + 1) / t;
      auto& h = hist[i];
      for (size_t j = s; j < e; ++j) ++h[sortKey(v[j]) >> SH];
    }
  });
  std::vector<size_t> start(NB + 1, 0);
  for (int b = 0; b < NB; ++b) {
    size_t c = 0;
    for (int i = 0; i < t; ++i) c += hist[i][b];
    start[b + 1] = start[b] + c;
  }
  // 순위마다 칸, 필요한 칸만 모음
  std::vector<int> kb(ks.size());
  std::vector<int> need; // 칸 번호(오름차순, 중복 없음)
  for (size_t q = 0; q < ks.size(); ++q) {
    kb[q] = int(std::upper_bound(start.begin(), start.end(), ks[q]) - start.begin()) - 1;
    if (need.empty() || need.back() != kb[q]) need.push_back(kb[q]);
  }
  std::vector<int> slot(NB, -1);
  for (size_t j = 0; j < need.size(); ++j) slot[need[j]] = int(j);
  std::vector<std::vector<std::vector<T>>> part(t, std::vector<std::vector<T>>(need.size()));
  parallelFor(t, [&](int a, int b) {
    for (int i = a; i < b; ++i) {
      size_t s = n * i / t, e = n * (i + 1) / t;
      for (size_t j = s; j < e; ++j) {
        int sl = slot[sortKey(v[j]) >> SH];
        if (sl >= 0) part[i][sl].push_back(v[j]);
      }
    }
  });
  std::vector<std::vector<T>> got(need.size());
  for (size_t j = 0; j < need.size(); ++j)
    for (int i = 0; i < t; ++i) got[j].insert(got[j].end(), part[i][j].begin(), part[i][j].end());
  std::vector<T> out(ks.size());
  for (size_t q = 0; q < ks.size(); ++q) {
    auto& g = got[slot[kb[q]]];
    size_t r = ks[q] - start[kb[q]];
    std::nth_element(g.begin(), g.begin() + r, g.end());
    out[q] = g[r];
  }
  return out;
}

} // namespace

double percentileInPlace(std::vector<double>& v, double q) {
  size_t n = v.size();
  if (n == 0) return NAN;
  double vi = (q / 100.0) * double(n - 1);
  size_t lo = size_t(std::floor(vi));
  if (rankParallel(n)) {
    if (lo >= n - 1) return rankValues(v, {n - 1})[0];
    auto ab = rankValues(v, {lo, lo + 1});
    return lerpPercentile(ab[0], ab[1], vi - double(lo));
  }
  if (lo >= n - 1) {
    std::nth_element(v.begin(), v.begin() + (n - 1), v.end());
    return v[n - 1];
  }
  std::nth_element(v.begin(), v.begin() + lo, v.end());
  double a = v[lo];
  double b = *std::min_element(v.begin() + lo + 1, v.end());
  return lerpPercentile(a, b, vi - double(lo));
}

double percentile(std::vector<double> v, double q) { return percentileInPlace(v, q); }

double percentileSorted(const std::vector<double>& v, double q) {
  size_t n = v.size();
  double vi = (q / 100.0) * double(n - 1);
  size_t lo = size_t(std::floor(vi));
  if (lo >= n - 1) return v[n - 1];
  return lerpPercentile(v[lo], v[lo + 1], vi - double(lo));
}

// 순위들(오름차순)을 나눠 정복으로 골라 냄: [lo, hi) 구간 안 순위 ks[a..b).
static void selectRanks(std::vector<float>& v, size_t lo, size_t hi, const std::vector<size_t>& ks, size_t a,
                        size_t b) {
  if (a >= b) return;
  size_t mid = (a + b) / 2, k = ks[mid];
  std::nth_element(v.begin() + lo, v.begin() + k, v.begin() + hi);
  selectRanks(v, lo, k, ks, a, mid);
  selectRanks(v, k + 1, hi, ks, mid + 1, b);
}

std::vector<double> percentiles(std::vector<float>& v, const std::vector<double>& qs) {
  size_t n = v.size();
  std::vector<size_t> ks;
  for (double q : qs) {
    double vi = (q / 100.0) * double(n - 1);
    size_t lo = std::min(size_t(std::floor(vi)), n - 1);
    ks.push_back(lo);
    if (lo + 1 < n) ks.push_back(lo + 1);
  }
  std::sort(ks.begin(), ks.end());
  ks.erase(std::unique(ks.begin(), ks.end()), ks.end());
  std::vector<float> vals;
  bool par = rankParallel(n);
  if (par)
    vals = rankValues(v, ks);
  else
    selectRanks(v, 0, n, ks, 0, ks.size());
  auto at = [&](size_t k) { return par ? vals[size_t(std::lower_bound(ks.begin(), ks.end(), k) - ks.begin())] : v[k]; };
  std::vector<double> out;
  for (double q : qs) {
    double vi = (q / 100.0) * double(n - 1);
    size_t lo = size_t(std::floor(vi));
    if (lo >= n - 1) {
      out.push_back(at(n - 1));
      continue;
    }
    out.push_back(lerpPercentile(at(lo), at(lo + 1), vi - double(lo)));
  }
  return out;
}

template <class T>
static T medianT(std::vector<T>& v) {
  size_t n = v.size(), m = n / 2;
  if (rankParallel(n)) {
    if (n % 2) return rankValues(v, {m})[0];
    auto lh = rankValues(v, {m - 1, m});
    return (lh[0] + lh[1]) / T(2);
  }
  std::nth_element(v.begin(), v.begin() + m, v.end());
  T hi = v[m];
  if (n % 2) return hi;
  T lo = *std::max_element(v.begin(), v.begin() + m);
  return (lo + hi) / T(2);
}

double medianInPlace(std::vector<double>& v) { return medianT(v); }
float medianInPlace(std::vector<float>& v) { return medianT(v); }

double interp(double x, const std::vector<double>& xp, const std::vector<double>& fp) {
  size_t n = xp.size();
  if (std::isnan(x)) return x;
  if (x < xp[0] || n == 1) return fp[0];
  if (x >= xp[n - 1]) return fp[n - 1];
  size_t j = size_t(std::upper_bound(xp.begin(), xp.end(), x) - xp.begin()) - 1;
  double slope = (fp[j + 1] - fp[j]) / (xp[j + 1] - xp[j]);
  double r = slope * (x - xp[j]) + fp[j];
  if (std::isnan(r)) {
    r = slope * (x - xp[j + 1]) + fp[j + 1];
    if (std::isnan(r) && fp[j] == fp[j + 1]) r = fp[j];
  }
  return r;
}

FastInterp::FastInterp(std::vector<double> xp, std::vector<double> fp) : xp_(std::move(xp)), fp_(std::move(fp)) {
  size_t n = xp_.size();
  slope_.resize(n);
  for (size_t i = 0; i + 1 < n; ++i) slope_[i] = (fp_[i + 1] - fp_[i]) / (xp_[i + 1] - xp_[i]);
  const int nb = 4096;
  lo_ = xp_[0];
  double span = xp_[n - 1] - xp_[0];
  scale_ = span > 0 ? nb / span : 0;
  bucket_.resize(nb + 1);
  for (int b = 0; b <= nb; ++b) {
    double x = lo_ + (scale_ > 0 ? b / scale_ : 0);
    int j = int(std::upper_bound(xp_.begin(), xp_.end(), x) - xp_.begin()) - 1;
    bucket_[b] = std::max(0, std::min(j, int(n) - 1));
  }
}

// 정렬된 64개 → 가운데 값·MAD
static void medMadSorted(const float* s, float& med, float& mad) {
  float m = (s[31] + s[32]) / 2.0f;
  int p = 0;
  while (p < 64 && s[p] < m) ++p;
  int lo = p - 1, hi = p;
  float d[2] = {0, 0};
  for (int k = 0; k < 33; ++k) { // 가운데에서 바깥으로 두 줄을 합치며 32·33번째 편차
    float dl = lo >= 0 ? std::fabs(s[lo] - m) : INFINITY, dh = hi < 64 ? std::fabs(s[hi] - m) : INFINITY;
    float v;
    if (dl <= dh) {
      v = dl;
      --lo;
    } else {
      v = dh;
      ++hi;
    }
    if (k >= 31) d[k - 31] = v;
  }
  med = m;
  mad = (d[0] + d[1]) / 2.0f;
}

std::vector<std::pair<int, int>> batcherPairs(int n) {
  std::vector<std::pair<int, int>> net;
  for (int p = 1; p < n; p <<= 1)
    for (int k = p; k >= 1; k >>= 1)
      for (int j = k % p; j + k < n; j += 2 * k)
        for (int i = 0; i < std::min(k, n - j - k); ++i)
          if ((i + j) / (2 * p) == (i + j + k) / (2 * p)) net.push_back({i + j, i + j + k});
  return net;
}

// 64칸 정렬망: 칸마다 정렬(std::sort) 대신 줄 단위 min/max 라 컴파일러가 묶어 계산함. 정렬 결과는 같음.
void median64Lanes(std::vector<std::vector<float>>& lanes, int n, float* med, float* mad) {
  static const auto net = batcherPairs(64);
  for (auto [a, b] : net) {
    float* x = lanes[a].data();
    float* y = lanes[b].data();
    for (int i = 0; i < n; ++i) {
      float lo = std::min(x[i], y[i]), hi = std::max(x[i], y[i]);
      x[i] = lo;
      y[i] = hi;
    }
  }
  float s[64];
  for (int i = 0; i < n; ++i) {
    for (int k = 0; k < 64; ++k) s[k] = lanes[k][i];
    medMadSorted(s, med[i], mad[i]);
  }
}

std::vector<double> centers(const std::vector<double>& e) {
  std::vector<double> c(e.size() - 1);
  for (size_t i = 0; i < c.size(); ++i) c[i] = 0.5 * (e[i] + e[i + 1]);
  return c;
}

int binIndex(double x, const std::vector<double>& e) {
  return int(std::upper_bound(e.begin(), e.end(), x) - e.begin()) - 1;
}

std::vector<double> linspace(double a, double b, int n) {
  std::vector<double> v(n);
  double step = (b - a) / double(n - 1);
  for (int i = 0; i < n; ++i) v[i] = a + double(i) * step;
  v[n - 1] = b;
  return v;
}

std::vector<double> fillGaps(std::vector<double> v) {
  std::vector<double> xp, fp;
  for (size_t i = 0; i < v.size(); ++i)
    if (std::isfinite(v[i])) {
      xp.push_back(double(i));
      fp.push_back(v[i]);
    }
  if (xp.empty()) return std::vector<double>(v.size(), 0.0);
  for (size_t i = 0; i < v.size(); ++i) v[i] = interp(double(i), xp, fp);
  return v;
}

} // namespace vn
