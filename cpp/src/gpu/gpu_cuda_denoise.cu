// CUDA 판 다듬기: 대역 나누기·위너 두 번·되합치기(denoiseYcc), 밝기 곱(applyGain), 대역 탑·가우스 단계·분리 합성곱,
// 칸 통계(blockStats·profileStats). 다른 파일도 띄우는 blur5Full·convTile·launchBlocks 가 여기 있음.

#include "gpu_cuda.cuh"

namespace vn::gpu {

using namespace cu;

namespace {

struct GainParams {
  int w, h, fullH, r0;
  int transfer;
  float kr, kb, kg, cr2, cb2;
  float logGain;
  int gy, gx;
};

__device__ __forceinline__ float cellMap(const float* lc, int gy, int gx, int y, int x, int h, int w) {
  float cy = fminf(fmaxf((float(y) + 0.5f) * float(gy) / float(h) - 0.5f, 0.0f), float(gy - 1));
  float cx = fminf(fmaxf((float(x) + 0.5f) * float(gx) / float(w) - 0.5f, 0.0f), float(gx - 1));
  int y0 = int(floorf(cy)), y1 = min(y0 + 1, gy - 1), x0 = int(floorf(cx)), x1 = min(x0 + 1, gx - 1);
  float fy = cy - float(y0), fx = cx - float(x0);
  return (1 - fy) * ((1 - fx) * lc[y0 * gx + x0] + fx * lc[y0 * gx + x1]) +
         fy * ((1 - fx) * lc[y1 * gx + x0] + fx * lc[y1 * gx + x1]);
}

__global__ void applyGainK(const float* i0, const float* i1, const float* i2, float* y0, float* y1, float* y2,
                           const float* lc, GainParams pr) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= pr.w || y >= pr.h) return;
  unsigned i = unsigned(y * pr.w + x);
  float Y = i0[i], Cb = i1[i], Cr = i2[i];
  float rgb[3];
  rgb[0] = Y + pr.cr2 * Cr;
  rgb[2] = Y + pr.cb2 * Cb;
  rgb[1] = (Y - pr.kr * rgb[0] - pr.kb * rgb[2]) / pr.kg;
  const float lr = GK_LUMA2020_R, lb = GK_LUMA2020_B, lg = 1.0f - GK_LUMA2020_R - GK_LUMA2020_B;
  float lin[3];
  if (pr.transfer == 1) {
    float s[3] = {hlgToScene(rgb[0]), hlgToScene(rgb[1]), hlgToScene(rgb[2])};
    float g = powf(fmaxf(lr * s[0] + lg * s[1] + lb * s[2], 1e-9f), GK_HLG_GAMMA_M1);
    for (int c = 0; c < 3; ++c) lin[c] = GK_HLG_PEAK_NITS * s[c] * g;
  } else {
    for (int c = 0; c < 3; ++c)
      lin[c] = pr.transfer == 0 ? pqToNits(rgb[c]) : GK_SDR_WHITE_NITS * powf(clip01(rgb[c]), GK_SDR_GAMMA);
  }
  float lgn = pr.logGain + (pr.gy > 0 ? cellMap(lc, pr.gy, pr.gx, y + pr.r0, x, pr.fullH, pr.w) : 0.0f);
  float gain = expf(lgn);
  float enc[3];
  for (int c = 0; c < 3; ++c) lin[c] = fmaxf(lin[c] * gain, 0.0f);
  if (pr.transfer == 1) {
    float rel[3];
    for (int c = 0; c < 3; ++c) rel[c] = fmaxf(lin[c] / GK_HLG_PEAK_NITS, 0.0f);
    float yd = lr * rel[0] + lg * rel[1] + lb * rel[2];
    float ys = powf(fmaxf(yd, 1e-9f), 1.0f / GK_HLG_GAMMA);
    float f = ys / fmaxf(yd, 1e-9f);
    for (int c = 0; c < 3; ++c) enc[c] = sceneToHlg(rel[c] * f);
  } else {
    for (int c = 0; c < 3; ++c)
      enc[c] = pr.transfer == 0 ? nitsToPq(lin[c]) : powf(clip01(lin[c] / GK_SDR_WHITE_NITS), 1.0f / GK_SDR_GAMMA);
  }
  float yy = pr.kr * enc[0] + pr.kg * enc[1] + pr.kb * enc[2];
  y0[i] = yy;
  y1[i] = (enc[2] - yy) / pr.cb2;
  y2[i] = (enc[0] - yy) / pr.cr2;
}

