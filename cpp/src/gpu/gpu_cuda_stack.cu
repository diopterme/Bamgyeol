// CUDA 판 겹치기: 결 에너지·닮음 무게·쌓기(similarAccumulate), 고르게 다듬기 재료(noiseCells·evenPred·evenFinish),
// 강하게 화소 단계(rejectPixels)·잔상 밝은 것만(echoWhole).

#include "gpu_cuda.cuh"

namespace vn::gpu {

using namespace cu;

namespace {

struct WeightParams {
  int w, h, bins;
  float allow, t, cut;
  int hasDetail;
};

__global__ void detailEnergy3(const float* r0, const float* o0, float* e, Dims dm) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= dm.w || y >= dm.h) return;
  float s = 0;
  for (int j = -1; j <= 1; ++j) {
    int yy = reflectIdx(y + j, dm.h) * dm.w;
    float row = 0;
    for (int i = -1; i <= 1; ++i) {
      int k = yy + reflectIdx(x + i, dm.w);
      float a = o0[k] - r0[k];
      row += a * a;
    }
    s += row / 3.0f;
  }
  e[y * dm.w + x] = s / 3.0f;
}

__global__ void similarWeightTile(const float* r0, const float* r1, const float* r2, const float* o0, const float* o1,
                                  const float* o2, const float* e, const float* s0, const float* s1, const float* s2,
                                  const float* guide, float* wt, const float* xp, const float* med, const float* sig,
                                  WeightParams pr) {
  __shared__ float raw[3][LH][LW];
  __shared__ float h5[3][TH + 4][TW];
  __shared__ float h15[LH][TW];
  const int w = pr.w, h = pr.h, nt = TW * TH, li = tileLi();
  const int x0 = int(blockIdx.x) * TW - HALO, y0 = int(blockIdx.y) * TH - HALO;
  for (int k = li; k < LW * LH; k += nt) {
    int ly = k / LW, lx = k % LW;
    int i = reflectIdx(y0 + ly, h) * w + reflectIdx(x0 + lx, w);
    raw[0][ly][lx] = o0[i] - r0[i];
    raw[1][ly][lx] = o1[i] - r1[i];
    raw[2][ly][lx] = o2[i] - r2[i];
  }
  __syncthreads();
  for (int k = li; k < LH * TW; k += nt) {
    int ly = k / TW, c = k % TW;
    float s = 0;
    for (int j = 0; j < 15; ++j) s += raw[0][ly][c + j];
    h15[ly][c] = s / 15.0f;
  }
  for (int k = li; k < 3 * (TH + 4) * TW; k += nt) {
    int ch = k / ((TH + 4) * TW), rem = k % ((TH + 4) * TW), r = rem / TW, c = rem % TW;
    float s = 0;
    for (int j = 0; j < 5; ++j) s += raw[ch][r + HALO - 2][c + HALO - 2 + j];
    h5[ch][r][c] = s / 5.0f;
  }
  __syncthreads();
  int lx = int(threadIdx.x), ly = int(threadIdx.y);
  int x = int(blockIdx.x) * TW + lx, y = int(blockIdx.y) * TH + ly;
  if (x >= w || y >= h) return;
  unsigned i = unsigned(y * w + x);
  float dd[3];
  for (int ch = 0; ch < 3; ++ch) {
    float s = 0;
    for (int j = 0; j < 5; ++j) s += h5[ch][ly + j][lx];
    dd[ch] = s / 5.0f;
  }
  float c15 = 0;
  for (int j = 0; j < 15; ++j) c15 += h15[ly + j][lx];
  c15 /= 15.0f;
  float a = pr.allow;
  float ss[3] = {s0[i], s1[i], s2[i]};
  float acc = 0;
  for (int ch = 0; ch < 3; ++ch) {
    float s = ss[ch];
    if (a != 0) s = sqrtf(s * s + a * a);
    float q = dd[ch] / s;
    acc += q * q;
  }
  float z = sqrtf(acc / 3.0f);
  if (pr.hasDetail) {
    float g = guide[i];
    float m = interp(g, xp, med, pr.bins), sg = interp(g, xp, sig, pr.bins);
    z = fmaxf(z, fmaxf(e[i] - m, 0.0f) / fmaxf(sg, 1e-12f));
  }
  float pc = ss[0] * 0.7f;
  float cm = fabsf(c15) / fmaxf(sqrtf(pc * pc + a * a), 1e-5f);
  float zz = fmaxf(z, cm);
  float r = pr.t / fmaxf(zz, 1e-6f);
  wt[i] = zz > pr.cut ? 0.0f : fminf(1.0f, r * r);
}

