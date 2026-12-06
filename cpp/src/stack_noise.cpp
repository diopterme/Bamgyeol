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

namespace stack_detail {

double statLowSigma(std::vector<float>& v) {
  std::vector<double> a(v.size());
  parallelEach(v.size(), [&](size_t i) { a[i] = std::fabs(v[i]); });
  return float(percentileInPlace(a, ST_LOW_Q)) / ST_LOW_Q_SCALE;
}
// 가운데 값 순위(짝수면 두 개): medianInPlace 와 같은 규칙
std::vector<size_t> medianRanks(size_t n) {
  if (n % 2) return {n / 2};
  return {n / 2 - 1, n / 2};
}

// BinnedGuide::medMad 의 GPU 판(같은 값): rows 표본 g 로 평면 K장(무리 = 평면·ST_BINS + 구간)의 구간별 가운데 값·퍼짐.
BinQuery binQuery(const BinnedGuide& g, size_t planes) {
  const auto& bins = g.binIdx();
  size_t ns = bins.size();
  BinQuery q;
  q.cnt.assign(ST_BINS, 0);
  for (uint8_t b : bins) ++q.cnt[b];
  q.sp.kind = 0;
  q.sp.step = g.sampleStep();
  q.sp.w = g.guide().w;
  q.sp.hw = g.guide().size();
  q.sp.perPlane = ns;
  q.sp.count = ns * planes;
  q.sp.groupsPerPlane = ST_BINS;
  q.first.assign(planes * ST_BINS, -1);
  for (size_t k = 0; k < planes; ++k)
    for (int b = 0; b < ST_BINS; ++b) {
      if (int(q.cnt[b]) < ST_MIN_PIX) continue;
      q.first[k * ST_BINS + b] = int(q.qs.size());
      for (size_t r : medianRanks(q.cnt[b])) q.qs.push_back({int(k * ST_BINS + b), r});
    }
  return q;
}

std::vector<std::array<std::vector<double>, 2>> medMadGpu(const BinnedGuide& g,
                                                          const std::vector<const Plane*>& planes) {
  size_t K = planes.size();
  BinQuery q = binQuery(g, K);
  std::vector<float> v1 = gpu::rankSelect(planes, q.sp, g.binIdx(), q.qs, 0, {});
  std::vector<float> centers(K * ST_BINS, 0.f);
  for (size_t grp = 0; grp < K * ST_BINS; ++grp)
    if (q.first[grp] >= 0) centers[grp] = q.pick(v1, grp);
  std::vector<float> v2 = gpu::rankSelect(planes, q.sp, g.binIdx(), q.qs, 2, centers);
  std::vector<std::array<std::vector<double>, 2>> out(K);
  for (size_t k = 0; k < K; ++k) {
    std::vector<double> med(ST_BINS, NAN), mad(ST_BINS, NAN);
    for (int b = 0; b < ST_BINS; ++b) {
      size_t grp = k * ST_BINS + b;
      if (q.first[grp] < 0) continue;
      med[b] = centers[grp];
      mad[b] = MAD_TO_SIGMA * q.pick(v2, grp);
    }
    out[k] = {BinnedGuide::fillTable(med), BinnedGuide::fillTable(mad)};
  }
  return out;
}

// noiseScale 의 σ 표(cb.table(statLowSigma)) GPU 판(같은 값): 이어 붙인 차이 dy 의 표본 |v| 에서 구간마다 하위
// ST_LOW_Q% 순위 둘을 골라 percentileInPlace 와 같은 식으로 보간.
std::vector<double> lowSigmaGpu(const BinnedGuide& cb, const std::vector<Plane>& dy) {
  const auto& bins = cb.binIdx();
  std::vector<size_t> cnt(ST_BINS, 0);
  for (uint8_t b : bins) ++cnt[b];
  gpu::SampleSpec sp;
  sp.kind = 1;
  sp.step = cb.sampleStep();
  sp.hw = cb.guide().size();
  sp.count = bins.size();
  std::vector<std::pair<int, size_t>> qs;
  std::vector<int> first(ST_BINS, -1);
  for (int b = 0; b < ST_BINS; ++b) {
    size_t n = cnt[b];
    if (int(n) < ST_MIN_PIX) continue;
    size_t lo = size_t(std::floor((ST_LOW_Q / 100.0) * double(n - 1)));
    first[b] = int(qs.size());
    qs.push_back({b, std::min(lo, n - 1)});
    if (lo < n - 1) qs.push_back({b, lo + 1});
  }
  std::vector<const Plane*> pl;
  for (const Plane& d : dy) pl.push_back(&d);
  std::vector<float> v = gpu::rankSelect(pl, sp, bins, qs, 1, {});
  std::vector<double> got(ST_BINS, NAN);
  for (int b = 0; b < ST_BINS; ++b) {
    if (first[b] < 0) continue;
    size_t n = cnt[b], i = size_t(first[b]);
    double vi = (ST_LOW_Q / 100.0) * double(n - 1);
    size_t lo = size_t(std::floor(vi));
    double r = lo >= n - 1 ? double(v[i]) : lerpPercentile(v[i], v[i + 1], vi - double(lo));
    got[b] = float(r) / ST_LOW_Q_SCALE;
  }
  return BinnedGuide::fillTable(got);
}

Plane diff(const Plane& a, const Plane& b) { // a - b
  Plane d(a.h, a.w);
  parallelEach(d.size(), [&](size_t i) { d.v[i] = a.v[i] - b.v[i]; });
  return d;
}

// 움직임 없는 곳(still)의 색 차이 퍼짐(GPU 판): 합을 스레드마다 나눠(더하는 순서가 달라 CPU 판과 끝자리 다름)
static float stillSdSplit(const Plane& dc, const std::vector<unsigned char>& still, int t) {
  size_t hw = still.size();
  std::vector<double> ps(t, 0), p2(t, 0);
  std::vector<size_t> pm(t, 0);
  parallelFor(t, [&](int a, int b) { // 스레드마다 지역 변수로 더함(같은 캐시 줄 다투기 막음)
    for (int k = a; k < b; ++k) {
      double acc = 0;
      size_t cnt = 0;
      for (size_t i = hw * k / t, e = hw * (k + 1) / t; i < e; ++i)
        if (still[i]) acc += dc.v[i], ++cnt;
      ps[k] = acc, pm[k] = cnt;
    }
  });
  double sum = 0;
  size_t m = 0;
  for (int k = 0; k < t; ++k) sum += ps[k], m += pm[k];
  double mu = sum / double(m);
  parallelFor(t, [&](int a, int b) {
    for (int k = a; k < b; ++k) {
      double acc = 0;
      for (size_t i = hw * k / t, e = hw * (k + 1) / t; i < e; ++i)
        if (still[i]) acc += (dc.v[i] - mu) * (dc.v[i] - mu);
      p2[k] = acc;
    }
  });
  double s2 = 0;
  for (double v : p2) s2 += v;
  return float(std::sqrt(s2 / double(m)));
}

// 움직임 없는 곳(still)의 색 차이 퍼짐(CPU 판, 차례로 더함)
static float stillSd(const Plane& dc, const std::vector<unsigned char>& still) {
  double s = 0, s2 = 0;
  size_t m = 0;
  for (size_t i = 0; i < dc.size(); ++i)
    if (still[i]) {
      s += dc.v[i];
      ++m;
    }
  double mu = s / double(m);
  for (size_t i = 0; i < dc.size(); ++i)
    if (still[i]) s2 += (dc.v[i] - mu) * (dc.v[i] - mu);
  return float(std::sqrt(s2 / double(m)));
}

// sample(s) = 이어 붙인 차이(dy[f] 의 픽셀 p, cb.index(s) = f·hw + p) 표본, dy0·dcs = 첫 이웃 밝기·색 차이(전체).
// syOut 을 주면 guide 에 적용한 밝기 σ 지도도 돌려줌(noiseMapsApply 를 다시 안 하게).
NoiseScale noiseScale(const BinnedGuide& cb, const std::function<float(size_t)>& sample, const Plane& guide,
                      const Plane& dy0, const std::array<Plane, 2>& dcs, Plane* syOut) {
  VN_PROF("noiseScale");
  NoiseScale ns;
  ns.syT = cb.table(sample, statLowSigma);
  Plane sy = cb.apply(ns.syT, guide);
  size_t hw = sy.size();
  std::vector<unsigned char> still(hw);
  // 움직임 없는 곳의 σ 가운데 값: 가운데 값은 모으는 순서와 무관 → 스레드마다 모아 이어 붙임
  int t = std::max(1, threadCount());
  std::vector<std::vector<float>> parts(t);
  parallelFor(t, [&](int a, int b) {
    for (int k = a; k < b; ++k)
      for (size_t i = hw * k / t, e = hw * (k + 1) / t; i < e; ++i)
        if ((still[i] = std::fabs(dy0.v[i]) < 2.5f * sy.v[i])) parts[k].push_back(sy.v[i]);
  });
  std::vector<float> syStill;
  for (auto& p : parts) syStill.insert(syStill.end(), p.begin(), p.end());
  ns.base = float(std::max(double(syStill.empty() ? 0.0 : medianInPlace(syStill)), double(ST_SIGMA_FLOOR)));
  // 이웃이 전부 같은 장(σ 0)이면 움직임 없는 곳이 없음 → 색 비 0(바닥으로 눌림, NaN 막기 — lab/stack.py 와 같음)
  if (syStill.empty()) {
    if (syOut) *syOut = std::move(sy);
    return ns;
  }
  for (int c = 1; c < 3; ++c)
    ns.sd[c - 1] = gpu::enabled() ? stillSdSplit(dcs[c - 1], still, t) : stillSd(dcs[c - 1], still);
  if (syOut) *syOut = std::move(sy);
  return ns;
}

// 밝기 σ 지도 sy → 밝기·색 노이즈 지도.
Image noiseMapsOf(const NoiseScale& ns, Plane sy) {
  Image maps{std::move(sy), Plane(), Plane()};
  const Plane& syr = maps[0];
  for (int c = 1; c < 3; ++c) {
    float sd = ns.sd[c - 1], base = ns.base;
    maps[c] = mapGrid(syr, [&](float v) { return v * sd / base; });
  }
  return maps;
}

// 표 → guide(몇 줄이어도 됨) 픽셀마다 밝기·색 노이즈 지도.
Image noiseMapsApply(const NoiseScale& ns, const BinnedGuide& cb, const Plane& guide) {
  return noiseMapsOf(ns, cb.apply(ns.syT, guide));
}

Image noiseMapsFrom(const std::vector<Plane>& dy, const std::array<Plane, 2>& dcs, const Plane& guide) {
  VN_PROF("noiseMapsFrom");
  BinnedGuide cb = BinnedGuide::concat(guide, dy.size());
  size_t hw = guide.size();
  Plane sy;
  auto ns = noiseScale(
      cb,
      [&](size_t s) {
        size_t k = cb.index(s);
        return dy[k / hw].v[k % hw];
      },
      guide, dy[0], dcs, &sy);
  return noiseMapsOf(ns, std::move(sy));
}

Image noiseMaps(const Image& ref, const Frames& others, bool patch, const Plane& guide) {
  if (patch && gpu::enabled()) {
    std::vector<Plane> dy;
    std::array<Plane, 2> dcs;
    gpu::patchDiffs(ref, others, std::min<size_t>(ST_NOISE_NB, others.size()), dy, dcs);
    return noiseMapsFrom(dy, dcs, guide);
  }
  auto prep = [patch](Plane d) { return patch ? uniform(d, ST_SIMILAR_PATCH) : d; };
  size_t n = std::min<size_t>(ST_NOISE_NB, others.size());
  std::vector<Plane> dy;
  for (size_t k = 0; k < n; ++k) dy.push_back(prep(diff((*others[k])[0], ref[0])));
  std::array<Plane, 2> dcs{prep(diff((*others[0])[1], ref[1])), prep(diff((*others[0])[2], ref[2]))};
  return noiseMapsFrom(dy, dcs, guide);
}
// 한 장 노이즈 상한: 장 전체로 잰 표(p) + 밝기 luma(몇 줄이어도 됨, 흐림 반경 2).
Plane capFrom(const NoiseProfile& p, const Plane& luma) {
  return mapGrid(sigmaMap(p, 0, blur5(luma)), [](float v) { return v * ST_CAP_SPATIAL; });
}

} // namespace stack_detail