__global__ void mixTo(const float* a, const float* b, float* out, Dims dm, float t) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= dm.w || y >= dm.h) return;
  unsigned i = unsigned(y) * unsigned(dm.w) + unsigned(x);
  out[i] = a[i] + t * (b[i] - a[i]);
}

__constant__ float K5[5] = {1.0f / 16, 4.0f / 16, 6.0f / 16, 4.0f / 16, 1.0f / 16};

__device__ __forceinline__ float blur5At(const float* x, int h, int w, int y, int xx) {
  int cs[5];
  for (int i = 0; i < 5; ++i) cs[i] = reflectIdx(xx + i - 2, w);
  float col[5];
  int rs[5];
  for (int j = 0; j < 5; ++j) rs[j] = reflectIdx(y + j - 2, h) * w;
  for (int i = 0; i < 5; ++i) {
    float s = x[rs[2] + cs[i]] * K5[2];
    s += (x[rs[0] + cs[i]] + x[rs[4] + cs[i]]) * K5[0];
    s += (x[rs[1] + cs[i]] + x[rs[3] + cs[i]]) * K5[1];
    col[i] = s;
  }
  float s = col[2] * K5[2];
  s += (col[0] + col[4]) * K5[0];
  s += (col[1] + col[3]) * K5[1];
  return s;
}

__global__ void down5(const float* x, float* out, Dims dm, Dims src) {
  int px = blockIdx.x * blockDim.x + threadIdx.x, py = blockIdx.y * blockDim.y + threadIdx.y;
  if (px >= dm.w || py >= dm.h) return;
  out[py * dm.w + px] = blur5At(x, src.h, src.w, 2 * py, 2 * px);
}

__device__ __forceinline__ float boxSq5Tile(float (&raw)[WHH][WW], float (&hs)[WHH][TW], const float* src, int w,
                                            int h) {
  const int nt = TW * TH, li = tileLi(), x0 = int(blockIdx.x) * TW - WH, y0 = int(blockIdx.y) * TH - WH;
  for (int q = li; q < WW * WHH; q += nt) {
    int ly = q / WW, lx = q % WW;
    float v = src[reflectIdx(y0 + ly, h) * w + reflectIdx(x0 + lx, w)];
    raw[ly][lx] = v * v;
  }
  __syncthreads();
  for (int q = li; q < WHH * TW; q += nt) {
    int ly = q / TW, c = q % TW;
    float s = 0;
    for (int j = 0; j < 5; ++j) s += raw[ly][c + j];
    hs[ly][c] = s / 5.0f;
  }
  __syncthreads();
  float s = 0;
  for (int j = 0; j < 5; ++j) s += hs[int(threadIdx.y) + j][threadIdx.x];
  return s / 5.0f;
}

struct WienerParams {
  int w, h, n;
  float m, f;
};

// scl 이 있으면 σ × 배율 지도(고르게 다듬기)
__global__ void wiener1Tile(const float* band, const float* guide, float* out, const float* scl, const float* xp,
                            const float* fp, WienerParams pr) {
  __shared__ float raw[WHH][WW];
  __shared__ float hs[WHH][TW];
  float e = boxSq5Tile(raw, hs, band, pr.w, pr.h);
  int x = int(blockIdx.x) * TW + int(threadIdx.x), y = int(blockIdx.y) * TH + int(threadIdx.y);
  if (x >= pr.w || y >= pr.h) return;
  unsigned i = unsigned(y * pr.w + x);
  float s = pr.m * interp(guide[i], xp, fp, pr.n);
  if (scl) s *= scl[i];
  out[i] = band[i] * (fmaxf(e - s * s, 0.0f) / fmaxf(e, 1e-12f));
}

