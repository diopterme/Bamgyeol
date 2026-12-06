#include "color.h"
#include "lang.h"
#include "parallel.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace vn {

namespace {
// preview.py / colorio.py
const double M1 = 2610.0 / 16384, M2 = 2523.0 / 4096 * 128;
const double C1 = 3424.0 / 4096, C2 = 2413.0 / 4096 * 32, C3 = 2392.0 / 4096 * 32;
const double HLG_A = 0.17883277, HLG_B = 0.28466892, HLG_C = 0.55991073;
const double HLG_PEAK_NITS = 1000.0, HLG_GAMMA = 1.2;

void weights(Matrix m, double& kr, double& kb) {
  kr = m == Matrix::BT2020 ? 0.2627 : 0.2126;
  kb = m == Matrix::BT2020 ? 0.0593 : 0.0722;
}

template <class T>
T clip01(T v) {
  return std::min(std::max(v, T(0)), T(1));
}

template <class T>
T pqToNits(T v) {
  T p = std::pow(clip01(v), T(1 / M2));
  return T(10000.0) * std::pow(std::max(p - T(C1), T(0)) / (T(C2) - T(C3) * p), T(1 / M1));
}

template <class T>
T nitsToPq(T n) {
  T y = std::pow(std::max(n, T(0)) / T(10000.0), T(M1));
  return std::pow((T(C1) + T(C2) * y) / (T(1) + T(C3) * y), T(M2));
}

template <class T>
T hlgToScene(T v) {
  v = clip01(v);
  return v <= T(0.5) ? v * v / T(3.0) : (std::exp((v - T(HLG_C)) / T(HLG_A)) + T(HLG_B)) / T(12.0);
}

template <class T>
T sceneToHlg(T e) {
  e = clip01(e);
  return e <= T(1.0 / 12) ? std::sqrt(T(3) * e)
                          : T(HLG_A) * std::log(std::max(T(12) * e - T(HLG_B), T(1e-12))) + T(HLG_C);
}

} // namespace

Transfer parseTransfer(const std::string& s) {
  if (s == "pq") return Transfer::PQ;
  if (s == "hlg") return Transfer::HLG;
  if (s == "sdr") return Transfer::SDR;
  throw std::invalid_argument(vn::tr("모르는 밝기 방식: ", "Unknown transfer function: ") + s);
}

Matrix parseMatrix(const std::string& s) {
  if (s == "bt2020") return Matrix::BT2020;
  if (s == "bt709") return Matrix::BT709;
  throw std::invalid_argument(vn::tr("모르는 색 행렬: ", "Unknown color matrix: ") + s);
}

