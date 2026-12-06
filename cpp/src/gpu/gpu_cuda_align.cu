// CUDA 판 맞추기: 하늘·땅 옮기기(alignRows, 옮긴 뒤 밝기 칸 맞추기), 조각마다 맞추기(blockSearch·flowWarpRows).

#include "gpu_cuda.cuh"

namespace vn::gpu {

using namespace cu;

namespace {

struct WarpParams {
  int w, fullH, srcOff, srcRows, r0, rows, maskW;
  int kind;
  float a[6];
  float cx[10], cy[10];
  int hasGround;
  float gx, gy;
  int hasSharp; // 별 둘레 지도: 거기만 하늘 쪽을 Catmull-Rom 4×4 로 섞음(align.h sampleCubic 과 같은 식)
  int nc;       // 옮길 채널 수: 3, 또는 1 = 밝기만(s1·s2·o1·o2 안 씀)
};

__device__ __forceinline__ void cubic3(const float* s0, const float* s1, const float* s2, int w, int h, int srcOff,
                                       int x, int y, float dx, float dy, float* v, int nc = 3) {
  float fx0 = floorf(dx), fy0 = floorf(dy);
  int ix = x + int(fx0), iy = y + int(fy0);
  float tx = dx - fx0, ty = dy - fy0;
  float kx[4] = {((-tx + 2) * tx - 1) * tx / 2, ((3 * tx - 5) * tx * tx + 2) / 2, ((-3 * tx + 4) * tx + 1) * tx / 2,
                 (tx - 1) * tx * tx / 2};
  float ky[4] = {((-ty + 2) * ty - 1) * ty / 2, ((3 * ty - 5) * ty * ty + 2) / 2, ((-3 * ty + 4) * ty + 1) * ty / 2,
                 (ty - 1) * ty * ty / 2};
  int xs[4];
  for (int i = 0; i < 4; ++i) xs[i] = min(max(ix - 1 + i, 0), w - 1);
  const float* d[3] = {s0, s1, s2};
  for (int c = 0; c < nc; ++c) {
    float acc = 0;
    for (int j = 0; j < 4; ++j) {
      const float* row = d[c] + unsigned(min(max(iy - 1 + j, 0), h - 1) - srcOff) * unsigned(w);
      float r = 0;
      for (int i = 0; i < 4; ++i) r += kx[i] * row[xs[i]];
      acc += ky[j] * r;
    }
    v[c] = acc;
  }
}

__device__ __forceinline__ void sample3(const float* s0, const float* s1, const float* s2, int w, int h, int srcOff,
                                        int x, int y, float dx, float dy, float* v, int nc = 3) {
  float fx0 = floorf(dx), fy0 = floorf(dy);
  int ix = x + int(fx0), iy = y + int(fy0);
  float tx = dx - fx0, ty = dy - fy0;
  if (ix < 0) ix = 0, tx = 0;
  if (ix >= w - 1) ix = w - 1, tx = 0;
  if (iy < 0) iy = 0, ty = 0;
  if (iy >= h - 1) iy = h - 1, ty = 0;
  int x1 = min(ix + 1, w - 1), y1 = min(iy + 1, h - 1);
  unsigned j0 = unsigned(iy - srcOff) * unsigned(w), j1 = unsigned(y1 - srcOff) * unsigned(w);
  float wy0 = 1 - ty, wx0 = 1 - tx;
  const float* d[3] = {s0, s1, s2};
  for (int c = 0; c < nc; ++c) {
    float s = d[c][j0 + ix] * wy0 * wx0;
    s += d[c][j0 + x1] * wy0 * tx;
    s += d[c][j1 + ix] * ty * wx0;
    s += d[c][j1 + x1] * ty * tx;
    v[c] = s;
  }
}

__global__ void alignRowsK(const float* s0, const float* s1, const float* s2, const float* mask, float* o0, float* o1,
                           float* o2, const float* sharp, WarpParams pr) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, yr = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= pr.w || yr >= pr.rows) return;
  int y = yr + pr.r0, w = pr.w, h = pr.fullH;
  float dx, dy;
  if (pr.kind == 1) {
    dx = pr.a[0] * float(x) + pr.a[1] * float(y) + pr.a[2];
    dy = pr.a[3] * float(x) + pr.a[4] * float(y) + pr.a[5];
  } else {
    float u = float(x) / float(w) * 2 - 1, v = float(y) / float(h) * 2 - 1;
    float pu[4] = {1, u, u * u, u * u * u}, pv[4] = {1, v, v * v, v * v * v};
    dx = 0, dy = 0;
    int k = 0;
    for (int i = 0; i <= 3; ++i)
      for (int j = 0; j <= 3 - i; ++j) {
        float t = pu[i] * pv[j];
        dx += t * pr.cx[k];
        dy += t * pr.cy[k];
        ++k;
      }
  }
  float m = mask[unsigned(y) * unsigned(pr.maskW) + unsigned(x)];
  float sv[3] = {0, 0, 0}, gv[3] = {0, 0, 0};
  if (m != 0.0f) {
    sample3(s0, s1, s2, w, h, pr.srcOff, x, y, dx, dy, sv, pr.nc);
    float k = pr.hasSharp ? sharp[unsigned(y) * unsigned(pr.maskW) + unsigned(x)] : 0.0f;
    if (k > 0.01f) {
      float cv[3];
      cubic3(s0, s1, s2, w, h, pr.srcOff, x, y, dx, dy, cv, pr.nc);
      for (int c = 0; c < pr.nc; ++c) sv[c] += k * (cv[c] - sv[c]);
    }
  }
  if (m != 1.0f) {
    if (pr.hasGround) {
      sample3(s0, s1, s2, w, h, pr.srcOff, x, y, pr.gx, pr.gy, gv, pr.nc);
    } else {
      unsigned i = unsigned(y - pr.srcOff) * unsigned(w) + unsigned(x);
      gv[0] = s0[i];
      if (pr.nc == 3) gv[1] = s1[i], gv[2] = s2[i];
    }
  }
  unsigned o = unsigned(yr) * unsigned(w) + unsigned(x);
  float r[3];
  for (int c = 0; c < 3; ++c) r[c] = m == 1.0f ? sv[c] : m == 0.0f ? gv[c] : m * sv[c] + (1 - m) * gv[c];
  o0[o] = r[0];
  if (pr.nc == 3) o1[o] = r[1], o2[o] = r[2];
}

