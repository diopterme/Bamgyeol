// 평면 한 장(행 우선). 파이썬은 (H,W,3) 인터리브, C++는 채널마다 따로.
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <vector>

#include "parallel.h"
#include "pool.h"

namespace vn {

struct Uninit {};
inline constexpr Uninit uninit{};
// GPU 에만 있는 평면(CUDA DeviceOnly 결과): 크기만 있고 호스트 값은 없음(v 가 빔) — 읽으려면 gpu::toHost.
struct DeviceShell {};
inline constexpr DeviceShell deviceShell{};

template <class T>
struct Grid {
  int h = 0, w = 0;
  std::vector<T, PoolAlloc<T>> v; // 큰 평면은 작업 공간 재사용(pool.h)
  // GPU 사본 표(DeviceShell 이거나 그 평면을 내려받은 것): 마지막 사본이 놓이면 GPU 쪽도 놓음. GPU 판이 열쇠로 씀.
  std::shared_ptr<const void> dev;
  Grid() = default;
  Grid(int h_, int w_, T fill = T(0)) : h(h_), w(w_), v(size_t(h_) * w_, fill) {}
  // 바로 전부 덮어쓸 평면: 0 채우기 생략(큰 평면을 쓸데없이 채우지 않게)
  Grid(int h_, int w_, Uninit) : h(h_), w(w_), v(size_t(h_) * w_) {}
  Grid(int h_, int w_, DeviceShell) : h(h_), w(w_) {}
  Grid(const Grid&) = default;
  Grid& operator=(const Grid&) = default;
  // 옮긴 뒤 빈 평면은 크기도 0(size() 가 h·w 라서)
  Grid(Grid&& o) noexcept : h(o.h), w(o.w), v(std::move(o.v)), dev(std::move(o.dev)) { o.h = o.w = 0; }
  Grid& operator=(Grid&& o) noexcept {
    if (this == &o) return *this;
    h = o.h, w = o.w, v = std::move(o.v), dev = std::move(o.dev);
    o.h = o.w = 0;
    return *this;
  }
  size_t size() const { return size_t(h) * w; }
  bool onDeviceOnly() const { return dev && v.empty() && h * w > 0; }
  T* row(int y) { return v.data() + size_t(y) * w; }
  const T* row(int y) const { return v.data() + size_t(y) * w; }
  T& at(int y, int x) { return v[size_t(y) * w + x]; }
  T at(int y, int x) const { return v[size_t(y) * w + x]; }
};

using Plane = Grid<float>;
using PlaneD = Grid<double>;
using Mask = Grid<unsigned char>;
using Image = std::array<Plane, 3>; // 채널 뜻은 쓰는 곳이 정함(YCbCr 또는 선형 RGB)

// [lo, hi) 줄만 복사(띠 처리).
template <class T>
Grid<T> rowsOf(const Grid<T>& g, int lo, int hi) {
  Grid<T> out(hi - lo, g.w, uninit);
  std::copy(g.row(lo), g.row(hi), out.v.begin());
  return out;
}
inline Image rowsOf(const Image& im, int lo, int hi) {
  return {rowsOf(im[0], lo, hi), rowsOf(im[1], lo, hi), rowsOf(im[2], lo, hi)};
}

template <class T, class F>
Grid<T> mapGrid(const Grid<T>& a, F f) {
  Grid<T> out(a.h, a.w, uninit);
  parallelEach(a.size(), [&](size_t i) { out.v[i] = f(a.v[i]); });
  return out;
}

} // namespace vn