__global__ void wiener2Tile(const float* band, const float* pilot, const float* guide, float* out, const float* scl,
                            const float* xp, const float* fp, WienerParams pr) {
  __shared__ float raw[WHH][WW];
  __shared__ float hs[WHH][TW];
  float sig = boxSq5Tile(raw, hs, pilot, pr.w, pr.h);
  int x = int(blockIdx.x) * TW + int(threadIdx.x), y = int(blockIdx.y) * TH + int(threadIdx.y);
  if (x >= pr.w || y >= pr.h) return;
  unsigned i = unsigned(y * pr.w + x);
  float n = pr.m * interp(guide[i], xp, fp, pr.n);
  if (scl) n *= scl[i];
  float v = band[i] * (sig / fmaxf(sig + n * n, 1e-12f));
  out[i] = pr.f != 1.0f ? v * pr.f : v;
}

__global__ void upAddTile(const float* low, const float* a, float* out, Dims dm, Dims lowD, float sign) {
  __shared__ float raw[WHH][WW];
  __shared__ float vs[TH][WW];
  const int w = dm.w, h = dm.h, nt = TW * TH, li = tileLi();
  const int x0 = int(blockIdx.x) * TW - WH, y0 = int(blockIdx.y) * TH - WH;
  for (int q = li; q < WW * WHH; q += nt) {
    int ly = q / WW, lx = q % WW;
    int r = reflectIdx(y0 + ly, h), c = reflectIdx(x0 + lx, w);
    raw[ly][lx] = ((r | c) & 1) == 0 ? low[(r >> 1) * lowD.w + (c >> 1)] : 0.0f;
  }
  __syncthreads();
  for (int q = li; q < TH * WW; q += nt) {
    int r = q / WW, c = q % WW;
    float t = raw[r + 2][c] * K5[2];
    t += (raw[r][c] + raw[r + 4][c]) * K5[0];
    t += (raw[r + 1][c] + raw[r + 3][c]) * K5[1];
    vs[r][c] = t;
  }
  __syncthreads();
  int x = int(blockIdx.x) * TW + int(threadIdx.x), y = int(blockIdx.y) * TH + int(threadIdx.y);
  if (x >= w || y >= h) return;
  int r = int(threadIdx.y), c = int(threadIdx.x);
  float s = vs[r][c + 2] * K5[2];
  s += (vs[r][c] + vs[r][c + 4]) * K5[0];
  s += (vs[r][c + 1] + vs[r][c + 3]) * K5[1];
  float up = s * 4.0f;
  unsigned i = unsigned(y * w + x);
  out[i] = sign > 0 ? a[i] + up : a[i] - up;
}

__device__ __forceinline__ int edgeIdx(int i, int n, int mode) {
  if (i >= 0 && i < n) return i;
  if (mode == 2 || n == 1) return i < 0 ? 0 : n - 1;
  if (mode == 0) return reflectIdx(i, n);
  int p = 2 * n - 2, m = i % p;
  if (m < 0) m += p;
  return m < n ? m : p - m;
}

__device__ void bitonic64(float* v, unsigned t) {
  for (unsigned k = 2; k <= 64; k <<= 1)
    for (unsigned j = k >> 1; j > 0; j >>= 1) {
      unsigned l = t ^ j;
      if (l > t) {
        float a = v[t], b = v[l];
        bool up = (t & k) == 0;
        if ((a > b) == up) {
          v[t] = b;
          v[l] = a;
        }
      }
      __syncthreads();
    }
}

