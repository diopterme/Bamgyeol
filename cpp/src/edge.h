// 하늘·땅 경계 고르기(lab/pipeline.py edge_band·edge_pick): 평균·강하게·잔상에서 경계(하늘 지도 0~1 사이) 화소는
// 이웃마다 하늘 옮긴 것·안 옮긴 것 중 지금 장과 맞는 쪽으로. 지도 값으로 섞으면 옛 자리 별이 남아, 쌓으면 별이 짧은
// 줄로 늘어짐.
#pragma once
#include <functional>
#include <vector>

#include "align.h"
#include "plane.h"
#include "settings.h"

namespace vn {

constexpr int EG_BOX = 2;                       // 고를 때 둘레 ± 이만큼(4K 폭 기준, 폭에 비례)
constexpr double EG_Z0 = 3.0;                   // 두 쪽 차이가 노이즈로 생길 만한 폭의 이 배 아래 = 지도 값 그대로
constexpr double EG_Z1 = 5.0;                   // 이 배 넘음 = 한쪽만(사이는 차츰)
constexpr float EG_LO = 0.001f, EG_HI = 0.999f; // 하늘 지도가 이 사이 = 경계(0·1 은 확실한 땅·하늘)
constexpr double EG_NULL = 1.2;                 // 노이즈만 있을 때 화소 하나의 |a|/σ − |b|/σ 퍼짐(a, b ~ N(0, 2σ²))
// 제자리 물체 네모는 노이즈를 이만큼(가로·세로)은 되는 둘레에서 잼(작은 네모는 밝기 구간마다 화소가 모자람)
constexpr int EG_NOISE_SIDE = 256;

// 고를 화소 mid([y0, y1) × [x0, x1) 네모 안, 네모는 고를 때 둘레 몫까지).
struct EdgeBand {
  int y0 = 0, y1 = 0, x0 = 0, x1 = 0;
  Mask mid;
  bool box = false; // 제자리 물체 네모: 노이즈 재기용 이웃을 네모 화소만 바로 섞어 만듦(줄 통째로 다시 맞추지 않게)
};
// 하늘 지도 0~1 사이 화소 = 줄 띠 하나(장 폭 전체) + zone(제자리 물체 둘레, steady.h steadyZone — 같은 방식으로 고름):
// 띠 줄 안은 띠에, 밖은 덩어리마다 네모 하나(작은 물체 몇 개 때문에 장 전체를 훑지 않게). 고를 화소가 없으면 빔
std::vector<EdgeBand> edgeBands(const Plane& sky, const Mask* zone = nullptr);
bool guardsEdge(const Settings& s); // 별 정렬 + 평균·강하게·잔상

// 이웃마다 경계 화소의 고른 값(줄 차례, 화소마다 3채널; 비면 안 바꿈)
struct EdgePick {
  int y0 = 0, y1 = 0;
  std::vector<int> rowStart; // 띠 줄 i 의 경계 화소 = [rowStart[i], rowStart[i + 1])
  std::vector<int> xs;
  std::vector<std::vector<float>> v;
};
// mixed(k, y0, y1) = 이웃 k 의 [y0, y1) 줄(지도 값으로 섞은 것, 노이즈 재기용), frame(k, tmp) = 이웃 k 원본 통째,
// sg[k] = 그 하늘 변환·땅 밀림. 띠·네모마다 하나
std::vector<EdgePick> edgePicks(const Image& ref, const Plane& sky, const Plane* sharp,
                                const std::vector<EdgeBand>& bands, size_t n,
                                const std::function<Image(size_t, int, int)>& mixed,
                                const std::function<const Image&(size_t, Image&)>& frame,
                                const std::vector<const SkyGround*>& sg);
// rows = 이웃 k 의 [r0, r0 + rows.h) 줄: 고를 화소를 고른 값으로(제자리)
void applyEdges(Image& rows, int r0, const std::vector<EdgePick>& ps, size_t k);
bool touchesEdges(const std::vector<EdgePick>& ps, int y0, int y1); // [y0, y1) 줄에 고를 화소가 있나

} // namespace vn
