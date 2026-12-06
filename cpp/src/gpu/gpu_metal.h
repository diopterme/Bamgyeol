// gpu_metal*.mm 이 같이 쓰는 것(Metal 판 안쪽 전용): 문맥·버퍼 감싸기·명령 묶음(Enc)·GPU 평면(DP).
// CPU·GPU 가 메모리를 같이 씀: 큰 평면(작업 공간 재사용 = 쪽 맞춤 mmap)은 복사 없이 그대로 GPU 버퍼로 감쌈.
#pragma once

#import <Metal/Metal.h>

#include "gpu.h"
#include "gpu_consts.h"
#include "gpu_params.h"
#include "gpu_host.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "even.h"
#include "extras.h"
#include "filters.h"
#include "lang.h"
#include "noise_profile.h"
#include "parallel.h"
#include "pyramid.h"
#include "stars.h"
#include "stats.h"
#include "prof.h"
#include "stack.h"

namespace vn::gpu::mtl {

struct Ctx {
  id<MTLDevice> dev = nil;
  std::map<std::string, id<MTLComputePipelineState>> ps;
};

// 문맥은 프로세스 끝까지 놓지 않음. 셰이더 컴파일이 실패하면 GPU 없음으로 기억(부를 때마다 다시 컴파일하지 않게).
Ctx& ctx();

// 평면 메모리를 GPU 버퍼로. 작업 공간 재사용(pool)이 잡은 큰 평면은 쪽 맞춤이라 복사 없이, 작은 건 복사(쓰는 쪽은
// 끝나고 되돌려 씀).
struct Buf {
  id<MTLBuffer> b = nil;
  float* back = nullptr; // 복사본이면 끝나고 여기로 되돌려 씀
  size_t n = 0;
};

// 버퍼를 못 잡으면(nil) 그대로 두면 다음 커널이 엉뚱하게 죽음 → 분명한 문구, 예외 형으로 렌더가 띠로 다시 돌림
[[noreturn]] void noMemory(size_t bytes);
id<MTLBuffer> checked(id<MTLBuffer> b, size_t bytes);
Buf wrap(const float* p, size_t n, bool writeBack);
void writeBack(const Buf& b);
// GPU 작업 버퍼는 매번 새로 잡음: 크기별로 모아 두고 다시 쓰면 작은 장은 조금 빨라도 큰 사진은 붙잡은 메모리 때문에
// 계산이 더 느려짐.
id<MTLBuffer> scratch(size_t n);
// 스레드마다 명령 큐 하나: 한 스레드의 큰 묶음 뒤에 다른 스레드의 작은 묶음이 줄 서지 않게.
id<MTLCommandQueue> myQueue();

class Enc {
 public:
  Enc() {
    cb_ = [myQueue() commandBuffer];
    en_ = [cb_ computeCommandEncoder];
  }
  // 예외로 빠질 때 열린 인코더를 닫지 않고 놓으면 Metal 이 프로세스를 끝냄 → 닫기만(보내지 않음)
  ~Enc() {
    if (!done_) [en_ endEncoding];
  }
  Enc(const Enc&) = delete;
  Enc& operator=(const Enc&) = delete;
  // 버퍼들(순서대로 0..) + 상수들(뒤이어) → (w, h) 격자
  template <class... Ts>
  void run(const char* kernel, int w, int h, std::initializer_list<id<MTLBuffer>> bufs, const Ts&... consts) {
    runList(kernel, w, h, std::vector<id<MTLBuffer>>(bufs), consts...);
  }
  template <class... Ts>
  void runList(const char* kernel, int w, int h, const std::vector<id<MTLBuffer>>& bufs, const Ts&... consts) {
    auto it = ctx().ps.find(kernel);
    if (it == ctx().ps.end())
      throw std::logic_error(std::string(vn::tr("GPU 커널 없음: ", "GPU kernel missing: ")) + kernel);
    [en_ setComputePipelineState:it->second];
    NSUInteger i = 0;
    for (id<MTLBuffer> b : bufs) [en_ setBuffer:b offset:0 atIndex:i++];
    (setBytes(consts, i++), ...);
    NSUInteger tw = it->second.threadExecutionWidth,
               th = std::max<NSUInteger>(1, it->second.maxTotalThreadsPerThreadgroup / tw);
    [en_ dispatchThreads:MTLSizeMake(w, h, 1) threadsPerThreadgroup:MTLSizeMake(tw, std::min<NSUInteger>(th, 8), 1)];
    split(kernel);
  }
  // 타일 커널: (gx, gy) 묶음 × 묶음 하나 (tw, th) 스레드
  template <class... Ts>
  void runTiles(const char* kernel, int gx, int gy, int tw, int th, std::initializer_list<id<MTLBuffer>> bufs,
                const Ts&... consts) {
    auto it = ctx().ps.find(kernel);
    if (it == ctx().ps.end())
      throw std::logic_error(std::string(vn::tr("GPU 커널 없음: ", "GPU kernel missing: ")) + kernel);
    [en_ setComputePipelineState:it->second];
    NSUInteger i = 0;
    for (id<MTLBuffer> b : bufs) [en_ setBuffer:b offset:0 atIndex:i++];
    (setBytes(consts, i++), ...);
    [en_ dispatchThreadgroups:MTLSizeMake(gx, gy, 1) threadsPerThreadgroup:MTLSizeMake(tw, th, 1)];
    split(kernel);
  }
  // VN_GPU_PROF=1: 커널마다 따로 보내 GPU 시간을 커널 이름별로 더함(느려짐, 시험용)
  void split(const char* kernel) {
    static const bool on = std::getenv("VN_GPU_PROF") != nullptr;
    if (!on) return;
    [en_ endEncoding];
    [cb_ commit];
    [cb_ waitUntilCompleted];
    profAdd((std::string("gpu.k.") + kernel).c_str(), cb_.GPUEndTime - cb_.GPUStartTime);
    cb_ = [myQueue() commandBuffer];
    en_ = [cb_ computeCommandEncoder];
  }
  // GPU 평면들을 CPU 쪽 버퍼로 복사(같은 명령 묶음 안에서, 계산 다음)
  void copy(id<MTLBuffer> src, id<MTLBuffer> dst, size_t bytes) {
    [en_ endEncoding];
    id<MTLBlitCommandEncoder> bl = [cb_ blitCommandEncoder];
    [bl copyFromBuffer:src sourceOffset:0 toBuffer:dst destinationOffset:0 size:bytes];
    [bl endEncoding];
    en_ = [cb_ computeCommandEncoder];
  }
  void finish() {
    [en_ endEncoding];
    done_ = true;
    [cb_ commit];
    [cb_ waitUntilCompleted];
    if (profOn()) profAdd("gpu.(GPU 실제 계산)", cb_.GPUEndTime - cb_.GPUStartTime);
    if (cb_.status != MTLCommandBufferStatusCompleted)
      throw std::runtime_error(std::string(vn::tr("GPU 계산 실패: ", "GPU compute failed: ")) +
                               (cb_.error ? cb_.error.localizedDescription.UTF8String : "?"));
  }