Plane backgroundGuide(const Image& ref, const Frames& others) {
  if (gpu::rankSelectSupported() && gpu::worthIt(ref[0].size())) { // GPU 판(같은 값), 결과는 GPU 에도 남김
    Plane g = gpu::backgroundGuide(ref, others);
    gpu::keep(g);
    return g;
  }
  size_t n = std::min<size_t>(ST_NOISE_NB, others.size());
  Plane med(ref[0].h, ref[0].w);
  parallelFor(med.h, [&](int a, int b) {
    size_t i0 = size_t(a) * med.w, i1 = size_t(b) * med.w;
    if (n == 4) { // 보통(5장): 가운데 값 비교망(7번, 분기 없음) — 정렬해 고르는 것과 같은 값
      const float *p0 = ref[0].v.data(), *p1 = (*others[0])[0].v.data(), *p2 = (*others[1])[0].v.data(),
                  *p3 = (*others[2])[0].v.data(), *p4 = (*others[3])[0].v.data();
      for (size_t i = i0; i < i1; ++i) med.v[i] = median5(p0[i], p1[i], p2[i], p3[i], p4[i]);
      return;
    }
    float v[5];
    for (size_t i = i0; i < i1; ++i) {
      v[0] = ref[0].v[i];
      for (size_t k = 0; k < n; ++k) v[k + 1] = (*others[k])[0].v[i];
      med.v[i] = medianSmall(v, int(n + 1));
    }
  });
  return blur5(med);
}

