// Metal 커널 인자 구조체: 호스트(gpu_metal.mm)와 셰이더(kernels.metal)가 같은 배치를 읽음 — 한 곳에만 적음.
// kernels.metal 은 실행 중 컴파일이라 CMake 가 이 파일을 셰이더 소스 앞에 붙임(#include 대신). CUDA 판은 gpu_cuda.cu
// 안에 따로.
#ifndef VN_GPU_PARAMS_H
#define VN_GPU_PARAMS_H

#ifdef __METAL_VERSION__
typedef ulong vn_u64;
typedef uint vn_u32;
#define VN_GPU_PARAM_CONST constant
#else
#include <cstdint>
typedef uint64_t vn_u64;
typedef uint32_t vn_u32;
#define VN_GPU_PARAM_CONST constexpr
#endif

VN_GPU_PARAM_CONST int RJ_MAX = 9; // gpu.h REJECT_MAX(gpu_metal.mm 이 같은지 검사)

struct Dims {
  int w, h;
};

struct WeightParams {
  int w, h, bins;
  float allow, t, cut;
  int hasDetail;
};

struct GainParams {
  int w, h, fullH, r0; // 띠면 r0 = 시작 줄, fullH = 장 높이
  int transfer;        // 0 PQ, 1 HLG, 2 SDR
  float kr, kb, kg, cr2, cb2;
  float logGain;
  int gy, gx; // 칸 수(0 이면 칸 지도 없음)
};

struct WienerParams {
  int w, h, n;
  float m, f; // σ 배수, 결과 배수(선명하게)
  int sc;     // 1 = σ × 배율 지도 sc(고르게 다듬기)
};

struct WarpParams {
  int w, fullH, srcOff, srcRows, r0, rows, maskW;
  int kind;   // 1 아핀, 2 3차 곡면
  float a[6]; // 아핀 이동량: dx = a0 x + a1 y + a2, dy = a3 x + a4 y + a5 (a0 = m0 − 1, a4 = m4 − 1)
  float cx[10], cy[10];
  int hasGround;
  float gx, gy;
  int hasSharp; // 별 둘레 지도(buffer 7): 거기만 하늘 쪽을 Catmull-Rom 4×4 로 섞음(align.cpp sampleCubic 과 같은 식)
  int nc;       // 옮길 채널 수: 3, 또는 1 = 밝기만(s1·s2·o1·o2 안 씀)
};

struct Down2Params {
  int w, h, inW; // 출력 크기, 입력 폭
};

struct BmParams {
  int w, h, nx, ny, pnx, pny, search;
};

struct FlowParams {
  int w, fullH, srcOff, r0, rows, nby, nbx;
};

struct ConvParams {
  int w, h, r, mode;
};

struct BlockParams {
  int w, bw, bh; // 평면 폭, 칸 수(가로·세로)
};

struct RankP {
  int kind, w, groupsPerPlane, tf;
  vn_u64 step, perPlane, hw, count;
  vn_u32 maskAbove;
  int shift, nb;
};

struct Interp1 {
  int n;
  vn_u32 count;
  float mul;
};

struct StillP {
  vn_u32 count;
  int second;
  float mu1, mu2;
};

struct PsigP {
  vn_u32 count;
  float sd1, sd2, base, floorV;
};

struct MedP {
  vn_u32 count;
  int n;
};

struct DarkP {
  int w, h;
  float k, nearK, agreeK;
};

struct LinP {
  int w, h, transfer;
  float kr, kb, kg, cr2, cb2;
};

struct BoostP {
  LinP c;
  float s1, th, maskGain;
  int hasSky;
};

struct RejP {
  int w, h, n, iters, hasStill, hasStars, hasKept, halfW;
  float k;
  float tw[RJ_MAX];
};

struct EchoP {
  int w, h, n, isY;
  float fade[RJ_MAX];
};

#endif
