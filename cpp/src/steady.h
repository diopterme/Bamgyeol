// 제자리 물체(칠한 하늘 안 전깃줄·전봇대) 찾기와 하늘에서 빼기(lab/steady.py). 안 옮긴 7장에서 별은 움직여 사라지고
// 물체의 잔무늬만 장마다 같은 자리에 남음 → 하늘 지도에서 빼면 하늘 움직임 재기가 물체 가장자리를 별로 세지 않고(근처
// 별 꼬리의 원인), 겹칠 때 물체 둘레는 하늘·땅 경계처럼 고름(edge.h).
#pragma once
#include <utility>
#include <vector>

#include "align.h"
#include "plane.h"
#include "stars.h"

namespace vn {

constexpr int SD_FRAMES = 7;              // 이만큼 이어진 장으로 찾음
constexpr float SD_MED_NOISE = 0.5f;      // 7장 가운데 값의 노이즈 ≈ 한 장 노이즈 × 이 값(√(π/2)/√7)
constexpr int SD_NOISE_BOX = 9;           // 자리마다 잰 노이즈를 이 크기 상자로 고르게
constexpr double SD_SEED = STAR_Z * 1.5;  // 덩어리 안 가장 뚜렷한 곳이 별 후보 문턱만큼은 넘어야 물체
constexpr double SD_GROW = STAR_Z * 0.75; // 덩어리 = 노이즈의 이 배 넘는 이어진 화소(8-연결)
constexpr int SD_AREA = 12;               // 이보다 작은 덩어리(노이즈 우연)는 안 뺌
constexpr int SD_PAD = 2;                 // 찾은 물체 둘레 ± 이만큼 더 뺌, 고르기 구역도 하늘 움직임 + 이만큼
constexpr int SD_SAMPLE = 64;             // 하늘 움직임 폭은 뺀 화소 이만큼마다 하나에서 잼
constexpr int SD_STRIP = 512;             // 찾을 때 한 번에 계산하는 줄 수(메모리)

// 안 옮긴 SD_FRAMES 장 밝기 → 제자리 물체(둘레 SD_PAD 까지)
Mask steadyObjects(const std::vector<const Plane*>& ys);

// 하늘 지도에서 제자리 물체를 뺀 것(sky)과 뺀 화소(cut = 물체 중 원래 하늘 쪽, 0.5 이상)
struct SteadyCut {
  Plane sky;
  Mask cut;
};
SteadyCut carveSky(const Plane& sky, const Mask& steady);

// 하늘 움직임 폭을 잴 뺀 화소(SD_SAMPLE 개마다 하나, 줄 차례)
std::vector<std::pair<int, int>> steadySamples(const Mask& cut);
// 경계 고르기 구역 폭: 이웃 하늘 변환이 뺀 화소(samples)를 옮기는 거리 중 가장 큰 것(올림) + SD_PAD. 뺀 곳이 없으면 0
int steadyReach(const std::vector<const SkyModel*>& models, const std::vector<std::pair<int, int>>& samples);
// 경계 고르기 구역: 뺀 화소에서 r 안쪽의 하늘(sky = 뺀 지도 0.5 이상)과 뺀 화소
Mask steadyZone(const Mask& cut, const Plane& sky, int r);

} // namespace vn