Plane spatialCap(const Image& ref) {
  NoiseProfile p;
  {
    VN_PROF("spatialCap.measure");
    p = measure(ref[0], ref[0], ST_LEVELS);
  }
  return capFrom(p, ref[0]);
}

void binnedStats(const Plane& values, const Plane& guide, Plane& med, Plane& sig) {
  BinnedGuide g = BinnedGuide::rows(guide);
  auto ms = g.mapMedMad(values);
  med = std::move(ms[0]);
  sig = std::move(ms[1]);
}

// GPU 판(similarPrepare 와 같은 길, 보간만 float): σ/√2 에 상한을 거는 것 = σ 에 √2 배 상한·바닥을 걸고 √2 로 나눈 것
static Image pixelNoiseGpu(const Image& ref, const Frames& others, const Plane& guide) {
  size_t n = std::min<size_t>(ST_NOISE_NB, others.size());
  std::vector<Plane> dy;
  for (size_t k = 0; k < n; ++k) dy.push_back(diff((*others[k])[0], ref[0]));
  std::array<Plane, 2> dcs{diff((*others[0])[1], ref[1]), diff((*others[0])[2], ref[2])};
  BinnedGuide cb = BinnedGuide::concat(guide, dy.size());
  std::vector<double> syT = lowSigmaGpu(cb, dy);
  NoiseProfile cp;
  {
    VN_PROF("spatialCap.measure");
    cp = measure(ref[0], ref[0], ST_LEVELS);
  }
  const float r2 = std::sqrt(2.f);
  Image sig =
      gpu::noiseSigma(guide, dy[0], dcs, ref[0], toFloats(cb.binCenters()), toFloats(syT), toFloats(centers(cp.edges)),
                      toFloats(cp.sigma[0]), ST_CAP_SPATIAL * r2, ST_SIGMA_FLOOR * r2);
  for (int c = 0; c < 3; ++c) parallelEach(sig[c].size(), [&](size_t i) { sig[c].v[i] /= r2; });
  gpu::forget(sig); // 제자리로 나눔 → CUDA 에 남은 나누기 전 사본을 다음 GPU 함수(강하게 화소 단계)가 빌려 쓰지 않게
  return sig;
}