struct AccPtrs {
  const float* n[4][4]; // 이웃 4장: 0..2 채널, 3 무게
};

// den2 가 있으면 무게 제곱 합도(고르게 다듬기)
__global__ void accumulate4(float* n0, float* n1, float* n2, float* den, float* den2, const float* s0, const float* s1,
                            const float* s2, AccPtrs nb, Dims dm, int cnt, int last, int first) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= dm.w || y >= dm.h) return;
  unsigned i = unsigned(y) * unsigned(dm.w) + unsigned(x);
  float x0 = s0[i], x1 = s1[i], x2 = s2[i], dn = first ? 1.0f : den[i];
  float d2 = den2 ? (first ? 1.0f : den2[i]) : 0.0f;
  for (int k = 0; k < cnt; ++k) {
    float w = nb.n[k][3][i];
    x0 += w * nb.n[k][0][i];
    x1 += w * nb.n[k][1][i];
    x2 += w * nb.n[k][2][i];
    dn += w;
    d2 += w * w;
  }
  if (den2) den2[i] = d2;
  if (last) {
    x0 /= dn;
    x1 /= dn;
    x2 /= dn;
  }
  n0[i] = x0;
  n1[i] = x1;
  n2[i] = x2;
  den[i] = dn;
}

__global__ void blurMinTile(const float* wt, float* out, Dims dm, const float* k, float fw) {
  __shared__ float raw[GH][GW];
  __shared__ float hs[GH][TW];
  const int w = dm.w, h = dm.h, nt = TW * TH, li = tileLi();
  const int x0 = int(blockIdx.x) * TW - GR, y0 = int(blockIdx.y) * TH - GR;
  for (int q = li; q < GW * GH; q += nt) {
    int ly = q / GW, lx = q % GW;
    raw[ly][lx] = wt[reflectIdx(y0 + ly, h) * w + reflectIdx(x0 + lx, w)];
  }
  __syncthreads();
  for (int q = li; q < GH * TW; q += nt) {
    int ly = q / TW, c = q % TW;
    float s = 0;
    for (int j = 0; j <= 2 * GR; ++j) s += raw[ly][c + j] * k[j];
    hs[ly][c] = s;
  }
  __syncthreads();
  int lx = int(threadIdx.x), ly = int(threadIdx.y);
  int x = int(blockIdx.x) * TW + lx, y = int(blockIdx.y) * TH + ly;
  if (x >= w || y >= h) return;
  float s = 0;
  for (int j = 0; j <= 2 * GR; ++j) s += hs[ly + j][lx] * k[j];
  out[y * w + x] = fminf(raw[ly + GR][lx + GR], s) * fw;
}

__global__ void boxDiff5Tile(const float* r, const float* o, float* out, Dims dm) {
  __shared__ float raw[BH5][BW5];
  __shared__ float hs[BH5][TW];
  const int w = dm.w, h = dm.h, nt = TW * TH, li = tileLi();
  const int x0 = int(blockIdx.x) * TW - BH, y0 = int(blockIdx.y) * TH - BH;
  for (int q = li; q < BW5 * BH5; q += nt) {
    int ly = q / BW5, lx = q % BW5;
    int i = reflectIdx(y0 + ly, h) * w + reflectIdx(x0 + lx, w);
    raw[ly][lx] = o[i] - r[i];
  }
  __syncthreads();
  for (int q = li; q < BH5 * TW; q += nt) {
    int ly = q / TW, c = q % TW;
    float s = 0;
    for (int j = 0; j < 5; ++j) s += raw[ly][c + j];
    hs[ly][c] = s / 5.0f;
  }
  __syncthreads();
  int lx = int(threadIdx.x), ly = int(threadIdx.y);
  int x = int(blockIdx.x) * TW + lx, y = int(blockIdx.y) * TH + ly;
  if (x >= w || y >= h) return;
  float s = 0;
  for (int j = 0; j < 5; ++j) s += hs[ly + j][lx];
  out[y * w + x] = s / 5.0f;
}

} // namespace