__global__ void blockStatsK(const float* band, const float* guide, float* sigma, float* bright, BlockParams pr) {
  __shared__ float v[BLK_PER_TG][BLK_N];
  __shared__ float g[BLK_PER_TG][BLK_N];
  unsigned li = threadIdx.x, s = li / BLK_N, t = li % BLK_N;
  int b = int(blockIdx.x) * BLK_PER_TG + int(s);
  bool ok = b < pr.bw * pr.bh;
  int by = ok ? b / pr.bw : 0, bx = ok ? b % pr.bw : 0;
  int y = by * BLK + int(t) / BLK, x = bx * BLK + int(t) % BLK;
  v[s][t] = ok ? band[y * pr.w + x] : 0.0f;
  g[s][t] = ok ? guide[y * pr.w + x] : 0.0f;
  __syncthreads();
  bitonic64(v[s], t);
  float m = (v[s][31] + v[s][32]) / 2.0f;
  __syncthreads();
  v[s][t] = fabsf(v[s][t] - m);
  __syncthreads();
  bitonic64(v[s], t);
  if (t == 0 && ok) {
    float sum = 0;
    for (int i = 0; i < BLK_N; ++i) sum += g[s][i];
    sigma[b] = GK_MAD_TO_SIGMA * ((v[s][31] + v[s][32]) / 2.0f);
    bright[b] = sum / float(BLK_N);
  }
}

DP blur5(const View& x) {
  DP o = newDP(x.h, x.w);
  blur5Full<<<grid2(x.w, x.h, PX), PX, 0, stream()>>>(x.p, o.b.f(), x.d());
  return o;
}
DP down(const View& x) {
  DP o = newDP((x.h + 1) / 2, (x.w + 1) / 2);
  down5<<<grid2(o.w, o.h, PX), PX, 0, stream()>>>(x.p, o.b.f(), o.d(), x.d());
  return o;
}
DP upAdd(const View& low, const View& a, float sign) {
  DP o = newDP(a.h, a.w);
  upAddTile<<<tiles(a.w, a.h), TILE, 0, stream()>>>(low.p, a.p, o.b.f(), a.d(), low.d(), sign);
  return o;
}

// scales = 대역마다 σ 배율(guides 와 같은 크기), 비면 1
DP denoisePlaneGpu(const View& plane, const std::vector<DP>& guides, const std::vector<DP>& scales,
                   const NoiseProfile& prof, double amount, const DenoiseKnobs& k, double sharpen) {
  const int n = DN_LEVELS - 1;
  std::vector<DP> bands;
  std::vector<DP> lows; // 줄인 평면은 다음 단과 마지막 합치기에 씀
  View cur = plane;
  for (int i = 0; i < n; ++i) {
    DP low = down(cur);
    bands.push_back(upAdd(view(low), cur, -1.0f));
    lows.push_back(std::move(low));
    cur = view(lows.back());
  }
  std::vector<float> xp = host::toFloats(centers(prof.edges));
  DBuf xpB = upVec(xp);
  double scale = amount * DN_TWO_PASS_SIGMA_SCALE;
  for (int i = 0; i < n; ++i) {
    DP& b = bands[i];
    double by = host::bandBySize(k, i, n);
    std::vector<float> fp = host::toFloats(prof.sigma[i]);
    DBuf fpB = upVec(fp);
    float f = host::bandSharpen(sharpen, i, n);
    WienerParams pr{b.w, b.h, int(xp.size()), float(scale * by), f};
    DP c1 = newDP(b.h, b.w), c2 = newDP(b.h, b.w);
    const float* sc = scales.empty() ? nullptr : scales[i].b.f();
    wiener1Tile<<<tiles(b.w, b.h), TILE, 0, stream()>>>(b.b.f(), guides[i].b.f(), c1.b.f(), sc, xpB.f(), fpB.f(), pr);
    wiener2Tile<<<tiles(b.w, b.h), TILE, 0, stream()>>>(b.b.f(), c1.b.f(), guides[i].b.f(), c2.b.f(), sc, xpB.f(),
                                                        fpB.f(), pr);
    bands[i] = std::move(c2);
  }
  DP acc;
  View c = cur;
  for (int i = n - 1; i >= 0; --i) {
    DP o = upAdd(c, view(bands[i]), 1.0f);
    acc = std::move(o);
    c = view(acc);
  }
  return acc;
}

} // namespace

