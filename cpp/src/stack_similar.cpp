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

Plane stack_detail::detailE(const Image& ref, const Image& other) {
  Plane d = diff(other[0], ref[0]);
  return uniform(mapGrid(d, [](float v) { return v * v; }), ST_DETAIL_PATCH);
}

static Plane detailFrom(const Plane& e, const Plane& med, const Plane& sig) {
  Plane out(e.h, e.w);
  parallelEach(e.size(), [&](size_t i) { out.v[i] = std::max(e.v[i] - med.v[i], 0.f) / std::max(sig.v[i], 1e-12f); });
  return out;
}

// 결 어긋남 표(가운데 값·퍼짐)를 노이즈만 있을 때 값(2σ², σ = 한 장 가장 고운 대역 × ST_PIXEL_FROM_FINEST)의
// ST_DETAIL_TOP 배로 누름 — 구간 대부분이 움직이면 움직임이 기준이 돼 무뎌지던 것 막음(lab/stack.py detail_pred).
// cp = 한 장 노이즈 상한 표(capProfile). 표만 바꾸므로 GPU 판도 같은 값.
static std::array<std::vector<double>, 2> detailTop(const std::array<std::vector<double>, 2>& ms,
                                                    const std::vector<double>& binCenters, const NoiseProfile& cp) {
  std::vector<double> pc = centers(cp.edges);
  const double sigOfMed = std::sqrt(2.0) / ST_DETAIL_PATCH;
  std::array<std::vector<double>, 2> out = ms;
  for (size_t b = 0; b < binCenters.size(); ++b) {
    double s = std::max(interp(binCenters[b], pc, cp.sigma[0]) * ST_PIXEL_FROM_FINEST, double(ST_SIGMA_FLOOR));
    double top = ST_DETAIL_TOP * 2 * s * s;
    out[0][b] = std::min(out[0][b], top);
    out[1][b] = std::min(out[1][b], top * sigOfMed);
  }
  return out;
}

static std::array<Plane, 2> detailMaps(const BinnedGuide& g, const Plane& e, const NoiseProfile& cp) {
  size_t hw = g.guide().size();
  auto t = detailTop(g.medMad([&](size_t s) { return e.v[g.index(s) % hw]; }), g.binCenters(), cp);
  return {g.apply(t[0], g.guide()), g.apply(t[1], g.guide())};
}

static Plane detailMismatchG(const Image& ref, const Image& other, const BinnedGuide& g, const NoiseProfile& cp) {
  Plane e = detailE(ref, other);
  auto ms = detailMaps(g, e, cp);
  return detailFrom(e, ms[0], ms[1]);
}

// e → 결 어긋남 z (장 전체 표로 정규화). 통째 처리는 그 자리에서 표를 만들고, 띠 처리는 1번째 훑기에서 만든 표를 씀.
using DetailFn = std::function<Plane(const Plane& e)>;

Plane detailMismatch(const Image& ref, const Image& other, const Plane& guide) {
  return detailMismatchG(ref, other, BinnedGuide::rows(guide), measure(ref[0], ref[0], ST_LEVELS));
}

Plane coarseMismatch(const Image& ref, const Image& other, const Image& psig, double allow) {
  Plane d = uniform(diff(other[0], ref[0]), ST_COARSE_SIZE);
  float a = float(allow);
  Plane out(d.h, d.w);
  parallelEach(d.size(), [&](size_t i) {
    float p = psig[0].v[i] * ST_COARSE_CAP;
    out.v[i] = std::fabs(d.v[i]) / std::max(std::sqrt(p * p + a * a), ST_SIGMA_FLOOR);
  });
  return out;
}

// 끊기 기준 z. 끔 = 안 닿는 큰 값(무한대는 Metal 빠른 수학에서 비교가 안 믿겨서 씀).
static double cutOf(double ghost, double strength) { return ghost > 0 ? ghost * strength : 1e30; }

