// GPU 커널(Metal·CUDA)이 같이 쓰는 숫자. 값과 float 형은 CPU 판과 같게 — 형을 바꾸면(double 등) 결과 화소가 바뀜.
// kernels.metal 은 실행 중 컴파일이라 CMake 가 이 파일을 셰이더 소스 앞에 붙임(#include 대신), CUDA·Metal 호스트는
// #include.
#ifndef VN_GPU_CONSTS_H
#define VN_GPU_CONSTS_H

#ifdef __METAL_VERSION__
#define VN_GPU_CONST constant // 셰이더 전역 상수는 constant 주소 공간
#else
#define VN_GPU_CONST constexpr
#endif

// PQ(ST 2084)·HLG(BT.2100) 전달 함수 (color.cpp 와 같은 식)
VN_GPU_CONST float PQ_M1 = 2610.0f / 16384, PQ_M2 = 2523.0f / 4096 * 128;
VN_GPU_CONST float PQ_C1 = 3424.0f / 4096, PQ_C2 = 2413.0f / 4096 * 32, PQ_C3 = 2392.0f / 4096 * 32;
VN_GPU_CONST float HLG_A = 0.17883277f, HLG_B = 0.28466892f, HLG_C = 0.55991073f;
VN_GPU_CONST float GK_PQ_PEAK_NITS = 10000.0f;
VN_GPU_CONST float GK_HLG_PEAK_NITS = 1000.0f; // color.cpp HLG_PEAK_NITS
// HLG 시스템 감마와 그 −1: 1.2f − 1.0f 는 0.2f 와 float 값이 달라 따로 적음
VN_GPU_CONST float GK_HLG_GAMMA = 1.2f, GK_HLG_GAMMA_M1 = 0.2f;
VN_GPU_CONST float GK_SDR_WHITE_NITS = 203.0f, GK_SDR_GAMMA = 2.4f; // color.h SDR_WHITE_NITS·SDR_GAMMA
// HLG 시스템 감마의 밝기 가중은 늘 BT.2020(color.cpp weights)
VN_GPU_CONST float GK_LUMA2020_R = 0.2627f, GK_LUMA2020_B = 0.0593f;

VN_GPU_CONST float GK_MAD_TO_SIGMA = 1.4826f; // noise_profile.h MAD_TO_SIGMA
VN_GPU_CONST float GK_STILL_K = 2.5f;         // 움직임 없는 곳: |dy0| < GK_STILL_K × sy (stack_noise.cpp)

#ifndef __METAL_VERSION__
#include "color.h"
#include "noise_profile.h"
static_assert(GK_MAD_TO_SIGMA == vn::MAD_TO_SIGMA, "CPU 판과 같은 값");
static_assert(GK_SDR_WHITE_NITS == float(vn::SDR_WHITE_NITS) && GK_SDR_GAMMA == float(vn::SDR_GAMMA),
              "CPU 판과 같은 값");
#endif

#endif