std::vector<Plane> detailEnergy(const Image& ref, const std::vector<const Image*>& others) {
  VN_PROF("gpu.detailEnergy");
  CallScope cs("detailEnergy");
  Dims d{ref[0].w, ref[0].h};
  size_t bytes = ref[0].size() * sizeof(float);
  DBuf r0 = upPlane(ref[0]);
  std::vector<Plane> es;
  es.reserve(others.size());
  for (const Image* o : others) {
    DBuf o0 = upPlane((*o)[0]), e(bytes);
    detailEnergy3<<<grid2(d.w, d.h, PX), PX, 0, stream()>>>(r0.f(), o0.f(), e.f(), d);
    es.push_back(outPlane(d.h, d.w));
    emit(es.back(), e);
  }
  finish("detailEnergy");
  return es;
}

void patchDiffs(const Image& ref, const std::vector<const Image*>& others, size_t ny, std::vector<Plane>& dy,
                std::array<Plane, 2>& dc) {
  VN_PROF("gpu.patchDiffs");
  CallScope cs("patchDiffs");
  int h = ref[0].h, w = ref[0].w;
  Dims d{w, h};
  size_t bytes = ref[0].size() * sizeof(float);
  std::vector<DBuf> outs;
  DBuf r[3];
  auto one = [&](int c, const Plane& o, Plane& out) {
    if (!r[c].p) r[c] = upPlane(ref[c]);
    DBuf ob = upPlane(o);
    outs.emplace_back(bytes);
    boxDiff5Tile<<<tiles(w, h), TILE, 0, stream()>>>(r[c].f(), ob.f(), outs.back().f(), d);
    out = outPlane(h, w);
    emit(out, outs.back());
  };
  dy.assign(ny, Plane());
  for (size_t k = 0; k < ny; ++k) one(0, (*others[k])[0], dy[k]);
  for (int c = 1; c < 3; ++c) one(c, (*others[0])[c], dc[c - 1]);
  finish("patchDiffs");
}

namespace {

// 무게 흐림 탭(float, 반경 = GR)
DBuf weightBlurTaps() {
  std::vector<float> gk;
  for (double v : gaussianKernel(ST_WEIGHT_BLUR)) gk.push_back(float(v));
  if (gk.size() != 2 * GR + 1)
    throw std::logic_error(vn::tr("GPU 무게 흐림 반경이 GR 과 다릅니다", "GPU weight blur radius differs from GR"));
  return upVec(gk);
}

} // namespace

void similarAccumulate(const Image& ref, const std::vector<const Image*>& others, const Image& psig, const Plane& guide,
                       const std::vector<Plane>& es, const std::vector<DetailTable>& tables, double strength,
                       double cut, double allow, const std::vector<double>* fw, Image& out, Plane& den, Plane* den2) {
  VN_PROF("gpu.similarAccumulate");
  CallScope cs("similarAccumulate");
  int h = ref[0].h, w = ref[0].w;
  Dims d{w, h};
  size_t n = ref[0].size(), m = others.size(), bytes = n * sizeof(float);
  if (m == 0) return host::similarNone(ref, out, den, den2);
  out = {outPlane(h, w), outPlane(h, w), outPlane(h, w)};
  den = outPlane(h, w);
  DBuf dn2 = den2 ? DBuf(bytes) : DBuf();
  DBuf r[3] = {upPlane(ref[0]), upPlane(ref[1]), upPlane(ref[2])};
  DBuf s[3] = {upPlane(psig[0]), upPlane(psig[1]), upPlane(psig[2])};
  DBuf nm[3] = {DBuf(bytes), DBuf(bytes), DBuf(bytes)}, dn(bytes), gd = upPlane(guide), wt(bytes);
  // 결 재료(es)를 안 주고 표만 주면 이웃마다 여기서 만듦(detailEnergy 와 같은 커널, 메모리 아끼기)
  bool detail = !tables.empty(), make = detail && es.empty();
  DBuf gkB = weightBlurTaps(), wk(bytes);
  // 이웃마다 무게 → 바로 더하기(한 장씩): 무게 평면 두 장만 다시 씀. 더하는 차례·float 계산이 같아 값 같음.
  // 놓는 것은 스트림 순서라 다음 장이 wk 를 덮어쓰는 것도 앞 더하기가 끝난 뒤.
  for (size_t k = 0; k < m; ++k) {
    const Image& o = *others[k];
    DBuf ob[3] = {upPlane(o[0]), upPlane(o[1]), upPlane(o[2])};
    DBuf eb = !detail ? DBuf() : make ? DBuf(bytes) : upPlane(es[k]);
    if (make) detailEnergy3<<<grid2(w, h, PX), PX, 0, stream()>>>(r[0].f(), ob[0].f(), eb.f(), d);
    static const DetailTable none{{0}, {0}, {1}};
    const DetailTable& tb = detail ? tables[k] : none;
    DBuf xp = upVec(tb.xp), md = upVec(tb.med), sg = upVec(tb.sig);
    WeightParams pr{w, h, int(tb.xp.size()), float(allow), float(strength), float(cut), detail ? 1 : 0};
    similarWeightTile<<<tiles(w, h), TILE, 0, stream()>>>(r[0].f(), r[1].f(), r[2].f(), ob[0].f(), ob[1].f(), ob[2].f(),
                                                          detail ? eb.f() : wt.f(), s[0].f(), s[1].f(), s[2].f(),
                                                          gd.f(), wt.f(), xp.f(), md.f(), sg.f(), pr);
    float f = fw ? float((*fw)[k]) : 1.0f;
    blurMinTile<<<tiles(w, h), TILE, 0, stream()>>>(wt.f(), wk.f(), d, gkB.f(), f);
    AccPtrs ap{};
    for (int c = 0; c < 3; ++c) ap.n[0][c] = ob[c].f();
    ap.n[0][3] = wk.f();
    int last = k + 1 == m, first = k == 0;
    const DBuf* from = first ? r : nm;
    accumulate4<<<grid2(w, h, PX), PX, 0, stream()>>>(nm[0].f(), nm[1].f(), nm[2].f(), dn.f(), den2 ? dn2.f() : nullptr,
                                                      from[0].f(), from[1].f(), from[2].f(), ap, d, 1, last, first);
  }
  for (int c = 0; c < 3; ++c) emit(out[c], nm[c]);
  emit(den, dn);
  if (den2) {
    *den2 = outPlane(h, w);
    emit(*den2, dn2);
  }
  finish("similarAccumulate");
}

