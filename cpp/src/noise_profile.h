// 대역 × 밝기 구간 노이즈 σ표 (lab/noise_profile.py).
#pragma once
#include <cstdint>
#include <vector>

#include "plane.h"

namespace vn {

constexpr int NP_BLOCK = 8;
constexpr int NP_BINS = 24;
constexpr double NP_FLAT_PERCENTILE = 20;
constexpr int NP_MIN_BLOCKS = 12;
constexpr float MAD_TO_SIGMA = 1.4826f;
constexpr int NP_COARSE_FROM = 2;
constexpr double NP_COARSE_RATIO = 0.55;
// noise_profile._calibration() 값(난수 씨앗 0 기반) — 다시 계산하지 말고 그대로 씀.
constexpr double NP_CALIB = 1.154660092859338;

struct NoiseProfile {
  std::vector<double> edges;              // NP_BINS + 1
  std::vector<std::vector<double>> sigma; // [대역][구간]
};

std::vector<double> brightnessEdges(const Plane& guide, int nBins = NP_BINS);
// 8×8 칸 통계(σ, 평균 밝기) → 밝기 구간마다 평평한 칸 σ (profileBand 의 뒷부분)
std::vector<double> profileFromStats(const std::vector<float>& sigma, const std::vector<double>& bright,
                                     const std::vector<double>& edges);
std::vector<double> profileBand(const Plane& band, const Plane& guide, const std::vector<double>& edges);
NoiseProfile measure(const Plane& channel, const Plane& luma, int levels, const std::vector<double>* edges = nullptr);
// 같은 luma 로 여러 채널을 잴 때: 경계·안내판(gaussian_levels)을 미리 만들어 넘김(결과 같음).
NoiseProfile measureWith(const Plane& channel, const std::vector<Plane>& guides, const std::vector<double>& edges,
                         int levels);
// GPU 판 measureWith 여럿(같은 luma): 피라미드·칸 통계를 GPU 에서 한 번에. 부르는 쪽이 gpu::worthIt 확인.
std::vector<NoiseProfile> measureGpu(const std::vector<const Plane*>& channels, const Plane& luma,
                                     const std::vector<double>& edges, int levels);
Plane sigmaMap(const NoiseProfile& p, int band, const Plane& guide);
// 노이즈 재는 곳(화면 겹쳐 보기): 밝기 luma 의 가장 고운 대역 8×8 칸 중 자동 기록이 쓰는 칸(밝기 구간마다 σ 하위
// NP_FLAT_PERCENTILE %, 칸이 NP_MIN_BLOCKS 개 넘는 구간만) = 1. [bh][bw], bh = luma.h / 8.
std::vector<uint8_t> flatBlocks(const Plane& luma, int& bh, int& bw);

} // namespace vn
