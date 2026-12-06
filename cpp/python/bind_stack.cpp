// vncore 묶기: 겹치기, 깜빡임.

#include "bind_common.h"

namespace vn::bind {

void bindStack(py::module_& m) {
  // stack
  m.def("background_guide", [](const ArrF& ref, const py::object& others) {
    auto o = toImages(others);
    return fromGrid(backgroundGuide(toImage(ref), ptrs(o)));
  });
  m.def("spatial_cap", [](const ArrF& ref) { return fromGrid(spatialCap(toImage(ref))); });
  m.def("binned_stats", [](const ArrF& values, const ArrF& guide) {
    Plane med, sig;
    binnedStats(toPlane(values), toPlane(guide), med, sig);
    return py::make_tuple(fromGrid(med), fromGrid(sig));
  });
  m.def("pixel_noise", [](const ArrF& ref, const py::object& others) {
    auto o = toImages(others);
    return fromImage(pixelNoise(toImage(ref), ptrs(o)));
  });
  m.def("patch_noise", [](const ArrF& ref, const py::object& others) {
    auto o = toImages(others);
    return fromImage(patchNoise(toImage(ref), ptrs(o)));
  });
  m.def("detail_mismatch", [](const ArrF& ref, const ArrF& other, const ArrF& guide) {
    return fromGrid(detailMismatch(toImage(ref), toImage(other), toPlane(guide)));
  });
  m.def(
      "coarse_mismatch",
      [](const ArrF& ref, const ArrF& other, const ArrF& psig, double allow) {
        return fromGrid(coarseMismatch(toImage(ref), toImage(other), toImage(psig), allow));
      },
      py::arg("ref"), py::arg("other"), py::arg("patch_sigma"), py::arg("flicker_allow") = 0.0);
  m.def(
      "similar_weights",
      [](const ArrF& ref, const ArrF& other, const ArrF& psig, double strength, double ghost, py::object guide,
         double allow) {
        Plane g;
        if (!guide.is_none()) g = toPlane(guide.cast<ArrF>());
        return fromGrid(similarWeights(toImage(ref), toImage(other), toImage(psig), strength, ghost,
                                       guide.is_none() ? nullptr : &g, allow));
      },
      py::arg("ref"), py::arg("other"), py::arg("patch_sigma"), py::arg("strength") = ST_SIMILAR_T,
      py::arg("ghost") = 0.0, py::arg("guide") = py::none(), py::arg("flicker_allow") = 0.0);
  m.def(
      "similar",
      [](const ArrF& ref, const py::object& others, double strength, double ghost, py::object fw, double allow,
         double even) {
        auto o = toImages(others);
        std::vector<double> w;
        if (!fw.is_none()) w = fw.cast<std::vector<double>>();
        auto r = similar(toImage(ref), ptrs(o), strength, ghost, fw.is_none() ? nullptr : &w, allow, nullptr, even);
        if (even > 0) return py::object(py::make_tuple(fromImage(r.out), fromGrid(r.den), fromGrid(r.scale)));
        return py::object(py::make_tuple(fromImage(r.out), fromGrid(r.den)));
      },
      py::arg("ref"), py::arg("others"), py::arg("strength") = ST_SIMILAR_T, py::arg("ghost") = 0.0,
      py::arg("frame_weights") = py::none(), py::arg("flicker_allow") = 0.0, py::arg("even") = 0.0);
  m.def(
      "match_light",
      [](const ArrF& ref, const ArrF& other, int cell) {
        Image o = toImage(other);
        matchLight(cellMeans(toPlane(ref[py::make_tuple(py::ellipsis(), 0)].cast<ArrF>()), cell), o, cell);
        return fromImage(o);
      },
      py::arg("ref"), py::arg("other"), py::arg("cell"));
  m.def(
      "reject",
      [](const py::object& frames, const ArrF& sigma, double k, int iters, const py::object& refAt) {
        auto f = toImages(frames);
        auto r = reject(ptrs(f), toImage(sigma), k, iters, refAt.is_none() ? -1 : refAt.cast<int>());
        return py::make_tuple(fromImage(r.out), fromImage(r.kept));
      },
      py::arg("frames"), py::arg("sigma"), py::arg("k") = ST_REJECT_K, py::arg("iters") = ST_REJECT_ITERS,
      py::arg("ref_at") = py::none());
  m.def("mean", [](const py::object& frames) {
    auto f = toImages(frames);
    return fromImage(meanFrames(ptrs(f)));
  });
  m.def("trails", [](const py::object& frames) {
    auto f = toImages(frames);
    return fromImage(trails(ptrs(f)));
  });
}

namespace {

// 깜빡임: 시간 계열 (T, …) → (T, C)
Series toSeries(const ArrD& a) {
  Series s(int(a.shape(0)), int(a.size() / std::max<py::ssize_t>(a.shape(0), 1)));
  std::copy_n(a.data(), a.size(), s.v.data());
  return s;
}
py::array_t<double> fromSeries(const Series& s, std::vector<py::ssize_t> shape) {
  py::array_t<double> a(shape);
  std::copy(s.v.begin(), s.v.end(), a.mutable_data());
  return a;
}
std::vector<py::ssize_t> shapeOf(const py::array& a) {
  return std::vector<py::ssize_t>(a.shape(), a.shape() + a.ndim());
}
std::vector<PlaneD> toLumas(const ArrD& a) {
  if (a.ndim() != 3) throw std::invalid_argument("lumas 는 (T, H, W)");
  std::vector<PlaneD> v;
  size_t hw = size_t(a.shape(1)) * a.shape(2);
  for (py::ssize_t t = 0; t < a.shape(0); ++t) {
    PlaneD p(int(a.shape(1)), int(a.shape(2)));
    std::copy_n(a.data() + t * hw, hw, p.v.data());
    v.push_back(std::move(p));
  }
  return v;
}

// 밝기 재기·곱 계열
void bindFlickerLevels(py::module_& m) {
  m.def(
      "level",
      [](const ArrD& y, py::object grid) {
        int gy = 1, gx = 1;
        if (!grid.is_none()) std::tie(gy, gx) = grid.cast<std::pair<int, int>>();
        auto v = level(toPlaneD(y), gy, gx);
        py::array_t<double> a({gy, gx});
        std::copy(v.begin(), v.end(), a.mutable_data());
        return a;
      },
      py::arg("lin_y"), py::arg("grid") = py::none());
  m.def(
      "cell_noise",
      [](const ArrD& lumas, std::pair<int, int> grid) {
        auto ls = toLumas(lumas);
        Series hv(int(ls.size()), grid.first * grid.second);
        for (size_t f = 0; f < ls.size(); ++f) {
          std::vector<double> h;
          level(ls[f], grid.first, grid.second, &h);
          std::copy(h.begin(), h.end(), hv.v.begin() + f * hv.c);
        }
        auto v = cellNoise(hv);
        py::array_t<double> a({grid.first, grid.second});
        std::copy(v.begin(), v.end(), a.mutable_data());
        return a;
      },
      py::arg("lumas"), py::arg("grid"));
  m.def(
      "shrink",
      [](const ArrD& cells, const ArrD& sigma) {
        std::vector<double> sg(sigma.data(), sigma.data() + sigma.size());
        return fromSeries(shrink(toSeries(cells), sg), shapeOf(cells));
      },
      py::arg("cell_gains"), py::arg("sigma"));
  m.def(
      "smooth_curve",
      [](const ArrD& lg, int window) { return fromSeries(smoothCurve(toSeries(lg), window), shapeOf(lg)); },
      py::arg("log_levels"), py::arg("window") = FL_WINDOW);
  m.def(
      "gains",
      [](const ArrD& lv, int window, py::object rc, py::object limit) {
        return fromSeries(gains(toSeries(lv), window, rc.is_none() ? -1.0 : rc.cast<double>(),
                                limit.is_none() ? 0.0 : limit.cast<double>()),
                          shapeOf(lv));
      },
      py::arg("levels"), py::arg("window") = FL_WINDOW, py::arg("real_change") = py::none(),
      py::arg("limit") = py::none());
  m.def(
      "global_from_cells",
      [](const ArrD& cells, int window) { return fromVec(globalFromCells(toSeries(cells), window)); },
      py::arg("cell_levels"), py::arg("window") = FL_WINDOW);
}

// 사건·지나가는 것·칸 맞춤
void bindFlickerCells(py::module_& m) {
  m.def("is_event", [](const std::vector<double>& g) {
    auto e = isEvent(g);
    py::array_t<bool> a(e.size());
    for (size_t i = 0; i < e.size(); ++i) a.mutable_data()[i] = e[i];
    return a;
  });
  m.def("without_passing", [](const ArrF& lumas) {
    if (lumas.ndim() != 3) throw std::invalid_argument("lumas 는 (T, H, W)");
    int t = int(lumas.shape(0)), h = int(lumas.shape(1)), w = int(lumas.shape(2));
    size_t hw = size_t(h) * w;
    std::vector<Plane> v;
    for (int i = 0; i < t; ++i) {
      Plane p(h, w);
      std::copy_n(lumas.data() + i * hw, hw, p.v.data());
      v.push_back(std::move(p));
    }
    auto o = withoutPassing(v);
    py::array_t<float> a({py::ssize_t(t), py::ssize_t(h), py::ssize_t(w)});
    for (int i = 0; i < t; ++i) std::copy(o[i].v.begin(), o[i].v.end(), a.mutable_data() + i * hw);
    return a;
  });
  m.def(
      "pair_shape_diff",
      [](const ArrD& lumas, int reach, std::pair<int, int> grid) {
        auto v = pairShapeDiff(toLumas(lumas), reach, grid.first, grid.second);
        py::array_t<double> a({py::ssize_t(lumas.shape(0)), py::ssize_t(2 * reach + 1), py::ssize_t(grid.first),
                               py::ssize_t(grid.second)});
        std::copy(v.begin(), v.end(), a.mutable_data());
        return a;
      },
      py::arg("lumas"), py::arg("reach") = FL_MATCH_REACH, py::arg("grid") = std::pair<int, int>{FL_GY, FL_GX});
  m.def(
      "matched_gains",
      [](const ArrD& lv, const ArrD& lumas, int reach, double rc, py::object limit, double ce,
         std::pair<int, int> grid) {
        double lim = limit.is_none() ? 0.0 : limit.cast<double>();
        return fromSeries(matchedGains(toSeries(lv), toLumas(lumas), reach, rc, lim, ce, grid.first, grid.second),
                          shapeOf(lv));
      },
      py::arg("levels"), py::arg("lumas"), py::arg("reach") = FL_MATCH_REACH, py::arg("real_change") = FL_REAL_CHANGE,
      py::arg("limit") = py::none(), py::arg("cloud_even") = 0.0, py::arg("grid") = std::pair<int, int>{FL_GY, FL_GX});
  m.def("gain_map", [](const ArrD& cells, std::pair<int, int> shape) {
    std::vector<double> v(cells.data(), cells.data() + cells.size());
    return fromGrid(gainMap(v, int(cells.shape(0)), int(cells.shape(1)), shape.first, shape.second));
  });
}

} // namespace

void bindFlicker(py::module_& m) {
  bindFlickerLevels(m);
  bindFlickerCells(m);
}

} // namespace vn::bind
