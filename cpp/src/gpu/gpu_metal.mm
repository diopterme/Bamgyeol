// gpu.h 의 Metal 판 바탕: 문맥·셰이더 컴파일(kernels.metal 을 실행 중에, Metal 도구 없이 됨, 프로세스마다 처음 한 번),
// 버퍼 감싸기·스레드별 큐, 켜기 확인, Metal 에서 할 것 없는 함수들. 계산 함수는 gpu_metal_<단계>.mm.

#include <unistd.h>

#include "kernels_src.h"

#include "gpu_metal.h"

namespace vn::gpu {

using namespace mtl;

namespace {

void compileKernels(Ctx& c) {
  NSError* err = nil;
  MTLCompileOptions* opt = [MTLCompileOptions new];
  opt.fastMathEnabled = NO; // 근사 수학 끔(나눗셈·제곱근·pow 를 CPU 판과 가깝게)
  id<MTLLibrary> lib = [c.dev newLibraryWithSource:[NSString stringWithUTF8String:KERNELS_SRC] options:opt error:&err];
  if (!lib)
    throw std::runtime_error(std::string(vn::tr("GPU 셰이더 컴파일 실패: ", "GPU shader compile failed: ")) +
                             err.localizedDescription.UTF8String);
  for (NSString* name in [lib functionNames]) {
    id<MTLComputePipelineState> p = [c.dev newComputePipelineStateWithFunction:[lib newFunctionWithName:name]
                                                                         error:&err];
    if (!p)
      throw std::runtime_error(std::string(vn::tr("GPU 파이프라인 실패: ", "GPU pipeline failed: ")) + name.UTF8String);
    c.ps[name.UTF8String] = p;
  }
}

size_t pageSize() {
  static const size_t p = size_t(getpagesize());
  return p;
}

} // namespace

namespace mtl {

Ctx& ctx() {
  static Ctx* c = [] {
    auto* c = new Ctx;
    c->dev = MTLCreateSystemDefaultDevice();
    if (!c->dev) return c;
    try {
      compileKernels(*c);
    } catch (const std::exception& e) {
      std::fprintf(stderr, "그래픽 카드에서 계산을 못 해 CPU 로 합니다(%s)\n", e.what());
      c->dev = nil;
      c->ps.clear();
    }
    return c;
  }();
  return *c;
}

[[noreturn]] void noMemory(size_t bytes) {
  throw OutOfMemory(vn::tr("GPU(Metal) 메모리를 못 잡았습니다(out of memory): ",
                           "Could not allocate GPU (Metal) memory (out of memory): ") +
                    std::to_string(bytes >> 20) + "MB");
}

id<MTLBuffer> checked(id<MTLBuffer> b, size_t bytes) {
  if (!b) noMemory(bytes);
  return b;
}

Buf wrap(const float* p, size_t n, bool writeBack) {
  Ctx& c = ctx();
  size_t bytes = n * sizeof(float), page = pageSize();
  Buf r;
  r.n = n;
  if (bytes >= pool::POOL_MIN && reinterpret_cast<uintptr_t>(p) % page == 0) {
    r.b = [c.dev newBufferWithBytesNoCopy:const_cast<float*>(p)
                                   length:(bytes + page - 1) / page * page
                                  options:MTLResourceStorageModeShared
                              deallocator:nil];
  }
  if (!r.b) {
    r.b = [c.dev newBufferWithBytes:p length:std::max<size_t>(bytes, 4) options:MTLResourceStorageModeShared];
    if (writeBack) r.back = const_cast<float*>(p);
  }
  if (!r.b) noMemory(bytes);
  return r;
}

void writeBack(const Buf& b) {
  if (b.back) std::memcpy(b.back, b.b.contents, b.n * sizeof(float));
}

id<MTLBuffer> scratch(size_t n) {
  id<MTLBuffer> b = [ctx().dev newBufferWithLength:std::max<size_t>(n * sizeof(float), 4)
                                           options:MTLResourceStorageModePrivate];
  if (!b) noMemory(n * sizeof(float));
  return b;
}

struct QueueHolder {
  id<MTLCommandQueue> q = [ctx().dev newCommandQueue];
};
id<MTLCommandQueue> myQueue() {
  thread_local QueueHolder h;
  return h.q;
}

} // namespace mtl

bool available() {
  try {
    return ctx().dev != nil;
  } catch (...) {
    return false;
  }
}

bool enabled() { return host::wanted() && available(); }

double deviceMemoryGb() { return 0; }

bool worthIt(size_t pixels) { return pixels >= GPU_MIN_PIXELS && enabled(); }

bool encodeFrame(const Image&, int, double, uint64_t, Matrix, int, std::vector<uint16_t>&, std::vector<uint8_t>&, int&,
                 int&) {
  return false; // CPU 판이 함
}
bool encodeSupported() { return false; }

void keep(const Plane&) {} // 메모리 공유라 남길 것 없음
void keep(const Image&) {}
void forget(const Image&) {}
bool noiseCells(const Plane&, const std::vector<const Plane*>&, int, int, size_t, std::vector<float>&) { return false; }
bool evenPred(const Plane&, const Plane&, const PlaneD&, Plane&) { return false; } // double 이 없어 같은 값 못 냄
bool evenFinish(const Plane&, const Plane&, const std::vector<double>&, const std::vector<double>&, float, float, float,
                Plane&) {
  return false;
}
DeviceOnly::DeviceOnly() : prev_(false) {}
DeviceOnly::~DeviceOnly() {}
void toHost(const Plane&) {}
void toHost(const Image&) {}

} // namespace vn::gpu