// 두 장 차이로 잰 노이즈 지도 → 한 장 노이즈(÷√2, double 로)
static std::array<PlaneD, 3> halved(const Image& m) {
  std::array<PlaneD, 3> d;
  const double r2 = std::sqrt(2.0);
  for (int c = 0; c < 3; ++c) {
    d[c] = PlaneD(m[c].h, m[c].w);
    parallelEach(m[c].size(), [&](size_t i) { d[c].v[i] = double(m[c].v[i]) / r2; });
  }
  return d;
}

Image pixelNoise(const Image& ref, const Frames& others) {
  Plane guide = backgroundGuide(ref, others);
  if (gpu::rankSelectSupported() && gpu::worthIt(ref[0].size()) && !others.empty())
    return pixelNoiseGpu(ref, others, guide);
  Image m = noiseMaps(ref, others, false, guide);
  return capped(halved(m), ref);
}

Image patchNoise(const Image& ref, const Frames& others) {
  return capped(noiseMaps(ref, others, true, backgroundGuide(ref, others)), ref);
}

namespace stack_detail {

// statsPass 띠마다 모으는 재료: 기준 밝기·결 표본(sp), 첫 이웃 밝기·색 차이(전체 크기), 이웃 1.. 밝기 차이 표본
struct StatsAcc {
  const RowSource& src;
  int n, w;
  bool patch, detail;
  size_t hw, m4, rstep, cstep;
  StatsPass& sp;
  std::vector<std::vector<float>> dySamples;
  Plane dy0;
  std::array<Plane, 2> dcs;

