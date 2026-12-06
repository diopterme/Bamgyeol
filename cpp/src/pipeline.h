// 전체 흐름 (lab/pipeline.py): 밝기 맞추기 → 맞추기 → 잡티 지우기 → 겹치기 → 한 장 다듬기.
#pragma once
#include <vector>

#include "align.h"
#include "color.h"
#include "denoise.h"
#include "flicker.h"
#include "plane.h"
#include "settings.h"
#include "stack.h"

namespace vn {

constexpr int PL_MASK_REACH = 7;
constexpr int PL_SKY_PX_PER_FRAME = 8;
constexpr int PL_DOWN = 4;
constexpr int PL_SHAPE_WIDTH = 512;
constexpr double PL_DUP_FRAC =
    0.002; // 이웃과 줄인 밝기 평균 차이가 밝기의 이만큼 이하면 같은 장(lab/pipeline.py DUP_FRAC)

struct FlickerRecord {
  std::vector<double> global;
  Series cells;       // 부분 깜빡임 끔이면 t = 0
  int gy = 0, gx = 0; // cells 칸 수
};

std::vector<Image> deflicker(const std::vector<Image>& frames, const Color& color, const Settings& s,
                             FlickerRecord* rec);
// 부분 깜빡임 칸 곱, 칸 수 = gridFor(h, w, s.flicker_cells) → *grid 에 돌려줌. lumas = 장마다 h·w 밝기 시작 주소
Series localFlicker(const std::vector<const float*>& lumas, int h, int w, const std::vector<double>& gGlobal,
                    const Settings& s, std::pair<int, int>* grid);
Image boostStars(Image img, const Settings& s, const Color& color, const Plane* sky);
double reachFor(int gap);
int span(const Settings& s);        // 겹치는 창 = 밝기 창·색 창(섬세하게일 때만) 중 큰 쪽
int reach(const Settings& s);       // 겹치기 앞쪽(지나간) 장 수 = span / 2
int ahead(const Settings& s);       // 겹치기 뒤쪽(앞으로 올) 장 수 — 잔상은 0, 나머지는 reach
int searchReach(const Settings& s); // 움직임 정렬 찾는 거리(화면 knobdefs.ts reachAuto 와 같게)
Plane findSky(const Frames& frames, int mid);
// points = 장마다 미리 찾은 별 자리(긴 영상에서 장마다 한 번만), 없으면 nullptr.
// 같은 장(복제 장)을 뺀 이웃(ys 번호). 같은 장은 노이즈도 같아 섞어도 안 줄고, 노이즈 재기에 끼면 σ = 0 → 섬세하게가
// 무너짐. ref·ys = checkStep 칸 평균으로 줄인 밝기. 같은 장이 없으면 0, 1, 2 … 전부(lab/pipeline.py distinct).
std::vector<size_t> distinct(const PlaneD& ref, const std::vector<const PlaneD*>& ys);
// 하늘 모델 고치기(땅 밀림은 sg 그대로): 하늘 지도 안 고르게 뽑은 별로 ±1 이웃을 맞추고, 먼 이웃은 ±1 움직임 × 간격에서
// 출발(디딤돌). 밝은 별 400 개만 쓰면 가장자리 별이 모자라 끝이 어긋나 강하게가 별을 지웠음. follow = 움직이는
// 카메라(이웃 별은 땅 밀림만큼 밀린 지도로 고름) 한 번 잰 하늘 움직임(off 장 간격의 모델, off = 0 이면 아직 없음).
// 가만있는 카메라 밤하늘은 장마다 같은 만큼 돌아 계속 씀
struct FixedSky {
  SkyModel m;
  int off = 0;
};
// fixed 가 있으면(가만있는 카메라만) 먼저 고정값 × 간격에서 출발해 다듬고, 이웃 절반 넘게 우연보다 잘 맞으면 그것으로
// 끝. 아니면 디딤돌 길. 어느 길이든 옮긴 이웃 중 가장 먼 것이 지금 고정값 간격 이상이면 fixed 를 그것으로(디딤돌 길이면
// 늘 새로)(파이썬 step_skies fixed)
void stepSkies(const Plane& refY, const std::vector<StarCand>& refC,
               const std::vector<const std::vector<StarCand>*>& nbC, const std::vector<int>& offsets, const Plane& sky,
               bool follow, std::vector<SkyGround>& sg, FixedSky* fixed = nullptr);
// 하늘 움직임 한 번 재기(설정 sky_hold): ys[mid] 기준 다른 장을 렌더처럼 맞춰(하늘·땅 → 디딤돌)
// 옮긴 가장 먼 이웃 모델. 못 재면(별이 모자람·카메라가 움직임·디딤돌이 못 믿음) off = 0. w = 잰 장 폭(sky 크기와 같아야
// 함). steady = 제자리 물체(steady.h, 있으면 하늘 지도에서 빼고 잼)
FixedSky measureSky(const std::vector<const Plane*>& ys, int mid, const Plane& sky, const Mask* steady = nullptr);
// 잰 움직임(폭 fw 장에서 off 장 간격)을 폭 w 장의 gap 장 간격 하늘 변환으로(미리보기는 줄인 장이라 크기를 맞춤)
SkyModel heldSky(const FixedSky& f, int fw, int w, int gap);
// 잰 움직임을 숫자 줄로(파일·화면 사이): [kind, off, fw, fh, m 6, cx 10, cy 10, 모델 h, 모델 w]
constexpr int SKY_MOTION_LEN = 32;
std::vector<double> packSky(const FixedSky& f, int fw, int fh);
FixedSky unpackSky(const double* v, int& fw);
// idx = 이웃 장 번호(없으면 시간 순). still 이 있으면 하늘 맞추기 때 하늘 안 옮긴 이웃(카메라 밀림만)을 같은 차례로
// 채움
std::vector<Image> alignedNeighbors(const Frames& frames, int t, const Settings& s, const Plane* sky,
                                    const std::vector<Points>* points = nullptr, const std::vector<int>* idx = nullptr,
                                    std::vector<Image>* still = nullptr);
// 하늘 안 옮긴 이웃: 카메라가 움직였으면 장 전체를 땅 밀림만큼, 아니면 그대로(강하게 움직이는 곳 시간 평균에 씀)
Image stillNeighbor(const Image& img, const SkyGround& g, const Plane& sky);
Image stillNeighborRows(const Image& img, const SkyGround& g, const Plane& sky, int y0, int y1, bool lumaOnly = false);
struct MergeResult {
  Image out;
  PlaneD blend; // similar: 섞인 장 수
  Image kept;   // reject: 남은 비율
  Plane scale;  // similar + even_denoise: 한 장 다듬기 σ 배율 지도(spatial 에 넘김), 아니면 비어 있음
};
// offsets = others 장마다 (j − t), 없으면 대칭으로 봄. chroma_window > window 면 밝기는 안쪽 장만, 색은 전부.
// cache = GPU 판 겹치기 통계 기억(렌더 창 처리기가 넘김, stack.h SimilarCache)
// 겹치기 앞 가운데 장 다듬기: 잡티 지우기 → 어두운 점 메우기(노이즈 σ 는 다듬기 전 장 기준). 둘 다 끔이면 부르지 말 것
Image cleanRef(const Image& refIn, const Frames& others, const Settings& s);
// still = 강하게 움직이는 곳 시간 평균에 쓸 하늘 안 옮긴 이웃(others 와 같은 차례), 없으면 others
// stars = 별 둘레 지도(still 쓸 때 그 자리는 옮긴 이웃 그대로)
MergeResult merge(const Image& ref, const Frames& others, const Settings& s,
                  const std::vector<double>* frameW = nullptr, const std::vector<int>* offsets = nullptr,
                  SimilarCache* cache = nullptr, const Frames* still = nullptr, const Plane* stars = nullptr);
// 띠 처리판 merge(같은 결과, 겹치기 방식·잡티 지우기 전부). src = 맞춘 이웃 k 의 줄 범위. 남은 비율·섞인 장 수 지도는
// 안 만듦.
MergeResult mergeStrips(const Image& ref, int n, const RowSource& src, const Settings& s,
                        const std::vector<int>& offsets, int stripRows, SimilarCache* cache = nullptr,
                        const RowSource* still = nullptr, const Plane* stars = nullptr);
// scale = 겹치기가 준 다듬기 σ 배율 지도(MergeResult::scale, 비었거나 없으면 장 전체 같은 σ)
Image spatial(const Image& img, const Settings& s, const Plane* scale = nullptr);
// C++ 코어가 못 하는 설정이면 오류(닮은 조각 다듬기 patch)
void requireSupported(const Settings& s);
DenoiseKnobs denoiseKnobs(const Settings& s); // 한 장 다듬기 손잡이(설정 → 다듬기)
struct FrameResult {
  Image out, merged;
  MergeResult info;
};
FrameResult processFrame(const Frames& frames, int t, const Settings& s, const Plane* sky,
                         const std::vector<double>* frameW = nullptr);

} // namespace vn
