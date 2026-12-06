#include "pool.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <new>
#include <unordered_map>
#include <vector>

namespace vn::pool {

namespace {

std::atomic<BlockHook> gOnMap{nullptr}, gOnUnmap{nullptr}, gOnPut{nullptr};

// 운영체제에서 쪽 단위로 직접 잡고 놓기(맥·리눅스 mmap, 윈도우 VirtualAlloc). 실패면 nullptr.
void* osMap(size_t b) {
#ifdef _WIN32
  void* p = VirtualAlloc(nullptr, b, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
  void* p = mmap(nullptr, b, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
  if (p == MAP_FAILED) p = nullptr;
#endif
  if (p)
    if (BlockHook h = gOnMap.load()) h(p, b);
  return p;
}
void osUnmap(void* p, size_t b) {
  if (BlockHook h = gOnUnmap.load()) h(p, b);
#ifdef _WIN32
  bool ok = VirtualFree(p, 0, MEM_RELEASE) != 0;
#else
  bool ok = munmap(p, b) == 0;
#endif
  // 돌려주기 실패는 메모리만 남고 계산은 그대로 → 멈추지 않고 진단 통로(VN_POOL_STATS)로만 알림
  if (!ok && std::getenv("VN_POOL_STATS")) std::fprintf(stderr, "pool: 메모리 돌려주기 실패(%zu 바이트)\n", b);
}
size_t osPage() {
#ifdef _WIN32
  SYSTEM_INFO si;
  GetSystemInfo(&si);
  return size_t(si.dwPageSize);
#else
  return size_t(sysconf(_SC_PAGESIZE));
#endif
}

// 쓰는 중(live) + 모아 둔(cached) 합이 지금까지 가장 많이 쓴 양(peak live)을 넘지 않게:
// 모아 둔 덩어리가 안 맞는 크기뿐이면 오래 안 쓴 크기부터 돌려주고 새로 잡음 → 메모리는 재사용 안 할 때와 같고 쪽
// 잡기는 줄어듦.
struct Bucket {
  std::vector<void*> blocks;
  size_t lastUse = 0;
};

std::mutex mu;
std::unordered_map<size_t, Bucket> buckets; // 쪽 단위로 올린 크기 → 놓인 덩어리
size_t live = 0, cached = 0, peakLive = 0, clock = 0;
size_t hits = 0, misses = 0;

struct Report { // VN_POOL_STATS=1 이면 끝날 때 재사용 횟수 출력(시험용)
  ~Report() {
    if (std::getenv("VN_POOL_STATS"))
      std::fprintf(stderr, "pool: 재사용 %zu / 새로 %zu, 가장 많이 쓴 양 %.2fGB\n", hits, misses,
                   peakLive / 1073741824.0);
  }
} report;

// VN_POOL_MB = 모아 두는 최대(MB). 숫자가 아니거나 범위 밖이면 기본값(음수를 시프트하면 한도가 아주 커졌음)
size_t limitMb(const char* e) {
  if (!e) return POOL_LIMIT_MB;
  char* end = nullptr;
  long v = std::strtol(e, &end, 10);
  if (end == e || *end != '\0' || v < 0 || v > POOL_MAX_MB) {
    std::fprintf(stderr, "pool: VN_POOL_MB=%s 는 0~%ld 사이 정수가 아니라 기본값 %zu 를 씀\n", e, POOL_MAX_MB,
                 POOL_LIMIT_MB);
    return POOL_LIMIT_MB;
  }
  return size_t(v);
}

size_t limitBytes() {
  static const size_t lim = limitMb(std::getenv("VN_POOL_MB")) << 20;
  return lim;
}

size_t pageRound(size_t b) {
  static const size_t page = osPage();
  return (b + page - 1) / page * page;
}

// cached 를 need 이하로: 오래 안 쓴 크기부터 munmap (mu 잡은 채로)
void evictTo(size_t need) {
  if (cached <= need) return;
  std::vector<std::pair<size_t, size_t>> order; // (lastUse, 크기)
  for (auto& [sz, bk] : buckets)
    if (!bk.blocks.empty()) order.push_back({bk.lastUse, sz});
  std::sort(order.begin(), order.end());
  for (auto& [use, sz] : order) {
    auto& bl = buckets[sz].blocks;
    while (!bl.empty() && cached > need) {
      osUnmap(bl.back(), sz);
      bl.pop_back();
      cached -= sz;
    }
    if (cached <= need) return;
  }
}

} // namespace

void* get(size_t bytes) {
  size_t b = pageRound(bytes);
  {
    std::lock_guard<std::mutex> lk(mu);
    Bucket& bk = buckets[b];
    bk.lastUse = ++clock;
    if (!bk.blocks.empty()) {
      void* p = bk.blocks.back();
      bk.blocks.pop_back();
      cached -= b;
      live += b;
      ++hits;
      return p;
    }
    ++misses;
    // 새로 잡아도 live + cached 가 지금까지의 최대를 안 넘게(최대 자체가 느는 건 진짜로 더 필요할 때뿐)
    size_t room = peakLive > live + b ? peakLive - live - b : 0;
    evictTo(room);
    live += b;
    peakLive = std::max(peakLive, live);
  }
  void* p = osMap(b);
  if (!p) {
    std::lock_guard<std::mutex> lk(mu);
    live -= b;
    throw std::bad_alloc();
  }
  return p;
}

void put(void* p, size_t bytes) {
  if (BlockHook h = gOnPut.load()) h(p, bytes);
  size_t b = pageRound(bytes);
  {
    std::lock_guard<std::mutex> lk(mu);
    live -= b;
    if (cached + b <= limitBytes()) {
      buckets[b].blocks.push_back(p);
      cached += b;
      return;
    }
  }
  osUnmap(p, b);
}

void setHooks(BlockHook onMap, BlockHook onUnmap, BlockHook onPut) {
  gOnMap = onMap;
  gOnUnmap = onUnmap;
  gOnPut = onPut;
}

size_t totalMemoryBytes() {
#ifdef _WIN32
  MEMORYSTATUSEX st;
  st.dwLength = sizeof st;
  GlobalMemoryStatusEx(&st);
  return size_t(st.ullTotalPhys);
#else
  return size_t(sysconf(_SC_PAGE_SIZE)) * size_t(sysconf(_SC_PHYS_PAGES));
#endif
}

} // namespace vn::pool