  StatsAcc(const RowSource& src, int n, int h, int w, bool patch, bool detail, StatsPass& sp)
      : src(src),
        n(n),
        w(w),
        patch(patch),
        detail(detail),
        hw(size_t(h) * w),
        m4(std::min(ST_NOISE_NB, n)),
        rstep(BinnedGuide::rowStep(hw)),
        cstep(BinnedGuide::rowStep(hw * m4)),
        sp(sp),
        dySamples(m4),
        dy0(h, w),
        dcs{Plane(h, w), Plane(h, w)} {}

  void strip(const Image& ref, const Strip& st) {
    auto prep = [this](Plane d) { return patch ? uniform(d, ST_SIMILAR_PATCH) : d; };
    Image r = rowsOf(ref, st.lo, st.hi);
    std::vector<Image> o;
    // 결 표(detail)가 없으면 이웃 m4 장까지만 읽음 → 그 뒤 이웃은 옮기지 않음
    // 이웃 1.. 은 밝기만 씀(기준 밝기·밝기 차이 표본·결 재료) — 색은 이웃 0 만
    for (int k = 0; k < (detail ? n : int(m4)); ++k) o.push_back(src(k, st.lo, st.hi, k > 0));
    Frames op = ptrsOf(o);
    putRows(sp.guide, backgroundGuide(r, op), st);
    std::vector<Plane> gdy; // GPU 판: 조각 평균한 차이(밝기 이웃 m4 장 + 색 이웃 0)를 한 번에
    std::array<Plane, 2> gdc;
    bool onGpu = patch && gpu::worthIt(r[0].size());
    if (onGpu) gpu::patchDiffs(r, op, m4, gdy, gdc);
    for (size_t f = 0; f < m4; ++f) {
      Plane d = onGpu ? std::move(gdy[f]) : prep(diff(o[f][0], r[0]));
      if (f == 0)
        putRows(dy0, d, st);
      else
        addSamples(f, d, st);
    }
    for (int c = 1; c < 3; ++c) putRows(dcs[c - 1], onGpu ? gdc[c - 1] : prep(diff(o[0][c], r[c])), st);
    if (!detail) return;
    std::vector<Plane> ges;
    if (onGpu) ges = gpu::detailEnergy(r, op);
    for (int k = 0; k < n; ++k) {
      Plane e = onGpu ? std::move(ges[k]) : detailE(r, o[k]);
      for (int y = st.a; y < st.b; ++y)
        if (size_t(y) % rstep == 0) sp.eSamples[k].insert(sp.eSamples[k].end(), e.row(y - st.lo), e.row(y - st.lo) + w);
    }
  }