// even.cpp cellMeans·applyLight 와 같은 순서·정밀도(double, fma 없이)
__global__ void cellSumK(const float* y, double* sums, int w, int gw, int gh, int cell) {
  int q = blockIdx.x * blockDim.x + threadIdx.x;
  if (q >= gw * gh) return;
  int cy = q / gw, cx = q % gw;
  double s = 0;
  for (int yy = 0; yy < cell; ++yy) {
    const float* p = y + size_t(cy * cell + yy) * w + cx * cell;
    for (int xx = 0; xx < cell; ++xx) s = __dadd_rn(s, double(p[xx]));
  }
  sums[q] = s;
}

__global__ void applyLightK(float* o0, float* o1, float* o2, const double* g, int gh, int gw, const int* iy,
                            const double* fy, const int* ix, const double* fx, int w, int h) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, k = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= w || k >= h) return;
  int y0 = iy[k], y1 = min(y0 + 1, gh - 1), x0 = ix[x], x1 = min(x0 + 1, gw - 1);
  double ty = fy[k], tx = fx[x];
  double l = __dadd_rn(__dmul_rn(g[y0 * gw + x0], 1 - ty), __dmul_rn(g[y1 * gw + x0], ty));
  double r = __dadd_rn(__dmul_rn(g[y0 * gw + x1], 1 - ty), __dmul_rn(g[y1 * gw + x1], ty));
  float gain = float(__dadd_rn(__dmul_rn(l, 1 - tx), __dmul_rn(r, tx)));
  size_t i = size_t(k) * w + x;
  o0[i] *= gain;
  o1[i] *= gain;
  o2[i] *= gain;
}