// 고르게 다듬기 σ 배율 지도(lab/stack.py even_scale): pred = 구역 노이즈(가우스 1칸·늘림) × spread(√Σw²/Σw)
// ÷ 같은 밝기 구간 가운데 값, EV_MIN~top. cells 가 비면(장이 구역보다 작음·이웃 없음) 1.
static Plane evenScale(const PlaneD& cells, Plane pred, const Plane& guide, double top, size_t nOthers) {
  if (cells.size() == 0 || nOthers == 0) return Plane(pred.h, pred.w, 1.0f);
  VN_PROF("similar.evenScale");
  Plane q = zoomCells(gaussian(cells, 1.0, Edge::Nearest), pred.h, pred.w);
  parallelEach(pred.size(), [&](size_t i) { pred.v[i] *= q.v[i]; });
  BinnedGuide bins = BinnedGuide::rows(guide);
  Plane base = bins.apply(bins.table([&](size_t s) { return pred.v[bins.index(s)]; },
                                     [](std::vector<float>& v) { return double(medianInPlace(v)); }),
                          guide);
  float hi = float(top);
  parallelEach(pred.size(),
               [&](size_t i) { pred.v[i] = std::clamp(pred.v[i] / std::max(base.v[i], ST_SIGMA_FLOOR), EV_MIN, hi); });
  return pred;
}

static PlaneD noiseCellsGrid(const Image& ref) { return PlaneD(ref[0].h / EV_BLOCK, ref[0].w / EV_BLOCK); }

// 통째 구역 노이즈: GPU 판(같은 값, 이웃 밝기를 안 내려받음)이 되면 그것, 아니면 CPU
static PlaneD noiseCellsOf(const Image& ref, const Frames& others) {
  PlaneD cells = noiseCellsGrid(ref);
  std::vector<const Plane*> oy;
  for (const Image* o : others) oy.push_back(&(*o)[0]);
  size_t kth = size_t(double(others.size() * EV_BLOCK * EV_BLOCK) * ST_LOW_Q / 100); // even.cpp noiseCells 와 같음
  std::vector<float> got;
  if (!others.empty() && gpu::noiseCells(ref[0], oy, cells.h, cells.w, kth, got)) {
    const double scale = 1.0 / (double(ST_LOW_Q_SCALE) * std::sqrt(2.0));
    for (size_t i = 0; i < got.size(); ++i) cells.v[i] = got[i] * scale;
    return cells;
  }
  for (const Plane* y : oy) gpu::toHost(*y);
  noiseCells(cells, ref[0], oy, 0, 0, ref[0].h);
  return cells;
}

// 밝기 구간마다 표본(bins 의 행 표본) 값의 가운데 값 표 — GPU 순위 고르기(BinnedGuide::table(medianInPlace) 와 같은 값)
static std::vector<double> medianTableGpu(const BinnedGuide& g, const Plane& plane) {
  BinQuery q = binQuery(g, 1);
  std::vector<float> v = gpu::rankSelect({&plane}, q.sp, g.binIdx(), q.qs, 0, {});
  std::vector<double> got(ST_BINS, NAN);
  for (int b = 0; b < ST_BINS; ++b)
    if (q.first[b] >= 0) got[b] = q.pick(v, b);
  return BinnedGuide::fillTable(got);
}

// evenScale(통째)의 GPU 판(같은 값): den·den2·배율 지도를 GPU 에서 안 내림. 못 하면 빈 것.
static std::optional<Plane> evenScaleGpu(const PlaneD& cells, const Plane& den, const Plane& den2,
                                         const BinnedGuide& bins, double top, size_t nOthers) {
  if (cells.size() == 0 || nOthers == 0 || !gpu::rankSelectSupported()) return std::nullopt;
  VN_PROF("similar.evenScale");
  Plane pred, out;
  if (!gpu::evenPred(den, den2, gaussian(cells, 1.0, Edge::Nearest), pred)) return std::nullopt;
  std::vector<double> table = medianTableGpu(bins, pred);
  if (!gpu::evenFinish(pred, bins.guide(), bins.binCenters(), table, ST_SIGMA_FLOOR, EV_MIN, float(top), out))
    return std::nullopt;
  return out;
}

static std::vector<const Plane*> lumas(const Frames& others) {
  std::vector<const Plane*> y;
  for (const Image* o : others) y.push_back(&(*o)[0]);
  return y;
}

