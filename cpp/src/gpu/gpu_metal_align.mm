// Metal 판 맞추기: 하늘·땅 옮기기(alignRows), 조각마다 맞추기(blockSearch·flowWarpRows).

#include "gpu_metal.h"

namespace vn::gpu {

using namespace mtl;

Image alignRows(const Image& img, int fullH, int srcOff, const SkyModel& t, const Plane& mask,
                const std::pair<double, double>* ground, int r0, int r1, const PlaneD* refCells, int cell,
                const Plane* sharp, bool lumaOnly) {
  VN_PROF("gpu.alignRows");
  if (t.kind == SkyModel::None) throw std::logic_error(vn::tr("GPU 옮기기: 변환 없음", "GPU warp: no transform"));
  int w = img[0].w, rows = r1 - r0;
  auto pr = host::warpParams<WarpParams>(w, fullH, srcOff, img[0].h, r0, rows, mask.w, t, ground, sharp, lumaOnly);
  const int nc = pr.nc;
  Image out;
  for (int c = 0; c < nc; ++c) out[c] = Plane(rows, w, uninit);
  @autoreleasepool {
    Buf in[3], ob[3];
    for (int c = 0; c < nc; ++c) {
      in[c] = wrap(img[c].v.data(), img[c].size(), false);
      ob[c] = wrap(out[c].v.data(), out[c].size(), true);
    }
    for (int c = nc; c < 3; ++c) in[c] = in[0], ob[c] = ob[0]; // 밝기만: 커널이 안 씀
    Buf mb = wrap(mask.v.data(), mask.size(), false);
    Buf sb = sharp ? wrap(sharp->v.data(), sharp->size(), false) : mb;
    Enc e;
    e.run("alignRows", w, rows, {in[0].b, in[1].b, in[2].b, mb.b, ob[0].b, ob[1].b, ob[2].b, sb.b}, pr);
    e.finish();
    for (int c = 0; c < nc; ++c) writeBack(ob[c]);
  }
  if (refCells && refCells->size()) { // 메모리를 같이 써서 CPU 에서 맞춰도 옮기는 일이 없음
    if (r0 != 0 || rows != fullH)
      throw std::logic_error(vn::tr("GPU 옮기기: 밝기 칸 맞추기는 통째만",
                                    "GPU warp: brightness cell matching only works on whole frames"));
    matchLight(*refCells, out, cell);
  }
  return out;
}

// ---- 조각마다 맞추기 ----
namespace {

constexpr int B = LA_BLOCK;
static_assert(LA_SEARCH == 4, "kernels.metal BM_S");
static_assert(LA_AGG == 1, "kernels.metal BM_AGG");

// 조각 찾기 단계 탑 하나: 줄인 그림(b)·별 남긴 그림(p, LA_PEAK_FROM.. 단계, 앞은 nil)
struct BmLevels {
  std::vector<id<MTLBuffer>> b, p;
};

// 기준·옮길 장의 단계 탑을 같이 만듦(2×2 최대는 별 남긴 그림 재료로만). dims = 단계마다 크기.
void bmPyramids(Enc& e, id<MTLBuffer> r0, id<MTLBuffer> i0, Dims d0, int levels, BmLevels& r, BmLevels& i,
                std::vector<Dims>& dims) {
  r.b = {r0}, i.b = {i0}, r.p = {nil}, i.p = {nil};
  id<MTLBuffer> rmax = r0, imax = i0;
  dims = {d0};
  for (int lv = 1; lv < levels; ++lv) {
    Down2Params dp{dims.back().w / 2, dims.back().h / 2, dims.back().w};
    size_t n = size_t(dp.w) * dp.h;
    r.b.push_back(scratch(n));
    i.b.push_back(scratch(n));
    e.run("down2K", dp.w, dp.h, {r.b[lv - 1], r.b[lv]}, dp);
    e.run("down2K", dp.w, dp.h, {i.b[lv - 1], i.b[lv]}, dp);
    id<MTLBuffer> rm = scratch(n), im = scratch(n);
    e.run("max2K", dp.w, dp.h, {rmax, rm}, dp);
    e.run("max2K", dp.w, dp.h, {imax, im}, dp);
    rmax = rm, imax = im;
    if (lv >= LA_PEAK_FROM) {
      Down2Params pp{dp.w, dp.h, dp.w};
      r.p.push_back(scratch(n));
      i.p.push_back(scratch(n));
      e.run("peakK", dp.w, dp.h, {rmax, r.b[lv], r.p[lv]}, pp);
      e.run("peakK", dp.w, dp.h, {imax, i.b[lv], i.p[lv]}, pp);
    } else {
      r.p.push_back(nil);
      i.p.push_back(nil);
    }
    dims.push_back({dp.w, dp.h});
  }
}

// 굵은 단계부터 조각마다 후보 차이 합 → 고르기, 고른 밀림이 다음 단계 출발점. 맨 아래 단계 밀림 버퍼를 돌려줌.
id<MTLBuffer> bmSearch(Enc& e, const BmLevels& r, const BmLevels& i, const std::vector<Dims>& dims,
                       const std::vector<int>& plan, float bias) {
  id<MTLBuffer> parent = checked([ctx().dev newBufferWithLength:8 options:MTLResourceStorageModePrivate], 8);
  int pnx = 0, pny = 0;
  for (int lv = int(plan.size()) - 1; lv >= 0; --lv) {
    int nx = dims[lv].w / B, ny = dims[lv].h / B;
    if (nx == 0 || ny == 0) continue;
    BmParams bp{dims[lv].w, dims[lv].h, nx, ny, pnx, pny, plan[lv]};
    const int nc = (2 * plan[lv] + 1) * (2 * plan[lv] + 1) + 1;
    id<MTLBuffer> sad = scratch(size_t(nx) * ny * nc), ag = scratch(size_t(nx) * ny * nc);
    id<MTLBuffer> vec = checked(
        [ctx().dev newBufferWithLength:size_t(nx) * ny * 8 options:MTLResourceStorageModePrivate], size_t(nx) * ny * 8);
    e.runTiles("bmSadTile", nx, ny, 96, 1, {r.b[lv], i.b[lv], parent, sad}, bp);
    const int hasPeak = lv >= LA_PEAK_FROM ? 1 : 0;
    id<MTLBuffer> sadP = sad;
    if (hasPeak) {
      sadP = scratch(size_t(nx) * ny * nc);
      e.runTiles("bmSadTile", nx, ny, 96, 1, {r.p[lv], i.p[lv], parent, sadP}, bp);
    }
    e.run("bmAgg", nx, ny, {sad, sadP, ag}, bp, hasPeak);
    e.run("bmPick", nx, ny, {ag, parent, vec}, bp, bias);
    parent = vec;
    pnx = nx, pny = ny;
  }
  return parent;
}

} // namespace

bool blockSearch(const Plane& refY, const Plane& imgY, const std::vector<int>& plan, float bias, std::vector<int>& vx,
                 std::vector<int>& vy, std::vector<float>& sads) {
  VN_PROF("gpu.blockSearch");
  int nx0 = refY.w / B, ny0 = refY.h / B;
  std::vector<float> around(size_t(nx0) * ny0 * 7);
  @autoreleasepool {
    Buf r0 = wrap(refY.v.data(), refY.size(), false), i0 = wrap(imgY.v.data(), imgY.size(), false);
    Buf ob = wrap(around.data(), around.size(), true);
    Enc e;
    BmLevels r, i;
    std::vector<Dims> dims;
    bmPyramids(e, r0.b, i0.b, {refY.w, refY.h}, int(plan.size()), r, i, dims);
    id<MTLBuffer> parent = bmSearch(e, r, i, dims, plan, bias);
    BmParams bp{refY.w, refY.h, nx0, ny0, 0, 0, plan[0]};
    e.run("bmAround", nx0 * 5, ny0, {r0.b, i0.b, parent, ob.b}, bp);
    e.finish();
    writeBack(ob);
  }
  size_t n = size_t(nx0) * ny0;
  vx.resize(n), vy.resize(n), sads.resize(n * 5);
  for (size_t k = 0; k < n; ++k) {
    vx[k] = int(around[k * 7]), vy[k] = int(around[k * 7 + 1]);
    std::copy(&around[k * 7 + 2], &around[k * 7 + 7], &sads[k * 5]);
  }
  return true;
}

bool flowWarpRows(const Image& img, int fullH, int srcOff, const BlockFlow& f, int r0, int r1, Image& out,
                  const PlaneD* refCells, int cell) {
  VN_PROF("gpu.flowWarp");
  int w = img[0].w, rows = r1 - r0;
  FlowParams pr{w, fullH, srcOff, r0, rows, f.nby, f.nbx};
  std::vector<float> fdx(f.dx.begin(), f.dx.end()), fdy(f.dy.begin(), f.dy.end());
  out = Image{Plane(rows, w, uninit), Plane(rows, w, uninit), Plane(rows, w, uninit)};
  @autoreleasepool {
    Buf in[3], ob[3];
    for (int c = 0; c < 3; ++c) {
      in[c] = wrap(img[c].v.data(), img[c].size(), false);
      ob[c] = wrap(out[c].v.data(), out[c].size(), true);
    }
    Buf bx = wrap(fdx.data(), fdx.size(), false), by = wrap(fdy.data(), fdy.size(), false);
    Enc e;
    e.run("flowWarp", w, rows, {in[0].b, in[1].b, in[2].b, bx.b, by.b, ob[0].b, ob[1].b, ob[2].b}, pr);
    e.finish();
    for (auto& b : ob) writeBack(b);
  }
  if (refCells && refCells->size()) { // 메모리를 같이 써서 CPU 에서 맞춰도 옮기는 일이 없음
    if (r0 != 0 || rows != fullH)
      throw std::logic_error(vn::tr("GPU 조각마다 옮기기: 밝기 칸 맞추기는 통째만",
                                    "GPU per-block warp: brightness cell matching only works on whole frames"));
    matchLight(*refCells, out, cell);
  }
  return true;
}

} // namespace vn::gpu