// 옮긴 장(GPU 위)을 기준 칸 평균에 맞춤(matchLight 와 같은 값)
void lightOnGpu(DBuf* o, int h, int w, const PlaneD& refCells, int cell) {
  int gh = h / cell, gw = w / cell;
  DBuf sb(size_t(gh) * gw * sizeof(double));
  cellSumK<<<(gh * gw + 255) / 256, 256, 0, stream()>>>(o[0].f(), static_cast<double*>(sb.p), w, gw, gh, cell);
  PlaneD cells(gh, gw);
  downTo(cells.v.data(), sb, cells.size() * sizeof(double));
  finish("cellSum");
  double inv = 1.0 / (double(cell) * cell);
  for (auto& v : cells.v) v *= inv;
  PlaneD gain = lightGain(refCells, cells);
  if (gain.size() == 0) return;
  std::vector<int> iy, ix;
  std::vector<double> fy, fx;
  axisMapH(gain.h, h, iy, fy);
  axisMapH(gain.w, w, ix, fx);
  DBuf gb = upload(gain.v.data(), gain.size() * sizeof(double)), iyb = upAny(iy), fyb = upAny(fy), ixb = upAny(ix),
       fxb = upAny(fx);
  applyLightK<<<grid2(w, h, PX), PX, 0, stream()>>>(o[0].f(), o[1].f(), o[2].f(), static_cast<double*>(gb.p), gain.h,
                                                    gain.w, static_cast<int*>(iyb.p), static_cast<double*>(fyb.p),
                                                    static_cast<int*>(ixb.p), static_cast<double*>(fxb.p), w, h);
  finish("applyLight"); // gain 은 작업 공간(고정 메모리)이라 비동기 올리기가 끝나기 전에 놓이면 안 됨
}

} // namespace

namespace cu {

void axisMapH(int n, int m, std::vector<int>& idx, std::vector<double>& frac) {
  idx.resize(m);
  frac.resize(m);
  double step = m > 1 ? double(n - 1) / (m - 1) : 0;
  for (int j = 0; j < m; ++j) {
    double t = m > 1 && j == m - 1 ? double(n - 1) : j * step;
    idx[j] = std::min(int(t), n - 1);
    frac[j] = t - idx[j];
  }
}

} // namespace cu

Image alignRows(const Image& img, int fullH, int srcOff, const SkyModel& t, const Plane& mask,
                const std::pair<double, double>* ground, int r0, int r1, const PlaneD* refCells, int cell,
                const Plane* sharp, bool lumaOnly) {
  VN_PROF("gpu.alignRows");
  CallScope cs("alignRows");
  if (t.kind == SkyModel::None) throw std::logic_error(vn::tr("GPU 옮기기: 변환 없음", "GPU warp: no transform"));
  int w = img[0].w, rows = r1 - r0;
  auto pr = host::warpParams<WarpParams>(w, fullH, srcOff, img[0].h, r0, rows, mask.w, t, ground, sharp, lumaOnly);
  const int nc = pr.nc;
  if (lumaOnly && refCells && refCells->size())
    throw std::logic_error(vn::tr("GPU 옮기기: 밝기만 옮길 땐 밝기 칸 맞추기 안 함",
                                  "GPU warp: no brightness cell matching when warping brightness only"));
  Image out;
  DBuf in[3], o[3];
  size_t ob = size_t(rows) * w * sizeof(float);
  for (int c = 0; c < nc; ++c) {
    out[c] = outPlane(rows, w);
    in[c] = upPlane(img[c]);
    o[c] = DBuf(ob);
  }
  DBuf mb = upPlane(mask);
  DBuf sb = sharp ? upPlane(*sharp) : DBuf();
  const float* s1 = in[nc == 3 ? 1 : 0].f();
  const float* s2 = in[nc == 3 ? 2 : 0].f();
  alignRowsK<<<grid2(w, rows, PX), PX, 0, stream()>>>(in[0].f(), s1, s2, mb.f(), o[0].f(), o[nc == 3 ? 1 : 0].f(),
                                                      o[nc == 3 ? 2 : 0].f(), sharp ? sb.f() : mb.f(), pr);
  if (refCells && refCells->size()) {
    if (r0 != 0 || rows != fullH)
      throw std::logic_error(vn::tr("GPU 옮기기: 밝기 칸 맞추기는 통째만",
                                    "GPU warp: brightness cell matching only works on whole frames"));
    lightOnGpu(o, rows, w, *refCells, cell);
  }
  for (int c = 0; c < nc; ++c) emit(out[c], o[c]);
  finish("alignRows");
  return out;
}