static Plane similarWeightsG(const Image& ref, const Image& other, const Image& psig, double strength, double ghost,
                             const DetailFn* detail, double allow) {
  int h = ref[0].h, w = ref[0].w;
  Image d;
  for (int c = 0; c < 3; ++c) d[c] = uniform(diff(other[c], ref[c]), ST_SIMILAR_PATCH);
  float a = float(allow);
  Plane z(h, w);
  parallelEach(z.size(), [&](size_t i) {
    float acc = 0;
    for (int c = 0; c < 3; ++c) {
      float s = psig[c].v[i];
      if (allow != 0) s = std::sqrt(s * s + a * a);
      float q = d[c].v[i] / s;
      acc = c == 0 ? q * q : acc + q * q;
    }
    z.v[i] = std::sqrt(acc / 3.0f);
  });
  if (detail) {
    Plane dm = (*detail)(detailE(ref, other));
    parallelEach(z.size(), [&](size_t i) { z.v[i] = std::max(z.v[i], dm.v[i]); });
  }
  Plane cm = coarseMismatch(ref, other, psig, allow);
  float t = float(strength), cut = float(cutOf(ghost, strength));
  Plane wt(h, w);
  parallelEach(z.size(), [&](size_t i) {
    float zz = std::max(z.v[i], cm.v[i]);
    float r = t / std::max(zz, 1e-6f);
    wt.v[i] = zz > cut ? 0.f : std::min(1.0f, r * r);
  });
  Plane g = gaussian(wt, ST_WEIGHT_BLUR);
  parallelEach(wt.size(), [&](size_t i) { wt.v[i] = std::min(wt.v[i], g.v[i]); });
  return wt;
}

Plane similarWeights(const Image& ref, const Image& other, const Image& psig, double strength, double ghost,
                     const Plane* guide, double allow) {
  if (!guide) return similarWeightsG(ref, other, psig, strength, ghost, nullptr, allow);
  BinnedGuide g = BinnedGuide::rows(*guide);
  NoiseProfile cp = measure(ref[0], ref[0], ST_LEVELS);
  DetailFn det = [&](const Plane& e) {
    auto ms = detailMaps(g, e, cp);
    return detailFrom(e, ms[0], ms[1]);
  };
  return similarWeightsG(ref, other, psig, strength, ghost, &det, allow);
}

struct SimilarCache::Entry {
  int age = 0;
  NoiseProfile cap; // 한 장 노이즈 상한 표
};

struct SimilarPrep {
  Plane guide;
  std::shared_ptr<BinnedGuide> rows; // guide 의 행 표본 구간(결 표·고르게 다듬기 표가 같이 씀)
  Image psig;
  std::vector<Plane> es;
  std::vector<gpu::DetailTable> tables;
  double strength = 0, cut = 0, allow = 0, even = 0;
  std::vector<double> fw;
  bool hasFw = false;
};

// 한 장 노이즈 상한 표. GPU 판 + 기억 칸이 있으면 이웃 수(n)별로 ST_STATS_EVERY 장마다만 다시 잼.
static NoiseProfile capProfile(const Plane& luma, size_t n, SimilarCache* cache) {
  std::shared_ptr<SimilarCache::Entry> ce;
  if (cache && gpu::enabled()) {
    auto& slot = cache->byCount[n];
    if (!slot) slot = std::make_shared<SimilarCache::Entry>();
    ce = slot;
    if (ce->age++ % ST_STATS_EVERY != 0) return ce->cap;
  }
  VN_PROF("spatialCap.measure");
  NoiseProfile p = measure(luma, luma, ST_LEVELS);
  if (ce) ce->cap = p;
  return p;
}

// 결 어긋남 표(구간 가운데·퍼짐)의 GPU 판(float)
static gpu::DetailTable detailTable(const BinnedGuide& bins, const std::vector<double>& med,
                                    const std::vector<double>& sig) {
  gpu::DetailTable t;
  t.xp = toFloats(bins.binCenters());
  t.med = toFloats(med);
  t.sig = toFloats(sig);
  return t;
}

// 결 어긋남 재료(이웃마다)를 다른 스레드(자기 GPU 큐)에서 먼저 보내 둠. ref·others 는 get() 까지 살아 있어야 함
static std::future<std::vector<Plane>> detailEnergyAsync(const Image& ref, const Frames& others, bool statsGpu) {
  return std::async(std::launch::async, [&ref, &others, statsGpu] {
    std::optional<gpu::DeviceOnly> dev;
    if (statsGpu) dev.emplace();
    std::vector<Plane> es = gpu::detailEnergy(ref, others);
    for (const Plane& e : es) gpu::keep(e); // 섞기(마무리)에서 다시 씀
    return es;
  });
}

