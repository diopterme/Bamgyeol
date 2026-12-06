// vncore 묶기: 한 장 처리 묶음, 창 처리기(Renderer), 저장·미리보기 계산.

#include "bind_common.h"

namespace vn::bind {

void bindPipeline(py::module_& m) {
  // pipeline
  m.def("validate_settings", [](const py::dict& d) {
    Settings s = toSettings(d);
    py::dict o;
#define VN_PUT(T, name, def) o[#name] = toPy(s.name);
    VN_SETTINGS_FIELDS(VN_PUT)
#undef VN_PUT
    return o;
  });
  m.def("deflicker", [](const py::object& frames, const py::dict& color, const py::dict& sd) {
    auto f = toImages(frames);
    FlickerRecord rec;
    auto out = deflicker(f, toColorDict(color), toSettings(sd), &rec);
    py::list l;
    for (auto& im : out) l.append(fromImage(im));
    py::dict r;
    r["global"] = fromVec(rec.global);
    if (rec.cells.t) {
      py::array_t<double> c({py::ssize_t(rec.cells.t), py::ssize_t(rec.gy), py::ssize_t(rec.gx)});
      std::copy(rec.cells.v.begin(), rec.cells.v.end(), c.mutable_data());
      r["cells"] = c;
    } else {
      r["cells"] = py::none();
    }
    return py::make_tuple(l, r);
  });
  m.def(
      "boost_stars",
      [](const ArrF& img, const py::dict& sd, const py::dict& color, py::object sky) {
        Plane sk;
        if (!sky.is_none()) sk = toPlane(sky.cast<ArrF>());
        return fromImage(boostStars(toImage(img), toSettings(sd), toColorDict(color), sky.is_none() ? nullptr : &sk));
      },
      py::arg("img"), py::arg("s"), py::arg("color"), py::arg("sky") = py::none());
  m.def("reach_for", &reachFor);
  m.def("find_sky", [](const py::list& frames, int mid) { // 가운데·앞뒤 PL_MASK_REACH 장만 씀(나머지는 None 이어도 됨)
    int n = int(frames.size());
    std::vector<int> use{mid, std::clamp(mid - PL_MASK_REACH, 0, n - 1), std::clamp(mid + PL_MASK_REACH, 0, n - 1)};
    std::map<int, Image> got;
    for (int j : use)
      if (!got.count(j)) got.emplace(j, toImage(frames[j].cast<ArrF>()));
    Frames f(n, nullptr);
    for (auto& [j, im] : got) f[j] = &im;
    return fromGrid(findSky(f, mid));
  });
  m.def(
      "aligned_neighbors",
      [](const py::object& frames, int t, const py::dict& sd, py::object sky, py::object pts) {
        auto f = toImages(frames);
        Plane sk;
        if (!sky.is_none()) sk = toPlane(sky.cast<ArrF>());
        std::vector<Points> p;
        if (!pts.is_none())
          for (auto o : pts) p.push_back(toPoints(py::reinterpret_borrow<py::object>(o)));
        py::list l;
        for (auto& im :
             alignedNeighbors(ptrs(f), t, toSettings(sd), sky.is_none() ? nullptr : &sk, pts.is_none() ? nullptr : &p))
          l.append(fromImage(im));
        return l;
      },
      py::arg("frames"), py::arg("t"), py::arg("s"), py::arg("sky") = py::none(), py::arg("points") = py::none());
  auto infoDict = [](const MergeResult& r) {
    py::dict d;
    if (r.blend.size()) d["blend"] = fromGrid(r.blend);
    if (r.kept[0].size()) d["kept"] = fromImage(r.kept);
    if (r.scale.size()) d["scale"] = fromGrid(r.scale);
    return d;
  };
  // GPU 판 겹치기 통계 기억(시험용: 렌더처럼 몇 장마다 다시 재는 효과를 재 볼 때 merge 에 넘김)
  py::class_<SimilarCache>(m, "SimilarCache").def(py::init<>());
  m.def(
      "merge",
      [=](const ArrF& ref, const py::object& others, const py::dict& sd, py::object fw, py::object offs,
          SimilarCache* cache) {
        auto o = toImages(others);
        auto w = toFrameW(fw);
        std::vector<int> offsets;
        if (!offs.is_none()) offsets = offs.cast<std::vector<int>>();
        auto r = merge(toImage(ref), ptrs(o), toSettings(sd), fw.is_none() ? nullptr : &w,
                       offs.is_none() ? nullptr : &offsets, cache);
        return py::make_tuple(fromImage(r.out), infoDict(r));
      },
      py::arg("ref"), py::arg("others"), py::arg("s"), py::arg("frame_w") = py::none(), py::arg("offsets") = py::none(),
      py::arg("cache") = nullptr);
  m.def(
      "spatial",
      [](const ArrF& img, const py::dict& sd, py::object scale) {
        Plane sc;
        if (!scale.is_none()) sc = toPlane(scale.cast<ArrF>());
        return fromImage(spatial(toImage(img), toSettings(sd), scale.is_none() ? nullptr : &sc));
      },
      py::arg("img"), py::arg("s"), py::arg("scale") = py::none());
  m.def(
      "process_frame",
      [=](const py::object& frames, int t, const py::dict& sd, py::object sky, py::object fw) {
        auto f = toImages(frames);
        Plane sk;
        if (!sky.is_none()) sk = toPlane(sky.cast<ArrF>());
        auto w = toFrameW(fw);
        auto r = processFrame(ptrs(f), t, toSettings(sd), sky.is_none() ? nullptr : &sk, fw.is_none() ? nullptr : &w);
        return py::make_tuple(fromImage(r.out), fromImage(r.merged), infoDict(r.info));
      },
      py::arg("frames"), py::arg("t"), py::arg("s"), py::arg("sky") = py::none(), py::arg("frame_w") = py::none());
}

namespace {

// Renderer 만들기(파이썬 인자 → RenderSetup)
std::unique_ptr<Renderer> makeRenderer(const py::dict& sd, const py::dict& color, int start, const ArrD& g,
                                       py::object cells, py::object sky, py::object skyKey, int stripRows,
                                       py::object codes) {
  RenderSetup su;
  su.stripRows = stripRows;
  if (!codes.is_none()) { // 16비트 보관: (Y 검은점, Y 폭, C 가운데, C 폭) = media_in.code_scale
    su.useCodes(codes.cast<std::array<double, 4>>().data());
  }
  su.s = toSettings(sd);
  su.color = toColorDict(color);
  su.start = start;
  su.g.assign(g.data(), g.data() + g.size());
  if (!cells.is_none()) {
    auto c = cells.cast<ArrD>();
    su.cells = Series(int(c.shape(0)), int(c.size() / std::max<py::ssize_t>(c.shape(0), 1)));
    std::copy_n(c.data(), c.size(), su.cells.v.data());
  }
  if (!sky.is_none()) su.sky = toPlane(sky.cast<ArrF>());
  if (!skyKey.is_none()) { // 카메라가 움직임: sky 는 이 장의 지도
    su.skyFollow = true;
    su.skyKey = skyKey.cast<int>();
  }
  return std::make_unique<Renderer>(std::move(su));
}

// 영상 코드값 (3, H, W) → 실수 장을 넣고 원본 미리보기를 돌려줌(add_codes)
py::array_t<uint8_t> addCodes(Renderer& r, int k,
                              const py::array_t<uint16_t, py::array::c_style | py::array::forcecast>& codes,
                              std::array<double, 4> cs, const std::string& matrix, int down) {
  if (codes.ndim() != 3 || codes.shape(0) != 3) throw std::invalid_argument("(3, H, W) 코드값이어야 합니다");
  int h = int(codes.shape(1)), w = int(codes.shape(2));
  const uint16_t* src = codes.data();
  Matrix mx = parseMatrix(matrix);
  int ph, pw;
  std::vector<uint8_t> pv;
  {
    py::gil_scoped_release g;
    Image im = imageFromCodes(src, h, w, cs.data());
    pv = sdrPreview(im, mx, down, 1.0, ph, pw);
    r.add(k, im);
  }
  py::array_t<uint8_t> a({ph, pw, 3});
  std::copy(pv.begin(), pv.end(), a.mutable_data());
  return a;
}

} // namespace

void bindRender(py::module_& m) {
  // render: 창 처리기
  py::class_<Renderer>(m, "Renderer")
      .def(py::init(&makeRenderer), py::arg("s"), py::arg("color"), py::arg("start"), py::arg("g"),
           py::arg("cells") = py::none(), py::arg("sky") = py::none(), py::arg("sky_key") = py::none(),
           py::arg("strip_rows") = -1, py::arg("codes") = py::none())
      // 계산하는 동안 파이썬 잠금을 풀어 둠(뒤 스레드의 영상 읽기가 같이 돎)
      .def("add",
           [](Renderer& r, int k, const ArrF& raw) {
             Image im = toImage(raw);
             py::gil_scoped_release g;
             r.add(k, im);
           })
      // 영상 코드값 (3, H, W) 그대로: (코드 − off) / scale 로 실수(media_in.read_video 와 같은 float 계산) → 원본
      // 미리보기 (sdr_preview 와 같은 값) 를 돌려주고 장은 add 와 같이 넣음. code_scale = (Y 검은점, Y 폭, C 가운데, C
      // 폭).
      .def("add_codes", &addCodes)
      .def("process",
           [](Renderer& r, int t, int lo, int hi) {
             Image out;
             {
               py::gil_scoped_release g;
               out = r.process(t, lo, hi);
             }
             return fromImage(out);
           })
      // 겹쳐 돌리기: t 를 맡기고 끝난 장 (장 번호, 결과) 또는 None. 다 맡긴 뒤 flush() 로 마지막 결과.
      // planar = 결과를 (3, H, W) 평면 그대로(저장·미리보기도 평면으로 받는 쪽: quantize_planes·sdr_preview_planes)
      // out = (비트, 디더, 씨앗, 행렬, 미리보기 줄임) 이면 결과 대신 (장, 저장 코드값 (3,H,W), 미리보기 (h,w,3)) — GPU
      // 면 GPU 에서
      .def(
          "submit",
          [](Renderer& r, int t, int lo, int hi, bool planar, py::object out) -> py::object {
            Renderer::Done got;
            std::optional<Renderer::OutSpec> spec;
            if (!out.is_none()) {
              auto o = out.cast<py::tuple>();
              spec = Renderer::OutSpec{o[0].cast<int>(), o[1].cast<double>(), o[2].cast<uint64_t>(),
                                       parseMatrix(o[3].cast<std::string>()), o[4].cast<int>()};
            }
            {
              py::gil_scoped_release g;
              got = r.submit(t, lo, hi, spec ? &*spec : nullptr);
            }
            return doneToPy(got, planar);
          },
          py::arg("t"), py::arg("lo"), py::arg("hi"), py::arg("planar") = false, py::arg("out") = py::none())
      .def(
          "flush",
          [](Renderer& r, bool planar) -> py::object {
            Renderer::Done got;
            {
              py::gil_scoped_release g;
              got = r.flush();
            }
            return doneToPy(got, planar);
          },
          py::arg("planar") = false)
      .def("held", &Renderer::held)
      .def("compact_frames", &Renderer::compactFrames);
}

namespace {

// SDR 미리보기 (h, w, 3) 8비트
py::array_t<uint8_t> previewArray(const Image& im, const std::string& matrix, int down, double exposure) {
  int h, w;
  Matrix mx = parseMatrix(matrix);
  std::vector<uint8_t> v;
  {
    py::gil_scoped_release g;
    v = sdrPreview(im, mx, down, exposure, h, w);
  }
  py::array_t<uint8_t> a({h, w, 3});
  std::copy(v.begin(), v.end(), a.mutable_data());
  return a;
}

} // namespace

void bindFrameOut(py::module_& m) {
  // 저장·미리보기 계산
  // 계산하는 동안 파이썬 잠금을 풂(render_video 는 저장·미리보기를 뒤 스레드에서 다음 장 계산과 같이 돌림)
  m.def(
      "quantize_ycc",
      [](const ArrF& ycc, int bits, double dither, uint64_t seed) -> py::object {
        Image im = toImage(ycc);
        std::vector<uint16_t> q;
        {
          py::gil_scoped_release g;
          q = quantizeYcc(im, bits, dither, seed);
        }
        std::vector<py::ssize_t> shape{3, im[0].h, im[0].w};
        if (bits == 8) {
          py::array_t<uint8_t> a(shape);
          std::copy(q.begin(), q.end(), a.mutable_data());
          return a;
        }
        py::array_t<uint16_t> a(shape);
        std::copy(q.begin(), q.end(), a.mutable_data());
        return a;
      },
      py::arg("ycc"), py::arg("bits"), py::arg("dither") = 0.0, py::arg("seed") = 0);
  m.def(
      "quantize_planes",
      [](const ArrF& ycc, int bits, double dither, uint64_t seed) { // (3, H, W) 판
        Image im = toImagePlanes(ycc);
        std::vector<uint16_t> q;
        {
          py::gil_scoped_release g;
          q = quantizeYcc(im, bits, dither, seed);
        }
        if (bits == 8)
          throw std::invalid_argument("quantize_planes 는 8비트 저장을 안 받습니다(quantize_ycc 를 쓸 것)");
        py::array_t<uint16_t> a(std::vector<py::ssize_t>{3, im[0].h, im[0].w});
        std::copy(q.begin(), q.end(), a.mutable_data());
        return a;
      },
      py::arg("ycc"), py::arg("bits"), py::arg("dither") = 0.0, py::arg("seed") = 0);
  m.def(
      "sdr_preview_planes",
      [](const ArrF& ycc, const std::string& matrix, int down, double exposure) {
        return previewArray(toImagePlanes(ycc), matrix, down, exposure);
      },
      py::arg("ycc"), py::arg("matrix"), py::arg("down") = 2, py::arg("exposure") = 1.0);
  m.def(
      "sdr_preview",
      [](const ArrF& ycc, const std::string& matrix, int down, double exposure) {
        return previewArray(toImage(ycc), matrix, down, exposure);
      },
      py::arg("ycc"), py::arg("matrix"), py::arg("down") = 2, py::arg("exposure") = 1.0);
}

} // namespace vn::bind
