// vncore 묶기 파일들(bind*.cpp)이 같이 쓰는 것: 파이썬 ↔ C++ 값 바꾸기, 묶음별 등록 함수.
#pragma once

#include <map>
#include <type_traits>
#include <pybind11/stl.h>

#include "convert.h"
#include "denoise.h"
#include "even.h"
#include "filters.h"
#include "noise_profile.h"
#include "parallel.h"
#include "pyramid.h"
#include "stars.h"
#include "stack.h"
#include "color.h"
#include "align.h"
#include "flow.h"
#include "dust.h"
#include "extras.h"
#include "pipeline.h"
#include "render.h"
#include "frameout.h"
#include "flicker.h"
#include "gpu/gpu.h"

namespace vn::bind {

inline std::vector<NoiseProfile> toProfiles(const py::object& o) {
  std::vector<NoiseProfile> v;
  for (auto p : o) v.push_back(toProfile(p.cast<py::dict>()));
  return v;
}

inline py::list fromProfiles(const std::vector<NoiseProfile>& v) {
  py::list l;
  for (auto& p : v) l.append(fromProfile(p));
  return l;
}

inline py::list fromPlanes(const std::vector<Plane>& v) {
  py::list l;
  for (auto& p : v) l.append(fromGrid(p));
  return l;
}

inline DenoiseKnobs knobs(double la, double ca, std::array<double, 3> by, double sharpen, double grain, bool twoPass,
                          double starKeep, double edges, double amount) {
  DenoiseKnobs k;
  k.lumaAmount = la;
  k.chromaAmount = ca;
  k.bySize = by;
  k.sharpen = sharpen;
  k.grain = grain;
  k.twoPass = twoPass;
  k.starKeep = starKeep;
  k.edges = edges;
  k.amount = amount;
  return k;
}

// 하늘 변환 ↔ 파이썬 튜플: ("none",) / ("affine", m6) / ("curved", cx10, cy10, h, w)
inline py::tuple fromModel(const SkyModel& t) {
  if (t.kind == SkyModel::Affine) return py::make_tuple("affine", std::vector<double>(t.m.begin(), t.m.end()));
  if (t.kind == SkyModel::Curved)
    return py::make_tuple("curved", std::vector<double>(t.cx.begin(), t.cx.end()),
                          std::vector<double>(t.cy.begin(), t.cy.end()), t.h, t.w);
  return py::make_tuple("none");
}

inline SkyModel toModel(const py::tuple& t) {
  SkyModel m;
  auto kind = t[0].cast<std::string>();
  if (kind == "affine") {
    auto v = t[1].cast<std::vector<double>>();
    std::copy_n(v.begin(), 6, m.m.begin());
    m.kind = SkyModel::Affine;
  } else if (kind == "curved") {
    auto cx = t[1].cast<std::vector<double>>(), cy = t[2].cast<std::vector<double>>();
    std::copy_n(cx.begin(), AL_CURVE_TERMS, m.cx.begin());
    std::copy_n(cy.begin(), AL_CURVE_TERMS, m.cy.begin());
    m.h = t[3].cast<int>();
    m.w = t[4].cast<int>();
    m.kind = SkyModel::Curved;
  }
  return m;
}

inline Points toPoints(const py::object& o) {
  Points p;
  if (o.is_none()) return p;
  auto a = o.cast<ArrD>();
  for (py::ssize_t i = 0; i < a.shape(0); ++i) p.emplace_back(a.at(i, 0), a.at(i, 1));
  return p;
}

// 설정 값 하나 파이썬 ↔ C++ (고르는 설정 = 글)
template <class T>
inline T fromPy(const py::handle& o) {
  if constexpr (std::is_enum_v<T>) {
    T v{};
    parseChoice(o.cast<std::string>(), v);
    return v;
  } else {
    return o.cast<T>();
  }
}
template <class T>
inline py::object toPy(const T& v) {
  if constexpr (std::is_enum_v<T>)
    return py::str(choiceName(v));
  else
    return py::cast(v);
}

// 파이썬 설정 dict → Settings (모르는 이름은 오류, 빠진 이름은 기본값)
inline Settings toSettings(const py::dict& d) {
  Settings s;
  size_t known = 0;
#define VN_GET(T, name, def)      \
  if (d.contains(#name)) {        \
    s.name = fromPy<T>(d[#name]); \
    ++known;                      \
  }
  VN_SETTINGS_FIELDS(VN_GET)
#undef VN_GET
  if (known != d.size())
    for (auto kv : d) {
      auto k = kv.first.cast<std::string>();
      bool found = false;
#define VN_HAS(T, name, def) found = found || k == #name;
      VN_SETTINGS_FIELDS(VN_HAS)
#undef VN_HAS
      if (!found) throw std::invalid_argument("모르는 설정: " + k);
    }
  validate(s);
  return s;
}

inline Color toColorDict(const py::dict& d) {
  return Color{parseTransfer(d["transfer"].cast<std::string>()), parseMatrix(d["matrix"].cast<std::string>())};
}

inline std::vector<double> toFrameW(const py::object& o) {
  return o.is_none() ? std::vector<double>() : o.cast<std::vector<double>>();
}

// Renderer 가 끝낸 장 → (장, 결과) 또는 (장, 저장 코드값, 미리보기)
inline py::object doneToPy(Renderer::Done& got, bool planar) {
  if (!got) return py::none();
  auto& o = got->second;
  if (!o.encoded) return py::make_tuple(got->first, planar ? fromImagePlanes(o.img) : fromImage(o.img));
  const Encoded& e = o.enc;
  py::array_t<uint16_t> c(std::vector<py::ssize_t>{3, e.h, e.w});
  std::copy(e.codes.begin(), e.codes.end(), c.mutable_data());
  py::array_t<uint8_t> pv(std::vector<py::ssize_t>{e.ph, e.pw, 3});
  std::copy(e.prev.begin(), e.prev.end(), pv.mutable_data());
  return py::make_tuple(got->first, c, pv);
}

// 묶음별 등록(bind_<묶음>.cpp)
void bindColor(py::module_& m);    // 깜빡임 곱 넣기·색(선형 빛)
void bindFilters(py::module_& m);  // 흐림·대역 탑·노이즈 표·별(시험용)
void bindDenoise(py::module_& m);  // 한 장 다듬기
void bindStack(py::module_& m);    // 겹치기
void bindFlicker(py::module_& m);  // 깜빡임
void bindAlign(py::module_& m);    // 맞추기(하늘·조각마다)
void bindExtras(py::module_& m);   // 잡티·별 밝게·기울기·핫픽셀
void bindPipeline(py::module_& m); // 한 장 처리 묶음
void bindRender(py::module_& m);   // 창 처리기(Renderer)
void bindFrameOut(py::module_& m); // 저장·미리보기 계산

} // namespace vn::bind
