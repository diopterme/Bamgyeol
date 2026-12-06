// Metal 판 장 단위 처리: 별 후보(starPrep·starCandidates), 어두운 점 메우기(darkDip), 별 밝게(boostStars).

#include "gpu_metal.h"

namespace vn::gpu {

using namespace mtl;

StarPrep starPrep(const Plane& luma, double scale) {
  VN_PROF("gpu.starPrep");
  std::vector<float> kf;
  for (double v : gaussianKernel(scale)) kf.push_back(float(v));
  if (kf.size() > 2 * CONV_MAX_R + 1)
    throw std::logic_error(vn::tr("GPU 별 찾기: 흐림 반경이 큼", "GPU star detection: blur radius too large"));
  int h = luma.h, w = luma.w;
  StarPrep sp{Plane(h, w, uninit), Plane(h, w, uninit), {}};
  int bh = h / 8, bw = w / 8, nb = bh * bw;
  std::vector<float> br(std::max(nb, 1));
  sp.blocks.sigma.assign(std::max(nb, 1), 0.f);
  @autoreleasepool {
    Buf lb = wrap(luma.v.data(), luma.size(), false), db = wrap(sp.detail.v.data(), sp.detail.size(), true),
        gb = wrap(sp.guide.v.data(), sp.guide.size(), true),
        so = wrap(sp.blocks.sigma.data(), sp.blocks.sigma.size(), true), bo = wrap(br.data(), br.size(), true);
    Enc e;
    DP g = newDP(h, w);
    ConvParams pr{w, h, int(kf.size()) / 2, 0};
    int gx = (w + TILE_W - 1) / TILE_W, gy = (h + TILE_H - 1) / TILE_H;
    e.runTiles("convTile", gx, gy, TILE_W, TILE_H, {lb.b, g.b}, kf, pr);
    Dims d{w, h};
    e.run("subtract", w, h, {lb.b, g.b, db.b}, d);
    e.run("blur5Full", w, h, {lb.b, gb.b}, d);
    if (nb > 0) {
      BlockParams bp{w, bw, bh};
      e.runTiles("blockStats", (nb + BLK_PER_TG - 1) / BLK_PER_TG, 1, 64 * BLK_PER_TG, 1, {db.b, gb.b, so.b, bo.b}, bp);
    }
    e.finish();
    for (Buf* b : {&db, &gb, &so, &bo}) writeBack(*b);
  }
  sp.blocks.sigma.resize(nb);
  sp.blocks.bright.assign(br.begin(), br.begin() + nb);
  return sp;
}

std::vector<unsigned char> starCandidates(const StarPrep& sp, const std::vector<float>& xp,
                                          const std::vector<float>& fp, double minZ) {
  VN_PROF("gpu.starCandidates");
  int h = sp.detail.h, w = sp.detail.w;
  size_t n = sp.detail.size();
  std::vector<unsigned char> flag(n);
  @autoreleasepool {
    Buf db = wrap(sp.detail.v.data(), n, false), gb = wrap(sp.guide.v.data(), n, false);
    id<MTLBuffer> fb =
        checked([ctx().dev newBufferWithLength:std::max<size_t>(n, 4) options:MTLResourceStorageModeShared], n);
    Enc e;
    e.run("starCand", w, h, {db.b, gb.b, fb}, xp, fp, Dims{w, h}, int(xp.size()), float(minZ));
    e.finish();
    std::memcpy(flag.data(), fb.contents, n);
  }
  return flag;
}

bool darkDip(const Image& f, const std::vector<const Image*>& nb, const Image& s, float k, float nearK, float agreeK,
             Plane& med, Mask& dip) {
  if (nb.empty() || nb.size() > 5 || !worthIt(f[0].size())) return false;
  VN_PROF("gpu.darkDip");
  int h = f[0].h, w = f[0].w;
  size_t n = f[0].size();
  med = Plane(h, w, uninit);
  Plane dp(h, w, uninit);
  @autoreleasepool {
    std::vector<Buf> in;
    for (const Image* o : nb) in.push_back(wrap((*o)[0].v.data(), n, false));
    std::vector<id<MTLBuffer>> b;
    for (size_t j = 0; j < 5; ++j) b.push_back(in[std::min(j, in.size() - 1)].b);
    Buf mb = wrap(med.v.data(), n, true), db = wrap(dp.v.data(), n, true);
    b.push_back(mb.b);
    std::array<Buf, 3> fb, sb;
    for (int c = 0; c < 3; ++c) {
      fb[c] = wrap(f[c].v.data(), n, false);
      sb[c] = wrap(s[c].v.data(), n, false);
    }
    DP m5 = newDP(h, w), br = newDP(h, w);
    DarkP a{w, h, k, nearK, agreeK};
    Enc e;
    e.runList("medianK", w, h, b, MedP{uint32_t(n), int(nb.size())});
    e.run("darkBrightK", w, h, {fb[0].b, fb[1].b, fb[2].b, sb[0].b, sb[1].b, sb[2].b, m5.b, br.b}, a);
    e.run("darkDipK", w, h, {fb[0].b, mb.b, m5.b, sb[0].b, br.b, db.b}, a);
    e.finish();
    writeBack(mb);
    writeBack(db);
  }
  dip = Mask(h, w, uninit);
  parallelEach(n, [&](size_t i) { dip.v[i] = dp.v[i] != 0.f; });
  return true;
}

// ---- 별 밝게 (pipeline.cpp boostStars) ----
bool boostStars(const Image& ycc, const Color& c, double strength, const Plane* sky, Image& out) {
  VN_PROF("gpu.boostStars");
  int h = ycc[0].h, w = ycc[0].w;
  size_t n = ycc[0].size();
  StarPrep sp = starPrep(ycc[0], STAR_SCALE); // 별 지도 재료: 결·안내·8×8 칸 통계
  auto [xp, fp] = host::starTables(sp.guide, sp.blocks.sigma, sp.blocks.bright);
  std::vector<float> k1 = host::starMaskTaps();
  YccToRgb1 mx(c.matrix); // 행렬 상수(color.cpp 와 같은 float 값)
  LinP lp{w, h, host::transferCode(c.transfer), mx.kr, mx.kb, mx.kg, mx.cr2, mx.cb2};
  BoostP bp{lp, float(strength - 1), float(SL_THRESHOLD), float(STAR_MASK_GAIN), sky ? 1 : 0};
  Dims d{w, h};
  int r = std::max(2, int(SL_RADIUS_PER_WIDTH * w));
  out = Image{Plane(h, w, uninit), Plane(h, w, uninit), Plane(h, w, uninit)};
  @autoreleasepool {
    Buf in[3], ob[3];
    for (int k = 0; k < 3; ++k) {
      in[k] = wrap(ycc[k].v.data(), n, false);
      ob[k] = wrap(out[k].v.data(), n, true);
    }
    Buf db = wrap(sp.detail.v.data(), n, false), gb = wrap(sp.guide.v.data(), n, false);
    Buf sb = sky ? wrap(sky->v.data(), n, false) : Buf{};
    DP L = newDP(h, w), m = newDP(h, w), t = newDP(h, w), core = newDP(h, w), bg = newDP(h, w);
    Enc e;
    // 밝게 할 몫 재료: 선형 평균 L, 바탕 bg = max(상자 평균 m, 여덟 방향 둘레)
    e.run("linMean", w, h, {in[0].b, in[1].b, in[2].b, L.b}, lp);
    e.run("boxPass", w, h, {L.b, t.b}, d, r, 0);
    e.run("boxPass", w, h, {t.b, m.b}, d, r, 1);
    e.run("ringMax", w, h, {L.b, m.b, bg.b}, d, ringTable(ringRadius(w)));
    // 별 지도 = gaussian(maximum3(핵), 1)
    e.run("starCore", w, h, {db.b, gb.b, core.b}, xp, fp, d, int(xp.size()), float(STAR_Z));
    e.run("max3x3", w, h, {core.b, t.b}, d);
    e.runTiles("convTile", (w + TILE_W - 1) / TILE_W, (h + TILE_H - 1) / TILE_H, TILE_W, TILE_H, {t.b, core.b}, k1,
               ConvParams{w, h, int(k1.size()) / 2, 0});
    e.run("boostApply", w, h,
          {in[0].b, in[1].b, in[2].b, L.b, bg.b, core.b, sky ? sb.b : L.b, ob[0].b, ob[1].b, ob[2].b}, bp);
    e.finish();
    for (auto& b : ob) writeBack(b);
  }
  return true;
}

} // namespace vn::gpu