namespace cu {

__global__ void blur5Full(const float* x, float* out, Dims dm) {
  int px = blockIdx.x * blockDim.x + threadIdx.x, py = blockIdx.y * blockDim.y + threadIdx.y;
  if (px >= dm.w || py >= dm.h) return;
  out[py * dm.w + px] = blur5At(x, dm.h, dm.w, py, px);
}

__global__ void convTile(const float* x, float* out, const float* k, ConvParams pr) {
  __shared__ float raw[GH][GW];
  __shared__ float vs[TH][GW];
  const int w = pr.w, h = pr.h, r = pr.r, nt = TW * TH, li = tileLi();
  const int x0 = int(blockIdx.x) * TW - GR, y0 = int(blockIdx.y) * TH - GR;
  for (int q = li; q < GW * GH; q += nt) {
    int ly = q / GW, lx = q % GW;
    raw[ly][lx] = x[edgeIdx(y0 + ly, h, pr.mode) * w + edgeIdx(x0 + lx, w, pr.mode)];
  }
  __syncthreads();
  for (int q = li; q < TH * GW; q += nt) {
    int ry = q / GW, c = q % GW, cy = ry + GR;
    float t = raw[cy][c] * k[r];
    for (int j = r; j >= 1; --j) t += (raw[cy - j][c] + raw[cy + j][c]) * k[r - j];
    vs[ry][c] = t;
  }
  __syncthreads();
  int xx = int(blockIdx.x) * TW + int(threadIdx.x), yy = int(blockIdx.y) * TH + int(threadIdx.y);
  if (xx >= w || yy >= h) return;
  int ry = int(threadIdx.y), cx = int(threadIdx.x) + GR;
  float t = vs[ry][cx] * k[r];
  for (int j = r; j >= 1; --j) t += (vs[ry][cx - j] + vs[ry][cx + j]) * k[r - j];
  out[yy * w + xx] = t;
}

// 칸 통계 커널 한 번(결과는 so·bo 로)
void launchBlocks(const float* band, const float* guide, int w, int bw, int bh, float* so, float* bo) {
  int nb = bw * bh;
  if (nb == 0) return;
  BlockParams pr{w, bw, bh};
  blockStatsK<<<(nb + BLK_PER_TG - 1) / BLK_PER_TG, 64 * BLK_PER_TG, 0, stream()>>>(band, guide, so, bo, pr);
}

} // namespace cu

Image denoiseYcc(const Image& ycc, const std::vector<NoiseProfile>& profiles, const DenoiseKnobs& k) {
  VN_PROF("gpu.denoise");
  CallScope cs("denoise");
  if (!denoiseSupported(k))
    throw std::logic_error(vn::tr("GPU 다듬기: 지원 안 하는 손잡이", "GPU smoothing: unsupported setting"));
  int h = ycc[0].h, w = ycc[0].w;
  size_t bytes = ycc[0].size() * sizeof(float);
  Image out{outPlane(h, w), outPlane(h, w), outPlane(h, w)};
  DBuf in[3] = {upPlane(ycc[0]), upPlane(ycc[1]), upPlane(ycc[2])};
  auto levels = [&](View cur) { // gaussianLevels: 대역마다 흐린 것
    std::vector<DP> lv, downs;
    for (int i = 0; i < DN_LEVELS - 1; ++i) {
      lv.push_back(blur5(cur));
      if (i + 1 < DN_LEVELS - 1) {
        downs.push_back(down(cur));
        cur = view(downs.back());
      }
    }
    return lv;
  };
  std::vector<DP> guides = levels(View{in[0].f(), h, w}), scales;
  DBuf scB;
  if (k.sigmaScale) {
    scB = upPlane(*k.sigmaScale);
    scales = levels(View{scB.f(), h, w});
  }
  Dims d{w, h};
  for (int c = 0; c < 3; ++c) {
    DP r = denoisePlaneGpu(View{in[c].f(), h, w}, guides, scales, profiles[c], c == 0 ? k.lumaAmount : k.chromaAmount,
                           k, c == 0 ? k.sharpen : 0.0);
    if (c == 0 && k.grain != 0)
      mixTo<<<grid2(w, h, PX), PX, 0, stream()>>>(r.b.f(), in[0].f(), r.b.f(), d, float(k.grain));
    DBuf ob(bytes);
    mixTo<<<grid2(w, h, PX), PX, 0, stream()>>>(in[c].f(), r.b.f(), ob.f(), d, float(k.amount));
    emit(out[c], ob); // 바로 뒤 저장 코드값·미리보기(encodeFrame)가 GPU 에서 그대로 씀
  }
  finish("denoise");
  return out;
}

