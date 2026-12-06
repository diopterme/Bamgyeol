// 사진 묶음 계산(C ABI vn_photo.cpp 가 부름): 칸 평균 줄이기, 색 상자·밝기 방식 바꾸기, RAW 현상.
#pragma once
#include <string>
#include <utility>

#include "color.h"
#include "plane.h"

namespace vn {

Image3<float> interleavedToPlanes(const float* rgb, int h, int w); // 인터리브 RGB (h*w*3) → 평면 셋
// loaders.downscale: f×f 칸 평균(남는 줄·칸은 버림)
Image3<float> downscale(const Image3<float>& x, int f);
// colorio.convert: 원본 색·밝기 방식 → 저장 설정(HDR→SDR 이면 확장 라인하르트로 눌러 넣음). 색 상자 = bt709·p3·bt2020
Image3<float> convertColor(const Image3<float>& rgb, Transfer st, const std::string& sp, Transfer dt,
                           const std::string& dp, double peakNits);

bool rawSupported();                           // LibRaw 를 넣고 만들었는지(아니면 아래 둘이 예외)
std::pair<int, int> rawSize(const char* path); // (h, w)
// 현상 → R'G'B'(PQ, 흰색 = 1000nit). small > 0 이면 반 크기 현상 뒤 폭이 small 언저리가 되게 칸 평균(분석용, 고장 점 안
// 고침).
Image3<float> rawRgb(const char* path, int small);

} // namespace vn
