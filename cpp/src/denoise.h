// 한 장 다듬기: 피라미드 대역별 위너 2판 (lab/denoise.py, method="pyramid").
#pragma once
#include <array>
#include <vector>

#include "noise_profile.h"
#include "plane.h"

namespace vn {

constexpr int DN_LEVELS = 5;
constexpr int DN_WINDOW = 5;
constexpr double DN_TWO_PASS_SIGMA_SCALE = 0.85;
constexpr int DN_LINE = 7;
// 띠 처리: 피라미드가 1/16 까지 줄이므로 띠 시작은 16 줄 배수, 여백은 영향 반경(줄이기·늘리기·창, 맨 아래 단에서 수십
// 줄 × 16)보다 넉넉히.
constexpr int DN_STRIP_ALIGN = 1 << (DN_LEVELS - 1);
constexpr int DN_STRIP_MARGIN = 256;

struct DenoiseKnobs {
  double lumaAmount = 1, chromaAmount = 1;
  std::array<double, 3> bySize{1, 1, 1};
  double sharpen = 0, grain = 0;
  bool twoPass = true;
  double starKeep = 1, edges = 0, amount = 1;
  const Plane* sigmaScale = nullptr; // 점마다 σ 배율 지도(고르게 다듬기, 장과 같은 크기), 없으면 1
};

// scaleLv = 대역마다 σ 에 곱할 지도(gaussianLevels(σ 배율 지도)), 없으면 1.
Plane denoisePlane(const Plane& plane, const Plane& luma, const NoiseProfile& profile, double amount,
                   const std::array<double, 3>& bySize, bool twoPass, double sharpen, double edges,
                   const std::vector<Plane>* scaleLv = nullptr);
std::vector<NoiseProfile> measureYcc(const Image& ycc, int levels = DN_LEVELS);
// denoiseYcc 를 띠마다(같은 결과, 메모리 적게). rows 는 16 배수로 올림. 별 지키기 켜면 통째로.
Image denoiseStrips(const Image& ycc, const std::vector<NoiseProfile>& profiles, const DenoiseKnobs& k, int rows);
Image denoiseYcc(const Image& ycc, const std::vector<NoiseProfile>& profiles, const DenoiseKnobs& k);
// 큰 사진: 겹치는 조각(램프 이음). 노이즈 표는 전체에서 한 번.
Image denoiseTiled(const Image& ycc, const std::vector<NoiseProfile>& profiles, const DenoiseKnobs& k, int tile = 1024,
                   int overlap = 64);

} // namespace vn
