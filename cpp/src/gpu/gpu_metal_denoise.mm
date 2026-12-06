// Metal 판 다듬기: 대역 나누기·위너 두 번·되합치기(denoiseYcc), 밝기 곱(applyGain), 분리 합성곱·대역 탑·가우스 단계,
// 칸 통계(blockStats·profileStats).

#include "gpu_metal.h"

namespace vn::gpu {

using namespace mtl;

namespace {

DP blur5(Enc& e, const DP& x) {
  DP o = newDP(x.h, x.w);
  e.run("blur5Full", x.w, x.h, {x.b, o.b}, x.d());
  return o;
}
DP down(Enc& e, const DP& x) {
  DP o = newDP((x.h + 1) / 2, (x.w + 1) / 2);
  e.run("down5", o.w, o.h, {x.b, o.b}, o.d(), x.d());
  return o;
}
// a ± 4 × 흐림(low 를 a 크기로 늘린 것)
DP upAdd(Enc& e, const DP& low, const DP& a, float sign) {
  DP o = newDP(a.h, a.w);
  e.runTiles("upAddTile", (a.w + TILE_W - 1) / TILE_W, (a.h + TILE_H - 1) / TILE_H, TILE_W, TILE_H, {low.b, a.b, o.b},
             a.d(), low.d(), sign);
  return o;
}

// scales = 대역마다 σ 배율(guides 와 같은 크기), 비면 1
DP denoisePlaneGpu(Enc& e, const DP& plane, const std::vector<DP>& guides, const std::vector<DP>& scales,
                   const NoiseProfile& prof, double amount, const DenoiseKnobs& k, double sharpen) {
  const int n = DN_LEVELS - 1;
  std::vector<DP> bands;
  DP cur = plane;
  for (int i = 0; i < n; ++i) {
    DP low = down(e, cur);
    bands.push_back(upAdd(e, low, cur, -1.0f));
    cur = low;
  }
  std::vector<float> xp = host::toFloats(centers(prof.edges));
  double scale = amount * DN_TWO_PASS_SIGMA_SCALE;
  for (int i = 0; i < n; ++i) {
    const DP& b = bands[i];
    double by = host::bandBySize(k, i, n);
    std::vector<float> fp = host::toFloats(prof.sigma[i]);
    float f = host::bandSharpen(sharpen, i, n);
    bool sc = !scales.empty();
    WienerParams pr{b.w, b.h, int(xp.size()), float(scale * by), f, sc ? 1 : 0};
    int gx = (b.w + TILE_W - 1) / TILE_W, gy = (b.h + TILE_H - 1) / TILE_H;
    DP c1 = newDP(b.h, b.w), c2 = newDP(b.h, b.w);
    id<MTLBuffer> sb = sc ? scales[i].b : guides[i].b; // 안 쓰면 아무 버퍼
    e.runTiles("wiener1Tile", gx, gy, TILE_W, TILE_H, {b.b, guides[i].b, c1.b, sb}, xp, fp, pr);
    e.runTiles("wiener2Tile", gx, gy, TILE_W, TILE_H, {b.b, c1.b, guides[i].b, c2.b, sb}, xp, fp, pr);
    bands[i] = c2;
  }
  for (int i = n - 1; i >= 0; --i) cur = upAdd(e, cur, bands[i], 1.0f);
  return cur;
}

} // namespace

Image denoiseYcc(const Image& ycc, const std::vector<NoiseProfile>& profiles, const DenoiseKnobs& k) {
  VN_PROF("gpu.denoise");
  if (!denoiseSupported(k))
    throw std::logic_error(vn::tr("GPU 다듬기: 지원 안 하는 손잡이", "GPU smoothing: unsupported setting"));
  int h = ycc[0].h, w = ycc[0].w;
  size_t n = ycc[0].size();
  Image out{Plane(h, w, uninit), Plane(h, w, uninit), Plane(h, w, uninit)};
  @autoreleasepool {
    Buf in[3], ob[3];
    for (int c = 0; c < 3; ++c) {
      in[c] = wrap(ycc[c].v.data(), n, false);
      ob[c] = wrap(out[c].v.data(), n, true);
    }
    Enc e;
    DP luma{in[0].b, h, w};
    auto levels = [&](DP cur) { // gaussianLevels: 대역마다 흐린 것
      std::vector<DP> lv;
      for (int i = 0; i < DN_LEVELS - 1; ++i) {
        lv.push_back(blur5(e, cur));
        if (i + 1 < DN_LEVELS - 1) cur = down(e, cur);
      }
      return lv;
    };
    std::vector<DP> guides = levels(luma), scales;
    Buf scB;
    if (k.sigmaScale) {
      scB = wrap(k.sigmaScale->v.data(), n, false);
      scales = levels(DP{scB.b, h, w});
    }
    Dims d{w, h};
    for (int c = 0; c < 3; ++c) {
      DP r = denoisePlaneGpu(e, DP{in[c].b, h, w}, guides, scales, profiles[c], c == 0 ? k.lumaAmount : k.chromaAmount,
                             k, c == 0 ? k.sharpen : 0.0);
      if (c == 0 && k.grain != 0) e.run("mixTo", w, h, {r.b, in[0].b, r.b}, d, float(k.grain));
      e.run("mixTo", w, h, {in[c].b, r.b, ob[c].b}, d, float(k.amount));
    }
    e.finish();
    for (auto& b : ob) writeBack(b);
  }
  return out;
}

Image applyGain(const Image& ycc, const Color& c, double logGain, const std::vector<double>* cells, int gy, int gx,
                int fullH, int r0) {
  VN_PROF("gpu.applyGain");
  int h = ycc[0].h, w = ycc[0].w;
  size_t n = ycc[0].size();
  YccToRgb1 mx(c.matrix); // 행렬 상수(color.cpp 와 같은 float 값)
  GainParams pr{w,
                h,
                fullH,
                r0,
                host::transferCode(c.transfer),
                mx.kr,
                mx.kb,
                mx.kg,
                mx.cr2,
                mx.cb2,
                float(logGain),
                cells ? gy : 0,
                cells ? gx : 0};
  std::vector<float> lc;
  if (cells)
    for (double v : *cells) lc.push_back(float(std::log(v)));
  if (lc.empty()) lc.push_back(0); // 빈 배열 주소를 GPU 로 넘기지 않게
  Image out{Plane(h, w, uninit), Plane(h, w, uninit), Plane(h, w, uninit)};
  @autoreleasepool {
    Buf in[3], b[3];
    for (int k = 0; k < 3; ++k) {
      in[k] = wrap(ycc[k].v.data(), n, false);
      b[k] = wrap(out[k].v.data(), n, true);
    }
    Enc e;
    e.run("applyGain", w, h, {in[0].b, in[1].b, in[2].b, b[0].b, b[1].b, b[2].b}, lc, pr);
    e.finish();
    for (auto& x : b) writeBack(x);
  }
  return out;
}

bool separable(const Plane& x, const std::vector<double>& k, int edge, Plane& out) {
  if (!host::symmetricOdd(k, CONV_MAX_R)) return false;
  int r = int(k.size()) / 2;
  VN_PROF("gpu.separable");
  std::vector<float> kf(k.begin(), k.end());
  out = Plane(x.h, x.w, uninit);
  @autoreleasepool {
    Buf in = wrap(x.v.data(), x.size(), false), ob = wrap(out.v.data(), out.size(), true);
    Enc e;
    ConvParams pr{x.w, x.h, r, edge};
    e.runTiles("convTile", (x.w + TILE_W - 1) / TILE_W, (x.h + TILE_H - 1) / TILE_H, TILE_W, TILE_H, {in.b, ob.b}, kf,
               pr);
    e.finish();
    writeBack(ob);
  }
  return true;
}

std::vector<Plane> buildPyramid(const Plane& x, int levels) {
  VN_PROF("gpu.buildPyramid");
  std::vector<Plane> out;
  @autoreleasepool {
    Buf in = wrap(x.v.data(), x.size(), false);
    Enc e;
    std::vector<DP> bands;
    DP cur{in.b, x.h, x.w};
    for (int i = 0; i < levels - 1; ++i) {
      DP low = down(e, cur);
      bands.push_back(upAdd(e, low, cur, -1.0f));
      cur = low;
    }
    bands.push_back(cur);
    std::vector<Buf> dst;
    for (const DP& b : bands) {
      out.emplace_back(b.h, b.w, uninit);
      dst.push_back(wrap(out.back().v.data(), out.back().size(), true));
    }
    copyAll(e, bands, dst);
    e.finish();
    for (auto& b : dst) writeBack(b);
  }
  return out;
}

std::vector<Plane> gaussianLevels(const Plane& x, int levels) {
  VN_PROF("gpu.gaussianLevels");
  std::vector<Plane> out;
  @autoreleasepool {
    Buf in = wrap(x.v.data(), x.size(), false);
    Enc e;
    std::vector<DP> lv;
    DP cur{in.b, x.h, x.w};
    for (int i = 0; i < levels - 1; ++i) {
      lv.push_back(blur5(e, cur));
      cur = down(e, cur);
    }
    lv.push_back(cur);
    std::vector<Buf> dst;
    for (const DP& b : lv) {
      out.emplace_back(b.h, b.w, uninit);
      dst.push_back(wrap(out.back().v.data(), out.back().size(), true));
    }
    copyAll(e, lv, dst);
    e.finish();
    for (auto& b : dst) writeBack(b);
  }
  return out;
}

void blockStats(const Plane& band, const Plane& guide, std::vector<float>& sigma, std::vector<double>& bright) {
  VN_PROF("gpu.blockStats");
  int bh = band.h / 8, bw = band.w / 8, nb = bh * bw;
  sigma.assign(nb, 0.f);
  std::vector<float> br(nb, 0.f);
  if (nb == 0) {
    bright.clear();
    return;
  }
  @autoreleasepool {
    Buf b = wrap(band.v.data(), band.size(), false), g = wrap(guide.v.data(), guide.size(), false);
    Buf so = wrap(sigma.data(), sigma.size(), true), bo = wrap(br.data(), br.size(), true);
    Enc e;
    BlockParams pr{band.w, bw, bh};
    e.runTiles("blockStats", (nb + BLK_PER_TG - 1) / BLK_PER_TG, 1, 64 * BLK_PER_TG, 1, {b.b, g.b, so.b, bo.b}, pr);
    e.finish();
    writeBack(so);
    writeBack(bo);
  }
  bright.assign(br.begin(), br.end());
}

std::vector<std::vector<BandStats>> profileStats(const std::vector<const Plane*>& channels, const Plane& luma,
                                                 int levels) {
  VN_PROF("gpu.profileStats");
  std::vector<std::vector<BandStats>> res(channels.size());
  @autoreleasepool {
    Enc e;
    Buf lb = wrap(luma.v.data(), luma.size(), false);
    std::vector<DP> guides;
    DP cur{lb.b, luma.h, luma.w};
    for (int i = 0; i < levels - 1; ++i) {
      guides.push_back(blur5(e, cur));
      if (i + 1 < levels - 1) cur = down(e, cur);
    }
    std::vector<Buf> keep;
    std::vector<std::vector<std::vector<float>>> br(channels.size());
    for (size_t c = 0; c < channels.size(); ++c) {
      const Plane& ch = *channels[c];
      keep.push_back(wrap(ch.v.data(), ch.size(), false));
      DP x{keep.back().b, ch.h, ch.w};
      res[c].resize(levels - 1);
      br[c].resize(levels - 1);
      for (int i = 0; i < levels - 1; ++i) {
        DP low = down(e, x), band = upAdd(e, low, x, -1.0f);
        int bh = band.h / 8, bw = band.w / 8, nb = bh * bw;
        auto& st = res[c][i];
        st.sigma.assign(std::max(nb, 1), 0.f);
        br[c][i].assign(std::max(nb, 1), 0.f);
        Buf so = wrap(st.sigma.data(), st.sigma.size(), true), bo = wrap(br[c][i].data(), br[c][i].size(), true);
        keep.push_back(so);
        keep.push_back(bo);
        if (nb > 0) {
          BlockParams pr{band.w, bw, bh};
          e.runTiles("blockStats", (nb + BLK_PER_TG - 1) / BLK_PER_TG, 1, 64 * BLK_PER_TG, 1,
                     {band.b, guides[i].b, so.b, bo.b}, pr);
        }
        x = low;
      }
    }
    e.finish();
    for (auto& b : keep) writeBack(b);
    host::trimBandStats(res, br, channels.empty() ? 0 : channels[0]->h, channels.empty() ? 0 : channels[0]->w, levels);
  }
  return res;
}

} // namespace vn::gpu