// 기준 밝기(p.guide)·노이즈 σ 지도(p.psig) → 한 장 노이즈 상한 표. 노이즈 재료는 다른 스레드(자기 GPU 큐)에서 먼저
// 보내 두고, 그동안 CPU 는 기준 밝기를 만듦.
static NoiseProfile prepareNoise(SimilarPrep& p, const Image& ref, const Frames& others, bool statsGpu,
                                 SimilarCache* cache) {
  std::vector<Plane> dy;
  std::array<Plane, 2> dcs;
  auto pdF = std::async(std::launch::async, [&] {
    std::optional<gpu::DeviceOnly> dev;
    if (statsGpu) dev.emplace();
    gpu::patchDiffs(ref, others, std::min<size_t>(ST_NOISE_NB, others.size()), dy,
                    dcs); // noiseMaps(patch) 의 GPU 판과 같음
    if (statsGpu) {
      for (const Plane& d : dy) gpu::keep(d);
      gpu::keep(dcs[0]);
      gpu::keep(dcs[1]);
    }
  });
  NoiseProfile cp; // 한 장 노이즈 상한 표(노이즈 지도 상한·결 표 상한이 같이 씀)
  VN_PROF("similar.guide+noiseMaps");
  {
    VN_PROF("similar.guide");
    p.guide = backgroundGuide(ref, others);
  }
  if (statsGpu) {
    VN_PROF("similar.noiseSigmaGpu");
    pdF.get();
    BinnedGuide cb = BinnedGuide::concat(p.guide, dy.size());
    std::vector<double> syT = lowSigmaGpu(cb, dy);
    cp = capProfile(ref[0], others.size(), cache);
    gpu::DeviceOnly dev; // σ 지도는 섞기(GPU)만 씀
    p.psig = gpu::noiseSigma(p.guide, dy[0], dcs, ref[0], toFloats(cb.binCenters()), toFloats(syT),
                             toFloats(centers(cp.edges)), toFloats(cp.sigma[0]), ST_CAP_SPATIAL, ST_SIGMA_FLOOR);
  } else {
    Image nm;
    {
      VN_PROF("similar.noiseMaps");
      pdF.get();
      nm = noiseMapsFrom(dy, dcs, p.guide);
    }
    VN_PROF("similar.capped");
    cp = capProfile(ref[0], others.size(), cache);
    p.psig = cappedWith(nm, capFrom(cp, ref[0]));
  }
  return cp;
}

// 이웃마다 결 어긋남 표(p.tables). 메모리 아끼기면 이웃마다 결 재료를 그때 만들어 표만 남기고 놓음(섞기가 다시 만듦)
static void prepareTables(SimilarPrep& p, const Image& ref, const Frames& others, const NoiseProfile& cp, bool statsGpu,
                          bool lowMem) {
  VN_PROF("similar.gpuTables");
  p.tables.resize(others.size());
  p.rows = std::make_shared<BinnedGuide>(BinnedGuide::rows(p.guide));
  const BinnedGuide& bins = *p.rows;
  std::vector<std::array<std::vector<double>, 2>> gms;
  if (statsGpu && !others.empty() && !lowMem) { // 순위 고르기를 GPU 에서(같은 값, 결 재료를 안 내려받음)
    std::vector<const Plane*> ep;
    for (const Plane& e : p.es) ep.push_back(&e);
    gms = medMadGpu(bins, ep);
  }
  for (size_t k = 0; k < others.size(); ++k) {
    std::vector<Plane> one; // 메모리 아끼기: 이 이웃의 결 재료만(무리별 표는 평면마다 따로라 값 같음)
    if (lowMem) {
      std::optional<gpu::DeviceOnly> dev;
      if (statsGpu) dev.emplace();
      one = gpu::detailEnergy(ref, {others[k]});
    }
    const Plane& ek = lowMem ? one[0] : p.es[k];
    auto sample = [&](size_t s) { return ek.v[bins.index(s)]; };
    std::array<std::vector<double>, 2> ms;
    if (lowMem && statsGpu)
      ms = medMadGpu(bins, {&ek})[0];
    else if (lowMem)
      ms = bins.medMad(sample);
    else
      ms = gms.empty() ? bins.medMad(sample) : gms[k];
    ms = detailTop(ms, bins.binCenters(), cp);
    p.tables[k] = detailTable(bins, ms[0], ms[1]);
  }
}