namespace {
// 행렬 상수(파이썬처럼 double 로 계산한 뒤 T 로)
template <class T>
struct Mat {
  T kr, kb, kg, cr2, cb2;
  explicit Mat(Matrix m) {
    double r, b;
    weights(m, r, b);
    kr = T(r), kb = T(b), kg = T(1 - r - b), cr2 = T(2 * (1 - r)), cb2 = T(2 * (1 - b));
  }
};

template <class T>
using Px = std::array<T, 3>;

template <class T>
inline Px<T> yccToRgbPx(const Px<T>& v, const Mat<T>& k) {
  T r = v[0] + k.cr2 * v[2], b = v[0] + k.cb2 * v[1];
  return {r, (v[0] - k.kr * r - k.kb * b) / k.kg, b};
}

template <class T>
inline Px<T> rgbToYccPx(const Px<T>& v, const Mat<T>& k) {
  T y = k.kr * v[0] + k.kg * v[1] + k.kb * v[2];
  return {y, (v[2] - y) / k.cb2, (v[0] - y) / k.cr2};
}

template <class T>
inline Px<T> toNitsPx(const Px<T>& v, Transfer t, const Mat<T>& l) {
  if (t == Transfer::HLG) {
    Px<T> s{hlgToScene(v[0]), hlgToScene(v[1]), hlgToScene(v[2])};
    T ys = l.kr * s[0] + l.kg * s[1] + l.kb * s[2];
    T g = std::pow(std::max(ys, T(1e-9)), T(HLG_GAMMA - 1));
    return {T(HLG_PEAK_NITS) * s[0] * g, T(HLG_PEAK_NITS) * s[1] * g, T(HLG_PEAK_NITS) * s[2] * g};
  }
  Px<T> o;
  for (int c = 0; c < 3; ++c)
    o[c] = t == Transfer::PQ ? pqToNits(v[c]) : T(SDR_WHITE_NITS) * std::pow(clip01(v[c]), T(SDR_GAMMA));
  return o;
}

template <class T>
inline Px<T> fromNitsPx(const Px<T>& v, Transfer t, const Mat<T>& l) {
  if (t == Transfer::HLG) {
    Px<T> rel;
    for (int c = 0; c < 3; ++c) rel[c] = std::max(v[c] / T(HLG_PEAK_NITS), T(0));
    T yd = l.kr * rel[0] + l.kg * rel[1] + l.kb * rel[2];
    T ys = std::pow(std::max(yd, T(1e-9)), T(1 / HLG_GAMMA));
    T f = ys / std::max(yd, T(1e-9));
    return {sceneToHlg(rel[0] * f), sceneToHlg(rel[1] * f), sceneToHlg(rel[2] * f)};
  }
  Px<T> o;
  for (int c = 0; c < 3; ++c)
    o[c] = t == Transfer::PQ ? nitsToPq(v[c]) : std::pow(clip01(v[c] / T(SDR_WHITE_NITS)), T(1 / SDR_GAMMA));
  return o;
}

// 픽셀마다 f(값 3개) → 새 이미지(중간 이미지 없이)
template <class T, class U, class F>
Image3<U> perPixel(const Image3<T>& in, F f) {
  Image3<U> out{Grid<U>(in[0].h, in[0].w), Grid<U>(in[0].h, in[0].w), Grid<U>(in[0].h, in[0].w)};
  parallelEach(in[0].size(), [&](size_t i) {
    Px<U> o = f(Px<T>{in[0].v[i], in[1].v[i], in[2].v[i]});
    for (int c = 0; c < 3; ++c) out[c].v[i] = o[c];
  });
  return out;
}
} // namespace

template <class T>
Image3<T> yccToRgb(const Image3<T>& ycc, Matrix m) {
  Mat<T> k(m);
  return perPixel<T, T>(ycc, [&](const Px<T>& v) { return yccToRgbPx(v, k); });
}

template <class T>
Image3<T> rgbToYcc(const Image3<T>& rgb, Matrix m) {
  Mat<T> k(m);
  return perPixel<T, T>(rgb, [&](const Px<T>& v) { return rgbToYccPx(v, k); });
}

void yccToRgbInterleaved(const Image3<float>& ycc, Matrix m, float* out) {
  Mat<float> k(m);
  parallelEach(ycc[0].size(), [&](size_t i) {
    Px<float> o = yccToRgbPx(Px<float>{ycc[0].v[i], ycc[1].v[i], ycc[2].v[i]}, k);
    out[3 * i] = o[0], out[3 * i + 1] = o[1], out[3 * i + 2] = o[2];
  });
}

Image3<float> rgbInterleavedToYcc(const float* rgb, int h, int w, Matrix m) {
  Mat<float> k(m);
  Image3<float> out{Plane(h, w, uninit), Plane(h, w, uninit), Plane(h, w, uninit)};
  parallelEach(size_t(h) * w, [&](size_t i) {
    Px<float> o = rgbToYccPx(Px<float>{rgb[3 * i], rgb[3 * i + 1], rgb[3 * i + 2]}, k);
    for (int c = 0; c < 3; ++c) out[c].v[i] = o[c];
  });
  return out;
}

float pqToNitsF(float v) { return pqToNits(v); }

YccToRgb1::YccToRgb1(Matrix m) {
  Mat<float> k(m);
  kr = k.kr, kb = k.kb, kg = k.kg, cr2 = k.cr2, cb2 = k.cb2;
}