// ---- 고르게 다듬기 재료 (even.cpp noiseCells · stack_similar.cpp evenScale 와 같은 값) ----
namespace {
constexpr int NC_BLOCK = 32; // even.h EV_BLOCK
constexpr int NC_MAX = 16;
struct NcPtrs {
  const float* o[NC_MAX];
};

// 구역 하나 = 블록 하나: |o − r| (모두 0 이상 → float 비트가 곧 정렬 키) 의 kth 를 11·11·10 비트씩 세어
// 좁힘(nth_element 와 같은 값)
__global__ void noiseCellsK(const float* r, NcPtrs nb, int n, int w, int gw, unsigned kth, float* out) {
  __shared__ unsigned hist[2048];
  __shared__ unsigned prefix, rank;
  int cell = blockIdx.x, cy = cell / gw, cx = cell % gw;
  unsigned per = NC_BLOCK * NC_BLOCK, total = per * unsigned(n);
  if (threadIdx.x == 0) prefix = 0, rank = kth;
  const int shifts[3] = {21, 10, 0}, widths[3] = {11, 11, 10};
  unsigned maskAbove = 0;
  for (int pass = 0; pass < 3; ++pass) {
    int nbk = 1 << widths[pass];
    for (int i = threadIdx.x; i < 2048; i += blockDim.x) hist[i] = 0;
    __syncthreads();
    for (unsigned j = threadIdx.x; j < total; j += blockDim.x) {
      unsigned k = j / per, q = j % per;
      size_t p = size_t(cy * NC_BLOCK + int(q / NC_BLOCK)) * w + cx * NC_BLOCK + int(q % NC_BLOCK);
      unsigned key = __float_as_uint(fabsf(nb.o[k][p] - r[p]));
      if ((key & maskAbove) == prefix) atomicAdd(&hist[(key >> shifts[pass]) & unsigned(nbk - 1)], 1u);
    }
    __syncthreads();
    if (threadIdx.x == 0) {
      unsigned acc = 0;
      int d = 0;
      for (; d < nbk - 1; ++d) {
        if (acc + hist[d] > rank) break;
        acc += hist[d];
      }
      rank -= acc;
      prefix |= unsigned(d) << shifts[pass];
    }
    maskAbove |= unsigned(nbk - 1) << shifts[pass];
    __syncthreads();
  }
  if (threadIdx.x == 0) out[cell] = __uint_as_float(prefix);
}

// zoomCells 늘림 × spread(√den2/den) — double 곱·합은 따로(CPU -ffp-contract=off 와 같게)
__global__ void evenPredK(const float* den, const float* den2, const double* g, int gh, int gw, const int* iy,
                          const double* fy, const int* ix, const double* fx, int w, int h, float* out) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, k = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= w || k >= h) return;
  int y0 = iy[k], y1 = min(y0 + 1, gh - 1), x0 = ix[x], x1 = min(x0 + 1, gw - 1);
  double ty = fy[k], tx = fx[x], uy = __dadd_rn(1.0, -ty), ux = __dadd_rn(1.0, -tx);
  double l = __dadd_rn(__dmul_rn(g[y0 * gw + x0], uy), __dmul_rn(g[y1 * gw + x0], ty));
  double rr = __dadd_rn(__dmul_rn(g[y0 * gw + x1], uy), __dmul_rn(g[y1 * gw + x1], ty));
  float q = float(__dadd_rn(__dmul_rn(l, ux), __dmul_rn(rr, tx)));
  size_t i = size_t(k) * w + x;
  out[i] = __fdiv_rn(__fsqrt_rn(den2[i]), den[i]) * q;
}