Image applyGain(const Image& ycc, const Color& c, double logGain, const std::vector<double>* cells, int gy, int gx,
                int fullH, int r0) {
  VN_PROF("gpu.applyGain");
  CallScope cs("applyGain");
  int h = ycc[0].h, w = ycc[0].w;
  size_t bytes = ycc[0].size() * sizeof(float);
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
  if (lc.empty()) lc.push_back(0);
  Image out{Plane(h, w, uninit), Plane(h, w, uninit), Plane(h, w, uninit)};
  DBuf in[3] = {upPlane(ycc[0]), upPlane(ycc[1]), upPlane(ycc[2])};
  DBuf o[3] = {DBuf(bytes), DBuf(bytes), DBuf(bytes)};
  DBuf lcB = upVec(lc);
  applyGainK<<<grid2(w, h, PX), PX, 0, stream()>>>(in[0].f(), in[1].f(), in[2].f(), o[0].f(), o[1].f(), o[2].f(),
                                                   lcB.f(), pr);
  for (int k = 0; k < 3; ++k) {
    downTo(out[k].v.data(), o[k], bytes);
    recordOut(out[k], o[k]);
  }
  finish("applyGain");
  return out;
}

bool separable(const Plane& x, const std::vector<double>& k, int edge, Plane& out) {
  if (!host::symmetricOdd(k, CONV_MAX_R)) return false;
  int r = int(k.size()) / 2;
  VN_PROF("gpu.separable");
  CallScope cs("separable");
  std::vector<float> kf(k.begin(), k.end());
  out = Plane(x.h, x.w, uninit);
  DBuf in = upPlane(x), ob(x.size() * sizeof(float)), kb = upVec(kf);
  ConvParams pr{x.w, x.h, r, edge};
  convTile<<<tiles(x.w, x.h), TILE, 0, stream()>>>(in.f(), ob.f(), kb.f(), pr);
  downTo(out.v.data(), ob, x.size() * sizeof(float));
  finish("separable");
  return true;
}

std::vector<Plane> buildPyramid(const Plane& x, int levels) {
  VN_PROF("gpu.buildPyramid");
  CallScope cs("buildPyramid");
  std::vector<Plane> out;
  DBuf in = upPlane(x);
  std::vector<DP> keep;
  View cur{in.f(), x.h, x.w};
  for (int i = 0; i < levels - 1; ++i) {
    DP low = down(cur);
    DP band = upAdd(view(low), cur, -1.0f);
    out.emplace_back(band.h, band.w, uninit);
    downTo(out.back().v.data(), band.b, out.back().size() * sizeof(float));
    keep.push_back(std::move(band));
    keep.push_back(std::move(low));
    cur = view(keep.back());
  }
  out.emplace_back(cur.h, cur.w, uninit);
  check(
      cudaMemcpyAsync(out.back().v.data(), cur.p, out.back().size() * sizeof(float), cudaMemcpyDeviceToHost, stream()),
      vn::tr("내리기", "download"));
  finish("buildPyramid");
  return out;
}