// ---- 조각마다 맞추기 (flow.cpp, kernels.metal 과 같은 식): 2배 줄이기 → 단계마다 후보 81개 + 0 차이 합 → 고르기 →
// 둘레 차이 합, 옮기기 ----
namespace {
constexpr int LB = LA_BLOCK, BM_S = LA_SEARCH, BM_SIDE = 2 * BM_S + 1, BM_NC = BM_SIDE * BM_SIDE + 1,
              BM_WIN = LB + 2 * BM_S;
constexpr int BM_THREADS = 96; // 후보 최대 82개 → 3 워프
static_assert(BM_NC <= BM_THREADS, "후보 수 > 스레드 수");

struct BmParams {
  int w, h, nx, ny, pnx, pny, search; // search = 이 단계 찾는 칸(≤ BM_S)
};
struct FlowParams {
  int w, fullH, srcOff, r0, rows, nby, nbx;
};

__global__ void down2K(const float* x, float* out, int w, int h, int inW) {
  int i = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
  if (i >= w || y >= h) return;
  const float* r0 = x + size_t(2 * y) * inW;
  const float* r1 = r0 + inW;
  out[size_t(y) * w + i] = ((r0[2 * i] + r0[2 * i + 1]) + (r1[2 * i] + r1[2 * i + 1])) / 4.f;
}

// 2×2 최대(별 남긴 그림 재료) · 최대 − 평균
__global__ void max2K(const float* x, float* out, int w, int h, int inW) {
  int i = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
  if (i >= w || y >= h) return;
  const float* r0 = x + size_t(2 * y) * inW;
  const float* r1 = r0 + inW;
  out[size_t(y) * w + i] = fmaxf(fmaxf(r0[2 * i], r0[2 * i + 1]), fmaxf(r1[2 * i], r1[2 * i + 1]));
}
__global__ void peakK(const float* mx, const float* mn, float* out, int w, int h) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= w || y >= h) return;
  size_t i = size_t(y) * w + x;
  out[i] = __fsub_rn(mx[i], mn[i]);
}

// flow.cpp blockSad 와 같은 더하기 순서(세로줄마다 따로 → 차례로 합침)
__device__ float bsad(const float* r, const float* im, int w, int h, int by, int bx, int cx, int cy) {
  int y0 = by * LB, x0 = bx * LB, sx = x0 + cx;
  float acc[LB];
  for (int k = 0; k < LB; ++k) acc[k] = 0;
  for (int oy = 0; oy < LB; ++oy) {
    const float* rr = r + size_t(y0 + oy) * w + x0;
    const float* ir = im + size_t(min(max(y0 + oy + cy, 0), h - 1)) * w;
    for (int ox = 0; ox < LB; ++ox) acc[ox] += fabsf(rr[ox] - ir[min(max(sx + ox, 0), w - 1)]);
  }
  float s = 0;
  for (int k = 0; k < LB; ++k) s += acc[k];
  return s;
}

__device__ __forceinline__ int2 baseOf(const int2* parent, const BmParams& pr, int bx, int by) {
  if (pr.pny == 0) return make_int2(0, 0);
  int2 p = parent[size_t(min(by / 2, pr.pny - 1)) * pr.pnx + min(bx / 2, pr.pnx - 1)];
  return make_int2(2 * p.x, 2 * p.y);
}

// 묶음 하나 = 조각 하나: 기준 조각과 이웃 (16 + 2·BM_S)² 칸을 공유 메모리에 한 번 올리고 스레드마다 후보 하나(마지막 =
// 0, 장에서 바로)
__global__ void bmSadTile(const float* r, const float* im, const int2* parent, float* sad, BmParams pr) {
  __shared__ float rb[LB * LB];
  __shared__ float wb[BM_WIN * BM_WIN];
  int t = threadIdx.x, nt = blockDim.x, bx = blockIdx.x, by = blockIdx.y;
  int y0 = by * LB, x0 = bx * LB;
  int2 base = baseOf(parent, pr, bx, by);
  for (int i = t; i < LB * LB; i += nt) rb[i] = r[size_t(y0 + i / LB) * pr.w + x0 + i % LB];
  for (int i = t; i < BM_WIN * BM_WIN; i += nt) {
    int yy = min(max(y0 + base.y - BM_S + i / BM_WIN, 0), pr.h - 1);
    int xx = min(max(x0 + base.x - BM_S + i % BM_WIN, 0), pr.w - 1);
    wb[i] = im[size_t(yy) * pr.w + xx];
  }
  __syncthreads();
  int side = 2 * pr.search + 1, nc = side * side + 1, off = BM_S - pr.search;
  if (t >= nc) return;
  float v;
  if (t == nc - 1) {
    v = bsad(r, im, pr.w, pr.h, by, bx, 0, 0);
  } else {
    int dx = t % side + off, dy = t / side + off; // 공유 칸 안 자리(= 후보 + BM_S)
    float acc[LB];
    for (int q = 0; q < LB; ++q) acc[q] = 0;
    for (int oy = 0; oy < LB; ++oy) {
      const float* rr = rb + oy * LB;
      const float* ww = wb + (oy + dy) * BM_WIN + dx;
      for (int ox = 0; ox < LB; ++ox) acc[ox] += fabsf(rr[ox] - ww[ox]);
    }
    v = 0;
    for (int q = 0; q < LB; ++q) v += acc[q];
  }
  sad[(size_t(by) * pr.nx + bx) * nc + t] = v;
}