// FastInterp(xp, fp)(guide) 로 나눈 뒤 [lo, hi] — std::max·std::clamp 와 같은 비교(NaN 도 같게)
__global__ void evenFinishK(const float* pred, const float* guide, const double* xp, const double* fp,
                            const double* slope, int n, float floorV, float lo, float hi, unsigned long long count,
                            float* out) {
  unsigned long long i = blockIdx.x * (unsigned long long)blockDim.x + threadIdx.x;
  if (i >= count) return;
  double x = guide[i], r;
  if (isnan(x)) {
    r = x;
  } else if (x < xp[0] || n == 1) {
    r = fp[0];
  } else if (x >= xp[n - 1]) {
    r = fp[n - 1];
  } else {
    int j = 0;
    while (xp[j + 1] <= x) ++j;
    r = __dadd_rn(__dmul_rn(slope[j], __dadd_rn(x, -xp[j])), fp[j]);
    if (isnan(r)) {
      r = __dadd_rn(__dmul_rn(slope[j], __dadd_rn(x, -xp[j + 1])), fp[j + 1]);
      if (isnan(r) && fp[j] == fp[j + 1]) r = fp[j];
    }
  }
  float base = float(r), m = base < floorV ? floorV : base;
  float v = __fdiv_rn(pred[i], m);
  out[i] = v < lo ? lo : (hi < v ? hi : v);
}
} // namespace

bool noiseCells(const Plane& refY, const std::vector<const Plane*>& oY, int gh, int gw, size_t kth,
                std::vector<float>& out) {
  if (!enabled() || oY.empty() || oY.size() > size_t(NC_MAX) || gh * gw == 0) return false;
  VN_PROF("gpu.noiseCells");
  CallScope cs("noiseCells");
  DBuf r = upPlane(refY);
  std::vector<DBuf> ob;
  NcPtrs np{};
  for (size_t k = 0; k < oY.size(); ++k) {
    ob.push_back(upPlane(*oY[k]));
    np.o[k] = ob.back().f();
  }
  DBuf o(size_t(gh) * gw * sizeof(float));
  noiseCellsK<<<gh * gw, 256, 0, stream()>>>(r.f(), np, int(oY.size()), refY.w, gw, unsigned(kth), o.f());
  out.resize(size_t(gh) * gw);
  downTo(out.data(), o, out.size() * sizeof(float));
  finish("noiseCells");
  return true;
}

bool evenPred(const Plane& den, const Plane& den2, const PlaneD& g, Plane& pred) {
  if (!enabled() || g.size() == 0) return false;
  VN_PROF("gpu.evenPred");
  CallScope cs("evenPred");
  int h = den.h, w = den.w;
  std::vector<int> iy, ix;
  std::vector<double> fy, fx;
  axisMapH(g.h, h, iy, fy);
  axisMapH(g.w, w, ix, fx);
  DBuf a = upPlane(den), b = upPlane(den2), gb = upAny(g.v), iyb = upAny(iy), fyb = upAny(fy), ixb = upAny(ix),
       fxb = upAny(fx);
  DBuf o(den.size() * sizeof(float));
  evenPredK<<<grid2(w, h, PX), PX, 0, stream()>>>(a.f(), b.f(), static_cast<double*>(gb.p), g.h, g.w,
                                                  static_cast<int*>(iyb.p), static_cast<double*>(fyb.p),
                                                  static_cast<int*>(ixb.p), static_cast<double*>(fxb.p), w, h, o.f());
  pred = outPlane(h, w);
  emit(pred, o);
  finish("evenPred");
  return true;
}

