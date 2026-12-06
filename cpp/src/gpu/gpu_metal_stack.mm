// Metal 판 겹치기: 결 에너지(detailEnergy)·닮음 무게·쌓기(similarAccumulate), 강하게 화소 단계(rejectPixels)·
// 잔상 밝은 것만(echoWhole).

#include "gpu_metal.h"

namespace vn::gpu {

using namespace mtl;

std::vector<Plane> detailEnergy(const Image& ref, const std::vector<const Image*>& others) {
  VN_PROF("gpu.detailEnergy");
  Dims d{ref[0].w, ref[0].h};
  size_t n = ref[0].size();
  @autoreleasepool {
    Buf r0 = wrap(ref[0].v.data(), n, false);
    std::vector<Plane> es;
    es.reserve(others.size());
    std::vector<Buf> outs;
    Enc e;
    for (const Image* o : others) {
      es.emplace_back(d.h, d.w, uninit);
      outs.push_back(wrap(es.back().v.data(), n, true));
      Buf o0 = wrap((*o)[0].v.data(), n, false);
      e.run("detailEnergy3", d.w, d.h, {r0.b, o0.b, outs.back().b}, d);
    }
    e.finish();
    for (auto& b : outs) writeBack(b);
    return es;
  }
}

void patchDiffs(const Image& ref, const std::vector<const Image*>& others, size_t ny, std::vector<Plane>& dy,
                std::array<Plane, 2>& dc) {
  VN_PROF("gpu.patchDiffs");
  int h = ref[0].h, w = ref[0].w;
  Dims d{w, h};
  size_t n = ref[0].size();
  int gx = (w + TILE_W - 1) / TILE_W, gy = (h + TILE_H - 1) / TILE_H;
  @autoreleasepool {
    std::vector<Buf> outs;
    Enc e;
    auto one = [&](const Plane& r, const Plane& o, Plane& out) {
      out = Plane(h, w, uninit);
      outs.push_back(wrap(out.v.data(), n, true));
      Buf rb = wrap(r.v.data(), n, false), ob = wrap(o.v.data(), n, false);
      e.runTiles("boxDiff5Tile", gx, gy, TILE_W, TILE_H, {rb.b, ob.b, outs.back().b}, d);
    };
    dy.assign(ny, Plane());
    for (size_t k = 0; k < ny; ++k) one(ref[0], (*others[k])[0], dy[k]);
    for (int c = 1; c < 3; ++c) one(ref[c], (*others[0])[c], dc[c - 1]);
    e.finish();
    for (auto& b : outs) writeBack(b);
  }
}
constexpr int ACC_BATCH = 4;                     // accumulate4
constexpr size_t ACC_BATCH_MAX_PX = 4096 * 2304; // 이 화소 수까지는 4장 묶어 더함
constexpr size_t BLUR_R = 8;                     // kernels.metal GR

namespace {

// 무게 흐림 탭(float, 반경 = kernels.metal GR)
std::vector<float> weightBlurTaps() {
  std::vector<float> gk;
  for (double v : gaussianKernel(ST_WEIGHT_BLUR)) gk.push_back(float(v));
  if (gk.size() != 2 * BLUR_R + 1)
    throw std::logic_error(vn::tr("GPU 무게 흐림 반경이 kernels.metal GR 과 다릅니다",
                                  "GPU weight blur radius differs from kernels.metal GR"));
  return gk;
}

// accumulate4 버퍼: 결과·den·시작 평면 + 이웃 ACC_BATCH 칸(밝기·색 둘·흐린 무게, 남는 칸은 안 읽음 = 첫 장 것으로 채움)
// + den2
std::vector<id<MTLBuffer>> accBuffers(const Buf (&nm)[3], const Buf& dn, const Buf* from,
                                      const std::vector<std::array<Buf, 3>>& obs, const std::vector<id<MTLBuffer>>& wks,
                                      size_t cnt, id<MTLBuffer> sq) {
  std::vector<id<MTLBuffer>> b{nm[0].b, nm[1].b, nm[2].b, dn.b, from[0].b, from[1].b, from[2].b};
  for (int j = 0; j < ACC_BATCH; ++j) {
    size_t q = size_t(j) < cnt ? j : 0;
    b.insert(b.end(), {obs[q][0].b, obs[q][1].b, obs[q][2].b, wks[q]});
  }
  b.push_back(sq);
  return b;
}

} // namespace

void similarAccumulate(const Image& ref, const std::vector<const Image*>& others, const Image& psig, const Plane& guide,
                       const std::vector<Plane>& es, const std::vector<DetailTable>& tables, double strength,
                       double cut, double allow, const std::vector<double>* fw, Image& out, Plane& den, Plane* den2) {
  VN_PROF("gpu.similarAccumulate");
  int h = ref[0].h, w = ref[0].w;
  Dims d{w, h};
  size_t n = ref[0].size(), m = others.size();
  if (m == 0) return host::similarNone(ref, out, den, den2);
  out = {Plane(h, w, uninit), Plane(h, w, uninit), Plane(h, w, uninit)};
  den = Plane(h, w, uninit);
  if (den2) *den2 = Plane(h, w, uninit);
  @autoreleasepool {
    Buf r[3], s[3], nm[3];
    for (int c = 0; c < 3; ++c) {
      r[c] = wrap(ref[c].v.data(), n, false);
      s[c] = wrap(psig[c].v.data(), n, false);
      nm[c] = wrap(out[c].v.data(), n, true);
    }
    Buf dn = wrap(den.v.data(), n, true), gd = wrap(guide.v.data(), n, false);
    Buf dn2 = den2 ? wrap(den2->v.data(), n, true) : Buf{};
    // 이웃마다 무게 → 바로 더하기(한 장씩): 무게 평면 두 장만 다시 씀(이웃 수만큼 들지 않음).
    // 더하는 차례·float 계산이 4장 묶음과 같아 값 같음.
    // 작은 장(4K 이하)은 흐린 무게를 4장까지 모아 한 번에 더함 — 결과 평면 읽고 쓰기가 이웃마다 → 4장마다(값 같음).
    // 큰 장은 무게 평면 3장을 더 드는 메모리가 아까워 한 장씩.
    size_t batch = n <= ACC_BATCH_MAX_PX ? ACC_BATCH : 1;
    id<MTLBuffer> wt = scratch(n);
    std::vector<id<MTLBuffer>> wks;
    for (size_t j = 0; j < std::min(batch, m); ++j) wks.push_back(scratch(n));
    // 결 재료(es)를 안 주고 표만 주면 이웃마다 여기서 만듦(detailEnergy 와 같은 커널, 메모리 아끼기)
    bool detail = !tables.empty(), make = detail && es.empty();
    id<MTLBuffer> eOwn = make ? scratch(n) : nil;
    Buf r0w = wrap(ref[0].v.data(), n, false);
    std::vector<float> gk = weightBlurTaps();
    Enc e;
    for (size_t k0 = 0; k0 < m; k0 += batch) {
      size_t cnt = std::min(batch, m - k0);
      std::vector<std::array<Buf, 3>> obs(cnt);
      for (size_t j = 0; j < cnt; ++j) {
        size_t k = k0 + j;
        std::array<Buf, 3>& ob = obs[j];
        for (int c = 0; c < 3; ++c) ob[c] = wrap((*others[k])[c].v.data(), n, false);
        Buf eb = !detail ? Buf{wt, nullptr, n} : make ? Buf{eOwn, nullptr, n} : wrap(es[k].v.data(), n, false);
        if (make) e.run("detailEnergy3", w, h, {r0w.b, ob[0].b, eOwn}, d);
        static const DetailTable none{{0}, {0}, {1}};
        const DetailTable& tb = detail ? tables[k] : none;
        WeightParams pr{w, h, int(tb.xp.size()), float(allow), float(strength), float(cut), detail ? 1 : 0};
        e.runTiles("similarWeightTile", (w + TILE_W - 1) / TILE_W, (h + TILE_H - 1) / TILE_H, TILE_W, TILE_H,
                   {r[0].b, r[1].b, r[2].b, ob[0].b, ob[1].b, ob[2].b, eb.b, s[0].b, s[1].b, s[2].b, gd.b, wt}, tb.xp,
                   tb.med, tb.sig, pr);
        float f = fw ? float((*fw)[k]) : 1.0f;
        e.runTiles("blurMinTile", (w + TILE_W - 1) / TILE_W, (h + TILE_H - 1) / TILE_H, TILE_W, TILE_H, {wt, wks[j]}, d,
                   gk, f);
      }
      int last = k0 + cnt == m, first = k0 == 0;
      const Buf* from = first ? r : nm; // 첫 장은 가운데 장에서 시작(den = 1)
      // den2 안 쓰면 아무 버퍼(sq = 0 이라 안 씀)
      e.runList("accumulate4", w, h, accBuffers(nm, dn, from, obs, wks, cnt, den2 ? dn2.b : dn.b), d, int(cnt), last,
                first, int(den2 != nullptr));
    }
    e.finish();
    for (int c = 0; c < 3; ++c) writeBack(nm[c]);
    writeBack(dn);
    if (den2) writeBack(dn2);
  }
}

// ---- 강하게 화소 단계·잔상 밝은 것만 (stack_reject.cpp reject·stack_echo.cpp echoWhole) ----
static_assert(size_t(RJ_MAX) == REJECT_MAX, "gpu_params.h 의 장 수 = gpu.h");
bool rejectPixels(const std::vector<const Image*>& frames, const std::vector<const Image*>* still, const Image& sigma,
                  double k, int iters, const std::vector<double>& tw, const Plane& move, const Plane* starFree,
                  const Plane* stars, Image& out, Image* kept) {
  size_t n = frames.size();
  if (n == 0 || n > REJECT_MAX || (still && still->size() != n)) return false;
  VN_PROF("gpu.rejectPixels");
  int h = sigma[0].h, w = sigma[0].w;
  size_t np = sigma[0].size();
  RejP a{w, h, int(n), iters, still ? 1 : 0, still && stars ? 1 : 0, kept ? 1 : 0, move.w, float(k), {}};
  for (size_t f = 0; f < n; ++f) a.tw[f] = float(tw[f]);
  @autoreleasepool {
    std::vector<Buf> hold;
    auto in = [&](const Plane& p) {
      hold.push_back(wrap(p.v.data(), p.size(), false));
      return hold.back().b;
    };
    id<MTLBuffer> mv = in(move);
    id<MTLBuffer> sf = still && starFree ? in(*starFree) : mv;
    id<MTLBuffer> st = still && stars ? in(*stars) : mv;
    std::vector<Buf> outs;
    Enc e;
    for (int c = 0; c < 3; ++c) {
      out[c] = Plane(h, w, uninit);
      if (kept) (*kept)[c] = Plane(h, w, uninit);
      std::vector<id<MTLBuffer>> b;
      for (size_t f = 0; f < REJECT_MAX; ++f) b.push_back(f < n ? in((*frames[f])[c]) : b[0]);
      for (size_t f = 0; f < REJECT_MAX; ++f) b.push_back(still && f < n ? in((*(*still)[f])[c]) : b[0]);
      b.push_back(in(sigma[c]));
      b.push_back(mv);
      b.push_back(sf);
      b.push_back(st);
      outs.push_back(wrap(out[c].v.data(), np, true));
      b.push_back(outs.back().b);
      if (kept) outs.push_back(wrap((*kept)[c].v.data(), np, true));
      b.push_back(outs.back().b);
      e.runList("rejectK", w, h, b, a);
    }
    e.finish();
    for (auto& o : outs) writeBack(o);
  }
  return true;
}

bool echoWhole(const Image& base, const std::vector<const Image*>& frames, const std::vector<float>& fade, Image& out) {
  size_t n = frames.size();
  if (n == 0 || n > REJECT_MAX) return false;
  VN_PROF("gpu.echoWhole");
  int h = base[0].h, w = base[0].w;
  size_t np = base[0].size();
  EchoP a{w, h, int(n), 1, {}};
  for (size_t f = 0; f < n; ++f) a.fade[f] = fade[f];
  @autoreleasepool {
    std::vector<Buf> hold, outs;
    id<MTLBuffer> pick = scratch(np); // 고른 장 번호(int, float 과 같은 크기)
    Enc e;
    for (int c = 0; c < 3; ++c) { // 밝기 먼저(고르기) → 색은 같은 명령 묶음 안에서 차례로 따라 씀
      out[c] = Plane(h, w, uninit);
      std::vector<id<MTLBuffer>> b;
      for (size_t f = 0; f < REJECT_MAX; ++f) {
        if (f < n && fade[f] > 0) hold.push_back(wrap((*frames[f])[c].v.data(), np, false));
        b.push_back(f < n && fade[f] > 0 ? hold.back().b : nil);
      }
      hold.push_back(wrap(base[c].v.data(), np, false));
      for (auto& x : b)
        if (!x) x = hold.back().b; // 안 읽는 자리
      b.push_back(hold.back().b);
      outs.push_back(wrap(out[c].v.data(), np, true));
      b.push_back(outs.back().b);
      b.push_back(pick);
      a.isY = c == 0;
      e.runList("echoWholeK", w, h, b, a);
    }
    e.finish();
    for (auto& o : outs) writeBack(o);
  }
  return true;
}

} // namespace vn::gpu
