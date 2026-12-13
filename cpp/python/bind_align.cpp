// vncore 묶기: 맞추기(하늘·조각마다), 잡티·별 밝게·기울기·핫픽셀.

#include "bind_common.h"
#include "preview.h"
#include "steady.h"

namespace vn::bind {

void bindAlign(py::module_& m) {
  // align (하늘)
  m.def(
      "sky_transform",
      [](const ArrF& ref, const ArrF& img, double reach, py::object pr, py::object pi) {
        Points a = toPoints(pr), b = toPoints(pi);
        return fromModel(
            skyTransform(toPlane(ref), toPlane(img), reach, pr.is_none() ? nullptr : &a, pi.is_none() ? nullptr : &b));
      },
      py::arg("ref_y"), py::arg("img_y"), py::arg("reach") = AL_VOTE_RADIUS, py::arg("p_ref") = py::none(),
      py::arg("p_img") = py::none());
  m.def(
      "sky_and_ground",
      [](const ArrF& ref, const ArrF& img, double reach, py::object pr, py::object pi, int rounds, bool ground) {
        Points a = toPoints(pr), b = toPoints(pi);
        SkyGround sg = skyAndGround(toPlane(ref), toPlane(img), reach, pr.is_none() ? nullptr : &a,
                                    pi.is_none() ? nullptr : &b, rounds, ground);
        return py::make_tuple(fromModel(sg.sky), sg.hasGround
                                                     ? py::object(py::make_tuple(sg.ground.first, sg.ground.second))
                                                     : py::none());
      },
      py::arg("ref_y"), py::arg("img_y"), py::arg("reach") = AL_VOTE_RADIUS, py::arg("p_ref") = py::none(),
      py::arg("p_img") = py::none(), py::arg("rounds") = 1, py::arg("ground") = true);
  m.def(
      "keep_sky",
      [](const ArrF& ref, const ArrF& img, const py::tuple& t, const ArrF& mask, bool hasGround) {
        return fromModel(keepSky(toPlane(ref), toPlane(img), toModel(t), toPlane(mask), hasGround));
      },
      py::arg("ref_y"), py::arg("img_y"), py::arg("tform"), py::arg("mask"), py::arg("has_ground") = false);
  m.def("apply_model", [](const py::tuple& t, const ArrD& p) {
    SkyModel md = toModel(t);
    py::array_t<double> out({p.shape(0), py::ssize_t(2)});
    for (py::ssize_t i = 0; i < p.shape(0); ++i) {
      auto q = md.apply(p.at(i, 0), p.at(i, 1));
      out.mutable_at(i, 0) = q.first;
      out.mutable_at(i, 1) = q.second;
    }
    return out;
  });
  m.def("warp", [](const ArrF& img, const py::tuple& t) {
    if (img.ndim() != 3) throw std::invalid_argument("(H, W, C) 배열이어야 합니다");
    int h = int(img.shape(0)), w = int(img.shape(1)), c = int(img.shape(2));
    SkyModel md = toModel(t);
    py::array_t<float> out({h, w, c});
    for (int k = 0; k < c; ++k) {
      Plane p(h, w);
      for (size_t i = 0; i < p.size(); ++i) p.v[i] = img.data()[i * c + k];
      Plane r = warpPlane(p, md);
      for (size_t i = 0; i < r.size(); ++i) out.mutable_data()[i * c + k] = r.v[i];
    }
    return out;
  });
  m.def("sky_evidence", [](const ArrF& r, const ArrF& w, const ArrF& s) {
    return fromGrid(skyEvidence(toPlane(r), toPlane(w), toPlane(s)));
  });
  m.def("sky_mask", [](const ArrF& ev, std::pair<int, int> shape) {
    return fromGrid(skyMask(toPlane(ev), shape.first, shape.second));
  });
  m.def(
      "align_sky_ground",
      [](const ArrF& img, const py::tuple& t, const ArrF& mask, py::object ground, py::object sharp) {
        std::pair<double, double> g;
        if (!ground.is_none()) g = ground.cast<std::pair<double, double>>();
        Plane sp = sharp.is_none() ? Plane() : toPlane(sharp.cast<ArrF>());
        return fromImage(alignSkyGround(toImage(img), toModel(t), toPlane(mask), ground.is_none() ? nullptr : &g,
                                        sharp.is_none() ? nullptr : &sp));
      },
      py::arg("img"), py::arg("tform"), py::arg("mask"), py::arg("ground") = py::none(), py::arg("sharp") = py::none());
  // 조각마다: block_motion → (nby, nbx, 2) 실수, align_local → (옮긴 장, 밀림)
  auto flowArr = [](const BlockFlow& f) {
    py::array_t<double> a({f.nby, f.nbx, 2});
    double* d = a.mutable_data();
    for (size_t i = 0; i < f.dx.size(); ++i) d[2 * i] = f.dx[i], d[2 * i + 1] = f.dy[i];
    return a;
  };
  m.def(
      "block_motion",
      [flowArr](const ArrF& r, const ArrF& i, int reach, double still) {
        return flowArr(blockMotion(toPlane(r), toPlane(i), reach, still));
      },
      py::arg("ref"), py::arg("img"), py::arg("reach") = LA_REACH, py::arg("still") = LA_STILL);
  m.def(
      "align_local",
      [flowArr](const ArrF& ref, const ArrF& img, int reach, double still) {
        Image im = toImage(img);
        BlockFlow f = blockMotion(toPlane(ref[py::make_tuple(py::ellipsis(), 0)].cast<ArrF>()), im[0], reach, still);
        return py::make_tuple(fromImage(alignLocal(im, f)), flowArr(f));
      },
      py::arg("ref"), py::arg("img"), py::arg("reach") = LA_REACH, py::arg("still") = LA_STILL);
  m.def("search_plan", &searchPlan, py::arg("reach"));
  m.def("local_reach", &localReach, py::arg("knob"), py::arg("window"));
  m.def("search_reach", [](const py::dict& sd) { return searchReach(toSettings(sd)); }, py::arg("settings"));
  m.attr("NB_MIN_BOX") = NB_MIN_BOX; // 화면과 대조(lab check_all check_ui_rules)
}

namespace {

py::array_t<bool> toMaskArr(const Mask& mk) {
  py::array_t<bool> a({mk.h, mk.w});
  for (size_t i = 0; i < mk.size(); ++i) a.mutable_data()[i] = mk.v[i];
  return a;
}

// 제자리 물체(steady.h): 안 옮긴 7장 밝기 → 0/1 지도
void bindSteady(py::module_& m) {
  m.def("steady_objects", [](const py::list& ys) {
    std::vector<Plane> p;
    for (auto o : ys) p.push_back(toPlane(o.cast<ArrF>()));
    std::vector<const Plane*> q;
    for (const Plane& x : p) q.push_back(&x);
    return toMaskArr(steadyObjects(q));
  });
}

// 잡티·어두운 점
void bindDust(py::module_& m) {
  m.def("find_lines", [](const ArrD& z) { return toMaskArr(findLines(toPlaneD(z))); });
  m.def("only_thin", [](py::array_t<bool, py::array::c_style | py::array::forcecast> a) {
    Mask mk(int(a.shape(0)), int(a.shape(1)));
    for (size_t i = 0; i < mk.size(); ++i) mk.v[i] = a.data()[i];
    return toMaskArr(onlyThin(mk));
  });
  m.def(
      "find_dust",
      [](const ArrF& frame, const py::object& nb, const ArrF& sigma, bool careful) {
        auto o = toImages(nb);
        auto r = findDust(toImage(frame), ptrs(o), toImage(sigma), careful);
        return py::make_tuple(toMaskArr(r.mask), fromImage(r.med));
      },
      py::arg("frame"), py::arg("neighbors"), py::arg("sigma"), py::arg("careful") = false);
  m.def(
      "remove_dust",
      [](const ArrF& frame, const py::object& nb, const ArrF& sigma, bool careful) {
        auto o = toImages(nb);
        Mask mk;
        Image out = removeDust(toImage(frame), ptrs(o), toImage(sigma), careful, &mk);
        return py::make_tuple(fromImage(out), toMaskArr(mk));
      },
      py::arg("frame"), py::arg("neighbors"), py::arg("sigma"), py::arg("careful") = false);
  m.def("fill_dark", [](const ArrF& frame, const py::object& nb, const ArrF& sigma, double k) {
    auto o = toImages(nb);
    Mask mk;
    Image out = fillDark(toImage(frame), ptrs(o), toImage(sigma), k, &mk);
    return py::make_tuple(fromImage(out), toMaskArr(mk));
  });
}

// 별 밝게·기울기·핫픽셀
void bindStarlight(py::module_& m) {
  m.def("star_gain", [](const ArrF& lin, double s) { return fromGrid(starGain(toImage(lin), s)); });
  m.def(
      "enhance",
      [](const ArrF& lin, const ArrF& luma, double s, bool only, py::object sky) {
        Plane sk;
        if (!sky.is_none()) sk = toPlane(sky.cast<ArrF>());
        return fromImage(enhanceStars(toImage(lin), toPlane(luma), s, only, sky.is_none() ? nullptr : &sk));
      },
      py::arg("lin_rgb"), py::arg("luma_code"), py::arg("strength"), py::arg("only_stars") = true,
      py::arg("sky") = py::none());
  m.def(
      "fit_background",
      [](const ArrF& img, py::object sky) {
        Plane sk;
        if (!sky.is_none()) sk = toPlane(sky.cast<ArrF>());
        return fromGrid(fitBackground(toPlane(img), sky.is_none() ? nullptr : &sk));
      },
      py::arg("img"), py::arg("sky") = py::none());
  m.def(
      "remove_gradient",
      [](const ArrF& lin, py::object sky, double strength) {
        Plane sk;
        if (!sky.is_none()) sk = toPlane(sky.cast<ArrF>());
        return fromImage(removeGradient(toImage(lin), sky.is_none() ? nullptr : &sk, strength));
      },
      py::arg("lin_rgb"), py::arg("sky") = py::none(), py::arg("strength") = 1.0);
  m.def("find_hot", [](const std::vector<ArrF>& planes) {
    std::vector<Plane> p;
    for (auto& a : planes) p.push_back(toPlane(a));
    auto r = findHot(p);
    py::list hot;
    for (auto& mk : r.hot) hot.append(toMaskArr(mk));
    return py::make_tuple(hot, r.stars);
  });
  m.def("fix_hot", [](const std::vector<ArrF>& planes,
                      const std::vector<py::array_t<bool, py::array::c_style | py::array::forcecast>>& hot) {
    std::vector<Plane> p;
    std::vector<Mask> h;
    for (size_t k = 0; k < planes.size(); ++k) {
      p.push_back(toPlane(planes[k]));
      Mask mk(p.back().h, p.back().w);
      for (size_t i = 0; i < mk.size(); ++i) mk.v[i] = hot[k].data()[i];
      h.push_back(std::move(mk));
    }
    py::list out;
    for (auto& q : fixHot(p, h)) out.append(fromGrid(q));
    return out;
  });
}

} // namespace

void bindExtras(py::module_& m) {
  bindDust(m);
  bindStarlight(m);
  bindSteady(m);
}

} // namespace vn::bind
