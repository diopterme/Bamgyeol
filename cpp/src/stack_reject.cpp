#include "stack.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include "even.h"
#include "filters.h"
#include "gpu/gpu.h"
#include "lang.h"
#include "noise_profile.h"
#include "parallel.h"
#include "prof.h"
#include "stack_internal.h"
#include "stars.h"
#include "stats.h"

namespace vn {

using namespace stack_detail;

// 7개 가운데 값(정렬망, NaN 없으면 medianSmall(v, 7) 과 같은 값)
static inline float median7(const float* v) {
  float a0 = v[0], a1 = v[1], a2 = v[2], a3 = v[3], a4 = v[4], a5 = v[5], a6 = v[6];
  auto sw = [](float& p, float& q) {
    float lo = std::min(p, q), hi = std::max(p, q);
    p = lo, q = hi;
  };
  sw(a0, a6), sw(a2, a3), sw(a4, a5), sw(a0, a2), sw(a1, a4), sw(a3, a6), sw(a0, a1), sw(a2, a5);
  sw(a3, a4), sw(a1, a2), sw(a4, a6), sw(a2, a3), sw(a4, a5), sw(a1, a2), sw(a3, a4), sw(a5, a6);
  return a3;
}

// 2×2 평균(lab/stack.py _half, 홀수 끝은 마지막 줄·칸을 한 번 더, 더하는 순서 같음)
static Plane halfMean(const Plane& p) {
  Plane o((p.h + 1) / 2, (p.w + 1) / 2);
  parallelFor(o.h, [&](int a, int b) {
    for (int y = a; y < b; ++y) {
      const float* r0 = p.row(2 * y);
      const float* r1 = p.row(std::min(2 * y + 1, p.h - 1));
      float* d = o.row(y);
      for (int x = 0; x < o.w; ++x) {
        int x0 = 2 * x, x1 = std::min(2 * x + 1, p.w - 1);
        d[x] = (((r0[x0] + r1[x0]) + r0[x1]) + r1[x1]) * 0.25f;
      }
    }
  });
  return o;
}

// 움직임 몫(lab/stack.py move_share): 절반 크기 칸마다 0~1, at(y, x) = 원래 크기 화소
struct MoveShare {
  Plane a;
  float at(int y, int x) const { return a.v[size_t(y / 2) * a.w + size_t(x / 2)]; }
};

// 절반 크기(2×2 평균 + ST_MOVE_BOX) 밝기의 장끼리 퍼짐(가운데 절대 편차) ÷ 픽셀 σ (lab/stack.py _spread)
static Plane spreadHalf(const Frames& frames, const Plane& sigmaY) {
  int n = int(frames.size());
  if (n > ST_SPREAD_MAX)
    throw std::invalid_argument(vn::tr("강하게 움직임 몫: 겹칠 장 ", "Strong blend motion share: ") +
                                std::to_string(n) + vn::tr("장이 최대 ", " frames to stack exceed the maximum of ") +
                                std::to_string(ST_SPREAD_MAX) + vn::tr("장을 넘습니다", ""));
  std::vector<Plane> c(frames.size());
  for (int f = 0; f < n; ++f) c[f] = uniform(halfMean((*frames[f])[0]), ST_MOVE_BOX);
  Plane sp = halfMean(sigmaY);
  parallelEach(sp.size(), [&](size_t i) {
    float cv[ST_SPREAD_MAX], t[ST_SPREAD_MAX];
    for (int f = 0; f < n; ++f) cv[f] = c[f].v[i];
    std::copy(cv, cv + n, t);
    float med = n == 7 ? median7(t) : medianAny(t, n);
    for (int f = 0; f < n; ++f) t[f] = std::fabs(cv[f] - med);
    float s = std::max(sp.v[i], ST_SIGMA_FLOOR);
    sp.v[i] = (n == 7 ? median7(t) : medianAny(t, n)) / s;
  });
  return sp;
}

static MoveShare moveShare(const Plane& spread) {
  MoveShare m{spread};
  parallelEach(m.a.size(),
               [&](size_t i) { m.a.v[i] = std::clamp((m.a.v[i] - ST_MOVE_LO) / ST_MOVE_SPAN, 0.0f, 1.0f); });
  return m;
}

// 밝기 시간 삼각 평균(tw = 합 1 무게, 장 차례대로 더함)
static Plane triY(const Frames& frames, const std::vector<double>& tw) {
  const Plane& p0 = (*frames[0])[0];
  Plane o(p0.h, p0.w);
  parallelEach(o.size(), [&](size_t i) {
    double t = 0;
    for (size_t f = 0; f < frames.size(); ++f) t += tw[f] * double((*frames[f])[0].v[i]);
    o.v[i] = float(t);
  });
  return o;
}

// 움직이는 곳 시간 평균을 하늘 안 옮긴 쪽으로 할 몫(절반 크기, 0 = 별, lab/stack.py star_free). ya·ys = 옮긴·안 옮긴
// triY
static MoveShare starFree(const Plane& ya, const Plane& ys, const Plane& sigmaY) {
  auto pk = [](const Plane& y) {
    Plane u = uniform(y, 3), d(y.h, y.w);
    parallelEach(d.size(), [&](size_t i) { d.v[i] = y.v[i] - u.v[i]; });
    return halfMean(d);
  };
  Plane ga = pk(ya), gs = pk(ys), sh = halfMean(sigmaY), st(ga.h, ga.w);
  const float r7 = float(std::sqrt(7.0));
  parallelEach(st.size(), [&](size_t i) {
    float gain = (ga.v[i] - gs.v[i]) / std::max(sh.v[i] / r7, ST_SIGMA_FLOOR);
    st.v[i] = std::clamp((gain - ST_STAR_LO) / ST_STAR_SPAN, 0.0f, 1.0f);
  });
  MoveShare m{maximum3(st)};
  parallelEach(m.a.size(), [&](size_t i) { m.a.v[i] = 1.0f - m.a.v[i]; });
  return m;
}

// 장마다 시간 삼각 무게(lab/stack.py time_weights, 합 1로 나눈 것): frames[0] = 기준 장, [1..] 시간 순, 기준 장 앞이
// refAt 장
static std::vector<double> timeWeights(int n, int refAt) {
  if (refAt < 0) refAt = (n - 1) / 2;
  std::vector<int> d(n, 0);
  for (int i = 1; i < n; ++i) d[i] = i <= refAt ? i - 1 - refAt : i - refAt;
  int far = 0;
  for (int x : d) far = std::max(far, std::abs(x));
  std::vector<double> w(n);
  double sum = 0;
  for (int i = 0; i < n; ++i) sum += w[i] = double(far + 1 - std::abs(d[i]));
  for (double& x : w) x /= sum;
  return w;
}

// 7장(기본) 전용: 줄마다 장 포인터 7개 + 정렬망 가운데값(NaN 없으면 medianSmall 과 같은 값), 더하는 순서도 같음 → 결과
// 화소 같음, 훨씬 빠름 가운데 값 center 에서 ±ks 로 자른 평균을 iters 번(더하는 순서 = 장 순서)
static inline double clipMean(const float* u, size_t n, double center, double ks, int iters) {
  for (int it = 0; it < iters; ++it) {
    double lo = center - ks, hi = center + ks, s = 0;
    for (size_t f = 0; f < n; ++f) s += std::clamp(double(u[f]), lo, hi);
    center = s / double(n);
  }
  return center;
}

// center ± ks 안에 든 장 수
static inline size_t keptCount(const float* u, size_t n, double center, double ks) {
  size_t kept = 0;
  for (size_t f = 0; f < n; ++f) kept += std::fabs(double(u[f]) - center) <= ks;
  return kept;
}

// 움직이는 곳(am > 0): 가운데 값 대신 시간 삼각 무게 평균 쪽으로. t = 하늘 안 옮긴 장 값(없으면 nullptr), b = 그 몫
static inline double towardTime(double center, float am, const float* u, const double* tw, size_t n, const float* t,
                                float b) {
  double tri = 0;
  for (size_t f = 0; f < n; ++f) tri += tw[f] * double(u[f]);
  if (t) {
    double ts = 0;
    for (size_t f = 0; f < n; ++f) ts += tw[f] * double(t[f]);
    tri += double(b) * (ts - tri);
  }
  return center + double(am) * (tri - center);
}

static void reject7(const Frames& frames, const Image& sigma, double k, int iters, const std::vector<double>& tw,
                    const MoveShare& ms, const MoveShare& bs, const Frames* still, bool wantKept, const Plane* stars,
                    RejectResult& r) {
  int h = sigma[0].h, w = sigma[0].w;
  const Frames& tf = still ? *still : frames;
  VN_PROF("reject.pixels");
  for (int c = 0; c < 3; ++c) {
    r.out[c] = Plane(h, w);
    if (wantKept) r.kept[c] = Plane(h, w);
    parallelFor(h, [&](int a, int b) {
      for (int y = a; y < b; ++y) {
        const float* F[7];
        const float* T[7];
        for (int f = 0; f < 7; ++f) F[f] = (*frames[f])[c].row(y), T[f] = (*tf[f])[c].row(y);
        const float* sg = sigma[c].row(y);
        float* out = r.out[c].row(y);
        float* kept = wantKept ? r.kept[c].row(y) : nullptr;
        for (int x = 0; x < w; ++x) {
          float v[7];
          for (int f = 0; f < 7; ++f) v[f] = F[f][x];
          double ks = k * double(sg[x]);
          double center = clipMean(v, 7, median7(v), ks, iters);
          size_t kp = keptCount(v, 7, center, ks);
          if (float am = ms.at(y, x); am > 0) {
            float t[7], b = 0;
            if (still) {
              for (int f = 0; f < 7; ++f) t[f] = T[f][x];
              b = bs.at(y, x);
              if (stars) b *= 1.0f - stars->row(y)[x];
            }
            center = towardTime(center, am, v, tw.data(), 7, still ? t : nullptr, b);
          }
          out[x] = float(center);
          if (kept) kept[x] = float(double(kp) / 7.0);
        }
      }
    });
  }
}

// 장 수 아무거나(reject7 과 같은 계산, 가운데 값은 medianAny)
static void rejectAny(const Frames& frames, const Image& sigma, double k, int iters, const std::vector<double>& tw,
                      const MoveShare& ms, const MoveShare& bs, const Frames* still, bool wantKept, const Plane* stars,
                      RejectResult& r) {
  int h = sigma[0].h, w = sigma[0].w;
  size_t n = frames.size();
  for (int c = 0; c < 3; ++c) {
    r.out[c] = Plane(h, w);
    if (wantKept) r.kept[c] = Plane(h, w);
    parallelFor(h, [&](int a, int b) {
      std::vector<float> v(n), u(n), t(n);
      for (size_t i = size_t(a) * w; i < size_t(b) * w; ++i) {
        for (size_t f = 0; f < n; ++f) u[f] = (*frames[f])[c].v[i];
        v = u;
        double ks = k * double(sigma[c].v[i]);
        double center = clipMean(u.data(), n, medianAny(v.data(), int(n)), ks, iters);
        size_t kept = keptCount(u.data(), n, center, ks);
        if (float am = ms.at(int(i / w), int(i % w)); am > 0) {
          float bv = 0;
          if (still) {
            for (size_t f = 0; f < n; ++f) t[f] = (*(*still)[f])[c].v[i];
            bv = bs.at(int(i / w), int(i % w));
            if (stars) bv *= 1.0f - stars->v[i];
          }
          center = towardTime(center, am, u.data(), tw.data(), n, still ? t.data() : nullptr, bv);
        }
        r.out[c].v[i] = float(center);
        if (wantKept) r.kept[c].v[i] = float(double(kept) / double(n));
      }
    });
  }
}

RejectResult reject(const Frames& frames, const Image& sigma, double k, int iters, int refAt, const Frames* still,
                    const Plane* stars, bool wantKept) {
  int h = sigma[0].h, w = sigma[0].w;
  size_t n = frames.size();
  // 움직이는 곳 시간 평균은 하늘 안 옮긴 장으로: 별에 맞춰 옮긴 이웃은 구름이 장마다 다른 만큼 어긋나(곡면 오차·안 옮긴
  // 장) 섞은 구름이 앞뒤로 흔들림. 별처럼 가만있는 곳(움직임 몫 0)은 옮긴 장 그대로
  RejectResult r;
  MoveShare ms;
  {
    VN_PROF("reject.moveShare");
    ms = moveShare(spreadHalf(frames, sigma[0]));
  }
  std::vector<double> tw = timeWeights(int(n), refAt);
  MoveShare bs;
  if (still) {
    VN_PROF("reject.starFree");
    bs = starFree(triY(frames, tw), triY(*still, tw), sigma[0]);
  }
  if (n <= gpu::REJECT_MAX && gpu::worthIt(size_t(h) * w)) {
    VN_PROF("reject.pixels");
    if (gpu::rejectPixels(frames, still, sigma, k, iters, tw, ms.a, still ? &bs.a : nullptr, stars, r.out,
                          wantKept ? &r.kept : nullptr))
      return r;
  }
  if (n == 7)
    reject7(frames, sigma, k, iters, tw, ms, bs, still, wantKept, stars, r);
  else
    rejectAny(frames, sigma, k, iters, tw, ms, bs, still, wantKept, stars, r);
  return r;
}

Image rejectStrips(const Image& ref, int n, const RowSource& src, int stripRows, double k, int refAt,
                   const RowSource* still, const Plane* stars) {
  RowsFn sigma = pixelNoiseRows(ref, n, src, stripRows);
  int h = ref[0].h, w = ref[0].w;
  Image out{Plane(h, w), Plane(h, w), Plane(h, w)};
  for (const Strip& st :
       stripsOf(h, stripRows)) { // 움직임 몫이 넓게 흐려서 여백 줄까지 읽음(lo 는 짝수 = 2×2 칸이 통째와 같게)
    Image r = rowsOf(ref, st.lo, st.hi);
    std::vector<Image> o;
    for (int i = 0; i < n; ++i) o.push_back(src(i, st.lo, st.hi));
    Frames all{&r};
    for (auto& im : o) all.push_back(&im);
    std::vector<Image> so;
    Frames allStill{&r};
    if (still) {
      VN_PROF("reject.stillRows");
      for (int i = 0; i < n; ++i) so.push_back((*still)(i, st.lo, st.hi));
      for (auto& im : so) allStill.push_back(&im);
    }
    Plane sp = stars ? rowsOf(*stars, st.lo, st.hi) : Plane();
    Image part = reject(all, sigma(st.lo, st.hi), k, ST_REJECT_ITERS, refAt, still ? &allStill : nullptr,
                        stars ? &sp : nullptr, false)
                     .out;
    for (int c = 0; c < 3; ++c) std::copy(part[c].row(st.a - st.lo), part[c].row(st.b - st.lo), out[c].row(st.a));
  }
  return out;
}

} // namespace vn
