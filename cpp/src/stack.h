// 여러 장 겹치기 (lab/stack.py): 노이즈 지도, 섬세하게(similar), 강하게(reject), 평균, 별 궤적.
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <type_traits>
#include <vector>

#include "plane.h"

namespace vn {

constexpr int ST_BINS = 24;
constexpr int ST_MIN_PIX = 200;
constexpr double ST_REJECT_K = 3.0;
constexpr int ST_REJECT_ITERS = 3;
constexpr double ST_SIMILAR_T = 2.0;
constexpr int ST_SIMILAR_PATCH = 5;
constexpr int ST_COARSE_SIZE = 15;
constexpr float ST_COARSE_CAP = 0.7f;
constexpr double ST_WEIGHT_BLUR = 2.0;
constexpr double ST_LOW_Q = 20;
constexpr float ST_LOW_Q_SCALE = 0.2533f;
constexpr float ST_CAP_SPATIAL = 2.5f;
constexpr int ST_LEVELS = 5;
constexpr int ST_DETAIL_PATCH = 3;
constexpr double ST_PIXEL_FROM_FINEST = 1.7; // 장끼리 잰 픽셀 σ ≈ 한 장 안 가장 고운 대역 σ × 1.7
constexpr double ST_DETAIL_TOP = 1.5; // 결 어긋남 표 상한 = 노이즈만 있을 때 값의 이 배(lab/stack.py detail_pred)
constexpr long ST_STAT_SAMPLES = 2000000;
constexpr int ST_NOISE_NB = 4; // 노이즈 지도(밝기 기준·차이 표본)는 이웃 이만큼까지만 봄
constexpr float ST_SIGMA_FLOOR = 1e-5f;
// 강하게: 넓게 흐린 밝기 장끼리 퍼짐 / 픽셀 σ 가 이 사이면 차츰 '움직임'으로 봐 가운데 값 대신 시간 삼각 무게 평균
// 쪽으로(lab/stack.py)
constexpr float ST_MOVE_LO = 0.3f;
constexpr float ST_MOVE_SPAN = 0.3f;
constexpr int ST_MOVE_BOX = 7; // 절반 크기에서 넓게 흐리는 칸(원래 크기 14화소)
// 움직이는 곳 시간 평균은 하늘 안 옮긴 이웃으로 하되, 옮겨야 점이 또렷해지는 곳(별)은 옮긴 쪽: 시간 삼각 평균의 점
// 또렷함 차가 σ/√7 의 이 사이면 차츰 별로 보고 둘레 1칸(절반 크기)까지(lab/stack.py STAR_*, star_free)
constexpr float ST_STAR_LO = 1.5f;
constexpr float ST_STAR_SPAN = 1.5f;
constexpr int ST_SPREAD_MAX = 256;  // 강하게 움직임 몫이 한 화소에 쌓는 장 수 최대(스택 배열 크기)
constexpr int ST_STRIP_MARGIN = 32; // 띠 위아래 여백: 필터 반경 합(조각 평균 7 + 무게 흐림 8 + 밝기 기준 2)보다 넉넉히

using Frames = std::vector<const Image*>;
inline Frames ptrsOf(const std::vector<Image>& v) {
  Frames f;
  for (auto& im : v) f.push_back(&im);
  return f;
}

Plane backgroundGuide(const Image& ref, const Frames& others);
Plane spatialCap(const Image& ref);
// 2D 값(행 솎기) 기준 밝기 구간 가운데 값·퍼짐 지도.
void binnedStats(const Plane& values, const Plane& guide, Plane& med, Plane& sig);
Image pixelNoise(const Image& ref, const Frames& others);
Image patchNoise(const Image& ref, const Frames& others);
Plane detailMismatch(const Image& ref, const Image& other, const Plane& guide);
Plane coarseMismatch(const Image& ref, const Image& other, const Image& patchSigma, double flickerAllow);
// ghost = 불빛 잔상 끊기(설정 ghost_cut): > 0 이면 z > ghost·strength 인 곳 무게 0, 0 = 끔.
Plane similarWeights(const Image& ref, const Image& other, const Image& patchSigma, double strength, double ghost,
                     const Plane* guide, double flickerAllow);
struct SimilarResult {
  Image out;
  PlaneD den;
  Plane scale; // even > 0: 한 장 다듬기 σ 배율 지도(lab/stack.py even_scale, 최대 even 배), 아니면 비어 있음
};
// GPU 판 겹치기(통째·띠): 한 장 노이즈 상한 표는 ST_STATS_EVERY 장마다 다시 재고 그 사이엔 그대로 씀(차이 작음,
// lab/gpu_stale.py). 노이즈 지도 표·결 표는 재사용하면 남은 노이즈가 눈에 띄게 늘어 장마다 잼.
// 값이 조금 바뀌므로 GPU 판에서만, CPU 판은 안 씀.
constexpr int ST_STATS_EVERY = 8;
struct SimilarCache {
  struct Entry;
  std::map<size_t, std::shared_ptr<Entry>> byCount; // 이웃 수별(색 창 넓히기·조각 끝은 이웃 수가 다름)
};
SimilarResult similar(const Image& ref, const Frames& others, double strength = ST_SIMILAR_T, double ghost = 0,
                      const std::vector<double>* frameWeights = nullptr, double flickerAllow = 0,
                      SimilarCache* cache = nullptr, double even = 0);
// GPU 판 similar 를 두 단계로(렌더 창 처리기가 다음 장의 준비(CPU 통계)와 이 장의 섞기(GPU)를 겹쳐 돌림):
// prepare = 기준 밝기·노이즈 지도·결 재료와 표까지, finish = 무게·더하기. finish(prepare(…)) = similar 의 GPU 판과 같은
// 값.
struct SimilarPrep;
// lowMem = 결 재료를 들고 있지 않음(이웃마다 표만 만들고 놓음, 섞기가 다시 만듦 — 값 같음, 큰 장 메모리 아끼기)
std::shared_ptr<SimilarPrep> similarPrepare(const Image& ref, const Frames& others, double strength, double ghost,
                                            const std::vector<double>* frameWeights, double flickerAllow,
                                            SimilarCache* cache, double even = 0, bool lowMem = false);
// wantDen = 섞인 장 수(den) 지도도(렌더의 미루는 길은 안 씀 — GPU 에서 안 내림)
SimilarResult similarFinish(const Image& ref, const Frames& others, const SimilarPrep& p, bool wantDen = true);
// 띠 처리판 similar(같은 결과, 이웃을 통째로 안 들고 있음). src(k, y0, y1) = 맞춘 이웃 k 의 [y0, y1) 줄.
// lumaOnly = 부르는 쪽이 밝기(채널 0)만 씀(띠 통계·밝기 칸 합) — GPU 정렬은 색 채널을 안 옮기고 빈 평면으로 둘 수
// 있음(밝기 값은 같음). 만드는 쪽 함수는 (k, y0, y1, lumaOnly) 넷을 받아 이웃을 옮기는 곳까지 넘김.
struct RowSource {
  std::function<Image(int k, int y0, int y1, bool lumaOnly)> f;
  RowSource() = default;
  template <class F, class = std::enable_if_t<!std::is_same_v<std::decay_t<F>, RowSource>>>
  RowSource(F fn) : f(std::move(fn)) {}
  Image operator()(int k, int y0, int y1, bool lumaOnly = false) const { return f(k, y0, y1, lumaOnly); }
};
// keepBlend = 섞인 장 수(den) 지도도 돌려줌(장 크기 double 한 장 더).
SimilarResult similarStrips(const Image& ref, int n, const RowSource& src, int stripRows,
                            double strength = ST_SIMILAR_T, double ghost = 0,
                            const std::vector<double>* frameWeights = nullptr, bool keepBlend = false,
                            SimilarCache* cache = nullptr, double even = 0);
// 띠: 남길 줄 [a, b), 계산할 줄 [lo, hi) (위아래 ST_STRIP_MARGIN 여백)
struct Strip {
  int a, b, lo, hi;
};
std::vector<Strip> stripsOf(int h, int rows);
// pixelNoise(ref, 맞춘 이웃 n 장) 의 띠 처리판: 장 전체 통계는 한 번 훑어 만들어 두고, 돌려준 함수(a, b)가 [a, b) 줄을
// 만듦.
using RowsFn = std::function<Image(int a, int b)>;
RowsFn pixelNoiseRows(const Image& ref, int n, const RowSource& src, int stripRows);
// meanFrames·reject 의 띠 처리판(같은 결과, 남은 비율 지도는 안 만듦). 이웃은 src 로 띠마다.
Image meanStrips(const Image& ref, int n, const RowSource& src, int stripRows);
// refAt = 기준 장 앞(시간) 이웃 수, -1 = 가운데(frames[1..] 은 시간 순). still = 움직이는 곳 시간 평균에 쓸 하늘 안
// 옮긴 이웃(없으면 src) stars = 별 둘레 지도(0~1, 원래 크기): 그 자리는 옮긴 이웃 그대로
Image rejectStrips(const Image& ref, int n, const RowSource& src, int stripRows, double k = ST_REJECT_K, int refAt = -1,
                   const RowSource* still = nullptr, const Plane* stars = nullptr);
struct RejectResult {
  Image out;
  Image kept;
};
// still = 움직이는 곳 시간 삼각 평균에 쓸 장(frames 와 같은 차례, [0] = 기준 장, 하늘 안 옮긴 이웃). 없으면 frames
// wantKept = 거짓이면 남은 비율 지도(kept)를 안 만듦(렌더는 안 씀, 검사 도구만 읽음)
RejectResult reject(const Frames& frames, const Image& sigma, double k = ST_REJECT_K, int iters = ST_REJECT_ITERS,
                    int refAt = -1, const Frames* still = nullptr, const Plane* stars = nullptr, bool wantKept = true);
Image meanFrames(const Frames& frames);
// 잔상: 지금 장 = base(섬세하게 결과) 그대로. 지나간 장(offset < 0)에서 바탕(창 가운데 값)보다 밝은 불빛만
// 한 장 앞설수록 decay 배로 얹어 더 밝은 쪽. 앞으로 올 장은 안 씀. frames[0] = 이 장, offsets 는 frames 와 같은 차례(0
// 포함).
constexpr float ST_ECHO_GATE = 3.0f; // 바탕보다 노이즈 σ 의 이 배 넘게 밝아야 불빛
constexpr float ST_ECHO_SOFT = 2.0f; // 문턱부터 σ 의 이만큼에 걸쳐 차츰 켬
Image echoLights(const Image& base, const Frames& frames, const std::vector<int>& offsets, double decay,
                 const Image& sigma);
// 잔상 밝은 것만 남기기(기본): base 그대로 + 지나간 장 decay^k 배 중 밝기가 가장 큰 화소를 색까지 씀(frames·offsets 는
// echoLights 와 같은 차례).
Image echoWhole(const Image& base, const Frames& frames, const std::vector<int>& offsets, double decay);
// 띠 처리판: base = 섬세하게 띠 결과(장 전체), 이웃은 src 로 띠마다. offsets = 이웃 n 장 자리(이 장 빼고).
Image echoStrips(const Image& base, const Image& ref, int n, const RowSource& src, int stripRows,
                 const std::vector<int>& offsets, double decay, bool lights);
// 밝기는 base, 색은 wide(더 많은 장 겹친 것). 별 자리 색은 base 로 되돌림(멀리 떨어진 장은 별이 어긋나 색이 묽어짐).
Image chromaFrom(const Image& base, const Image& wide);
Image trails(const Frames& frames);

} // namespace vn
