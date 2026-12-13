// 하늘 맞추기 (lab/align.py 하늘 부분): 별 투표 → 짝 → RANSAC 아핀 2번 → 3차 곡면, 쌍선형 옮기기, 하늘·땅 지도.
#pragma once
#include <algorithm>
#include <array>
#include <functional>
#include <utility>
#include <vector>

#include "plane.h"
#include "stars.h"

namespace vn {

constexpr int AL_VOTE_RADIUS = 40;
constexpr double AL_PAIR_RADIUS = 3.0;
constexpr double AL_RANSAC_PX = 1.0;
constexpr int AL_MIN_PAIRS = 12;
constexpr int AL_CURVE_DEGREE = 3;
constexpr int AL_CURVE_TERMS = 10;
constexpr int AL_CURVE_MIN_PAIRS = 60;
constexpr int AL_MASK_BLOCK = 32;
constexpr double AL_MASK_FEATHER = 8.0;
constexpr double AL_SURE = 0.3;
constexpr double AL_DETAIL_SCALE = 3.0;
constexpr int AL_RANSAC_TRIALS = 500;
constexpr int AL_VOTE_ROUNDS = 3;
constexpr double AL_GROUND_MIN_PX = 0.5;
constexpr double AL_MAX_STRETCH = 0.02; // 하늘은 장 사이에 돌기만 함: 아핀이 이보다 늘이거나 줄이면 별을 잘못 짝지은 것
constexpr double AL_CHECK_W = 1024;     // 옮겨 본 결과 확인은 이 폭 근처로 줄여서(확인은 대강이면 됨, 줄일수록 빠름)
constexpr double AL_CHECK_WORSE = 2.0;  // 하늘 칸에서 옮긴 쪽 차이(RMS)가 안 옮긴 쪽의 이 배를 넘으면 안 옮김
// 하늘 안 고르게 뽑은 별(24×16 칸마다 밝은 순 같은 수)로 하늘 모델: 밝은 400 개만 쓰면 가장자리 별이 모자라 끝이
// 어긋남(10px 넘게)
constexpr int AL_GRID_X = 24, AL_GRID_Y = 16;
constexpr int AL_GRID_COUNT = 2000;
constexpr int AL_CHAIN_ROUNDS = 3; // 곡면 짝 → 맞추기 되풀이 수
constexpr float AL_SKY_IN = 0.5f;  // 하늘 지도 이 값 이상 = 하늘(별 고르기·움직임 확인)
constexpr int AL_SKY_STEP = 64;    // 움직임 확인(거울·원근)은 하늘 지도를 이 화소마다
constexpr int AL_VIEW_MIN_PTS = 8; // 원근 변환 맞추기(값 8개)에 드는 최소 점 수, 모자라면 확인 안 함
constexpr int AL_CURVE_REFITS = 4; // 곡면: 크게 어긋난 짝 빼고 다시 맞추는 횟수
constexpr double AL_CURVE_OUT_K = 3, AL_CURVE_OUT_PX = 0.3; // 어긋남 > K × 가운데 값 + PX 이면 뺌
// ±1 두 움직임은 서로 거울 — 합이 짝 반지름보다 크면 한쪽이 엉터리(낮 구름 결에 맞춘 것은 수십 px, 별 하늘은 몇 px 안)
constexpr double AL_MIRROR_GAP = AL_PAIR_RADIUS;
// 우연 짝 재기: 내다본 자리를 이만큼(짝 반지름 2배 넘게) 비켜 놓고도 생기는 짝. 내다본 짝이 우연의 AL_LUCK_TIMES 배를
// 넘어야 믿음
constexpr double AL_LUCK_SHIFT = 8.0;
constexpr double AL_LUCK_TIMES = 3.0;
// 하늘이 돌면 화면에선 원근 변환: 그걸로 못 맞춘 나머지(90%)가 max(짝 반지름, 이 몫 × 움직임)를 넘으면 엉터리
// (별 하늘은 이 몫보다 작고 — 어안이 큰 편 — 낮 구름 결에 맞춘 것은 넘음)
constexpr double AL_VIEW_SHARE = 0.25;
// ±1 한쪽 움직임만으로 하늘을 옮길 때: 그걸로 창 안 다른 장을 다 내다본 짝 ÷ 우연 짝의 기하평균 하한(별 하늘은 넉넉히
// 넘고 낮 구름은 못 넘음)
constexpr double AL_WINDOW_LUCK = 5.5;
// 내다보는 장은 움직임의 이 배 거리까지(파이썬 WINDOW_LOOK) — 더 먼 장은 별 하늘도 못 맞춰 하늘을 안 옮기게 됨
constexpr double AL_WINDOW_LOOK = 3.0;

using Points = std::vector<std::pair<double, double>>; // (x, y)

// ref 좌표 → img 좌표. None = 별이 모자라 못 찾음.
struct SkyModel {
  enum Kind { None, Affine, Curved } kind = None;
  std::array<double, 6> m{}; // x' = m0 x + m1 y + m2, y' = m3 x + m4 y + m5
  std::array<double, AL_CURVE_TERMS> cx{}, cy{};
  int h = 0, w = 0;
  std::pair<double, double> apply(double x, double y) const;
};

// 하늘 변환 + 카메라가 움직인 땅의 통째 밀림(ref → img, 없으면 hasGround = false).
struct SkyGround {
  SkyModel sky;
  bool hasGround = false;
  std::pair<double, double> ground{0, 0};
  const std::pair<double, double>* groundPtr() const { return hasGround ? &ground : nullptr; }
};

// rounds = 곡면 짝 → 맞추기 되풀이 수(1 = 예전 그대로). findsGround = false 면 땅 밀림을 안 찾음(별 정렬 = 가만있는
// 카메라: 해 질 녘 차 불빛 줄끼리 우연히 짝지어 가짜 땅 밀림으로 이웃 땅을 옮겼음)
SkyGround skyAndGround(const Plane& refY, const Plane& imgY, double reach = AL_VOTE_RADIUS,
                       const Points* pRef = nullptr, const Points* pImg = nullptr, int rounds = 1,
                       bool findsGround = true);
SkyModel skyTransform(const Plane& refY, const Plane& imgY, double reach = AL_VOTE_RADIUS, const Points* pRef = nullptr,
                      const Points* pImg = nullptr);
SkyModel translation(double dx, double dy);
// p + g·(m(p) − p): 한 장 사이 움직임을 g 장 사이로 늘림(음수 = 반대쪽)
SkyModel scaled(const SkyModel& m, double g);
// 하늘 지도(≥ 0.5) 안 별 후보를 칸마다 밝은 순 count/(칸 수) 개씩. shift = 이 장 좌표 − 지도 좌표(움직이는 카메라 땅
// 밀림)
Points skyGridPoints(const std::vector<StarCand>& c, const Plane& sky, std::pair<double, double> shift = {0, 0},
                     int count = AL_GRID_COUNT);
// near 를 ratio 배 늘려 내다본 짝이 우연(AL_LUCK_SHIFT 비켜 본 짝, 적어도 1개)의 AL_LUCK_TIMES 배를 넘나(파이썬
// align.trusted)
bool trusted(const SkyModel& near, double ratio, const Points& pr, const Points& pi);
// off 장 움직임으로 창 안 다른 장을 다 내다본 짝 ÷ 우연 짝(파이썬 align.luck_times)의 기하평균 ≥ AL_WINDOW_LUCK 인가. 1
// 믿음 / 0 못 믿음 / -1 내다볼 장 없음 (파이썬 align.window_trusted)
int windowTrusted(const SkyModel& near, int off, const std::vector<int>& offsets, const Points& pr,
                  const std::vector<Points>& pi);
// ±1 움직임 합의 가운데값(하늘 지도 64 화소마다, 파이썬 align.mirror_gap)
double mirrorGap(const SkyModel& plus, const SkyModel& minus, const Plane& sky);
// 하늘 변환이 '하늘이 돈 것' 일 수 있나(파이썬 align.plausible)
bool plausibleSky(const SkyModel& m, const Plane& sky);
// 디딤돌: 가까운 이웃 모델 near 를 ratio 배 늘린 것에서 출발해 짝 → 곡면(AL_CHAIN_ROUNDS 번)
SkyModel chainSky(const SkyModel& near, double ratio, const Points& pr, const Points& pi, int h, int w);
// lab/align.keep_sky: 옮겨 본 하늘이 안 옮긴 것보다 기준 장과 크게 어긋나면 안 옮김(땅 밀림이 있으면 제자리 변환,
// 없으면 None). 줄인 Y(checkStep 칸 평균)와 하늘 지도(같은 칸 평균)로 비교 — 렌더는 줄인 장을 한 번만 만들어 이웃마다
// 씀.
int checkStep(int w);
PlaneD shrinkMean(const Plane& y, int k);
SkyModel keepSkySmall(const PlaneD& refS, const PlaneD& imgS, const PlaneD& maskS, int k, const SkyModel& t,
                      bool hasGround);
SkyModel keepSky(const Plane& refY, const Plane& imgY, const SkyModel& t, const Plane& mask, bool hasGround);
// 좌표 p 의 쌍선형 값(채널 nc 개). src 는 원본 [srcOff, …) 줄.
inline void sampleAt(const float* const* src, int nc, int h, int w, int srcOff, std::pair<double, double> p, float* v) {
  double cy = std::clamp(p.second, 0.0, double(h - 1)), cx = std::clamp(p.first, 0.0, double(w - 1));
  int y0 = int(cy), x0 = int(cx);
  int y1 = std::min(y0 + 1, h - 1), x1 = std::min(x0 + 1, w - 1);
  double ty = cy - y0, tx = cx - x0, wy0 = 1 - ty, wx0 = 1 - tx;
  size_t j0 = size_t(y0 - srcOff) * w, j1 = size_t(y1 - srcOff) * w;
  size_t i00 = j0 + x0, i01 = j0 + x1, i10 = j1 + x0, i11 = j1 + x1;
  for (int c = 0; c < nc; ++c) {
    const float* d = src[c];
    double s = 0;
    s += double(d[i00]) * wy0 * wx0;
    s += double(d[i01]) * wy0 * tx;
    s += double(d[i10]) * ty * wx0;
    s += double(d[i11]) * ty * tx;
    v[c] = float(s);
  }
}

Plane warpPlane(const Plane& img, const SkyModel& t);
Image warp(const Image& img, const SkyModel& t);
Plane skyEvidence(const Plane& refY, const Plane& skyWarpedY, const Plane& stillY);
Plane skyMask(const Plane& evidenceSum, int h, int w);
// sharp(있으면, 지도와 같은 크기 0~1) = 별 둘레: 거기만 하늘 쪽을 3차(Catmull-Rom 4×4)로 옮겨 섞음 — 쌍선형은 별
// 꼭대기를 깎아 강하게가 흐린 별을 지움
Image alignSkyGround(const Image& img, const SkyModel& t, const Plane& mask,
                     const std::pair<double, double>* ground = nullptr, const Plane* sharp = nullptr);
// 출력 [r0, r1) 줄만(띠 처리). 하늘을 못 찾았으면 그 줄 그대로.
// lumaOnly = 밝기(채널 0)만 씀: GPU 판은 색 채널을 안 옮기고 빈 평면으로 둘 수 있음(밝기 값은 같음, RowSource 참고)
Image alignSkyGroundRows(const Image& img, const SkyModel& t, const Plane& mask,
                         const std::pair<double, double>* ground, int r0, int r1, const Plane* sharp = nullptr,
                         bool lumaOnly = false);
// 같은 결과를 원본 통째 없이: source(s0, s1) = 원본 [s0, s1) 줄(16비트 보관에서 그때그때 풀어 씀), 원본 크기 h×w.
Image alignSkyGroundRowsFrom(const std::function<Image(int, int)>& source, int h, int w, const SkyModel& t,
                             const Plane& mask, const std::pair<double, double>* ground, int r0, int r1,
                             const Plane* sharp = nullptr, bool lumaOnly = false);
Image alignRowsFrom(const Image& img, int fullH, int srcOff, const SkyModel& t, const Plane& mask,
                    const std::pair<double, double>* ground, int r0, int r1, const Plane* sharp = nullptr,
                    bool lumaOnly = false);
// 별 둘레 지도: 별 후보(z > 6) 자리를 5×5 넓히고 1px 흐림(0~1)
Plane sharpMap(const std::vector<StarCand>& c, int h, int w);
constexpr float AL_SHARP_MIN = 0.01f; // 이보다 작은 곳은 쌍선형 그대로

// Catmull-Rom 4×4(src = 원본 [srcOff, srcOff + 줄) 만 들고 있음, 칸 번호는 원본 안으로 자름)
inline void sampleCubic(const float* const* src, int nc, int h, int w, int srcOff, std::pair<double, double> p,
                        float* v) {
  double fx0 = std::floor(p.first), fy0 = std::floor(p.second);
  int ix = int(std::clamp(fx0, -4.0, double(w + 4))), iy = int(std::clamp(fy0, -4.0, double(h + 4)));
  float tx = float(p.first - fx0), ty = float(p.second - fy0);
  auto wts = [](float t, float* k) {
    k[0] = ((-t + 2) * t - 1) * t / 2;
    k[1] = ((3 * t - 5) * t * t + 2) / 2;
    k[2] = ((-3 * t + 4) * t + 1) * t / 2;
    k[3] = (t - 1) * t * t / 2;
  };
  float kx[4], ky[4];
  wts(tx, kx);
  wts(ty, ky);
  int xs[4];
  for (int i = 0; i < 4; ++i) xs[i] = std::clamp(ix - 1 + i, 0, w - 1);
  for (int c = 0; c < nc; ++c) {
    float acc = 0;
    for (int j = 0; j < 4; ++j) {
      const float* row = src[c] + size_t(std::clamp(iy - 1 + j, 0, h - 1) - srcOff) * w;
      float r = 0;
      for (int i = 0; i < 4; ++i) r += kx[i] * row[xs[i]];
      acc += ky[j] * r;
    }
    v[c] = acc;
  }
}

} // namespace vn
