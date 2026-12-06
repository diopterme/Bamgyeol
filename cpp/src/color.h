// 밝기 방식(PQ·HLG·SDR) ↔ 화면 빛 양(nits), YCbCr ↔ RGB (lab/colorio.py, preview.py, media_in.*_m).
// float 이면 파이썬 float32 계산, double 이면 float64 계산과 같은 순서.
#pragma once
#include <array>
#include <string>

#include "plane.h"

namespace vn {

constexpr double SDR_WHITE_NITS = 203.0; // 보통 흰색(BT.2408) nit
constexpr double SDR_GAMMA = 2.4;        // SDR 저장 감마

enum class Transfer { PQ, HLG, SDR };
enum class Matrix { BT2020, BT709 };
struct Color {
  Transfer transfer = Transfer::PQ;
  Matrix matrix = Matrix::BT2020;
};

Transfer parseTransfer(const std::string& s);
Matrix parseMatrix(const std::string& s);

template <class T>
using Image3 = std::array<Grid<T>, 3>;

template <class T>
Image3<T> yccToRgb(const Image3<T>& ycc, Matrix m);
template <class T>
Image3<T> rgbToYcc(const Image3<T>& rgb, Matrix m);
// 같은 계산을 인터리브(RGB RGB …)와 바로: 장 크기 평면 세 장 사본 없이(큰 사진 메모리 아끼기)
void yccToRgbInterleaved(const Image3<float>& ycc, Matrix m, float* out);
Image3<float> rgbInterleavedToYcc(const float* rgb, int h, int w, Matrix m);
// luma 는 HLG 시스템 감마 가중(파이썬 기본 bt2020 그대로).
template <class T>
Image3<T> toNits(const Image3<T>& rgb, Transfer t, Matrix luma = Matrix::BT2020);
float pqToNitsF(float v); // PQ 신호 한 값 → nits(float 계산, toNits 와 같은 식)
// YCbCr → RGB 한 점(float). yccToRgb 의 점 계산과 같은 식(미리보기를 한 번에 훑을 때).
struct YccToRgb1 {
  float kr, kb, kg, cr2, cb2;
  explicit YccToRgb1(Matrix m);
  std::array<float, 3> operator()(float y, float cb, float cr) const {
    float r = y + cr2 * cr, b = y + cb2 * cb;
    return {r, (y - kr * r - kb * b) / kg, b};
  }
};
template <class T>
Image3<T> fromNits(const Image3<T>& nits, Transfer t, Matrix luma = Matrix::BT2020);

Image toLinear(const Image& ycc, const Color& c);
// 선형(nits, double) → 0 아래 자르고 → 인코딩 → YCbCr float32 (pipeline.from_linear)
Image fromLinear(const Image3<double>& nits, const Color& c);
Image fromLinear(const Image& nits, const Color& c);
// 깜빡임 고치기 왕복: 선형(float) × exp(logGain + map) (double) → 다시 인코딩 (render_video.deflickered,
// pipeline.deflicker). map 없으면(nullptr) 장 전체 곱 하나.
Image applyGainLinear(const Image& ycc, const Color& c, double logGain, const Plane* map);
// 1/down 솎은 선형 밝기 (pipeline.lin_luma)
Plane linLuma(const Image& ycc, const Color& c, int down = 4);

} // namespace vn
