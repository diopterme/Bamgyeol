// numpy ↔ Plane/Image 복사. 파이썬 (H,W,3) 인터리브 ↔ C++ 채널 분리.
#pragma once
#include <pybind11/numpy.h>
#include <pybind11/pybind11.h>

#include "noise_profile.h"
#include "plane.h"

namespace py = pybind11;

using ArrF = py::array_t<float, py::array::c_style | py::array::forcecast>;
using ArrD = py::array_t<double, py::array::c_style | py::array::forcecast>;

inline vn::Plane toPlane(const ArrF& a) {
  if (a.ndim() != 2) throw std::invalid_argument("2차원 배열이어야 합니다");
  vn::Plane p(int(a.shape(0)), int(a.shape(1)), vn::uninit);
  std::copy_n(a.data(), p.size(), p.v.data());
  return p;
}

inline vn::PlaneD toPlaneD(const ArrD& a) {
  if (a.ndim() != 2) throw std::invalid_argument("2차원 배열이어야 합니다");
  vn::PlaneD p(int(a.shape(0)), int(a.shape(1)));
  std::copy_n(a.data(), p.size(), p.v.data());
  return p;
}

inline vn::Image toImage(const ArrF& a) {
  if (a.ndim() != 3 || a.shape(2) != 3) throw std::invalid_argument("(H, W, 3) 배열이어야 합니다");
  int h = int(a.shape(0)), w = int(a.shape(1));
  vn::Image im{vn::Plane(h, w, vn::uninit), vn::Plane(h, w, vn::uninit), vn::Plane(h, w, vn::uninit)};
  const float* s = a.data();
  float *d0 = im[0].v.data(), *d1 = im[1].v.data(), *d2 = im[2].v.data();
  vn::parallelEach(size_t(h) * w, [&](size_t i) { d0[i] = s[i * 3], d1[i] = s[i * 3 + 1], d2[i] = s[i * 3 + 2]; });
  return im;
}

// (3, H, W) 평면 ↔ Image(평면 복사만)
inline vn::Image toImagePlanes(const ArrF& a) {
  if (a.ndim() != 3 || a.shape(0) != 3) throw std::invalid_argument("(3, H, W) 배열이어야 합니다");
  int h = int(a.shape(1)), w = int(a.shape(2));
  size_t n = size_t(h) * w;
  vn::Image im{vn::Plane(h, w, vn::uninit), vn::Plane(h, w, vn::uninit), vn::Plane(h, w, vn::uninit)};
  for (int c = 0; c < 3; ++c) std::copy_n(a.data() + c * n, n, im[c].v.data());
  return im;
}

inline py::array_t<float> fromImagePlanes(const vn::Image& im) {
  int h = im[0].h, w = im[0].w;
  size_t n = size_t(h) * w;
  py::array_t<float> a({3, h, w});
  float* d = a.mutable_data();
  vn::parallelFor(3, [&](int c0, int c1) {
    for (int c = c0; c < c1; ++c) std::copy_n(im[c].v.data(), n, d + c * n);
  });
  return a;
}

template <class T>
inline py::array_t<T> fromGrid(const vn::Grid<T>& p) {
  py::array_t<T> a({p.h, p.w});
  std::copy_n(p.v.data(), p.size(), a.mutable_data());
  return a;
}

inline py::array_t<float> fromImage(const vn::Image& im) {
  int h = im[0].h, w = im[0].w;
  py::array_t<float> a({h, w, 3});
  float* d = a.mutable_data();
  const float *s0 = im[0].v.data(), *s1 = im[1].v.data(), *s2 = im[2].v.data();
  vn::parallelEach(size_t(h) * w, [&](size_t i) { d[i * 3] = s0[i], d[i * 3 + 1] = s1[i], d[i * 3 + 2] = s2[i]; });
  return a;
}

template <class T>
inline std::array<vn::Grid<T>, 3> toImage3(const py::array_t<T, py::array::c_style | py::array::forcecast>& a) {
  if (a.ndim() != 3 || a.shape(2) != 3) throw std::invalid_argument("(H, W, 3) 배열이어야 합니다");
  int h = int(a.shape(0)), w = int(a.shape(1));
  std::array<vn::Grid<T>, 3> im{vn::Grid<T>(h, w), vn::Grid<T>(h, w), vn::Grid<T>(h, w)};
  for (size_t i = 0; i < size_t(h) * w; ++i)
    for (int c = 0; c < 3; ++c) im[c].v[i] = a.data()[i * 3 + c];
  return im;
}

template <class T>
inline py::array_t<T> fromImage3(const std::array<vn::Grid<T>, 3>& im) {
  int h = im[0].h, w = im[0].w;
  py::array_t<T> a({h, w, 3});
  for (size_t i = 0; i < size_t(h) * w; ++i)
    for (int c = 0; c < 3; ++c) a.mutable_data()[i * 3 + c] = im[c].v[i];
  return a;
}

inline py::array_t<double> fromVec(const std::vector<double>& v) {
  py::array_t<double> a(v.size());
  std::copy(v.begin(), v.end(), a.mutable_data());
  return a;
}

inline std::vector<double> toVec(const ArrD& a) { return {a.data(), a.data() + a.size()}; }

inline py::dict fromProfile(const vn::NoiseProfile& p) {
  size_t nb = p.sigma.size(), nk = nb ? p.sigma[0].size() : 0;
  py::array_t<double> s({nb, nk});
  for (size_t i = 0; i < nb; ++i) std::copy(p.sigma[i].begin(), p.sigma[i].end(), s.mutable_data() + i * nk);
  py::dict d;
  d["edges"] = fromVec(p.edges);
  d["sigma"] = s;
  return d;
}

inline vn::NoiseProfile toProfile(const py::dict& d) {
  vn::NoiseProfile p;
  p.edges = toVec(d["edges"].cast<ArrD>());
  auto s = d["sigma"].cast<ArrD>();
  if (s.ndim() != 2) throw std::invalid_argument("노이즈 표 모양이 맞지 않습니다");
  for (py::ssize_t i = 0; i < s.shape(0); ++i)
    p.sigma.emplace_back(s.data() + i * s.shape(1), s.data() + (i + 1) * s.shape(1));
  return p;
}

inline std::vector<vn::Image> toImages(const py::object& seq) {
  std::vector<vn::Image> v;
  for (auto o : seq) v.push_back(toImage(o.cast<ArrF>()));
  return v;
}

inline std::vector<const vn::Image*> ptrs(const std::vector<vn::Image>& v) {
  std::vector<const vn::Image*> p;
  for (auto& im : v) p.push_back(&im);
  return p;
}