// GPU 판 준비: 결 어긋남 재료만 GPU 에서 받아 표(구간 가운데 값·퍼짐)는 CPU.
std::shared_ptr<SimilarPrep> similarPrepare(const Image& ref, const Frames& others, double strength, double ghost,
                                            const std::vector<double>* fw, double allow, SimilarCache* cache,
                                            double even, bool lowMem) {
  auto p = std::make_shared<SimilarPrep>();
  bool statsGpu = gpu::rankSelectSupported(); // 노이즈 표·지도·상한도 GPU 에서 — 그러면 재료를 CPU 가 안 읽음
  // 메모리 아끼기면 결 재료는 노이즈 재료를 놓은 뒤 이웃마다 하나씩(prepareTables)
  std::future<std::vector<Plane>> esF;
  if (!lowMem) esF = detailEnergyAsync(ref, others, statsGpu);
  NoiseProfile cp = prepareNoise(*p, ref, others, statsGpu, cache);
  if (!lowMem) p->es = esF.get();
  prepareTables(*p, ref, others, cp, statsGpu, lowMem);
  p->strength = strength;
  p->cut = cutOf(ghost, strength);
  p->allow = allow;
  p->even = even;
  if (fw) p->fw = *fw;
  p->hasFw = fw != nullptr;
  return p;
}

// GPU 판 마무리: 무게·더하기.
SimilarResult similarFinish(const Image& ref, const Frames& others, const SimilarPrep& p, bool wantDen) {
  VN_PROF("similar.finish");
  SimilarResult r;
  Plane den, den2;
  gpu::similarAccumulate(ref, others, p.psig, p.guide, p.es, p.tables, p.strength, p.cut, p.allow,
                         p.hasFw ? &p.fw : nullptr, r.out, den, p.even > 0 ? &den2 : nullptr);
  gpu::keep(r.out); // 다듬기·노이즈 재기가 다시 씀
  if (wantDen) {
    gpu::toHost(den);
    r.den = PlaneD(den.h, den.w, uninit);
    parallelEach(den.size(), [&](size_t i) { r.den.v[i] = den.v[i]; });
  }
  if (p.even > 0) {
    PlaneD cells = noiseCellsOf(ref, others);
    if (auto sc = evenScaleGpu(cells, den, den2, *p.rows, p.even, others.size())) {
      r.scale = std::move(*sc);
    } else {
      gpu::toHost(den);
      gpu::toHost(den2);
      parallelEach(den.size(), [&](size_t i) { den2.v[i] = std::sqrt(den2.v[i]) / den.v[i]; });
      r.scale = evenScale(cells, std::move(den2), p.guide, p.even, others.size());
    }
  }
  return r;
}

// 무게 평균 쌓기(CPU 판): num = ref + Σ w·이웃, den = 1 + Σ w, den2 = 1 + Σ w²(고르게 다듬기 때만)
struct WeightedSum {
  std::array<PlaneD, 3> num;
  PlaneD den, den2;
  WeightedSum(const Image& ref, bool even) {
    int h = ref[0].h, w = ref[0].w;
    for (int c = 0; c < 3; ++c) {
      num[c] = PlaneD(h, w, uninit);
      parallelEach(num[c].size(), [&](size_t i) { num[c].v[i] = ref[c].v[i]; });
    }
    den = PlaneD(h, w, 1.0);
    den2 = PlaneD(even ? h : 0, w, 1.0);
  }
  void add(const Plane& wt, const Image& o) {
    for (int c = 0; c < 3; ++c) parallelEach(wt.size(), [&](size_t i) { num[c].v[i] += double(wt.v[i] * o[c].v[i]); });
    parallelEach(wt.size(), [&](size_t i) { den.v[i] += wt.v[i]; });
    if (!den2.v.empty()) parallelEach(wt.size(), [&](size_t i) { den2.v[i] += wt.v[i] * wt.v[i]; });
  }
  Plane mean(int c) const {
    Plane o(den.h, den.w, uninit);
    parallelEach(den.size(), [&](size_t i) { o.v[i] = float(num[c].v[i] / den.v[i]); });
    return o;
  }
  Plane spread() const { // 고르게 다듬기: √Σw²/Σw
    Plane o(den.h, den.w, uninit);
    parallelEach(o.size(), [&](size_t i) { o.v[i] = float(std::sqrt(den2.v[i]) / den.v[i]); });
    return o;
  }
};

