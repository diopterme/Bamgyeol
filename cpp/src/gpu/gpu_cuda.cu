// gpu.h 의 CUDA 판(윈도우·리눅스 NVIDIA) 바탕: 카드 확인·켜기, GPU 버퍼·평면 올리고 내리기, 장 상주(GPU 사본),
// keep·forget·toHost·DeviceOnly. 계산 함수는 gpu_cuda_<단계>.cu, 같이 쓰는 것은 gpu_cuda.cuh.
// Metal(맥)과 달리 GPU 메모리가 따로라 함수마다 입력을 올리고 결과를 내림. 스레드마다 자기 스트림(per-thread 기본
// 스트림, CMake --default-stream per-thread)이라 여러 스레드가 동시에 불러도 됨(Metal 판의 스레드별 큐와 같은 구조).
// 곱·더하기를 합치지 않음(--fmad=false): CPU 판(-ffp-contract=off)과 가깝게.

#include "gpu_cuda.cuh"

namespace vn::gpu {

using namespace cu;

namespace {

thread_local const char* tFn = "기타"; // 지금 도는 GPU 함수(VN_PROF 면 옮긴 양을 함수별로 셈)

// VN_PROF: 함수별 올림·내림 MB(단계 합 자리에 초 대신 MB)
void countPcie(bool up, size_t bytes) {
  if (!profOn() || bytes < pool::POOL_MIN) return;
  profAdd((std::string(up ? "pcie.up(MB) " : "pcie.down(MB) ") + tFn).c_str(), double(bytes) / 1e6);
}

// ---- 장 상주: 평면(호스트 주소)의 GPU 사본 ----
// gKept = keep() 으로 남긴 것(그 평면 메모리가 작업 공간에 돌아갈 때까지).
// gRecent = 각 스레드의 바로 앞 GPU 함수 결과(같은 스레드의 다음 함수 한 번 동안만 빌려 씀, 그 뒤 버림 — keep 하면
// gKept 로). 둘 다 평면 메모리가 놓이면(pool::put → forgetBlock) 바로 지움 → 같은 주소를 다른 평면이 다시 써도 옛
// 사본을 안 씀.
struct Recent {
  std::thread::id owner;
  long gen;
  std::shared_ptr<DBuf> buf;
};
std::mutex gResMu;
std::unordered_map<const void*, std::shared_ptr<DBuf>> gKept;
std::unordered_map<const void*, Recent> gRecent;
std::mutex gHostMu; // toHost 한 번에 하나(같은 평면을 두 스레드가 동시에 내리지 않게)
thread_local long tGen = 0;
thread_local bool tDevOnly = false;

void forgetBlock(void* p, size_t) {
  std::lock_guard<std::mutex> g(gResMu);
  gKept.erase(p);
  gRecent.erase(p);
}

// 평면의 GPU 사본 열쇠: GPU 에만 있던 평면(DeviceShell, 내려받은 뒤에도)은 그 표, 그 밖엔 호스트 주소
const void* keyOf(const Plane& p) { return p.dev ? p.dev.get() : static_cast<const void*>(p.v.data()); }

// GPU 에만 있는 평면의 표: 마지막 사본(평면 복사본들)이 놓이면 남긴 GPU 버퍼도 놓음
std::shared_ptr<const void> devToken() {
  return std::shared_ptr<const void>(new char(0), [](const void* t) {
    {
      std::lock_guard<std::mutex> g(gResMu);
      gKept.erase(t);
    }
    delete static_cast<const char*>(t);
  });
}

std::shared_ptr<DBuf> findCopy(const void* h, size_t bytes) {
  std::lock_guard<std::mutex> g(gResMu);
  auto k = gKept.find(h);
  if (k != gKept.end() && k->second->bytes >= bytes) return k->second;
  auto r = gRecent.find(h);
  if (r != gRecent.end() && r->second.owner == std::this_thread::get_id() && r->second.gen >= tGen - 1 &&
      r->second.buf->bytes >= bytes)
    return r->second.buf;
  return nullptr;
}

// DeviceOnly 범위에서 결과를 GPU 에만 둘 크기인가
bool deviceOnlyOut(size_t pixels) { return tDevOnly && pixels * sizeof(float) >= pool::POOL_MIN; }

} // namespace

namespace cu {

void check(cudaError_t e, const char* what) {
  if (e == cudaSuccess) return;
  std::string msg = std::string("GPU(CUDA) ") + what + ": " + cudaGetErrorString(e);
  if (e == cudaErrorMemoryAllocation) throw OutOfMemory(msg); // 렌더가 띠·CPU 로 다시 돌림
  throw std::runtime_error(msg);
}

DBuf upload(const void* h, size_t bytes) {
  countPcie(true, bytes);
  DBuf d(bytes);
  check(cudaMemcpyAsync(d.p, h, bytes, cudaMemcpyHostToDevice, stream()), vn::tr("올리기", "upload"));
  return d;
}

CallScope::CallScope(const char* fn) : prevFn(tFn) {
  ++tGen;
  tFn = fn;
}
CallScope::~CallScope() {
  tFn = prevFn;
  // 예외로 빠지면 아직 도는 비동기 내리기를 기다림: 부르는 쪽이 받을 호스트 메모리를 놓은 뒤 GPU 가 거기 쓰지 않게
  if (std::uncaught_exceptions() > 0) {
    cudaStreamSynchronize(stream());
    cudaGetLastError();
  }
  std::lock_guard<std::mutex> g(gResMu);
  auto me = std::this_thread::get_id();
  for (auto it = gRecent.begin(); it != gRecent.end();)
    it = it->second.owner == me && it->second.gen < tGen ? gRecent.erase(it) : std::next(it);
}

DBuf upPlane(const Plane& p) {
  size_t bytes = p.size() * sizeof(float);
  if (bytes >= pool::POOL_MIN)
    if (auto s = findCopy(keyOf(p), bytes)) return DBuf::borrow(s);
  if (p.onDeviceOnly())
    throw std::logic_error(
        vn::tr("GPU 에만 있던 평면의 GPU 사본이 없습니다", "GPU copy of a GPU-only plane is missing"));
  return upload(p.v.data(), bytes);
}

void recordOut(const Plane& host, DBuf& d) {
  size_t bytes = host.size() * sizeof(float);
  if (bytes < pool::POOL_MIN || d.shared) return;
  auto sp = std::make_shared<DBuf>(std::move(d));
  d = DBuf::borrow(sp);
  std::lock_guard<std::mutex> g(gResMu);
  gRecent[host.v.data()] = {std::this_thread::get_id(), tGen, sp};
}

DBuf upVec(const std::vector<float>& v) {
  if (v.empty()) throw std::logic_error(vn::tr("GPU 상수 배열이 비었습니다", "GPU constant array is empty"));
  return upload(v.data(), v.size() * sizeof(float));
}
void downTo(void* h, const DBuf& d, size_t bytes) {
  countPcie(false, bytes);
  check(cudaMemcpyAsync(h, d.p, bytes, cudaMemcpyDeviceToHost, stream()), vn::tr("내리기", "download"));
}
void finish(const char* what) {
  check(cudaGetLastError(), what);
  check(cudaStreamSynchronize(stream()), what);
}

Plane outPlane(int h, int w) { return deviceOnlyOut(size_t(h) * w) ? Plane(h, w, deviceShell) : Plane(h, w, uninit); }

void emit(Plane& host, DBuf& d) {
  size_t bytes = host.size() * sizeof(float);
  if (deviceOnlyOut(host.size()) && !d.shared) {
    host = Plane(host.h, host.w, deviceShell);
    host.dev = devToken();
    auto sp = std::make_shared<DBuf>(std::move(d));
    d = DBuf::borrow(sp);
    std::lock_guard<std::mutex> g(gResMu);
    gKept[host.dev.get()] = sp;
    return;
  }
  downTo(host.v.data(), d, bytes);
  recordOut(host, d);
}

} // namespace cu

__global__ void probeKernel(int* p) { *p = 7; }

// 카드가 있어도 이 빌드가 그 세대를 모르면(CMake CUDA 세대 목록 밖) 첫 계산에서 실패 → 시작 때 작은 계산 하나로 확인,
// 안 되면 CPU. 확인한 뒤 판(context)을 지움: 본 프로세스가 GPU 메모리를 쥐고 있지 않게(조각 프로세스가 씀).
bool available() {
  static const bool ok = [] {
    int n = 0;
    if (cudaGetDeviceCount(&n) != cudaSuccess || n <= 0) {
      cudaGetLastError();
      return false;
    }
    int* d = nullptr;
    int h = 0;
    cudaError_t e = cudaMalloc(&d, sizeof(int));
    if (e == cudaSuccess) {
      probeKernel<<<1, 1>>>(d);
      e = cudaGetLastError();
    }
    if (e == cudaSuccess) e = cudaMemcpy(&h, d, sizeof(int), cudaMemcpyDeviceToHost);
    if (d) cudaFree(d);
    cudaGetLastError();
    cudaDeviceReset();
    if (e != cudaSuccess || h != 7) {
      std::fprintf(stderr, "그래픽 카드에서 계산을 못 해 CPU 로 합니다(%s)\n",
                   e != cudaSuccess ? cudaGetErrorString(e) : "값이 다름");
      return false;
    }
    return true;
  }();
  return ok;
}

double deviceMemoryGb() {
  cudaDeviceProp p;
  if (!available() || cudaGetDeviceProperties(&p, 0) != cudaSuccess) return 0;
  return double(p.totalGlobalMem) / double(1ull << 30);
}

namespace {
// 작업 공간(pool)의 큰 덩어리를 고정 메모리로 등록: GPU 로 올리고 내리는 복사가 중간 복사 없이 빨라짐(PCIe).
// 덩어리는 pool 이 다시 쓰므로 등록은 처음 잡을 때 한 번. 실패하면(한도 등) 그냥 일반 메모리로.
void pinBlock(void* p, size_t b) {
  cudaHostRegister(p, b, cudaHostRegisterDefault) == cudaSuccess || cudaGetLastError();
}
void unpinBlock(void* p, size_t) { cudaHostUnregister(p) == cudaSuccess || cudaGetLastError(); }
} // namespace

bool enabled() {
  bool on = host::wanted() && available();
  static std::once_flag hooked;
  if (on) // 놓일 때 GPU 사본 지우기는 늘, 고정 메모리는 VN_NO_PIN 이면 안 함
    std::call_once(hooked, [] {
      bool pin = !std::getenv("VN_NO_PIN");
      pool::setHooks(pin ? pinBlock : nullptr, pin ? unpinBlock : nullptr, forgetBlock);
    });
  return on;
}

// CUDA 는 크기와 상관없이 GPU: 결과를 GPU 에만 두는(DeviceOnly) 단계 뒤에 작은 장이 CPU 판으로 가면 비어 있는 본체
// 사본을 읽어 죽음(1MP 미만 사진·영상). Metal 은 메모리를 같이 써 해당 없음.
bool worthIt(size_t pixels) { return pixels > 0 && enabled(); }

void keep(const Plane& p) {
  size_t bytes = p.size() * sizeof(float);
  if (bytes < pool::POOL_MIN || !enabled()) return; // 작은 평면은 작업 공간 밖이라 놓일 때 알 수 없음 → 안 남김
  const void* h = keyOf(p);
  {
    std::lock_guard<std::mutex> g(gResMu);
    if (gKept.count(h)) return;
    if (p.onDeviceOnly())
      throw std::logic_error(
          vn::tr("GPU 에만 있던 평면의 GPU 사본이 없습니다", "GPU copy of a GPU-only plane is missing"));
    auto r = gRecent.find(h); // 바로 앞 GPU 함수 결과면 그 GPU 버퍼를 그대로
    if (r != gRecent.end() && r->second.owner == std::this_thread::get_id() && r->second.buf->bytes >= bytes) {
      gKept[h] = r->second.buf;
      return;
    }
  }
  const char* fn = tFn;
  tFn = "keep";
  auto sp = std::make_shared<DBuf>(upload(h, bytes));
  tFn = fn;
  finish("keep");
  std::lock_guard<std::mutex> g(gResMu);
  gKept[h] = sp;
}

void keep(const Image& im) {
  for (const Plane& p : im) keep(p);
}

void forget(const Image& im) {
  toHost(im); // 안 내린 GPU 결과면 사본을 버리기 전에 값부터
  std::lock_guard<std::mutex> g(gResMu);
  for (const Plane& p : im) {
    gKept.erase(keyOf(p));
    gRecent.erase(p.v.data());
  }
}

DeviceOnly::DeviceOnly() : prev_(tDevOnly) { tDevOnly = true; }
DeviceOnly::~DeviceOnly() { tDevOnly = prev_; }

void toHost(const Plane& p) {
  if (!p.onDeviceOnly()) return;
  std::lock_guard<std::mutex> one(gHostMu); // 같은 평면을 두 스레드가 동시에 채우지 않게
  if (!p.onDeviceOnly()) return;
  std::shared_ptr<DBuf> b;
  {
    std::lock_guard<std::mutex> g(gResMu);
    b = gKept.at(p.dev.get());
  }
  VN_PROF("gpu.toHost");
  countPcie(false, p.size() * sizeof(float));
  // 호스트 그릇을 이제 잡음(평면 겉은 const 지만 값 채우기는 내용 그대로 보이게 하는 것). GPU 사본은 남김(열쇠 = 표).
  // 만든 GPU 함수는 끝에서 자기 스트림을 기다렸으므로 값은 다 나와 있음.
  auto& m = const_cast<Plane&>(p);
  decltype(m.v) host(p.size());
  check(cudaMemcpyAsync(host.data(), b->p, p.size() * sizeof(float), cudaMemcpyDeviceToHost, stream()),
        vn::tr("내리기", "download"));
  finish("toHost");
  m.v = std::move(host);
}

void toHost(const Image& im) {
  for (const Plane& p : im) toHost(p);
}

} // namespace vn::gpu