template <class T>
Image3<T> toNits(const Image3<T>& rgb, Transfer t, Matrix luma) {
  Mat<T> l(luma);
  return perPixel<T, T>(rgb, [&](const Px<T>& v) { return toNitsPx(v, t, l); });
}

template <class T>
Image3<T> fromNits(const Image3<T>& nits, Transfer t, Matrix luma) {
  Mat<T> l(luma);
  return perPixel<T, T>(nits, [&](const Px<T>& v) { return fromNitsPx(v, t, l); });
}

Image toLinear(const Image& ycc, const Color& c) {
  Mat<float> k(c.matrix), l(Matrix::BT2020);
  return perPixel<float, float>(ycc, [&](const Px<float>& v) { return toNitsPx(yccToRgbPx(v, k), c.transfer, l); });
}

// 0 아래 자름 → 인코딩 → YCbCr → float
template <class T>
static Px<float> fromLinearPx(Px<T> v, const Color& c, const Mat<T>& k, const Mat<T>& l) {
  for (auto& x : v) x = std::max(x, T(0));
  Px<T> y = rgbToYccPx(fromNitsPx(v, c.transfer, l), k);
  return {float(y[0]), float(y[1]), float(y[2])};
}

Image fromLinear(const Image3<double>& nits, const Color& c) {
  Mat<double> k(c.matrix), l(Matrix::BT2020);
  return perPixel<double, float>(nits, [&](const Px<double>& v) { return fromLinearPx(v, c, k, l); });
}

Image fromLinear(const Image& nits, const Color& c) {
  Mat<float> k(c.matrix), l(Matrix::BT2020);
  return perPixel<float, float>(nits, [&](const Px<float>& v) { return fromLinearPx(v, c, k, l); });
}

Image applyGainLinear(const Image& ycc, const Color& c, double logGain, const Plane* map) {
  Mat<float> kf(c.matrix), lf(Matrix::BT2020);
  Mat<double> kd(c.matrix), ld(Matrix::BT2020);
  const double scale = std::exp(logGain);
  Image out{Plane(ycc[0].h, ycc[0].w), Plane(ycc[0].h, ycc[0].w), Plane(ycc[0].h, ycc[0].w)};
  parallelEach(ycc[0].size(), [&](size_t i) {
    Px<float> lin = toNitsPx(yccToRgbPx(Px<float>{ycc[0].v[i], ycc[1].v[i], ycc[2].v[i]}, kf), c.transfer, lf);
    double g = map ? std::exp(logGain + double(map->v[i])) : scale;
    Px<float> o = fromLinearPx(Px<double>{double(lin[0]) * g, double(lin[1]) * g, double(lin[2]) * g}, c, kd, ld);
    for (int k = 0; k < 3; ++k) out[k].v[i] = o[k];
  });
  return out;
}

Plane linLuma(const Image& ycc, const Color& c, int down) {
  int h = (ycc[0].h + down - 1) / down, w = (ycc[0].w + down - 1) / down;
  Image small;
  for (int k = 0; k < 3; ++k) {
    small[k] = Plane(h, w);
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) small[k].at(y, x) = ycc[k].at(y * down, x * down);
  }
  Image lin = toLinear(small, c);
  Plane out(h, w);
  const float a = 0.2627f, b = 0.6780f, d = 0.0593f;
  parallelEach(out.size(), [&](size_t i) { out.v[i] = a * lin[0].v[i] + b * lin[1].v[i] + d * lin[2].v[i]; });
  return out;
}

#define VN_COLOR(T)                                              \
  template Image3<T> yccToRgb(const Image3<T>&, Matrix);         \
  template Image3<T> rgbToYcc(const Image3<T>&, Matrix);         \
  template Image3<T> toNits(const Image3<T>&, Transfer, Matrix); \
  template Image3<T> fromNits(const Image3<T>&, Transfer, Matrix);
VN_COLOR(float)
VN_COLOR(double)

} // namespace vn