SimilarResult similar(const Image& ref, const Frames& others, double strength, double ghost,
                      const std::vector<double>* fw, double allow, SimilarCache* cache, double even) {
  if (gpu::enabled())
    return similarFinish(ref, others, *similarPrepare(ref, others, strength, ghost, fw, allow, cache, even));
  Plane guide;
  Image psig;
  NoiseProfile cp;
  {
    VN_PROF("similar.guide+noiseMaps");
    {
      VN_PROF("similar.guide");
      guide = backgroundGuide(ref, others);
    }
    Image nm;
    {
      VN_PROF("similar.noiseMaps");
      nm = noiseMaps(ref, others, true, guide);
    }
    VN_PROF("similar.capped");
    cp = capProfile(ref[0], others.size(), cache);
    psig = cappedWith(nm, capFrom(cp, ref[0]));
  }
  BinnedGuide bins = BinnedGuide::rows(guide);
  int h = ref[0].h;
  WeightedSum sum(ref, even > 0);
  DetailFn det = [&](const Plane& e) {
    auto ms = detailMaps(bins, e, cp);
    return detailFrom(e, ms[0], ms[1]);
  };
  for (size_t k = 0; k < others.size(); ++k) {
    Plane wt;
    {
      VN_PROF("similar.weights");
      wt = similarWeightsG(ref, *others[k], psig, strength, ghost, &det, allow);
    }
    VN_PROF("similar.accumulate");
    if (fw) wt = mapGrid(wt, [f = float((*fw)[k])](float v) { return v * f; });
    sum.add(wt, *others[k]);
  }
  SimilarResult r{{sum.mean(0), sum.mean(1), sum.mean(2)}, {}, {}};
  if (even > 0) {
    PlaneD cells = noiseCellsGrid(ref);
    noiseCells(cells, ref[0], lumas(others), 0, 0, h);
    r.scale = evenScale(cells, sum.spread(), guide, even, others.size());
  }
  r.den = std::move(sum.den);
  return r;
}

// similarStrips 의 띠마다 같은 재료(장 전체 표)와 채울 결과
struct StripMix {
  int n;
  const RowSource& src;
  const BinnedGuide& bins;
  const std::vector<std::vector<double>>& medT; // 이웃마다 결 어긋남 표(구간 가운데 값)
  const std::vector<std::vector<double>>& sigT; // 이웃마다 결 어긋남 표(퍼짐)
  double strength, ghost;
  const std::vector<double>* fw;
  bool wantEven, keepBlend;
  SimilarResult& res;
  Plane& spread; // 고르게 다듬기: √Σw²/Σw
  PlaneD& cells; // 고르게 다듬기: 구역 노이즈
};

// 장 전체 결 어긋남 표본 → 이웃마다 표(표본은 놓음)
static void detailTables(std::vector<std::vector<float>>& eSamples, const BinnedGuide& bins, const NoiseProfile& capP,
                         std::vector<std::vector<double>>& medT, std::vector<std::vector<double>>& sigT) {
  for (size_t k = 0; k < eSamples.size(); ++k) {
    if (eSamples[k].size() != bins.samples())
      throw std::logic_error(
          vn::tr("띠 처리: 결 어긋남 표본 수가 다릅니다", "Strip processing: texture mismatch sample count differs"));
    auto ms = detailTop(bins.medMad([&](size_t s) { return eSamples[k][s]; }), bins.binCenters(), capP);
    medT[k] = std::move(ms[0]);
    sigT[k] = std::move(ms[1]);
    std::vector<float>().swap(eSamples[k]);
  }
}

// GPU 판 띠 하나: 이 띠의 이웃을 다 받아 무게·더하기 한 번에
static void mixStripGpu(const StripMix& m, const Strip& st, const Image& r, const Plane& gs, const Image& ps) {
  std::vector<Image> o;
  for (int k = 0; k < m.n; ++k) o.push_back(m.src(k, st.lo, st.hi));
  Frames op = ptrsOf(o);
  std::vector<Plane> es = gpu::detailEnergy(r, op);
  std::vector<gpu::DetailTable> tables(m.n);
  for (int k = 0; k < m.n; ++k) tables[k] = detailTable(m.bins, m.medT[k], m.sigT[k]);
  Image part;
  Plane pden, pden2;
  gpu::similarAccumulate(r, op, ps, gs, es, tables, m.strength, cutOf(m.ghost, m.strength), 0.0, m.fw, part, pden,
                         m.wantEven ? &pden2 : nullptr);
  for (int c = 0; c < 3; ++c) putRows(m.res.out[c], part[c], st);
  if (m.wantEven) {
    noiseCells(m.cells, r[0], lumas(op), st.lo, st.a, st.b);
    parallelEach(pden.size(), [&](size_t i) { pden2.v[i] = std::sqrt(pden2.v[i]) / pden.v[i]; });
    putRows(m.spread, pden2, st);
  }
  if (m.keepBlend) {
    PlaneD dd(pden.h, pden.w);
    parallelEach(pden.size(), [&](size_t i) { dd.v[i] = pden.v[i]; });
    putRows(m.res.den, dd, st);
  }
}