// 조각마다 후보 차이 합(평균 그림 a + 별 남긴 그림 b) 을 둘레 조각 같은 후보 칸과 더함. 순서는 flow.cpp searchCpu 와
// 같음.
__global__ void bmAgg(const float* a, const float* b, float* out, BmParams pr, int hasB) {
  int bx = blockIdx.x * blockDim.x + threadIdx.x, by = blockIdx.y * blockDim.y + threadIdx.y;
  if (bx >= pr.nx || by >= pr.ny) return;
  int side = 2 * pr.search + 1, nc = side * side + 1;
  for (int k = 0; k < nc; ++k) {
    float acc = 0;
    for (int j = -LA_AGG; j <= LA_AGG; ++j)
      for (int i = -LA_AGG; i <= LA_AGG; ++i) {
        size_t n = (size_t(min(max(by + j, 0), pr.ny - 1)) * pr.nx + min(max(bx + i, 0), pr.nx - 1)) * nc + k;
        float v = a[n];
        if (hasB) v = __fadd_rn(v, b[n]);
        acc = __fadd_rn(acc, v);
      }
    out[(size_t(by) * pr.nx + bx) * nc + k] = acc;
  }
}

__global__ void bmPick(const float* sad, const int2* parent, int2* vec, BmParams pr, float bias) {
  int bx = blockIdx.x * blockDim.x + threadIdx.x, by = blockIdx.y * blockDim.y + threadIdx.y;
  if (bx >= pr.nx || by >= pr.ny) return;
  int side = 2 * pr.search + 1, nc = side * side + 1;
  const float* s = sad + (size_t(by) * pr.nx + bx) * nc;
  int2 base = baseOf(parent, pr, bx, by), bestV = base;
  float best = INFINITY;
  for (int k = 0; k < nc - 1; ++k)
    if (s[k] < best) best = s[k], bestV = make_int2(base.x + k % side - pr.search, base.y + k / side - pr.search);
  if (s[nc - 1] <= best * bias) bestV = make_int2(0, 0);
  vec[size_t(by) * pr.nx + bx] = bestV;
}

// 원본 단계: 조각마다 최선·x−1·x+1·y−1·y+1 차이 합 5개
__global__ void bmAround(const float* r, const float* im, const int2* vec, float* out, BmParams pr) {
  int q = blockIdx.x * blockDim.x + threadIdx.x, by = blockIdx.y * blockDim.y + threadIdx.y;
  int bx = q / 5, k = q % 5;
  if (bx >= pr.nx || by >= pr.ny) return;
  size_t i = size_t(by) * pr.nx + bx;
  int2 c = vec[i];
  const int ddx[5] = {0, -1, 1, 0, 0}, ddy[5] = {0, 0, 0, -1, 1};
  out[i * 5 + k] = bsad(r, im, pr.w, pr.h, by, bx, c.x + ddx[k], c.y + ddy[k]);
}

// flow.cpp flowWarpRows: 조각 중심 밀림을 쌍선형으로 늘려(float) 쌍선형 옮기기
__global__ void flowWarpK(const float* s0, const float* s1, const float* s2, const float* fdx, const float* fdy,
                          float* o0, float* o1, float* o2, FlowParams pr) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, yr = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= pr.w || yr >= pr.rows) return;
  int y = yr + pr.r0;
  float gy = fminf(fmaxf((float(y) + 0.5f) / float(LB) - 0.5f, 0.0f), float(pr.nby - 1));
  float gx = fminf(fmaxf((float(x) + 0.5f) / float(LB) - 0.5f, 0.0f), float(pr.nbx - 1));
  int y0 = int(gy), x0 = int(gx), y1 = min(y0 + 1, pr.nby - 1), x1 = min(x0 + 1, pr.nbx - 1);
  float ty = gy - float(y0), tx = gx - float(x0);
  size_t i00 = size_t(y0) * pr.nbx + x0, i01 = size_t(y0) * pr.nbx + x1;
  size_t i10 = size_t(y1) * pr.nbx + x0, i11 = size_t(y1) * pr.nbx + x1;
  float w00 = (1 - ty) * (1 - tx), w01 = (1 - ty) * tx, w10 = ty * (1 - tx), w11 = ty * tx;
  float dx = fdx[i00] * w00 + fdx[i01] * w01 + fdx[i10] * w10 + fdx[i11] * w11;
  float dy = fdy[i00] * w00 + fdy[i01] * w01 + fdy[i10] * w10 + fdy[i11] * w11;
  float v[3];
  sample3(s0, s1, s2, pr.w, pr.fullH, pr.srcOff, x, y, dx, dy, v);
  size_t o = size_t(yr) * pr.w + x;
  o0[o] = v[0], o1[o] = v[1], o2[o] = v[2];
}
} // namespace

