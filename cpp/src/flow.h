// 조각마다 맞추기 (lab/align.py block_motion·dense_flow·flow_warp): 16×16 조각마다 굵게 → 곱게 찾은 밀림을
// 화소마다 부드럽게 늘려 쌍선형으로 옮김. 별 지도·하늘 지도 없이 밝기만 봄(움직이는 카메라·물체).
#pragma once
#include <vector>

#include "plane.h"

namespace vn {

constexpr int LA_BLOCK = 16;
constexpr int LA_SEARCH = 4; // 단계마다 찾는 칸(최대, GPU 묶음 메모리 크기)
constexpr int LA_MAX_LEVELS = 6;
constexpr int LA_REACH = 28;    // 기본 찾는 거리(화소) = 4 + 8 + 16 = 3단계
constexpr int LA_AGG = 1;       // 이웃 조각 반지름: 둘레 3×3 조각 차이 합을 더해 고름(lab/align.py AGG)
constexpr int LA_PEAK_FROM = 2; // 이 단계부터 평균 그림 + 별 남긴 그림(2×2 최대 − 평균) 차이 합(lab/align.py PEAK_FROM)
constexpr double LA_STILL = 3.0; // 가만히 두는 정도(%): 안 움직임(0)이 최선보다 이만큼 안쪽으로 나쁘면 0(0벡터 우선)

// 조각마다 (dx, dy): img 의 (x + dx, y + dy) 가 ref 의 (x, y). 조각 중심 사이는 쌍선형.
struct BlockFlow {
  int nby = 0, nbx = 0;
  std::vector<double> dx, dy;
  double minDy = 0, maxDy = 0;
  bool empty() const { return nby == 0 || nbx == 0; }
};

// 찾는 거리(화소) → 단계마다 찾는 칸 [고운 단계 … 굵은 단계]. 고운 단계들은 ±LA_SEARCH, 맨 굵은 단계만 모자란 만큼
// (단계 하나 = 절반 크기라 거리 = Σ 칸 × 2^단계). 28 = {4, 4, 4}(예전 고정값과 같음).
std::vector<int> searchPlan(int reach);
// 설정 local_reach(0 = 자동) → 찾는 거리. 자동 = 가장 먼 이웃((window − 1) / 2 장 거리, window = 밝기·색 중 큰 쪽)까지
// 장당 LA_REACH / 2 화소.
int localReach(int knob, int window);
BlockFlow blockMotion(const Plane& refY, const Plane& imgY, int reach = LA_REACH, double still = LA_STILL);
// 출력 [r0, r1) 줄. img = 원본 [srcOff, srcOff + img.h) 줄, fullH = 원본 높이. 조각이 없으면(장이 16 화소보다 작음)
// 그대로.
Image flowWarpRows(const Image& img, int fullH, int srcOff, const BlockFlow& f, int r0, int r1);
Image alignLocal(const Image& img, const BlockFlow& f);
// 출력 [r0, r1) 줄이 읽는 원본 줄 [s0, s1)
void flowSourceRows(const BlockFlow& f, int h, int r0, int r1, int& s0, int& s1);

} // namespace vn