// CPU 판 띠 하나: 이웃마다 무게를 만들어 차례로 더함
static void mixStripCpu(const StripMix& m, const Strip& st, const Image& r, const Plane& gs, const Image& ps) {
  WeightedSum sum(r, m.wantEven);
  std::vector<Plane> oys; // 고르게 다듬기: 이웃 밝기 줄(구역 노이즈)
  for (int k = 0; k < m.n; ++k) {
    Image o = m.src(k, st.lo, st.hi);
    DetailFn det = [&](const Plane& e) {
      return detailFrom(e, m.bins.apply(m.medT[k], gs), m.bins.apply(m.sigT[k], gs));
    };
    Plane wt;
    {
      VN_PROF("similarStrips.weights");
      wt = similarWeightsG(r, o, ps, m.strength, m.ghost, &det, 0.0);
    }
    if (m.fw) wt = mapGrid(wt, [f = float((*m.fw)[k])](float v) { return v * f; });
    sum.add(wt, o);
    if (m.wantEven) oys.push_back(std::move(o[0]));
  }
  if (m.wantEven) {
    std::vector<const Plane*> oy;
    for (const Plane& p : oys) oy.push_back(&p);
    noiseCells(m.cells, r[0], oy, st.lo, st.a, st.b);
    putRows(m.spread, sum.spread(), st);
  }
  for (int c = 0; c < 3; ++c) putRows(m.res.out[c], sum.mean(c), st);
  if (m.keepBlend) putRows(m.res.den, sum.den, st);
}

// similar 와 같은 계산을 띠마다: 이웃을 통째로 들고 있지 않고 src(k, 줄 범위)로 그때그때 만듦.
// 장 전체 통계(노이즈 표·색 비율·결 어긋남 표)가 있어서 두 번 훑음 — 1번째는 통계 재료만(statsPass), 2번째에 섞기.
// 노이즈 지도·상한도 띠마다 표에서 만듦.
SimilarResult similarStrips(const Image& ref, int n, const RowSource& src, int stripRows, double strength, double ghost,
                            const std::vector<double>* fw, bool keepBlend, SimilarCache* cache, double even) {
  int h = ref[0].h, w = ref[0].w;
  size_t m4 = std::min(ST_NOISE_NB, n);
  auto ss = stripsOf(h, stripRows);
  NoiseProfile capP = capProfile(ref[0], size_t(n), cache);
  StatsPass sp;
  {
    VN_PROF("similarStrips.statsPass");
    sp = statsPass(ref, n, src, ss, true, true);
  }
  const Plane& guide = sp.guide;
  BinnedGuide cb = BinnedGuide::concat(guide, m4), bins = BinnedGuide::rows(guide);
  std::vector<std::vector<double>> medT(n), sigT(n);
  detailTables(sp.eSamples, bins, capP, medT, sigT);
  SimilarResult res{{Plane(h, w), Plane(h, w), Plane(h, w)}, keepBlend ? PlaneD(h, w) : PlaneD(), {}};
  bool wantEven = even > 0;
  Plane spread(wantEven ? h : 0, w, uninit);
  PlaneD cells = wantEven ? noiseCellsGrid(ref) : PlaneD();
  StripMix m{n, src, bins, medT, sigT, strength, ghost, fw, wantEven, keepBlend, res, spread, cells};
  for (const Strip& st : ss) {
    Image r = rowsOf(ref, st.lo, st.hi);
    Plane gs = rowsOf(guide, st.lo, st.hi);
    Image ps = cappedWith(noiseMapsApply(sp.ns, cb, gs), capFrom(capP, r[0]));
    if (gpu::worthIt(r[0].size())) // GPU 판: 띠 이웃을 한 번에(CPU 판은 이웃마다)
      mixStripGpu(m, st, r, gs, ps);
    else
      mixStripCpu(m, st, r, gs, ps);
  }
  if (wantEven) res.scale = evenScale(cells, std::move(spread), guide, even, size_t(n));
  return res;
}

} // namespace vn