namespace {

// 조각 찾기 단계 탑 하나: 줄인 그림(b)·2×2 최대(m)·별 남긴 그림(p, LA_PEAK_FROM.. 단계). 맨 아래 m·p 와 앞 단계 p 는 빈
// 것.
struct BmLevels {
  std::vector<DBuf> b, m, p;
};

// 기준·옮길 장의 단계 탑을 같이 만듦. dims = 단계마다 크기.
void bmPyramids(const Plane& refY, const Plane& imgY, int levels, BmLevels& r, BmLevels& i, std::vector<Dims>& dims) {
  r.b.push_back(upPlane(refY));
  i.b.push_back(upPlane(imgY));
  r.m.emplace_back(), i.m.emplace_back(), r.p.emplace_back(), i.p.emplace_back();
  dims = {{refY.w, refY.h}};
  for (int lv = 1; lv < levels; ++lv) {
    Dims d{dims.back().w / 2, dims.back().h / 2};
    size_t bytes = size_t(d.w) * d.h * sizeof(float);
    r.b.emplace_back(bytes);
    i.b.emplace_back(bytes);
    r.m.emplace_back(bytes);
    i.m.emplace_back(bytes);
    down2K<<<grid2(d.w, d.h, PX), PX, 0, stream()>>>(r.b[lv - 1].f(), r.b[lv].f(), d.w, d.h, dims.back().w);
    down2K<<<grid2(d.w, d.h, PX), PX, 0, stream()>>>(i.b[lv - 1].f(), i.b[lv].f(), d.w, d.h, dims.back().w);
    const float* rmIn = lv == 1 ? r.b[0].f() : r.m[lv - 1].f();
    const float* imIn = lv == 1 ? i.b[0].f() : i.m[lv - 1].f();
    max2K<<<grid2(d.w, d.h, PX), PX, 0, stream()>>>(rmIn, r.m[lv].f(), d.w, d.h, dims.back().w);
    max2K<<<grid2(d.w, d.h, PX), PX, 0, stream()>>>(imIn, i.m[lv].f(), d.w, d.h, dims.back().w);
    if (lv >= LA_PEAK_FROM) {
      r.p.emplace_back(bytes);
      i.p.emplace_back(bytes);
      peakK<<<grid2(d.w, d.h, PX), PX, 0, stream()>>>(r.m[lv].f(), r.b[lv].f(), r.p[lv].f(), d.w, d.h);
      peakK<<<grid2(d.w, d.h, PX), PX, 0, stream()>>>(i.m[lv].f(), i.b[lv].f(), i.p[lv].f(), d.w, d.h);
    } else {
      r.p.emplace_back(), i.p.emplace_back();
    }
    dims.push_back(d);
  }
}

// 굵은 단계부터 조각마다 후보 차이 합 → 고르기, 고른 밀림이 다음 단계 출발점. 맨 아래 단계 밀림(int2)을 돌려줌.
DBuf bmSearch(const BmLevels& r, const BmLevels& i, const std::vector<Dims>& dims, const std::vector<int>& plan,
              float bias) {
  DBuf parent;
  int pnx = 0, pny = 0;
  for (int lv = int(plan.size()) - 1; lv >= 0; --lv) {
    int nx = dims[lv].w / LB, ny = dims[lv].h / LB;
    if (nx == 0 || ny == 0) continue; // 이 단계가 조각보다 작음: 다음 단계는 0 에서 시작
    BmParams bp{dims[lv].w, dims[lv].h, nx, ny, pnx, pny, plan[lv]};
    const int nc = (2 * plan[lv] + 1) * (2 * plan[lv] + 1) + 1;
    const size_t sb = size_t(nx) * ny * nc * sizeof(float);
    DBuf sad(sb), ag(sb), vec(size_t(nx) * ny * sizeof(int2));
    const int2* par = static_cast<const int2*>(parent.p);
    bmSadTile<<<dim3(nx, ny), BM_THREADS, 0, stream()>>>(r.b[lv].f(), i.b[lv].f(), par, sad.f(), bp);
    const int hasPeak = lv >= LA_PEAK_FROM ? 1 : 0;
    DBuf sadP;
    if (hasPeak) {
      sadP = DBuf(sb);
      bmSadTile<<<dim3(nx, ny), BM_THREADS, 0, stream()>>>(r.p[lv].f(), i.p[lv].f(), par, sadP.f(), bp);
    }
    bmAgg<<<grid2(nx, ny, PX), PX, 0, stream()>>>(sad.f(), hasPeak ? sadP.f() : sad.f(), ag.f(), bp, hasPeak);
    bmPick<<<grid2(nx, ny, PX), PX, 0, stream()>>>(ag.f(), par, static_cast<int2*>(vec.p), bp, bias);
    parent = std::move(vec);
    pnx = nx, pny = ny;
  }
  return parent;
}

} // namespace