bool evenFinish(const Plane& pred, const Plane& guide, const std::vector<double>& xp, const std::vector<double>& fp,
                float floorV, float lo, float hi, Plane& out) {
  if (!enabled() || xp.empty() || xp.size() != fp.size()) return false;
  VN_PROF("gpu.evenFinish");
  CallScope cs("evenFinish");
  size_t n = pred.size();
  std::vector<double> slope(xp.size(), 0.0);
  for (size_t i = 0; i + 1 < xp.size(); ++i) slope[i] = (fp[i + 1] - fp[i]) / (xp[i + 1] - xp[i]); // FastInterp 와 같음
  DBuf p = upPlane(pred), gd = upPlane(guide), xb = upAny(xp), fb = upAny(fp), sb = upAny(slope), o(n * sizeof(float));
  evenFinishK<<<unsigned((n + 255) / 256), 256, 0, stream()>>>(p.f(), gd.f(), static_cast<double*>(xb.p),
                                                               static_cast<double*>(fb.p), static_cast<double*>(sb.p),
                                                               int(xp.size()), floorV, lo, hi, n, o.f());
  out = outPlane(pred.h, pred.w);
  emit(out, o);
  finish("evenFinish");
  return true;
}

// ---- 강하게 화소 단계·잔상 밝은 것만 (stack_reject.cpp reject·stack_echo.cpp echoWhole, CPU 판과 같은 계산) ----
namespace {
struct RejPtrs {
  const float* f[REJECT_MAX];
  const float* t[REJECT_MAX];
};
struct RejP {
  int w, h, n, iters, hasStill, hasStars, hasKept, halfW;
  double k;
  double tw[REJECT_MAX];
};
__global__ void rejectK(RejPtrs ptr, const float* sg, const float* move, const float* sfree, const float* stars,
                        float* out, float* kept, RejP pr) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= pr.w || y >= pr.h) return;
  size_t i = size_t(y) * pr.w + x;
  int n = pr.n;
  float v[REJECT_MAX], t[REJECT_MAX];
  for (int f = 0; f < n; ++f) t[f] = v[f] = ptr.f[f][i];
  for (int a = 1; a < n; ++a) { // stats.h medianSmall 과 같은 끼워 넣기 정렬
    float xv = t[a];
    int j = a - 1;
    for (; j >= 0 && t[j] > xv; --j) t[j + 1] = t[j];
    t[j + 1] = xv;
  }
  double center = n % 2 ? t[n / 2] : (t[n / 2 - 1] + t[n / 2]) / 2.0f;
  double ks = __dmul_rn(pr.k, double(sg[i]));
  for (int it = 0; it < pr.iters; ++it) {
    double lo = center - ks, hi = center + ks, s = 0;
    for (int f = 0; f < n; ++f) s += fmin(fmax(double(v[f]), lo), hi);
    center = s / double(n);
  }
  int kp = 0;
  for (int f = 0; f < n; ++f) kp += fabs(double(v[f]) - center) <= ks;
  size_t hi2 = size_t(y / 2) * pr.halfW + x / 2;
  float am = move[hi2];
  if (am > 0) {
    double tri = 0;
    for (int f = 0; f < n; ++f) tri = __dadd_rn(tri, __dmul_rn(pr.tw[f], double(v[f])));
    if (pr.hasStill) {
      double ts = 0;
      for (int f = 0; f < n; ++f) ts = __dadd_rn(ts, __dmul_rn(pr.tw[f], double(ptr.t[f][i])));
      float b = sfree[hi2];
      if (pr.hasStars) b *= 1.0f - stars[i];
      tri = __dadd_rn(tri, __dmul_rn(double(b), ts - tri));
    }
    center = __dadd_rn(center, __dmul_rn(double(am), tri - center));
  }
  out[i] = float(center);
  if (pr.hasKept) kept[i] = float(double(kp) / double(n));
}
struct EchoP {
  int w, h, n, isY;
  float fade[REJECT_MAX];
};
// 밝기 평면(isY)에서 base 와 fade·장 중 가장 밝은 장을 골라 pick 에 적고, 색 평면은 같은 흐름에서 차례로 따라 씀
__global__ void echoWholeK(RejPtrs ptr, const float* base, float* out, int* pick, EchoP pr) {
  size_t i = blockIdx.x * size_t(blockDim.x) + threadIdx.x;
  if (i >= size_t(pr.w) * pr.h) return;
  int k = -1;
  if (pr.isY) {
    float best = base[i];
    for (int f = 0; f < pr.n; ++f) {
      if (pr.fade[f] <= 0) continue;
      float c = __fmul_rn(pr.fade[f], ptr.f[f][i]);
      if (c > best) {
        best = c;
        k = f;
      }
    }
    pick[i] = k;
  } else {
    k = pick[i];
  }
  out[i] = k < 0 ? base[i] : __fmul_rn(pr.fade[k], ptr.f[k][i]);
}
} // namespace