 private:
  template <class T>
  void setBytes(const T& v, NSUInteger i) {
    if constexpr (std::is_same_v<T, std::vector<float>>) {
      if (v.empty()) throw std::logic_error(vn::tr("GPU 상수 배열이 비었습니다", "GPU constant array is empty"));
      size_t bytes = v.size() * 4;
      if (bytes <= 4096)
        [en_ setBytes:v.data() length:bytes atIndex:i]; // setBytes 는 4KB 까지
      else
        [en_ setBuffer:checked([ctx().dev newBufferWithBytes:v.data()
                                                      length:bytes
                                                     options:MTLResourceStorageModeShared],
                               bytes)
                offset:0
               atIndex:i];
    } else
      [en_ setBytes:&v length:sizeof(T) atIndex:i];
  }
  id<MTLCommandBuffer> cb_;
  id<MTLComputeCommandEncoder> en_;
  bool done_ = false;
};

template <class DPs>
void copyAll(Enc& e, const DPs& src, const std::vector<Buf>& dst) {
  for (size_t i = 0; i < src.size(); ++i) e.copy(src[i].b, dst[i].b, size_t(src[i].h) * src[i].w * sizeof(float));
}

struct DP { // GPU 평면
  id<MTLBuffer> b = nil;
  int h = 0, w = 0;
  Dims d() const { return {w, h}; }
};
inline DP newDP(int h, int w) { return {scratch(size_t(h) * w), h, w}; }

// kernels.metal 타일·묶음 크기와 같게
constexpr int TILE_W = 32, TILE_H = 16; // TW·TH
constexpr int CONV_MAX_R = 8;           // GR
constexpr int BLK_PER_TG = 4;

} // namespace vn::gpu::mtl