bool blockSearch(const Plane& refY, const Plane& imgY, const std::vector<int>& plan, float bias, std::vector<int>& vx,
                 std::vector<int>& vy, std::vector<float>& sads) {
  VN_PROF("gpu.blockSearch");
  CallScope cs("blockSearch");
  BmLevels r, i;
  std::vector<Dims> dims;
  bmPyramids(refY, imgY, int(plan.size()), r, i, dims);
  DBuf parent = bmSearch(r, i, dims, plan, bias);
  int nx0 = refY.w / LB, ny0 = refY.h / LB;
  size_t n = size_t(nx0) * ny0;
  BmParams bp{refY.w, refY.h, nx0, ny0, 0, 0, plan[0]};
  DBuf ab(n * 5 * sizeof(float));
  bmAround<<<grid2(nx0 * 5, ny0, PX), PX, 0, stream()>>>(r.b[0].f(), i.b[0].f(), static_cast<const int2*>(parent.p),
                                                         ab.f(), bp);
  std::vector<int2> v(n);
  sads.resize(n * 5);
  downTo(v.data(), parent, n * sizeof(int2));
  downTo(sads.data(), ab, n * 5 * sizeof(float));
  finish("blockSearch");
  vx.resize(n), vy.resize(n);
  for (size_t k = 0; k < n; ++k) vx[k] = v[k].x, vy[k] = v[k].y;
  return true;
}

bool flowWarpRows(const Image& img, int fullH, int srcOff, const BlockFlow& f, int r0, int r1, Image& out,
                  const PlaneD* refCells, int cell) {
  VN_PROF("gpu.flowWarp");
  CallScope cs("flowWarp");
  int w = img[0].w, rows = r1 - r0;
  FlowParams pr{w, fullH, srcOff, r0, rows, f.nby, f.nbx};
  std::vector<float> fdx(f.dx.begin(), f.dx.end()), fdy(f.dy.begin(), f.dy.end());
  out = Image{outPlane(rows, w), outPlane(rows, w), outPlane(rows, w)};
  DBuf in[3] = {upPlane(img[0]), upPlane(img[1]), upPlane(img[2])};
  DBuf bx = upVec(fdx), by = upVec(fdy);
  size_t ob = size_t(rows) * w * sizeof(float);
  DBuf o[3] = {DBuf(ob), DBuf(ob), DBuf(ob)};
  flowWarpK<<<grid2(w, rows, PX), PX, 0, stream()>>>(in[0].f(), in[1].f(), in[2].f(), bx.f(), by.f(), o[0].f(),
                                                     o[1].f(), o[2].f(), pr);
  if (refCells && refCells->size()) {
    if (r0 != 0 || rows != fullH)
      throw std::logic_error(vn::tr("GPU 조각마다 옮기기: 밝기 칸 맞추기는 통째만",
                                    "GPU per-block warp: brightness cell matching only works on whole frames"));
    lightOnGpu(o, rows, w, *refCells, cell);
  }
  for (int c = 0; c < 3; ++c) emit(out[c], o[c]);
  finish("flowWarp");
  return true;
}

} // namespace vn::gpu
