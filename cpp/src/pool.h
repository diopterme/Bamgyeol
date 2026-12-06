// 큰 작업 공간 재사용: 띠·장마다 같은 크기 평면을 잡았다 놓으므로, 놓은 덩어리를 크기별로 모아 두고 다음에 그대로 씀.
// 맥 malloc 은 놓은 큰 덩어리를 운영체제에 늦게 돌려줘 메모리가 쌓임(MallocLargeCache 를 끄면 느려짐)
// → 큰 덩어리는 직접 mmap/munmap 하고, 놓은 건 모아 두되 "쓰는 중 + 모아 둔 양"이 지금까지의 최대를 안 넘게 함
//   (안 맞는 크기는 오래 안 쓴 것부터 돌려줌). 모아 두기를 무제한으로 두면 메모리가 늘어남.
#pragma once
#include <cstddef>
#include <memory>
#include <utility>

namespace vn::pool {

constexpr size_t POOL_MIN = size_t(1) << 20; // 이보다 작은 건 보통 malloc
constexpr size_t POOL_LIMIT_MB = 4096;       // 모아 두는 절대 최대(VN_POOL_MB 로 덮어씀, 0 = 재사용 끔)
constexpr long POOL_MAX_MB = 1L << 20;       // VN_POOL_MB 가 받는 최대(1TB)

void* get(size_t bytes);
void put(void* p, size_t bytes);
size_t totalMemoryBytes(); // 이 컴퓨터 실제 메모리
// 큰 덩어리를 운영체제에서 새로 잡은 뒤·돌려주기 전(onMap·onUnmap: CUDA 판이 고정 메모리로 등록 → GPU 복사 빠르게),
// 그리고 쓰던 덩어리를 놓을 때마다(onPut: CUDA 판이 그 평면의 GPU 사본을 지움) 부를 함수. nullptr = 없음.
using BlockHook = void (*)(void* p, size_t bytes);
void setHooks(BlockHook onMap, BlockHook onUnmap, BlockHook onPut = nullptr);

} // namespace vn::pool

namespace vn {

template <class T>
struct PoolAlloc {
  using value_type = T;
  PoolAlloc() = default;
  template <class U>
  PoolAlloc(const PoolAlloc<U>&) {}
  T* allocate(size_t n) {
    size_t b = n * sizeof(T);
    return b >= pool::POOL_MIN ? static_cast<T*>(pool::get(b)) : std::allocator<T>{}.allocate(n);
  }
  void deallocate(T* p, size_t n) {
    size_t b = n * sizeof(T);
    if (b >= pool::POOL_MIN)
      pool::put(p, b);
    else
      std::allocator<T>{}.deallocate(p, n);
  }
  // 값 없이 만들면 초기화 안 함(Grid(h, w, uninit)), 값을 주면 그 값으로
  template <class U>
  void construct(U* p) noexcept {
    ::new (static_cast<void*>(p)) U;
  }
  template <class U, class... A>
  void construct(U* p, A&&... a) {
    ::new (static_cast<void*>(p)) U(std::forward<A>(a)...);
  }
  friend bool operator==(const PoolAlloc&, const PoolAlloc&) { return true; }
};

} // namespace vn