  // 이어 붙인 차이에서 cstep 마다 뽑는 표본 중 이웃 f·이 띠에 드는 것(픽셀 순서 = 표본 순서)
  void addSamples(size_t f, const Plane& d, const Strip& st) {
    size_t first = f * hw + size_t(st.a) * w, last = f * hw + size_t(st.b) * w;
    for (size_t k = (first + cstep - 1) / cstep * cstep; k < last; k += cstep) {
      size_t p = k - f * hw;
      dySamples[f].push_back(d.at(int(p / w) - st.lo, int(p % w)));
    }
  }

  NoiseScale scale() const {
    BinnedGuide cb = BinnedGuide::concat(sp.guide, m4);
    std::vector<size_t> firstS(m4);
    for (size_t f = 0; f < m4; ++f) {
      firstS[f] = (f * hw + cstep - 1) / cstep;
      if (f && dySamples[f].size() != (((f + 1) * hw + cstep - 1) / cstep) - firstS[f])
        throw std::logic_error(
            vn::tr("띠 처리: 노이즈 표본 수가 다릅니다", "Strip processing: noise sample count differs"));
    }
    return noiseScale(
        cb,
        [&](size_t s) {
          size_t k = cb.index(s), f = k / hw;
          return f == 0 ? dy0.v[k] : dySamples[f][s - firstS[f]];
        },
        sp.guide, dy0, dcs);
  }
};

StatsPass statsPass(const Image& ref, int n, const RowSource& src, const std::vector<Strip>& ss, bool patch,
                    bool detail) {
  int h = ref[0].h, w = ref[0].w;
  StatsPass sp;
  sp.guide = Plane(h, w);
  if (detail) sp.eSamples.resize(n);
  StatsAcc acc(src, n, h, w, patch, detail, sp);
  for (const Strip& st : ss) acc.strip(ref, st);
  sp.ns = acc.scale();
  return sp;
}

} // namespace stack_detail

RowsFn pixelNoiseRows(const Image& ref, int n, const RowSource& src, int stripRows) {
  struct State {
    StatsPass sp;
    NoiseProfile capP;
    std::optional<BinnedGuide> cb; // sp.guide 를 가리킴(State 안에서 안 옮김)
  };
  auto st = std::make_shared<State>();
  {
    VN_PROF("pixelNoiseRows.statsPass");
    st->sp = statsPass(ref, n, src, stripsOf(ref[0].h, stripRows), false, false);
  }
  st->capP = measure(ref[0], ref[0], ST_LEVELS);
  st->cb.emplace(BinnedGuide::concat(st->sp.guide, std::min(ST_NOISE_NB, n)));
  const Image* refp = &ref; // ref 는 돌려준 함수를 쓰는 동안 살아 있어야 함
  return [st, refp](int a, int b) {
    const Image& ref = *refp;
    int h = ref[0].h, lo = std::max(0, a - ST_STRIP_MARGIN), hi = std::min(h, b + ST_STRIP_MARGIN);
    Plane gs = rowsOf(st->sp.guide, lo, hi);
    Image m = noiseMapsApply(st->sp.ns, *st->cb, gs);
    Image full = cappedWith(halved(m), capFrom(st->capP, rowsOf(ref[0], lo, hi)));
    return Image{rowsOf(full[0], a - lo, b - lo), rowsOf(full[1], a - lo, b - lo), rowsOf(full[2], a - lo, b - lo)};
  };
}

} // namespace vn
