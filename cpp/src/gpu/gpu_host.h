// Metal·CUDA 판이 같이 쓰는 호스트(CPU) 쪽 계산: 커널에 넘길 값 만들기·GPU 결과 읽기.
// 식·연산 순서는 두 판에 있던 것 그대로(바꾸면 GPU 결과가 바뀜).
#pragma once
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "gpu.h"

namespace vn::gpu::host {

// VN_GPU 또는 setEnabled 로 정한 켬/끔(그래픽 카드가 있는지는 판마다 따로 봄)
bool wanted();

int transferCode(Transfer t); // 커널의 전달 방식 번호: 0 PQ, 1 HLG, 2 SDR
std::vector<float> toFloats(const std::vector<double>& v);

// 순위 고르기(stats.cpp nth_element 와 같은 값): 32비트 정렬 키를 11·11·10 비트씩 세어 좁힘
constexpr int RANK_PASSES = 3, RANK_NB = 2048;
constexpr int RANK_SHIFTS[RANK_PASSES] = {21, 10, 0}, RANK_WIDTHS[RANK_PASSES] = {11, 11, 10};
// 질문을 무리 순으로 묶음: order = 원래 자리, qStart = 무리마다 첫 질문 번호(무리 수 + 1 개), rank = 무리 순 질문의
// 순위
struct RankPlan {
  std::vector<size_t> order;
  std::vector<int> qStart;
  std::vector<size_t> rank;
};
RankPlan planQueries(const SampleSpec& sp, size_t planes, const std::vector<std::pair<int, size_t>>& queries,
                     const std::vector<float>& centers);
// 한 단계: 질문마다 히스토그램(RANK_NB 칸씩)에서 순위가 든 칸을 찾아 prefix 에 넣고 rank 를 그 칸 안 순위로
void narrowRanks(const uint32_t* hist, int pass, std::vector<size_t>& rank, std::vector<uint32_t>& prefix);
std::vector<float> keysToFloats(const std::vector<uint32_t>& prefix); // 정렬 키 → 값

// 움직임 없는 곳 통계(noiseSigma): 퍼짐 = √(제곱 합 / 개수), 가운데 값 순위·값
float spread(double sq, double m);
std::vector<size_t> medianRanks(size_t n);
float medianOf(const std::vector<float>& v); // medianRanks 로 고른 값 1~2개

// profileStats: 칸이 없는 대역은 자리만 1칸 잡았던 것을 비움, 밝기는 double 로
void trimBandStats(std::vector<std::vector<BandStats>>& res, const std::vector<std::vector<std::vector<float>>>& br,
                   int h, int w, int levels);

// 다듬기 대역 i(전체 n): 크기별 세기, 선명하게 배수
double bandBySize(const DenoiseKnobs& k, int i, int n);
float bandSharpen(double sharpen, int i, int n);

// 정렬 커널 인자(Metal·CUDA 구조체 배치가 같음)
template <class P>
P warpParams(int w, int fullH, int srcOff, int srcRows, int r0, int rows, int maskW, const SkyModel& t,
             const std::pair<double, double>* ground, bool sharp, bool lumaOnly) {
  P pr{w,
       fullH,
       srcOff,
       srcRows,
       r0,
       rows,
       maskW,
       t.kind == SkyModel::Affine ? 1 : 2,
       {},
       {},
       {},
       ground ? 1 : 0,
       ground ? float(ground->first) : 0.f,
       ground ? float(ground->second) : 0.f,
       sharp ? 1 : 0,
       lumaOnly ? 1 : 3};
  const double a[6] = {t.m[0] - 1, t.m[1], t.m[2], t.m[3], t.m[4] - 1, t.m[5]};
  for (int k = 0; k < 6; ++k) pr.a[k] = float(a[k]);
  for (int k = 0; k < AL_CURVE_TERMS; ++k) pr.cx[k] = float(t.cx[k]), pr.cy[k] = float(t.cy[k]);
  return pr;
}

bool symmetricOdd(const std::vector<double>& k,
                  int maxR); // separable 이 GPU 로 할 수 있는 흐림(대칭·홀수·반경 maxR 까지)

// 이웃이 없을 때 similarAccumulate 결과: 기준 장 그대로, 무게 1
void similarNone(const Image& ref, Image& out, Plane& den, Plane* den2);

// 별 밝게: 별 찾기 노이즈 표(가운데 값 xp → σ fp), 별 지도 흐림
struct StarTables {
  std::vector<float> xp, fp;
};
StarTables starTables(const Plane& guide, const std::vector<float>& sigma, const std::vector<double>& bright);
std::vector<float> starMaskTaps();

extern const std::vector<float> BLUR5_TAPS; // filters blur5 = gpu::separable 과 같음

} // namespace vn::gpu::host
