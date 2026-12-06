// stack_*.cpp 끼리만 쓰는 도우미(밖에서 쓰지 말 것): 밝기 구간 표, 노이즈 지도 재료, 띠 처리 틀.
#pragma once

#include <array>
#include <functional>
#include <vector>

#include "gpu/gpu.h"
#include "lang.h"
#include "noise_profile.h"
#include "parallel.h"
#include "stack.h"
#include "stats.h"

namespace vn::stack_detail {

using StatFn = std::function<double(std::vector<float>&)>;

// stack._binned 의 앞부분(솎기 → 밝기 분위수 25경계 → 표본마다 구간)을 한 번만: 같은 guide·솎기로 여러 지도를 만들 때
// 재사용.
class BinnedGuide {
 public:
  // 2차원 배열 values[::step] = 행 솎기 (values 크기 = guide 크기)
  static BinnedGuide rows(const Plane& guide) {
    BinnedGuide g(guide);
    size_t step = rowStep(guide.size());
    g.step_ = step;
    g.rows_ = true;
    for (size_t y = 0; y < size_t(guide.h); y += step)
      for (int x = 0; x < guide.w; ++x) g.idx_.push_back(y * guide.w + x);
    g.finish();
    return g;
  }
  // n 장을 1차원으로 이어 붙인 것(장 순서, 행 우선)의 요소 솎기 — 밝기는 guide 를 장마다 되풀이
  static BinnedGuide concat(const Plane& guide, size_t n) {
    BinnedGuide g(guide);
    size_t total = guide.size() * n, step = std::max<size_t>(1, total / ST_STAT_SAMPLES);
    g.step_ = step;
    for (size_t k = 0; k < total; k += step) g.idx_.push_back(k);
    g.finish();
    return g;
  }
  static size_t rowStep(size_t size) { return std::max<size_t>(1, size / ST_STAT_SAMPLES); }
  // GPU 순위 고르기용: 표본 구간 번호, 표본 간격(rows = 줄 간격, concat = 이어 붙인 간격), 표본 모양
  const std::vector<uint8_t>& binIdx() const { return bin_; }
  size_t sampleStep() const { return step_; }
  bool isRows() const { return rows_; }
  const Plane& guide() const { return *guide_; }
  size_t samples() const { return idx_.size(); }
  const std::vector<double>& binCenters() const { return centers_; }
  size_t index(size_t s) const { return idx_[s]; }
  // 표본 s(idx_ 순서) 값 → 밝기 구간마다 stat 한 표(빈 구간은 이웃에서 채움).
  std::vector<double> table(const std::function<float(size_t)>& sample, const StatFn& stat) const {
    return tables(sample, {stat})[0];
  }
  // 표본을 밝기 구간별로 모음. 통계는 구간 안 순서와 무관 → 스레드마다 나눠 모음.
  std::vector<std::vector<float>> groups(const std::function<float(size_t)>& sample) const {
    int t = std::max(1, std::min(threadCount(), 16));
    size_t ns = idx_.size();
    std::vector<std::vector<std::vector<float>>> part(t, std::vector<std::vector<float>>(ST_BINS));
    parallelFor(t, [&](int a, int b) {
      for (int k = a; k < b; ++k)
        for (size_t s = ns * k / t, e = ns * (k + 1) / t; s < e; ++s) part[k][bin_[s]].push_back(sample(s));
    });
    std::vector<std::vector<float>> groups(ST_BINS);
    for (int b = 0; b < ST_BINS; ++b)
      for (int k = 0; k < t; ++k) groups[b].insert(groups[b].end(), part[k][b].begin(), part[k][b].end());
    return groups;
  }
  // 가운데 값 표 + 퍼짐(MAD) 표: 가운데 값을 한 번만 구함(가운데 값 → |x − 가운데| 의 가운데 × 1.4826, 따로 구하던 때와
  // 같은 값).
  std::array<std::vector<double>, 2> medMad(const std::function<float(size_t)>& sample) const {
    auto groups = this->groups(sample);
    std::vector<double> med(ST_BINS, NAN), mad(ST_BINS, NAN);
    parallelFor(ST_BINS, [&](int a, int b) {
      for (int k = a; k < b; ++k) {
        auto& v = groups[k];
        if (int(v.size()) < ST_MIN_PIX) continue;
        float m = medianInPlace(v);
        med[k] = m;
        for (auto& x : v) x = std::fabs(x - m);
        mad[k] = MAD_TO_SIGMA * medianInPlace(v);
      }
    });
    return {fillTable(med), fillTable(mad)};
  }
  std::array<Plane, 2> mapMedMad(const Plane& values) const {
    size_t hw = guide_->size();
    auto t = medMad([&](size_t s) { return values.v[idx_[s] % hw]; });
    return {apply(t[0], *guide_), apply(t[1], *guide_)};
  }
  // 같은 표본으로 stat 여러 개(구간 나누기는 한 번).
  std::vector<std::vector<double>> tables(const std::function<float(size_t)>& sample,
                                          const std::vector<StatFn>& stats) const {
    auto groups = this->groups(sample);
    std::vector<std::vector<double>> out;
    for (size_t si = 0; si < stats.size(); ++si) {
      std::vector<double> got(ST_BINS, NAN);
      parallelFor(ST_BINS, [&](int a, int b) {
        for (int k = a; k < b; ++k) {
          if (int(groups[k].size()) < ST_MIN_PIX) continue;
          if (si + 1 == stats.size())
            got[k] = stats[si](groups[k]); // 통계가 값을 바꾸므로 마지막만 제자리
          else {
            std::vector<float> g = groups[k];
            got[k] = stats[si](g);
          }
        }
      });
      out.push_back(fillTable(got));
    }
    return out;
  }
  static std::vector<double> fillTable(const std::vector<double>& got) {
    std::vector<double> xp, fp;
    for (int k = 0; k < ST_BINS; ++k)
      if (!std::isnan(got[k])) {
        xp.push_back(k);
        fp.push_back(got[k]);
      }
    if (xp.empty())
      throw std::invalid_argument(vn::tr("노이즈를 잴 픽셀이 모자랍니다", "Not enough pixels to measure noise"));
    std::vector<double> filled(ST_BINS);
    for (int k = 0; k < ST_BINS; ++k) filled[k] = interp(k, xp, fp);
    return filled;
  }
  // 표 → 밝기 g(guide 의 몇 줄이어도 됨) 픽셀마다 값.
  Plane apply(const std::vector<double>& filled, const Plane& g) const {
    FastInterp f(centers_, filled);
    Plane out(g.h, g.w, uninit);
    parallelFor(g.h, [&](int a, int b) {
      for (size_t i = size_t(a) * g.w; i < size_t(b) * g.w; ++i) out.v[i] = float(f(g.v[i]));
    });
    return out;
  }