std::vector<Plane> gaussianLevels(const Plane& x, int levels) {
  VN_PROF("gpu.gaussianLevels");
  CallScope cs("gaussianLevels");
  std::vector<Plane> out;
  DBuf in = upPlane(x);
  std::vector<DP> keep;
  View cur{in.f(), x.h, x.w};
  for (int i = 0; i < levels - 1; ++i) {
    DP g = blur5(cur);
    out.emplace_back(g.h, g.w, uninit);
    downTo(out.back().v.data(), g.b, out.back().size() * sizeof(float));
    keep.push_back(std::move(g));
    keep.push_back(down(cur));
    cur = view(keep.back());
  }
  out.emplace_back(cur.h, cur.w, uninit);
  check(
      cudaMemcpyAsync(out.back().v.data(), cur.p, out.back().size() * sizeof(float), cudaMemcpyDeviceToHost, stream()),
      vn::tr("내리기", "download"));
  finish("gaussianLevels");
  return out;
}

void blockStats(const Plane& band, const Plane& guide, std::vector<float>& sigma, std::vector<double>& bright) {
  VN_PROF("gpu.blockStats");
  CallScope cs("blockStats");
  int bh = band.h / 8, bw = band.w / 8, nb = bh * bw;
  sigma.assign(nb, 0.f);
  bright.clear();
  if (nb == 0) return;
  std::vector<float> br(nb, 0.f);
  DBuf b = upPlane(band), g = upPlane(guide), so(nb * sizeof(float)), bo(nb * sizeof(float));
  launchBlocks(b.f(), g.f(), band.w, bw, bh, so.f(), bo.f());
  downTo(sigma.data(), so, nb * sizeof(float));
  downTo(br.data(), bo, nb * sizeof(float));
  finish("blockStats");
  bright.assign(br.begin(), br.end());
}

std::vector<std::vector<BandStats>> profileStats(const std::vector<const Plane*>& channels, const Plane& luma,
                                                 int levels) {
  VN_PROF("gpu.profileStats");
  CallScope cs("profileStats");
  std::vector<std::vector<BandStats>> res(channels.size());
  DBuf lb = upPlane(luma);
  std::vector<DP> guides, keep;
  View cur{lb.f(), luma.h, luma.w};
  for (int i = 0; i < levels - 1; ++i) {
    guides.push_back(blur5(cur));
    if (i + 1 < levels - 1) {
      keep.push_back(down(cur));
      cur = view(keep.back());
    }
  }
  std::vector<std::vector<std::vector<float>>> br(channels.size());
  std::vector<DBuf> outs;
  for (size_t c = 0; c < channels.size(); ++c) {
    const Plane& ch = *channels[c];
    outs.push_back(upPlane(ch));
    View x{outs.back().f(), ch.h, ch.w};
    res[c].resize(levels - 1);
    br[c].resize(levels - 1);
    for (int i = 0; i < levels - 1; ++i) {
      DP low = down(x);
      DP band = upAdd(view(low), x, -1.0f);
      int bh = band.h / 8, bw = band.w / 8, nb = bh * bw;
      auto& st = res[c][i];
      st.sigma.assign(std::max(nb, 1), 0.f);
      br[c][i].assign(std::max(nb, 1), 0.f);
      if (nb > 0) {
        DBuf so(nb * sizeof(float)), bo(nb * sizeof(float));
        launchBlocks(band.b.f(), guides[i].b.f(), band.w, bw, bh, so.f(), bo.f());
        downTo(st.sigma.data(), so, nb * sizeof(float));
        downTo(br[c][i].data(), bo, nb * sizeof(float));
        outs.push_back(std::move(so));
        outs.push_back(std::move(bo));
      }
      keep.push_back(std::move(band));
      keep.push_back(std::move(low));
      x = view(keep.back());
    }
  }
  finish("profileStats");
  host::trimBandStats(res, br, channels.empty() ? 0 : channels[0]->h, channels.empty() ? 0 : channels[0]->w, levels);
  return res;
}

} // namespace vn::gpu
