// gpu_cuda*.cu 가 같이 쓰는 것(CUDA 판 안쪽 전용): 타일 크기·장치 함수, GPU 버퍼·평면, GPU 사본 관리 입구,
// 여러 파일이 띄우는 커널. 커널은 kernels.metal 과 같은 식·같은 타일 구조.
#pragma once

#include "gpu.h"
#include "gpu_consts.h"
#include "gpu_host.h"

#include <cuda_runtime.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#include "even.h"
#include "extras.h"
#include "filters.h"
#include "frameout.h"
#include "lang.h"
#include "noise_profile.h"
#include "pool.h"
#include "prof.h"
#include "pyramid.h"
#include "stack.h"
#include "stars.h"
#include "stats.h"

namespace vn::gpu::cu {

// ---------------------------------------------------------------- 커널 쪽

struct Dims {
  int w, h;
};

constexpr int TW = 32, TH = 16, HALO = 7;
constexpr int LW = TW + 2 * HALO, LH = TH + 2 * HALO;
constexpr int GR = 8;
constexpr int GW = TW + 2 * GR, GH = TH + 2 * GR;
constexpr int BH = 2;
constexpr int BW5 = TW + 2 * BH, BH5 = TH + 2 * BH;
constexpr int WH = 2;
constexpr int WW = TW + 2 * WH, WHH = TH + 2 * WH;
constexpr int BLK = 8, BLK_N = 64, BLK_PER_TG = 4;

__device__ __forceinline__ int reflectIdx(int i, int n) {
  if (i >= 0 && i < n) return i;
  if (n == 1) return 0;
  int p = 2 * n, m = i % p;
  if (m < 0) m += p;
  return m < n ? m : p - 1 - m;
}

__device__ __forceinline__ float interp(float x, const float* xp, const float* fp, int n) {
  if (x < xp[0] || n == 1) return fp[0];
  if (x >= xp[n - 1]) return fp[n - 1];
  int j = 0;
  while (xp[j + 1] <= x) ++j;
  return fp[j] + (fp[j + 1] - fp[j]) / (xp[j + 1] - xp[j]) * (x - xp[j]);
}

__device__ __forceinline__ int tileLi() { return int(threadIdx.y) * TW + int(threadIdx.x); }

__device__ __forceinline__ float clip01(float v) { return fminf(fmaxf(v, 0.0f), 1.0f); }
__device__ __forceinline__ float pqToNits(float v) {
  float p = powf(clip01(v), 1.0f / PQ_M2);
  return GK_PQ_PEAK_NITS * powf(fmaxf(p - PQ_C1, 0.0f) / (PQ_C2 - PQ_C3 * p), 1.0f / PQ_M1);
}
__device__ __forceinline__ float nitsToPq(float n) {
  float y = powf(fmaxf(n, 0.0f) / GK_PQ_PEAK_NITS, PQ_M1);
  return powf((PQ_C1 + PQ_C2 * y) / (1.0f + PQ_C3 * y), PQ_M2);
}
__device__ __forceinline__ float hlgToScene(float v) {
  v = clip01(v);
  return v <= 0.5f ? v * v / 3.0f : (expf((v - HLG_C) / HLG_A) + HLG_B) / 12.0f;
}
__device__ __forceinline__ float sceneToHlg(float e) {
  e = clip01(e);
  return e <= 1.0f / 12 ? sqrtf(3.0f * e) : HLG_A * logf(fmaxf(12.0f * e - HLG_B, 1e-12f)) + HLG_C;
}

struct ConvParams {
  int w, h, r, mode;
};
struct BlockParams {
  int w, bw, bh;
};
// 밝기 가운데 값(stats.h median5 / medianSmall 과 같은 값). 이웃 0~4장.
struct MedPtrs {
  const float* p[5];
};

constexpr int CONV_MAX_R = 8; // convTile 반지름 한도(호스트가 넘기 전에 확인)

// 여러 파일이 띄우는 커널(정의는 gpu_cuda_denoise.cu·gpu_cuda_stats.cu)
__global__ void blur5Full(const float* x, float* out, Dims dm);
__global__ void convTile(const float* x, float* out, const float* k, ConvParams pr);
__global__ void medianK(MedPtrs m, int n, float* out, unsigned long long count);
// 칸 통계 커널 한 번(결과는 so·bo 로)
void launchBlocks(const float* band, const float* guide, int w, int bw, int bh, float* so, float* bo);

// ---------------------------------------------------------------- 호스트 쪽

// CUDA 오류면 던짐(메모리 부족은 OutOfMemory — 렌더가 띠·CPU 로 다시 돌림)
void check(cudaError_t e, const char* what);

// 이 스레드의 스트림(per-thread 기본 스트림)
inline cudaStream_t stream() { return cudaStreamPerThread; }

// GPU 버퍼(스트림 순서 할당 — 함수 끝에 스트림 순서대로 놓음). shared 가 있으면 남겨 둔 GPU 사본을 빌려 쓰는 것(놓지
// 않음).
struct DBuf {
  void* p = nullptr;
  size_t bytes = 0;
  std::shared_ptr<DBuf> shared;
  DBuf() = default;
  explicit DBuf(size_t b) : bytes(std::max<size_t>(b, 4)) {
    check(cudaMallocAsync(&p, bytes, stream()), vn::tr("할당", "allocate"));
  }
  DBuf(DBuf&& o) noexcept : p(o.p), bytes(o.bytes), shared(std::move(o.shared)) { o.p = nullptr; }
  DBuf& operator=(DBuf&& o) noexcept {
    std::swap(p, o.p);
    std::swap(bytes, o.bytes);
    std::swap(shared, o.shared);
    return *this;
  }
  DBuf(const DBuf&) = delete;
  ~DBuf() {
    if (p && !shared) cudaFreeAsync(p, stream());
  }
  float* f() const { return static_cast<float*>(p); }
  static DBuf borrow(const std::shared_ptr<DBuf>& s) {
    DBuf b;
    b.p = s->p;
    b.bytes = s->bytes;
    b.shared = s;
    return b;
  }
};

// n 칸을 m 점으로 늘릴 때 점마다 왼쪽 칸 번호·남는 몫(even.cpp 칸 지도와 같은 값)
void axisMapH(int n, int m, std::vector<int>& idx, std::vector<double>& frac);

DBuf upload(const void* h, size_t bytes);
template <class V>
DBuf upAny(const V& v) {
  return upload(v.data(), v.size() * sizeof(v[0]));
}
// 큰 평면이면 GPU 사본이 있는지 보고 빌려 씀, 없으면 올림
DBuf upPlane(const Plane& p);
// GPU 함수 결과(d → host 로 내림)를 이 스레드의 "바로 앞 결과"로 기록. d 는 그 뒤에도 그대로 씀(같은 GPU 버퍼를 빌림).
void recordOut(const Plane& host, DBuf& d);
DBuf upVec(const std::vector<float>& v);
void downTo(void* h, const DBuf& d, size_t bytes);
void finish(const char* what);
// 결과 평면 그릇: DeviceOnly 범위의 큰 평면은 호스트 메모리 없이(DeviceShell — 큰 장이면 장마다 잡아만 두던 호스트
// 메모리가 큼)
Plane outPlane(int h, int w);
// 결과 평면 하나 내보내기: 보통은 내리고 "바로 앞 결과"로 기록. DeviceOnly 범위면 안 내리고 GPU 사본만 남김(keep 과
// 같음, 평면은 호스트 값 없는 DeviceShell — CPU 가 읽으려면 toHost).
void emit(Plane& host, DBuf& d);

// GPU 함수 하나의 범위: 들어올 때 세대 +1(바로 앞 함수 결과는 이번까지 빌려 쓸 수 있음), 나갈 때 그보다 오래된 것 버림
struct CallScope {
  const char* prevFn;
  explicit CallScope(const char* fn);
  ~CallScope();
};

inline dim3 grid2(int w, int h, dim3 b) { return dim3((w + b.x - 1) / b.x, (h + b.y - 1) / b.y); }
const dim3 PX(32, 8);    // 점마다 커널
const dim3 TILE(TW, TH); // 타일 커널
inline dim3 tiles(int w, int h) { return dim3((w + TW - 1) / TW, (h + TH - 1) / TH); }

struct DP { // GPU 평면
  DBuf b;
  int h = 0, w = 0;
  Dims d() const { return {w, h}; }
};
inline DP newDP(int h, int w) { return {DBuf(size_t(h) * w * sizeof(float)), h, w}; }
// 이미 올린 버퍼를 빌려 쓰는 평면(소유 안 함)
struct View {
  const float* p;
  int h, w;
  Dims d() const { return {w, h}; }
};
inline View view(const DP& d) { return {d.b.f(), d.h, d.w}; }

} // namespace vn::gpu::cu
