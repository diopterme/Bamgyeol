// 밝기 맞추기·깜빡임 잡기 (lab/flicker.py). 작은 배열이라 전부 double.
// 시간 계열 = (T, C) 행렬(C = 칸 수, 칸은 행 우선).
#pragma once
#include <vector>

#include "plane.h"
#include "stats.h"

namespace vn {

constexpr int FL_WINDOW = 9;
constexpr int FL_GY = 6, FL_GX = 10; // 화면 전체 깜빡임 칸. 부분 깜빡임은 gridFor(손잡이 flicker_cells)
constexpr double FL_REAL_CHANGE = 0.10;
constexpr double FL_LO_PCT = 5, FL_HI_PCT = 95;
constexpr double FL_OUTLIER_K = 3.0;
constexpr double FL_MAD_TO_SIGMA = MAD_TO_SIGMA_D;
constexpr double FL_CELL_SPREAD_FLOOR = 1e-4; // 칸 무게 1/출렁임² 가 무한대 되지 않게
constexpr double FL_STRUCT_BLUR = 1.5;
constexpr int FL_MATCH_REACH = 12;
constexpr double FL_SHAPE_T = 0.03;
constexpr double FL_EVENT_FACTOR = 3;
// 한쪽 맞춤: 양쪽 직선 어긋남 / 앞쪽만·뒤쪽만 중 덜 어긋난 쪽 어긋남이 LO~HI 사이에서 차츰 그쪽 값(가로등 켜짐 앞뒤 휨,
// lab/flicker.py SIDE_*)
constexpr double FL_SIDE_LO = 1.5, FL_SIDE_HI = 2.5, FL_SIDE_MIN_W = 3.0; // 한쪽 무게 합이 이만큼 넘어야 후보
// 수축: 칸 재기 노이즈 σ 에 비해 뚜렷한 만큼만 고침 (lab/flicker.py SHRINK_*)
constexpr double FL_SHRINK_C = 1.0;
constexpr int FL_SHRINK_HALF = 3;
constexpr int FL_FINE_GATE = 8;        // 잔 칸 나머지 움직임 문 지수 (lab/flicker.py FINE_GATE_POWER)
constexpr double FL_SHAPE_ADAPT = 2.0; // 칸의 평소 모양 차이 × 이 배수를 문턱에 더함 (lab/flicker.py SHAPE_ADAPT)
constexpr double FL_SPREAD_K = 3.0;    // 칸이 늘 튀는 양 × 이 배수까지는 깜빡임으로 봄 (SPREAD_K)
constexpr double FL_TAIL_LO = 1.3,
                 FL_TAIL_HI = 2.0; // 튐의 표준편차/MAD: 이 아래면 고른 깜빡임(느슨하게), 위면 드문 튐(그대로)
// 지나가는 것 빼고 재기 (lab/flicker.py PASS_*)
constexpr int FL_PASS_REACH = 2;
constexpr int FL_PASS_TILE = 16;
constexpr double FL_PASS_Z = 5.0;
constexpr int FL_PASS_GROW = 2;
constexpr double FL_PASS_MIN = 1.03; // 그리고 이 배 넘게 밝아야 지나가는 것(PASS_MIN = log 1.03)
// 사건(장면이 바뀜): 고침이 이 배보다 작으면 사건 아님(EVENT_MIN), 이 배 넘게 튀면 무조건 사건(EVENT_MAX)
constexpr double FL_EVENT_MIN = 1.03, FL_EVENT_MAX = 1.25;
// 칸 재기 노이즈: 반쪽 분산 2v, 두 반 차이 4v, 장 사이 8v → MAD/√8 (lab/flicker.py cell_noise)
constexpr double FL_HALVES_VAR = 8.0;
constexpr double FL_FINE_GATE_DIV =
    3.0; // 잔 칸 움직임 몫 = (±2 모양 차² − ±1 모양 차²) / 이 값 / ±1 모양 차²(fine_residual)

struct Series {
  int t = 0, c = 0;
  std::vector<double> v; // [t][c]
  Series() = default;
  Series(int t_, int c_, double fill = 0) : t(t_), c(c_), v(size_t(t_) * c_, fill) {}
  double& at(int i, int j) { return v[size_t(i) * c + j]; }
  double at(int i, int j) const { return v[size_t(i) * c + j]; }
};

// 가로 칸 수 → (세로, 가로), 세로는 화면 비율대로(파이썬 grid_for, 짝수 반올림 같음).
inline std::pair<int, int> gridFor(int h, int w, int cellsX) {
  return {std::max(1, int(std::nearbyint(double(cellsX) * h / w))), cellsX};
}
// 칸마다 선형 밝기 평균(위아래 5% 뺌). 반환 gy*gx (행 우선).
// halves 를 주면 칸마다 바둑판 두 반 밝기의 로그 차이도(cellNoise 재료).
std::vector<double> level(const PlaneD& linY, int gy = FL_GY, int gx = FL_GX, std::vector<double>* halves = nullptr);
// 장마다 halves (T, C) → 칸 재기 노이즈 로그 σ (lab/flicker.py cell_noise)
std::vector<double> cellNoise(const Series& halves);
// 칸 곱 → σ 에 비해 뚜렷한 만큼만 남긴 곱 (lab/flicker.py shrink)
Series shrink(const Series& cellGains, const std::vector<double>& sigma);
// 두 단계 부분 깜빡임의 잔 칸 나머지: d = 로그 고칠 양, sd = 모양 차이(T, 2·reach+1, C) → 위너 수축 × (1 − 움직임
// 몫)^FL_FINE_GATE (lab/flicker.py fine_residual)
Series fineResidual(const Series& d, const std::vector<double>& sigma, const std::vector<double>& sd, int reach);
Series smoothCurve(const Series& logLevels, int window = FL_WINDOW);
// real_change < 0 이면 끔, limit <= 0 이면 끔. 반환 = 곱할 값.
Series gains(const Series& levels, int window, double realChange, double limit);
std::vector<double> globalFromCells(const Series& cellLevels, int window = FL_WINDOW); // 로그
std::vector<bool> isEvent(const std::vector<double>& logCorr);
// lumas: T 장(같은 크기). 반환 (T, 2·reach+1, C) — 범위 밖 inf.
std::vector<double> pairShapeDiff(const std::vector<PlaneD>& lumas, int reach, int gy, int gx);
// pairShapeDiff 조각: 모양 비교용 로그 판, 두 판의 칸마다 차이(out[gy*gx])
PlaneD shapeLog(const PlaneD& luma);
void cellShapeDiff(const PlaneD& lgA, const PlaneD& lgB, int gy, int gx, double* out);
Series matchedGains(const Series& levels, const std::vector<PlaneD>& lumas, int reach, double realChange, double limit,
                    double cloudEven, int gy, int gx);
// sd = pairShapeDiff 결과(장 수만큼 미리 다 들지 않고 만든 것도 같음)
Series matchedGainsFromDiff(const Series& levels, const std::vector<double>& sd, int reach, double realChange,
                            double limit, double cloudEven);
// 지나가는 것(비행기·위성·유성·차 불빛)을 앞뒤 장 가운데 값으로 메운 새 밝기(부분 깜빡임 재기용). 3장 미만이면 그대로.
std::vector<Plane> withoutPassing(const std::vector<Plane>& lumas);
// 위의 f 장 하나만(lumas = 장마다 h·w 밝기 시작 주소)
Plane withoutPassingAt(const std::vector<const float*>& lumas, int h, int w, int f);
// 칸 곱 → 픽셀마다 로그 곱 지도.
// [r0, r1) 줄만(띠·16비트 보관에서 줄마다 만듦). r1 < 0 = 끝까지.
Plane gainMap(const std::vector<double>& cellGains, int gy, int gx, int h, int w, int r0 = 0, int r1 = -1);

} // namespace vn