bool rejectPixels(const std::vector<const Image*>& frames, const std::vector<const Image*>* still, const Image& sigma,
                  double k, int iters, const std::vector<double>& tw, const Plane& move, const Plane* starFree,
                  const Plane* stars, Image& out, Image* kept) {
  size_t n = frames.size();
  if (n == 0 || n > REJECT_MAX || (still && still->size() != n)) return false;
  VN_PROF("gpu.rejectPixels");
  CallScope cs("rejectPixels");
  int h = sigma[0].h, w = sigma[0].w;
  size_t bytes = sigma[0].size() * sizeof(float);
  RejP a{w, h, int(n), iters, still ? 1 : 0, still && stars ? 1 : 0, kept ? 1 : 0, move.w, k, {}};
  for (size_t f = 0; f < n; ++f) a.tw[f] = tw[f];
  DBuf mv = upPlane(move);
  DBuf sf = still && starFree ? upPlane(*starFree) : DBuf(4);
  DBuf st = still && stars ? upPlane(*stars) : DBuf(4);
  for (int c = 0; c < 3; ++c) { // 채널마다(GPU 에 한 채널 몫만)
    std::vector<DBuf> in;
    in.reserve(2 * n + 1);
    RejPtrs p{};
    for (size_t f = 0; f < n; ++f) {
      in.push_back(upPlane((*frames[f])[c]));
      p.f[f] = in.back().f();
      if (!still) continue;
      in.push_back(upPlane((*(*still)[f])[c]));
      p.t[f] = in.back().f();
    }
    in.push_back(upPlane(sigma[c]));
    DBuf o(bytes), kb(kept ? bytes : 4);
    rejectK<<<grid2(w, h, PX), PX, 0, stream()>>>(p, in.back().f(), mv.f(), sf.f(), st.f(), o.f(), kb.f(), a);
    out[c] = outPlane(h, w);
    emit(out[c], o);
    if (kept) {
      (*kept)[c] = outPlane(h, w);
      emit((*kept)[c], kb);
    }
  }
  finish("rejectPixels");
  return true;
}

bool echoWhole(const Image& base, const std::vector<const Image*>& frames, const std::vector<float>& fade, Image& out) {
  size_t n = frames.size();
  if (n == 0 || n > REJECT_MAX) return false;
  VN_PROF("gpu.echoWhole");
  CallScope cs("echoWhole");
  int h = base[0].h, w = base[0].w;
  size_t np = base[0].size(), bytes = np * sizeof(float);
  EchoP a{w, h, int(n), 1, {}};
  for (size_t f = 0; f < n; ++f) a.fade[f] = fade[f];
  DBuf pick(np * sizeof(int));
  for (int c = 0; c < 3; ++c) { // 밝기 먼저(고르기) → 색
    std::vector<DBuf> in;
    in.reserve(n + 1);
    RejPtrs p{};
    for (size_t f = 0; f < n; ++f)
      if (fade[f] > 0) {
        in.push_back(upPlane((*frames[f])[c]));
        p.f[f] = in.back().f();
      }
    DBuf b = upPlane(base[c]), o(bytes);
    a.isY = c == 0;
    echoWholeK<<<unsigned((np + 255) / 256), 256, 0, stream()>>>(p, b.f(), o.f(), static_cast<int*>(pick.p), a);
    out[c] = outPlane(h, w);
    emit(out[c], o);
  }
  finish("echoWhole");
  return true;
}

} // namespace vn::gpu
