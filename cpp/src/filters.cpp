#include "filters.h"

#include <algorithm>
#include <cmath>

#include "gpu/gpu.h"
#include "parallel.h"

namespace vn {

int edgeIndex(int i, int n, Edge e) {
  if (i >= 0 && i < n) return i;
  if (e == Edge::Nearest || n == 1) return i < 0 ? 0 : n - 1;
  if (e == Edge::Reflect) {
    int p = 2 * n, m = i % p;
    if (m < 0) m += p;
    return m < n ? m : p - 1 - m;
  }
  int p = 2 * n - 2, m = i % p;
  if (m < 0) m += p;
  return m < n ? m : p - m;
}

std::vector<double> gaussianKernel(double sigma) {
  int r = int(4.0 * sigma + 0.5);
  std::vector<double> k(2 * r + 1);
  double c = -0.5 / (sigma * sigma), s = 0;
  for (int i = -r; i <= r; ++i) s += (k[i + r] = std::exp(c * double(i * i)));
  for (auto& v : k) v /= s;
  return k;
}

// 줄 하나를 양쪽 pad 칸 늘린 double 버퍼로(가운데는 그대로 복사, 끝만 경계 규칙).
template <class T>
static void padLine(const T* src, int n, int before, int after, Edge e, std::vector<double>& buf) {
  buf.resize(size_t(n) + before + after);
  double* b = buf.data() + before;
  for (int i = 0; i < n; ++i) b[i] = double(src[i]);
  for (int i = -before; i < 0; ++i) b[i] = double(src[edgeIndex(i, n, e)]);
  for (int i = n; i < n + after; ++i) b[i] = double(src[edgeIndex(i, n, e)]);
}

static bool symmetric(const std::vector<double>& k) {
  for (size_t i = 0; i < k.size() / 2; ++i)
    if (k[i] != k[k.size() - 1 - i]) return false;
  return true;
}

// 가로(행 안). 대칭 가중이면 scipy 와 같은 순서(가운데 + 먼 짝부터 합)로 더함.
template <class T>
static Grid<T> correlateRows(const Grid<T>& x, const std::vector<double>& k, Edge e) {
  Grid<T> out(x.h, x.w);
  int r = int(k.size()) / 2;
  bool sym = symmetric(k);
  parallelFor(x.h, [&](int a, int b) {
    std::vector<double> buf, acc(x.w);
    for (int y = a; y < b; ++y) {
      padLine(x.row(y), x.w, r, r, e, buf);
      const double* c = buf.data() + r;
      int w = x.w;
      // x 방향으로 한꺼번에(벡터화) — 픽셀마다 더하는 순서는 scipy 와 같음
      if (sym) {
        for (int i = 0; i < w; ++i) acc[i] = c[i] * k[r];
        for (int j = r; j >= 1; --j) {
          double kk = k[r - j];
          for (int i = 0; i < w; ++i) acc[i] += (c[i - j] + c[i + j]) * kk;
        }
      } else {
        std::fill(acc.begin(), acc.end(), 0.0);
        for (int j = -r; j <= r; ++j)
          for (int i = 0; i < w; ++i) acc[i] += c[i + j] * k[j + r];
      }
      T* dst = out.row(y);
      for (int i = 0; i < w; ++i) dst[i] = T(acc[i]);
    }
  });
  return out;
}

// 세로: 출력 행마다 이웃 행들을 통째로 더함(열 단위로 훑지 않아 캐시에 맞음). 픽셀마다 더하는 순서는 가로와 같음.
template <class T>
static Grid<T> correlateCols(const Grid<T>& x, const std::vector<double>& k, Edge e) {
  Grid<T> out(x.h, x.w);
  int r = int(k.size()) / 2, w = x.w;
  bool sym = symmetric(k);
  parallelFor(x.h, [&](int a, int b) {
    std::vector<double> acc(w);
    for (int y = a; y < b; ++y) {
      if (sym) {
        const T* c = x.row(y);
        for (int i = 0; i < w; ++i) acc[i] = double(c[i]) * k[r];
        for (int j = r; j >= 1; --j) {
          const T* up = x.row(edgeIndex(y - j, x.h, e));
          const T* dn = x.row(edgeIndex(y + j, x.h, e));
          double kk = k[r - j];
          for (int i = 0; i < w; ++i) acc[i] += (double(up[i]) + double(dn[i])) * kk;
        }
      } else {
        std::fill(acc.begin(), acc.end(), 0.0);
        for (int j = -r; j <= r; ++j) {
          const T* src = x.row(edgeIndex(y + j, x.h, e));
          for (int i = 0; i < w; ++i) acc[i] += double(src[i]) * k[j + r];
        }
      }
      T* dst = out.row(y);
      for (int i = 0; i < w; ++i) dst[i] = T(acc[i]);
    }
  });
  return out;
}

template <class T>
Grid<T> correlate1d(const Grid<T>& x, const std::vector<double>& k, int axis, Edge e) {
  return axis == 1 ? correlateRows(x, k, e) : correlateCols(x, k, e);
}

// 세로 → 가로 두 번 상관. GPU 켜져 있고 큰 float 평면이면 GPU 판(값 끝자리 다름).
template <class T>
static Grid<T> separable(const Grid<T>& x, const std::vector<double>& k, Edge e) {
  if constexpr (std::is_same_v<T, float>) {
    Grid<T> out;
    if (gpu::worthIt(x.size()) && gpu::separable(x, k, int(e), out)) return out;
  }
  return correlate1d(correlate1d(x, k, 0, e), k, 1, e);
}

template <class T>
Grid<T> blur5(const Grid<T>& x) {
  static const std::vector<double> K = {1 / 16., 4 / 16., 6 / 16., 4 / 16., 1 / 16.};
  return separable(x, K, Edge::Reflect);
}

template <class T>
Grid<T> gaussian(const Grid<T>& x, double sigma, Edge e) {
  if (sigma <= 0) return x;
  return separable(x, gaussianKernel(sigma), e);
}

// scipy NI_UniformFilter1D: 창 [i - n/2, i + n - n/2 - 1], 평균을 이어 더하기로 갱신.
template <class T>
Grid<T> uniform1d(const Grid<T>& x, int n, int axis, Edge e) {
  Grid<T> out(x.h, x.w);
  int before = n / 2, after = n - before - 1;
  double dn = double(n);
  if (axis == 1) {
    parallelFor(x.h, [&](int a, int b) {
      std::vector<double> buf;
      for (int y = a; y < b; ++y) {
        padLine(x.row(y), x.w, before, after, e, buf);
        T* dst = out.row(y);
        double tmp = 0;
        for (int i = 0; i < n; ++i) tmp += buf[i];
        tmp /= dn;
        dst[0] = T(tmp);
        for (int i = 1; i < x.w; ++i) {
          tmp += (buf[i + n - 1] - buf[i - 1]) / dn;
          dst[i] = T(tmp);
        }
      }
    });
    return out;
  }
  // 세로: 열 묶음마다 위에서 아래로 이어 더하기(열마다 따로 계산하는 것과 같은 값)
  parallelFor((x.w + 63) / 64, [&](int a, int b) {
    int x0 = a * 64, x1 = std::min(x.w, b * 64), m = x1 - x0;
    std::vector<double> tmp(m, 0.0);
    for (int j = -before; j <= after; ++j) {
      const T* src = x.row(edgeIndex(j, x.h, e)) + x0;
      for (int i = 0; i < m; ++i) tmp[i] += double(src[i]);
    }
    for (int i = 0; i < m; ++i) {
      tmp[i] /= dn;
      out.row(0)[x0 + i] = T(tmp[i]);
    }
    for (int y = 1; y < x.h; ++y) {
      const T* add = x.row(edgeIndex(y + after, x.h, e)) + x0;
      const T* sub = x.row(edgeIndex(y - before - 1, x.h, e)) + x0;
      T* dst = out.row(y) + x0;
      for (int i = 0; i < m; ++i) {
        tmp[i] += (double(add[i]) - double(sub[i])) / dn;
        dst[i] = T(tmp[i]);
      }
    }
  });
  return out;
}

template <class T>
Grid<T> uniform(const Grid<T>& x, int n, Edge e) {
  return uniform1d(uniform1d(x, n, 0, e), n, 1, e);
}

template <class T>
static Grid<T> max1d(const Grid<T>& x, int axis) {
  Grid<T> out(x.h, x.w);
  parallelFor(x.h, [&](int a, int b) {
    for (int y = a; y < b; ++y) {
      T* dst = out.row(y);
      if (axis == 1) {
        const T* s = x.row(y);
        int w = x.w;
        for (int i = 0; i < w; ++i)
          dst[i] =
              std::max(std::max(s[edgeIndex(i - 1, w, Edge::Reflect)], s[i]), s[edgeIndex(i + 1, w, Edge::Reflect)]);
      } else {
        const T* up = x.row(edgeIndex(y - 1, x.h, Edge::Reflect));
        const T* c = x.row(y);
        const T* dn = x.row(edgeIndex(y + 1, x.h, Edge::Reflect));
        for (int i = 0; i < x.w; ++i) dst[i] = std::max(std::max(up[i], c[i]), dn[i]);
      }
    }
  });
  return out;
}

template <class T>
Grid<T> maximum3(const Grid<T>& x) {
  return max1d(max1d(x, 0), 1);
}

template <class T>
Grid<T> lineMean(const Grid<T>& x, int n, int dy, int dx) {
  Grid<T> out(x.h, x.w);
  int r = n / 2;
  parallelFor(x.h, [&](int a, int b) {
    for (int y = a; y < b; ++y)
      for (int xx = 0; xx < x.w; ++xx) {
        double acc = 0;
        for (int j = -r; j <= r; ++j) {
          int yy = edgeIndex(y + j * dy, x.h, Edge::Reflect);
          int xc = edgeIndex(xx + j * dx, x.w, Edge::Reflect);
          acc += double(x.at(yy, xc));
        }
        out.at(y, xx) = T(acc / n);
      }
  });
  return out;
}

#define VN_INST(T)                                                                     \
  template Grid<T> correlate1d(const Grid<T>&, const std::vector<double>&, int, Edge); \
  template Grid<T> blur5(const Grid<T>&);                                              \
  template Grid<T> gaussian(const Grid<T>&, double, Edge);                             \
  template Grid<T> uniform1d(const Grid<T>&, int, int, Edge);                          \
  template Grid<T> uniform(const Grid<T>&, int, Edge);                                 \
  template Grid<T> maximum3(const Grid<T>&);                                           \
  template Grid<T> lineMean(const Grid<T>&, int, int, int);
VN_INST(float)
VN_INST(double)

} // namespace vn