 private:
  explicit BinnedGuide(const Plane& guide) : guide_(&guide) {}
  void finish() {
    size_t hw = guide_->size();
    std::vector<float> gds(idx_.size());
    parallelEach(idx_.size(), [&](size_t s) { gds[s] = guide_->v[idx_[s] % hw]; });
    std::vector<float> work = gds;
    std::vector<double> qs;
    for (int i = 0; i <= ST_BINS; ++i) qs.push_back(0.5 + i * (99.0 / ST_BINS));
    std::vector<double> edges = percentiles(work, qs);
    bin_.resize(idx_.size());
    parallelEach(idx_.size(),
                 [&](size_t s) { bin_[s] = uint8_t(std::clamp(binIndex(gds[s], edges), 0, ST_BINS - 1)); });
    centers_ = centers(edges);
  }
  const Plane* guide_;
  size_t step_ = 1;
  bool rows_ = false;
  std::vector<size_t> idx_;
  std::vector<uint8_t> bin_;
  std::vector<double> centers_;
};

double statLowSigma(std::vector<float>& v);
// 가운데 값 순위(짝수면 두 개): medianInPlace 와 같은 규칙
std::vector<size_t> medianRanks(size_t n);
// 밝기 구간 가운데 값의 GPU 순위 질의: 평면 K장 × 구간(표본 ST_MIN_PIX 이상)마다 가운데 순위(짝수면 둘)
struct BinQuery {
  gpu::SampleSpec sp;
  std::vector<size_t> cnt;                // 구간마다 표본 수
  std::vector<std::pair<int, size_t>> qs; // (평면·ST_BINS + 구간, 순위)
  std::vector<int> first;                 // 무리마다 qs 첫 칸(-1 = 표본 모자람)
  // rankSelect 결과 v 에서 무리 grp 의 가운데 값: float 끼리 평균(medianInPlace 와 같게)
  float pick(const std::vector<float>& v, size_t grp) const {
    size_t i = size_t(first[grp]);
    return cnt[grp % ST_BINS] % 2 ? v[i] : (v[i] + v[i + 1]) / 2.0f;
  }
};
BinQuery binQuery(const BinnedGuide& g, size_t planes);
std::vector<std::array<std::vector<double>, 2>> medMadGpu(const BinnedGuide& g,
                                                          const std::vector<const Plane*>& planes);
std::vector<double> lowSigmaGpu(const BinnedGuide& cb, const std::vector<Plane>& dy);
Plane diff(const Plane& a, const Plane& b); // a - b
inline std::vector<float> toFloats(const std::vector<double>& v) { return std::vector<float>(v.begin(), v.end()); }

// 노이즈 지도의 장 전체 통계: 밝기 구간마다 σ 표(이웃 4장까지 차이의 표본) + 색 비율(움직임 없는 곳의 색 차이 퍼짐 / σ
// 가운데 값).
struct NoiseScale {
  std::vector<double> syT;
  float sd[2] = {0, 0}, base = 0;
};

NoiseScale noiseScale(const BinnedGuide& cb, const std::function<float(size_t)>& sample, const Plane& guide,
                      const Plane& dy0, const std::array<Plane, 2>& dcs, Plane* syOut = nullptr);
Image noiseMapsOf(const NoiseScale& ns, Plane sy);
Image noiseMapsApply(const NoiseScale& ns, const BinnedGuide& cb, const Plane& guide);
Image noiseMapsFrom(const std::vector<Plane>& dy, const std::array<Plane, 2>& dcs, const Plane& guide);
Image noiseMaps(const Image& ref, const Frames& others, bool patch, const Plane& guide);

template <class T>
Image cappedWith(const std::array<Grid<T>, 3>& sig, const Plane& cap) {
  Image out{Plane(cap.h, cap.w), Plane(cap.h, cap.w), Plane(cap.h, cap.w)};
  parallelEach(cap.size(), [&](size_t i) {
    T scale = std::min(T(1), T(cap.v[i]) / std::max(sig[0].v[i], T(ST_SIGMA_FLOOR)));
    for (int c = 0; c < 3; ++c) out[c].v[i] = float(std::max(sig[c].v[i] * scale, T(ST_SIGMA_FLOOR)));
  });
  return out;
}

template <class T>
Image capped(const std::array<Grid<T>, 3>& sig, const Image& ref) {
  return cappedWith(sig, spatialCap(ref));
}

Plane capFrom(const NoiseProfile& p, const Plane& luma);
// 결 에너지(지금 장과 이웃 한 장)
Plane detailE(const Image& ref, const Image& other);

template <class T>
void putRows(Grid<T>& dst, const Grid<T>& src, const Strip& st) {
  std::copy(src.row(st.a - st.lo), src.row(st.b - st.lo), dst.row(st.a));
}

// 띠 처리 1번째 훑기: 장 전체 통계 재료(전체 크기로 남기는 건 밝기 기준·첫 이웃 차이 3장, 나머지는 표본만).
// patch = 조각 평균한 차이(섬세하게 = patchNoise), 아니면 점 차이(pixelNoise). detail = 결 어긋남 표본도(섬세하게).
struct StatsPass {
  Plane guide;
  NoiseScale ns;
  std::vector<std::vector<float>> eSamples;
};
StatsPass statsPass(const Image& ref, int n, const RowSource& src, const std::vector<Strip>& ss, bool patch,
                    bool detail);

// 띠마다 지금 장 + 이웃 n 장(src)을 f(all, 띠)에 넘겨 장 하나로 이어 붙임
template <class F>
Image perStrip(const Image& ref, int n, const RowSource& src, int stripRows, F f) {
  int h = ref[0].h, w = ref[0].w;
  Image out{Plane(h, w), Plane(h, w), Plane(h, w)};
  for (const Strip& st : stripsOf(h, stripRows)) {
    Image r = rowsOf(ref, st.a, st.b);
    std::vector<Image> o;
    for (int k = 0; k < n; ++k) o.push_back(src(k, st.a, st.b));
    Frames all{&r};
    for (auto& im : o) all.push_back(&im);
    Image part = f(all, st);
    for (int c = 0; c < 3; ++c) std::copy(part[c].v.begin(), part[c].v.end(), out[c].row(st.a));
  }
  return out;
}

} // namespace vn::stack_detail
