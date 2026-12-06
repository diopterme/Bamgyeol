// vncore 묶기: 깜빡임 곱·색, 흐림·대역 탑·노이즈 표·별, 한 장 다듬기.

#include "bind_common.h"

namespace vn::bind {

void bindColor(py::module_& m) {
  // 깜빡임 곱 넣기(시험용): GPU 켜져 있으면 GPU 판
  m.def(
      "apply_gain",
      [](const ArrF& ycc, const py::dict& color, double lg, py::object cells, int gy, int gx) {
        Image im = toImage(ycc);
        Color c = toColorDict(color);
        std::vector<double> cv;
        if (!cells.is_none()) cv = cells.cast<std::vector<double>>();
        if (gpu::enabled())
          return fromImage(gpu::applyGain(im, c, lg, cells.is_none() ? nullptr : &cv, gy, gx, im[0].h));
        Plane map = cv.empty() ? Plane(im[0].h, im[0].w) : gainMap(cv, gy, gx, im[0].h, im[0].w);
        return fromImage(applyGainLinear(im, c, lg, &map));
      },
      py::arg("ycc"), py::arg("color"), py::arg("log_gain"), py::arg("cells") = py::none(), py::arg("gy") = 0,
      py::arg("gx") = 0);

  // color: float32 이면 float32 계산, float64 이면 float64 (numpy 와 같게)
  auto colorFn = [&m](const char* name, auto fnF, auto fnD) {
    m.def(name, [fnF, fnD](py::array a, const std::string& arg) -> py::object {
      if (a.dtype().is(py::dtype::of<double>())) return fromImage3(fnD(toImage3<double>(a.cast<ArrD>()), arg));
      return fromImage3(fnF(toImage3<float>(a.cast<ArrF>()), arg));
    });
  };
  colorFn(
      "to_nits", [](const Image3<float>& x, const std::string& t) { return toNits(x, parseTransfer(t)); },
      [](const Image3<double>& x, const std::string& t) { return toNits(x, parseTransfer(t)); });
  colorFn(
      "from_nits", [](const Image3<float>& x, const std::string& t) { return fromNits(x, parseTransfer(t)); },
      [](const Image3<double>& x, const std::string& t) { return fromNits(x, parseTransfer(t)); });
  colorFn(
      "ycc_to_rgb_m", [](const Image3<float>& x, const std::string& mm) { return yccToRgb(x, parseMatrix(mm)); },
      [](const Image3<double>& x, const std::string& mm) { return yccToRgb(x, parseMatrix(mm)); });
  colorFn(
      "rgb_to_ycc_m", [](const Image3<float>& x, const std::string& mm) { return rgbToYcc(x, parseMatrix(mm)); },
      [](const Image3<double>& x, const std::string& mm) { return rgbToYcc(x, parseMatrix(mm)); });
  m.def("to_linear",
        [](const ArrF& ycc, const py::dict& c) { return fromImage(toLinear(toImage(ycc), toColorDict(c))); });
  m.def("from_linear", [](py::array nits, const py::dict& c) {
    if (nits.dtype().is(py::dtype::of<double>()))
      return fromImage(fromLinear(toImage3<double>(nits.cast<ArrD>()), toColorDict(c)));
    return fromImage(fromLinear(toImage(nits.cast<ArrF>()), toColorDict(c)));
  });
  m.def("lin_luma", [](const ArrF& ycc, const py::dict& c) { return fromGrid(linLuma(toImage(ycc), toColorDict(c))); });
}

void bindFilters(py::module_& m) {
  // filters (시험용)
  m.def("gaussian_filter", [](const ArrF& x, double s) { return fromGrid(gaussian(toPlane(x), s)); });
  m.def("uniform_filter", [](const ArrF& x, int n) { return fromGrid(uniform(toPlane(x), n)); });
  m.def("maximum_filter3", [](const ArrF& x) { return fromGrid(maximum3(toPlane(x))); });

  // pyramid
  m.def("blur", [](const ArrF& x) { return fromGrid(blur5(toPlane(x))); });
  m.def("build", [](const ArrF& x, int levels) { return fromPlanes(buildPyramid(toPlane(x), levels)); });
  m.def("gaussian_levels", [](const ArrF& x, int levels) { return fromPlanes(gaussianLevels(toPlane(x), levels)); });
  m.def("collapse", [](const std::vector<ArrF>& b) {
    std::vector<Plane> v;
    for (auto& a : b) v.push_back(toPlane(a));
    return fromGrid(collapse(v));
  });

  // noise_profile
  m.def("brightness_edges", [](const ArrF& g) { return fromVec(brightnessEdges(toPlane(g))); });
  m.def("profile_band", [](const ArrF& b, const ArrF& g, const ArrD& e) {
    return fromVec(profileBand(toPlane(b), toPlane(g), toVec(e)));
  });
  m.def(
      "measure",
      [](const ArrF& ch, const ArrF& luma, int levels, py::object edges) {
        std::vector<double> e;
        if (!edges.is_none()) e = toVec(edges.cast<ArrD>());
        return fromProfile(measure(toPlane(ch), toPlane(luma), levels, edges.is_none() ? nullptr : &e));
      },
      py::arg("channel"), py::arg("luma"), py::arg("levels"), py::arg("edges") = py::none());
  m.def("sigma_map",
        [](const py::dict& p, int band, const ArrF& g) { return fromGrid(sigmaMap(toProfile(p), band, toPlane(g))); });

  // stars
  m.def("star_z", [](const ArrF& l) {
    auto s = starZ(toPlane(l));
    return py::make_tuple(fromGrid(s.z), fromGrid(s.detail));
  });
  m.def(
      "star_points",
      [](const ArrF& l, int count, double minZ) {
        auto pts = starPoints(toPlane(l), count, minZ);
        py::array_t<double> a({py::ssize_t(pts.size()), py::ssize_t(2)});
        for (size_t i = 0; i < pts.size(); ++i) {
          a.mutable_at(i, 0) = pts[i].first;
          a.mutable_at(i, 1) = pts[i].second;
        }
        return a;
      },
      py::arg("luma"), py::arg("count") = 400, py::arg("min_z") = STAR_Z * 1.5);
  m.def("star_mask", [](const ArrF& l) { return fromGrid(starMask(toPlane(l))); });
}

void bindDenoise(py::module_& m) {
  // denoise
  m.def(
      "measure_ycc", [](const ArrF& ycc, int levels) { return fromProfiles(measureYcc(toImage(ycc), levels)); },
      py::arg("ycc"), py::arg("levels") = DN_LEVELS);
  m.def(
      "denoise_plane",
      [](const ArrF& plane, const ArrF& luma, const py::dict& prof, double amount, std::array<double, 3> by,
         bool twoPass, double sharpen, int levels, double edges) {
        if (levels != DN_LEVELS) throw std::invalid_argument("levels 는 5만 지원");
        return fromGrid(
            denoisePlane(toPlane(plane), toPlane(luma), toProfile(prof), amount, by, twoPass, sharpen, edges));
      },
      py::arg("plane"), py::arg("luma"), py::arg("profile"), py::arg("amount") = 1.0,
      py::arg("by_size") = std::array<double, 3>{1, 1, 1}, py::arg("two_pass") = true, py::arg("sharpen") = 0.0,
      py::arg("levels") = DN_LEVELS, py::arg("edges") = 0.0);
  m.def(
      "denoise_ycc",
      [](const ArrF& ycc, py::object profiles, double la, double ca, std::array<double, 3> by, double sharpen,
         double grain, bool twoPass, double starKeep, double edges, double amount, py::object sigmaScale) {
        Image im = toImage(ycc);
        auto prof = profiles.is_none() ? measureYcc(im) : toProfiles(profiles);
        DenoiseKnobs k = knobs(la, ca, by, sharpen, grain, twoPass, starKeep, edges, amount);
        Plane sc;
        if (!sigmaScale.is_none()) {
          sc = toPlane(sigmaScale.cast<ArrF>());
          k.sigmaScale = &sc;
        }
        Image out = denoiseYcc(im, prof, k);
        return py::make_tuple(fromImage(out), profiles.is_none() ? py::object(fromProfiles(prof)) : profiles);
      },
      py::arg("ycc"), py::arg("profiles") = py::none(), py::arg("luma_amount") = 1.0, py::arg("chroma_amount") = 1.0,
      py::arg("by_size") = std::array<double, 3>{1, 1, 1}, py::arg("sharpen") = 0.0, py::arg("grain") = 0.0,
      py::arg("two_pass") = true, py::arg("star_keep") = 1.0, py::arg("edges") = 0.0, py::arg("amount") = 1.0,
      py::arg("sigma_scale") = py::none());
  m.def(
      "denoise_tiled",
      [](const ArrF& ycc, int tile, int overlap, py::object profiles, double la, double ca, std::array<double, 3> by,
         double sharpen, double grain, bool twoPass, double starKeep, double edges, double amount) {
        Image im = toImage(ycc);
        auto prof = profiles.is_none() ? measureYcc(im) : toProfiles(profiles);
        return fromImage(
            denoiseTiled(im, prof, knobs(la, ca, by, sharpen, grain, twoPass, starKeep, edges, amount), tile, overlap));
      },
      py::arg("ycc"), py::arg("tile") = 1024, py::arg("overlap") = 64, py::arg("profiles") = py::none(),
      py::arg("luma_amount") = 1.0, py::arg("chroma_amount") = 1.0, py::arg("by_size") = std::array<double, 3>{1, 1, 1},
      py::arg("sharpen") = 0.0, py::arg("grain") = 0.0, py::arg("two_pass") = true, py::arg("star_keep") = 1.0,
      py::arg("edges") = 0.0, py::arg("amount") = 1.0);
}

} // namespace vn::bind
