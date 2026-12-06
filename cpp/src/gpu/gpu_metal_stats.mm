// Metal 판 순위·통계(gpu_cuda_stats.cu 와 같은 식): 순위 고르기(rankSelect), 노이즈 σ(noiseSigma), 배경
// 안내(backgroundGuide).

#include "gpu_metal.h"

namespace vn::gpu {

using namespace mtl;

namespace {

id<MTLBuffer> bytesBuf(const void* p, size_t n) {
  return checked([ctx().dev newBufferWithBytes:p length:std::max<size_t>(n, 4) options:MTLResourceStorageModeShared],
                 n);
}

// 순위 고르기 본체(stats.cpp nth_element 와 같은 값): 32비트 정렬 키를 11·11·10 비트씩 세어 좁힘
std::vector<float> rankCore(const std::vector<id<MTLBuffer>>& planes, id<MTLBuffer> bins, RankP a,
                            const std::vector<int>& qStart, std::vector<size_t> rank,
                            const std::vector<float>& centers) {
  size_t nq = rank.size();
  std::vector<uint32_t> prefix(nq, 0u);
  const int NB = host::RANK_NB;
  std::vector<float> cen = centers.empty() ? std::vector<float>{0.f} : centers;
  id<MTLBuffer> qsB = bytesBuf(qStart.data(), qStart.size() * sizeof(int)),
                cenB = bytesBuf(cen.data(), cen.size() * sizeof(float));
  id<MTLBuffer> preB =
      checked([ctx().dev newBufferWithLength:std::max<size_t>(nq * 4, 4) options:MTLResourceStorageModeShared], nq * 4);
  id<MTLBuffer> histB = checked([ctx().dev newBufferWithLength:std::max<size_t>(nq * NB * 4, 4)
                                                       options:MTLResourceStorageModeShared],
                                nq * NB * 4);
  std::vector<id<MTLBuffer>> b(16, planes[0]);
  for (size_t k = 0; k < planes.size(); ++k) b[k] = planes[k];
  b.insert(b.end(), {bins ? bins : planes[0], cenB, qsB, preB, histB});
  uint32_t maskAbove = 0;
  for (int pass = 0; pass < host::RANK_PASSES; ++pass) {
    int nb = 1 << host::RANK_WIDTHS[pass];
    std::memcpy(preB.contents, prefix.data(), nq * 4);
    std::memset(histB.contents, 0, nq * NB * 4);
    a.maskAbove = maskAbove, a.shift = host::RANK_SHIFTS[pass], a.nb = nb;
    Enc e;
    e.runList("rankHist", int(std::min<uint64_t>(a.count, 1u << 30)), int((a.count + (1u << 30) - 1) >> 30), b, a);
    e.finish();
    host::narrowRanks(static_cast<const uint32_t*>(histB.contents), pass, rank, prefix);
    maskAbove |= uint32_t(nb - 1) << host::RANK_SHIFTS[pass];
  }
  return host::keysToFloats(prefix);
}

} // namespace

bool rankSelectSupported() { return enabled(); }

std::vector<float> rankSelect(const std::vector<const Plane*>& planes, const SampleSpec& sp,
                              const std::vector<uint8_t>& bins, const std::vector<std::pair<int, size_t>>& queries,
                              int tf, const std::vector<float>& centers) {
  VN_PROF("gpu.rankSelect");
  if (planes.empty() || planes.size() > 16)
    throw std::logic_error(vn::tr("GPU 순위 고르기: 평면 1~16장", "GPU rank select: 1 to 16 planes"));
  size_t nq = queries.size();
  std::vector<float> out(nq);
  if (nq == 0) return out;
  host::RankPlan plan = host::planQueries(sp, planes.size(), queries, centers);
  @autoreleasepool {
    std::vector<Buf> keepB;
    std::vector<id<MTLBuffer>> pl;
    for (const Plane* p : planes) {
      keepB.push_back(wrap(p->v.data(), p->size(), false));
      pl.push_back(keepB.back().b);
    }
    RankP a{sp.kind, sp.w, sp.groupsPerPlane, tf, sp.step, sp.perPlane, sp.hw, sp.count, 0, 0, 0};
    std::vector<float> got = rankCore(pl, bytesBuf(bins.data(), bins.size()), a, plan.qStart, plan.rank, centers);
    for (size_t j = 0; j < nq; ++j) out[plan.order[j]] = got[j];
  }
  return out;
}

namespace {

// stillSums 묶음별 부분 합(묶음마다 3개) → 합 셋
void partSums(id<MTLBuffer> part, uint32_t groups, double& a, double& b, double& m) {
  const float* ph = static_cast<const float*>(part.contents);
  a = b = m = 0;
  for (uint32_t k = 0; k < groups; ++k) a += ph[k * 3], b += ph[k * 3 + 1], m += ph[k * 3 + 2];
}

// 움직임 없는 곳(still 개) 밝기 노이즈의 가운데 값. 그런 곳이 없으면(이웃이 전부 같은 장) CPU 판
// (stack_similar.cpp similarPrepare)처럼 0.
float stillMedian(id<MTLBuffer> sy, id<MTLBuffer> d0, int w, size_t n, size_t still) {
  if (still == 0) return 0;
  std::vector<size_t> r = host::medianRanks(still);
  RankP a{2, w, 0, 0, 1, 0, uint64_t(n), uint64_t(n), 0, 0, 0};
  return host::medianOf(rankCore({sy, d0}, nil, a, {0, int(r.size())}, r, {}));
}

} // namespace

Image noiseSigma(const Plane& guide, const Plane& dy0, const std::array<Plane, 2>& dcs, const Plane& luma,
                 const std::vector<float>& xs, const std::vector<float>& syT, const std::vector<float>& capXs,
                 const std::vector<float>& capSig, float capMul, float floorV) {
  VN_PROF("gpu.noiseSigma");
  int h = guide.h, w = guide.w;
  size_t n = guide.size();
  uint32_t groups = uint32_t((n + 255) / 256);
  Image out{Plane(h, w, uninit), Plane(h, w, uninit), Plane(h, w, uninit)};
  @autoreleasepool {
    Buf g = wrap(guide.v.data(), n, false), d0 = wrap(dy0.v.data(), n, false), c1 = wrap(dcs[0].v.data(), n, false),
        c2 = wrap(dcs[1].v.data(), n, false), lu = wrap(luma.v.data(), n, false);
    Buf o[3];
    for (int c = 0; c < 3; ++c) o[c] = wrap(out[c].v.data(), n, true);
    id<MTLBuffer> xsB = bytesBuf(xs.data(), xs.size() * 4), syB = bytesBuf(syT.data(), syT.size() * 4),
                  cxB = bytesBuf(capXs.data(), capXs.size() * 4), csB = bytesBuf(capSig.data(), capSig.size() * 4);
    id<MTLBuffer> sy = checked([ctx().dev newBufferWithLength:n * 4 options:MTLResourceStorageModePrivate], n * 4);
    id<MTLBuffer> part = checked([ctx().dev newBufferWithLength:size_t(groups) * 3 * 4
                                                        options:MTLResourceStorageModeShared],
                                 size_t(groups) * 12);
    {
      Enc e;
      e.runList("interpK", w, h, {g.b, sy, xsB, syB}, Interp1{int(xs.size()), uint32_t(n), 1.0f});
      e.runTiles("stillSums", int(groups), 1, 256, 1, {sy, d0.b, c1.b, c2.b, part}, StillP{uint32_t(n), 0, 0, 0});
      e.finish();
    }
    double s1, s2, m, v1, v2, m2;
    partSums(part, groups, s1, s2, m);
    {
      Enc e;
      e.runTiles("stillSums", int(groups), 1, 256, 1, {sy, d0.b, c1.b, c2.b, part},
                 StillP{uint32_t(n), 1, float(s1 / m), float(s2 / m)});
      e.finish();
    }
    partSums(part, groups, v1, v2, m2);
    // 움직임 없는 곳이 없으면 색 비 0·가운데 값 0 → 바닥
    float sd1 = host::spread(v1, m), sd2 = host::spread(v2, m);
    float base = stillMedian(sy, d0.b, w, n, size_t(m));
    base = float(std::max(double(base), double(floorV)));
    Enc e;
    DP lb = newDP(h, w), cap = newDP(h, w);
    e.runTiles("convTile", (w + TILE_W - 1) / TILE_W, (h + TILE_H - 1) / TILE_H, TILE_W, TILE_H, {lu.b, lb.b},
               host::BLUR5_TAPS, ConvParams{w, h, 2, 0});
    e.runList("interpK", w, h, {lb.b, cap.b, cxB, csB}, Interp1{int(capXs.size()), uint32_t(n), capMul});
    e.runList("psigK", w, h, {sy, cap.b, o[0].b, o[1].b, o[2].b}, PsigP{uint32_t(n), sd1, sd2, base, floorV});
    e.finish();
    for (auto& b : o) writeBack(b);
  }
  return out;
}

Plane backgroundGuide(const Image& ref, const std::vector<const Image*>& others) {
  VN_PROF("gpu.backgroundGuide");
  int h = ref[0].h, w = ref[0].w;
  size_t n = ref[0].size(), m = std::min<size_t>(4, others.size());
  Plane out(h, w, uninit);
  @autoreleasepool {
    std::vector<Buf> in{wrap(ref[0].v.data(), n, false)};
    for (size_t k = 0; k < m; ++k) in.push_back(wrap((*others[k])[0].v.data(), n, false));
    std::vector<id<MTLBuffer>> b;
    for (int k = 0; k < 5; ++k) b.push_back(in[std::min<size_t>(k, in.size() - 1)].b);
    Buf ob = wrap(out.v.data(), n, true);
    DP med = newDP(h, w);
    b.push_back(med.b);
    Enc e;
    e.runList("medianK", w, h, b, MedP{uint32_t(n), int(m + 1)});
    e.runTiles("convTile", (w + TILE_W - 1) / TILE_W, (h + TILE_H - 1) / TILE_H, TILE_W, TILE_H, {med.b, ob.b},
               host::BLUR5_TAPS, ConvParams{w, h, 2, 0});
    e.finish();
    writeBack(ob);
  }
  return out;
}

} // namespace vn::gpu
