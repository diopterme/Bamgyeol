// 잡티 지우기(별똥별·비행기·먼지) (lab/dust.py).
#pragma once
#include "plane.h"
#include "stack.h"

namespace vn {

constexpr double DU_DUST_K = 5.0, DU_GROW_K = 2.5, DU_AGREE_K = 5.0;
constexpr int DU_MAX_GROW = 3;
constexpr double DU_GAUSS_Q99 = 2.576, DU_TAIL_PCT = 99;
constexpr int DU_LINE_LEN = 15, DU_LINE_ANGLES = 16;
constexpr double DU_LINE_CLIP = 4.0, DU_LINE_K = 6.0;
constexpr double DU_LINE_KEEP_Z = 1.5; // 찾은 줄 둘레 중 노이즈 점수가 이만큼 넘는 화소만 줄로
constexpr int DU_THICK = 9;
constexpr int DU_DARK_DIP = 5, DU_DARK_NEAR = 9;
constexpr float DU_DARK_NEAR_K = 8.0f, DU_DARK_AGREE_K = 2.0f; // lab/dust.py DARK_*

Mask findLines(const PlaneD& z);
Mask onlyThin(const Mask& m);
struct DustResult {
  Mask mask;
  Image med;
};
// neighbors 는 시간 순. careful = 앞뒤 짝마다 모두 튈 때만.
DustResult findDust(const Image& frame, const Frames& neighbors, const Image& sigma, bool careful);
Image removeDust(const Image& frame, const Frames& neighbors, const Image& sigma, bool careful,
                 Mask* maskOut = nullptr);
// 띠 처리판(같은 결과, 큰 장 메모리 적게): 이웃은 src(k, 줄 범위)로 띠마다,
// 노이즈는 sigma(a, b). 장 전체로 남기는 건 줄 점수(double 1장)·지도 몇 장뿐.
Image removeDustStrips(const Image& frame, int n, const RowSource& src, const RowsFn& sigma, bool careful,
                       int stripRows);
// 어두운 점 메우기: 이 장에만 있는 어두운 작은 점(앞뒤 가운데 값보다도, 이 장 둘레보다도 k·σ 넘게 어두움, 별·불빛·색
// 불빛 둘레 빼고, 메울 값이 둘레와 맞을 때만)을 앞뒤 가운데 값으로. 띠 처리판은 같은 결과(필터 반경 7 < 띠 여백).
Image fillDark(const Image& frame, const Frames& neighbors, const Image& sigma, double k, Mask* maskOut = nullptr);
Image fillDarkStrips(const Image& frame, int n, const RowSource& src, const RowsFn& sigma, double k, int stripRows);

} // namespace vn
