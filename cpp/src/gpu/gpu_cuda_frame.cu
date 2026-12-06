// CUDA 판 장 단위 처리: 저장 코드값·미리보기(encodeFrame), 별 후보(starPrep·starCandidates),
// 어두운 점 메우기(darkDip), 별 밝게(boostStars).

#include "gpu_cuda.cuh"

namespace vn::gpu {

using namespace cu;

namespace {

__global__ void subtractK(const float* a, const float* b, float* out, Dims dm) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= dm.w || y >= dm.h) return;
  unsigned i = unsigned(y) * unsigned(dm.w) + unsigned(x);
  out[i] = a[i] - b[i];
}

__global__ void starCand(const float* detail, const float* guide, unsigned char* flag, const float* xp, const float* fp,
                         Dims dm, int n, float minZ) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y, w = dm.w;
  if (x >= w || y >= dm.h) return;
  unsigned i = unsigned(y * w + x);
  if (x < 2 || y < 2 || x >= w - 2 || y >= dm.h - 2) {
    flag[i] = 0;
    return;
  }
  float d = detail[i], mx = d;
  for (int j = -1; j <= 1; ++j)
    for (int k = -1; k <= 1; ++k) mx = fmaxf(mx, detail[(y + j) * w + x + k]);
  float z = d / fmaxf(interp(guide[i], xp, fp, n), 1e-12f);
  flag[i] = (mx == d && z > minZ) ? 1 : 0;
}

// ---- 저장 코드값·미리보기 (frameout.cpp 와 같은 식) ----
__device__ __forceinline__ unsigned long long splitmixD(unsigned long long x) {
  x += 0x9e3779b97f4a7c15ull;
  x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
  x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
  return x ^ (x >> 31);
}

__global__ void quantK(const float* src, unsigned short* dst, unsigned long long n, float scale, float off, double top,
                       double dither, unsigned long long seed, unsigned long long cOff) {
  unsigned long long i = blockIdx.x * (unsigned long long)blockDim.x + threadIdx.x;
  if (i >= n) return;
  float vf = src[i] * scale + off;
  if (dither == 0) {
    dst[i] = (unsigned short)fminf(fmaxf(rintf(vf), 0.0f), float(top));
    return;
  }
  double v = vf;
  unsigned long long r = splitmixD(seed * 0x100000001b3ull + cOff + i);
  double u1 = double(r >> 40) / double(1 << 24), u2 = double((r >> 16) & 0xffffff) / double(1 << 24);
  v += dither * (u1 - u2);
  dst[i] = (unsigned short)fmin(fmax(rint(v), 0.0), top);
}

struct PrevParams {
  int h, w, oh, ow, down;
  float inv, kr, kb, kg, cr2, cb2;
};
__global__ void previewK(const float* y, const float* cb, const float* cr, unsigned char* out, const float* t,
                         const unsigned char* start, PrevParams p) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, yy = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= p.ow || yy >= p.oh) return;
  const float* ch[3] = {y, cb, cr};
  float v[3];
  for (int c = 0; c < 3; ++c) {
    float s = 0;
    for (int dy = 0; dy < p.down; ++dy) {
      const float* row = ch[c] + (size_t)(yy * p.down + dy) * p.w + (size_t)x * p.down;
      for (int dx = 0; dx < p.down; ++dx) s += row[dx];
    }
    v[c] = s * p.inv;
  }
  float r = v[0] + p.cr2 * v[2], b = v[0] + p.cb2 * v[1];
  float rgb[3] = {r, (v[0] - p.kr * r - p.kb * b) / p.kg, b};
  unsigned char* o = out + ((size_t)yy * p.ow + x) * 3;
  for (int c = 0; c < 3; ++c) {
    float q = fminf(fmaxf(rgb[c], 0.0f), 1.0f);
    int k = start[int(q * 4096.0f)];
    while (k < 255 && q >= t[k + 1]) ++k;
    o[c] = (unsigned char)k;
  }
}

} // namespace

bool encodeSupported() { return enabled(); }

bool encodeFrame(const Image& ycc, int bits, double dither, uint64_t seed, Matrix m, int down,
                 std::vector<uint16_t>& codes, std::vector<uint8_t>& prev, int& ph, int& pw) {
  if (!enabled() || bits == 8) return false;
  VN_PROF("gpu.encodeFrame");
  CallScope cs("encodeFrame");
  int h = ycc[0].h, w = ycc[0].w;
  size_t n = ycc[0].size();
  double k = std::ldexp(1.0, bits - 8), top = std::ldexp(1.0, bits) - 1;
  const double y0 = 16 * k, ys = 219 * k, c0 = 128 * k, cs2 = 224 * k; // frameout.cpp quantizeYcc 와 같음
  DBuf in[3] = {upPlane(ycc[0]), upPlane(ycc[1]), upPlane(ycc[2])};
  DBuf qb(3 * n * sizeof(uint16_t));
  for (int c = 0; c < 3; ++c) {
    float off = float(c ? c0 : y0), scale = float(c ? cs2 : ys);
    quantK<<<unsigned((n + 255) / 256), 256, 0, stream()>>>(in[c].f(), static_cast<unsigned short*>(qb.p) + c * n, n,
                                                            scale, off, top, dither, seed, (unsigned long long)c * n);
  }
  codes.resize(3 * n);
  if (down < 1) { // 미리보기 안 만듦(완성 작업)
    ph = pw = 0;
    prev.clear();
    downTo(codes.data(), qb, codes.size() * sizeof(uint16_t));
    finish("encodeFrame");
    return true;
  }
  ph = h / down, pw = w / down;
  PreviewLut lut{1.0f};
  YccToRgb1 cv(m);
  DBuf tB = upload(lut.t, sizeof(lut.t)), sB = upload(lut.start, sizeof(lut.start));
  DBuf pb(size_t(ph) * pw * 3);
  PrevParams pp{h, w, ph, pw, down, 1.0f / float(down * down), cv.kr, cv.kb, cv.kg, cv.cr2, cv.cb2};
  previewK<<<grid2(pw, ph, PX), PX, 0, stream()>>>(in[0].f(), in[1].f(), in[2].f(), static_cast<unsigned char*>(pb.p),
                                                   tB.f(), static_cast<const unsigned char*>(sB.p), pp);
  prev.resize(size_t(ph) * pw * 3);
  downTo(codes.data(), qb, codes.size() * sizeof(uint16_t));
  downTo(prev.data(), pb, prev.size());
  finish("encodeFrame");
  return true;
}

StarPrep starPrep(const Plane& luma, double scale) {
  VN_PROF("gpu.starPrep");
  CallScope cs("starPrep");
  std::vector<float> kf;
  for (double v : gaussianKernel(scale)) kf.push_back(float(v));
  if (kf.size() > 2 * CONV_MAX_R + 1)
    throw std::logic_error(vn::tr("GPU 별 찾기: 흐림 반경이 큼", "GPU star detection: blur radius too large"));
  int h = luma.h, w = luma.w;
  StarPrep sp{Plane(h, w, uninit), Plane(h, w, uninit), {}};
  int bh = h / 8, bw = w / 8, nb = bh * bw;
  std::vector<float> br(std::max(nb, 1));
  sp.blocks.sigma.assign(std::max(nb, 1), 0.f);
  size_t bytes = luma.size() * sizeof(float);
  DBuf lb = upPlane(luma), g(bytes), db(bytes), gb(bytes), kb = upVec(kf);
  DBuf so(sp.blocks.sigma.size() * sizeof(float)), bo(br.size() * sizeof(float));
  ConvParams pr{w, h, int(kf.size()) / 2, 0};
  convTile<<<tiles(w, h), TILE, 0, stream()>>>(lb.f(), g.f(), kb.f(), pr);
  Dims d{w, h};
  subtractK<<<grid2(w, h, PX), PX, 0, stream()>>>(lb.f(), g.f(), db.f(), d);
  blur5Full<<<grid2(w, h, PX), PX, 0, stream()>>>(lb.f(), gb.f(), d);
  launchBlocks(db.f(), gb.f(), w, bw, bh, so.f(), bo.f());
  downTo(sp.detail.v.data(), db, bytes);
  downTo(sp.guide.v.data(), gb, bytes);
  recordOut(sp.detail, db);
  recordOut(sp.guide, gb);
  downTo(sp.blocks.sigma.data(), so, sp.blocks.sigma.size() * sizeof(float));
  downTo(br.data(), bo, br.size() * sizeof(float));
  finish("starPrep");
  sp.blocks.sigma.resize(nb);
  sp.blocks.bright.assign(br.begin(), br.begin() + nb);
  return sp;
}

std::vector<unsigned char> starCandidates(const StarPrep& sp, const std::vector<float>& xp,
                                          const std::vector<float>& fp, double minZ) {
  VN_PROF("gpu.starCandidates");
  CallScope cs("starCandidates");
  int h = sp.detail.h, w = sp.detail.w;
  size_t n = sp.detail.size();
  std::vector<unsigned char> flag(n);
  DBuf db = upPlane(sp.detail), gb = upPlane(sp.guide), fb(n), xb = upVec(xp), fpb = upVec(fp);
  starCand<<<grid2(w, h, PX), PX, 0, stream()>>>(db.f(), gb.f(), static_cast<unsigned char*>(fb.p), xb.f(), fpb.f(),
                                                 Dims{w, h}, int(xp.size()), float(minZ));
  downTo(flag.data(), fb, n);
  finish("starCandidates");
  return flag;
}

// ---- 어두운 점 메우기 (dust.cpp darkMask, kernels.metal darkBrightK·darkDipK 와 같은 식) ----
namespace {
struct DarkP {
  int w, h;
  float k, nearK, agreeK;
};

// 5×5 가운데 값(reflect): 25칸 가운데만 내는 비교 교환망(dust.cpp makeMedianNet 과 같은 망에서 +무한 칸 비교만 뺌,
// 값은 정렬한 가운데와 같음). 번호가 고정이라 레지스터에서 돎(삽입 정렬은 메모리로 넘쳐 느림).
#define CS(a, b)                                            \
  {                                                         \
    float lo_ = fminf(v[a], v[b]), hi_ = fmaxf(v[a], v[b]); \
    v[a] = lo_;                                             \
    v[b] = hi_;                                             \
  }
__device__ float median25(const float* p, int x, int y, int w, int h) {
  int xs[5], ys[5];
  for (int d = 0; d < 5; ++d) {
    xs[d] = reflectIdx(x + d - 2, w);
    ys[d] = reflectIdx(y + d - 2, h);
  }
  float v[25];
  for (int a = 0; a < 5; ++a)
    for (int b = 0; b < 5; ++b) v[a * 5 + b] = p[size_t(ys[a]) * w + xs[b]];
  CS(0, 1);
  CS(2, 3);
  CS(4, 5);
  CS(6, 7);
  CS(8, 9);
  CS(10, 11);
  CS(12, 13);
  CS(14, 15);
  CS(16, 17);
  CS(18, 19);
  CS(20, 21);
  CS(22, 23);
  CS(0, 2);
  CS(1, 3);
  CS(4, 6);
  CS(5, 7);
  CS(8, 10);
  CS(9, 11);
  CS(12, 14);
  CS(13, 15);
  CS(16, 18);
  CS(17, 19);
  CS(20, 22);
  CS(21, 23);
  CS(1, 2);
  CS(5, 6);
  CS(9, 10);
  CS(13, 14);
  CS(17, 18);
  CS(21, 22);
  CS(0, 4);
  CS(1, 5);
  CS(2, 6);
  CS(3, 7);
  CS(8, 12);
  CS(9, 13);
  CS(10, 14);
  CS(11, 15);
  CS(16, 20);
  CS(17, 21);
  CS(18, 22);
  CS(19, 23);
  CS(2, 4);
  CS(3, 5);
  CS(10, 12);
  CS(11, 13);
  CS(18, 20);
  CS(19, 21);
  CS(1, 2);
  CS(3, 4);
  CS(5, 6);
  CS(9, 10);
  CS(11, 12);
  CS(13, 14);
  CS(17, 18);
  CS(19, 20);
  CS(21, 22);
  CS(0, 8);
  CS(1, 9);
  CS(2, 10);
  CS(3, 11);
  CS(4, 12);
  CS(5, 13);
  CS(6, 14);
  CS(7, 15);
  CS(16, 24);
  CS(4, 8);
  CS(5, 9);
  CS(6, 10);
  CS(7, 11);
  CS(20, 24);
  CS(2, 4);
  CS(3, 5);
  CS(6, 8);
  CS(7, 9);
  CS(10, 12);
  CS(11, 13);
  CS(18, 20);
  CS(19, 21);
  CS(22, 24);
  CS(1, 2);
  CS(3, 4);
  CS(5, 6);
  CS(7, 8);
  CS(9, 10);
  CS(11, 12);
  CS(13, 14);
  CS(17, 18);
  CS(19, 20);
  CS(21, 22);
  CS(23, 24);
  CS(0, 16);
  CS(1, 17);
  CS(2, 18);
  CS(3, 19);
  CS(4, 20);
  CS(5, 21);
  CS(6, 22);
  CS(7, 23);
  CS(8, 24);
  CS(8, 16);
  CS(9, 17);
  CS(10, 18);
  CS(11, 19);
  CS(12, 20);
  CS(13, 21);
  CS(6, 10);
  CS(7, 11);
  CS(12, 16);
  CS(13, 17);
  CS(10, 12);
  CS(11, 13);
  CS(11, 12);
  return v[12];
}
#undef CS

__global__ void darkBrightK(const float* y, const float* cb, const float* cr, const float* s0, const float* s1,
                            const float* s2, float* m5, float* bright, DarkP a) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, yy = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= a.w || yy >= a.h) return;
  size_t i = size_t(yy) * a.w + x;
  float m = median25(y, x, yy, a.w, a.h);
  float b = (y[i] - m) / s0[i];
  b = fmaxf(b, fabsf(cb[i] - median25(cb, x, yy, a.w, a.h)) / s1[i]);
  b = fmaxf(b, fabsf(cr[i] - median25(cr, x, yy, a.w, a.h)) / s2[i]);
  m5[i] = m;
  bright[i] = b;
}

__global__ void darkDipK(const float* y, const float* med, const float* m5, const float* s0, const float* bright,
                         float* dip, DarkP a) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, yy = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= a.w || yy >= a.h) return;
  size_t i = size_t(yy) * a.w + x;
  bool on = (y[i] - med[i]) / s0[i] < -a.k && (y[i] - m5[i]) / s0[i] < -a.k && fabsf(med[i] - m5[i]) / s0[i] < a.agreeK;
  if (on) {
    float near = -INFINITY;
    for (int dy = -4; dy <= 4; ++dy) {
      size_t r = size_t(reflectIdx(yy + dy, a.h)) * a.w;
      for (int dx = -4; dx <= 4; ++dx) near = fmaxf(near, bright[r + reflectIdx(x + dx, a.w)]);
    }
    on = near < a.nearK;
  }
  dip[i] = on ? 1.0f : 0.0f;
}
} // namespace

bool darkDip(const Image& f, const std::vector<const Image*>& nb, const Image& s, float k, float nearK, float agreeK,
             Plane& med, Mask& dip) {
  if (nb.empty() || nb.size() > 5 || !worthIt(f[0].size())) return false;
  VN_PROF("gpu.darkDip");
  CallScope cs("darkDip");
  int h = f[0].h, w = f[0].w;
  size_t n = f[0].size(), bytes = n * sizeof(float);
  std::vector<DBuf> in;
  MedPtrs mp{};
  for (size_t j = 0; j < nb.size(); ++j) {
    in.push_back(upPlane((*nb[j])[0]));
    mp.p[j] = in.back().f();
  }
  std::array<DBuf, 3> fb, sb;
  for (int c = 0; c < 3; ++c) {
    fb[c] = upPlane(f[c]);
    sb[c] = upPlane(s[c]);
  }
  DBuf md(bytes), m5(bytes), br(bytes), dp(bytes);
  medianK<<<unsigned((n + 255) / 256), 256, 0, stream()>>>(mp, int(nb.size()), md.f(), n);
  DarkP a{w, h, k, nearK, agreeK};
  darkBrightK<<<grid2(w, h, PX), PX, 0, stream()>>>(fb[0].f(), fb[1].f(), fb[2].f(), sb[0].f(), sb[1].f(), sb[2].f(),
                                                    m5.f(), br.f(), a);
  darkDipK<<<grid2(w, h, PX), PX, 0, stream()>>>(fb[0].f(), md.f(), m5.f(), sb[0].f(), br.f(), dp.f(), a);
  med = Plane(h, w, uninit);
  Plane d(h, w, uninit);
  downTo(med.v.data(), md, bytes);
  downTo(d.v.data(), dp, bytes);
  finish("darkDip");
  dip = Mask(h, w, uninit);
  for (size_t i = 0; i < n; ++i) dip.v[i] = d.v[i] != 0.f;
  return true;
}

// ---- 별 밝게 (pipeline.cpp boostStars = extras.cpp enhanceStars + stars.cpp starMask, float 판) ----
namespace {
struct LinP {
  int w, h, transfer;
  float kr, kb, kg, cr2, cb2;
};

__device__ __forceinline__ void yccToLin(float Y, float Cb, float Cr, const LinP& pr, float* lin) {
  float rgb[3];
  rgb[0] = Y + pr.cr2 * Cr;
  rgb[2] = Y + pr.cb2 * Cb;
  rgb[1] = (Y - pr.kr * rgb[0] - pr.kb * rgb[2]) / pr.kg;
  const float lr = GK_LUMA2020_R, lb = GK_LUMA2020_B, lg = 1.0f - GK_LUMA2020_R - GK_LUMA2020_B;
  if (pr.transfer == 1) {
    float s[3] = {hlgToScene(rgb[0]), hlgToScene(rgb[1]), hlgToScene(rgb[2])};
    float g = powf(fmaxf(lr * s[0] + lg * s[1] + lb * s[2], 1e-9f), GK_HLG_GAMMA_M1);
    for (int c = 0; c < 3; ++c) lin[c] = GK_HLG_PEAK_NITS * s[c] * g;
  } else {
    for (int c = 0; c < 3; ++c)
      lin[c] = pr.transfer == 0 ? pqToNits(rgb[c]) : GK_SDR_WHITE_NITS * powf(clip01(rgb[c]), GK_SDR_GAMMA);
  }
}

__device__ __forceinline__ void linToYcc(float* lin, const LinP& pr, float& Y, float& Cb, float& Cr) {
  const float lr = GK_LUMA2020_R, lb = GK_LUMA2020_B, lg = 1.0f - GK_LUMA2020_R - GK_LUMA2020_B;
  float enc[3];
  for (int c = 0; c < 3; ++c) lin[c] = fmaxf(lin[c], 0.0f);
  if (pr.transfer == 1) {
    float rel[3];
    for (int c = 0; c < 3; ++c) rel[c] = lin[c] / GK_HLG_PEAK_NITS;
    float yd = lr * rel[0] + lg * rel[1] + lb * rel[2];
    float ys = powf(fmaxf(yd, 1e-9f), 1.0f / GK_HLG_GAMMA);
    float f = ys / fmaxf(yd, 1e-9f);
    for (int c = 0; c < 3; ++c) enc[c] = sceneToHlg(rel[c] * f);
  } else {
    for (int c = 0; c < 3; ++c)
      enc[c] = pr.transfer == 0 ? nitsToPq(lin[c]) : powf(clip01(lin[c] / GK_SDR_WHITE_NITS), 1.0f / GK_SDR_GAMMA);
  }
  Y = pr.kr * enc[0] + pr.kg * enc[1] + pr.kb * enc[2];
  Cb = (enc[2] - Y) / pr.cb2;
  Cr = (enc[0] - Y) / pr.cr2;
}

__global__ void linMeanK(const float* i0, const float* i1, const float* i2, float* L, LinP pr) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= pr.w || y >= pr.h) return;
  unsigned i = unsigned(y) * unsigned(pr.w) + unsigned(x);
  float lin[3];
  yccToLin(i0[i], i1[i], i2[i], pr, lin);
  L[i] = (lin[0] + lin[1] + lin[2]) / 3.0f;
}

// 상자 평균 한 방향(nearest). axis 0 = 세로, 1 = 가로
__global__ void boxK(const float* x, float* out, Dims dm, int r, int axis) {
  int xx = blockIdx.x * blockDim.x + threadIdx.x, yy = blockIdx.y * blockDim.y + threadIdx.y;
  if (xx >= dm.w || yy >= dm.h) return;
  float s = 0;
  if (axis == 1) {
    const float* row = x + size_t(yy) * dm.w;
    for (int j = -r; j <= r; ++j) s += row[min(max(xx + j, 0), dm.w - 1)];
  } else {
    for (int j = -r; j <= r; ++j) s += x[size_t(min(max(yy + j, 0), dm.h - 1)) * dm.w + xx];
  }
  out[size_t(yy) * dm.w + xx] = s / float(2 * r + 1);
}

// 별 바탕 = max(상자 평균 m, 여덟 방향 둘레 평균 중 가장 밝은 것). tab = extras.cpp ringTable
__global__ void ringMaxK(const float* L, const float* m, float* out, Dims dm, const float* tab) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= dm.w || y >= dm.h) return;
  float best = m[size_t(y) * dm.w + x];
  for (int o = 0; o < 8; ++o) {
    int k0 = int(tab[o]), k1 = int(tab[o + 1]);
    float s = 0;
    for (int k = k0; k < k1; ++k)
      s += L[size_t(min(max(y + int(tab[9 + 2 * k]), 0), dm.h - 1)) * dm.w +
             min(max(x + int(tab[10 + 2 * k]), 0), dm.w - 1)];
    best = max(best, s / float(k1 - k0));
  }
  out[size_t(y) * dm.w + x] = best;
}

// 별 핵: 3×3 최대(reflect) 자리 && z > zt 면 clamp((z − zt)/zt + 0.5)
__global__ void starCoreK(const float* detail, const float* guide, float* core, const float* xp, const float* fp,
                          Dims dm, int n, float zt) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y, w = dm.w;
  if (x >= w || y >= dm.h) return;
  unsigned i = unsigned(y * w + x);
  float d = detail[i], mx = d;
  for (int j = -1; j <= 1; ++j)
    for (int k = -1; k <= 1; ++k) mx = fmaxf(mx, detail[reflectIdx(y + j, dm.h) * w + reflectIdx(x + k, w)]);
  float z = d / fmaxf(interp(guide[i], xp, fp, n), 1e-12f);
  core[i] = (mx == d && z > zt) ? fminf(fmaxf((z - zt) / zt + 0.5f, 0.0f), 1.0f) : 0.0f;
}

__global__ void max3K(const float* x, float* out, Dims dm) {
  int xx = blockIdx.x * blockDim.x + threadIdx.x, yy = blockIdx.y * blockDim.y + threadIdx.y, w = dm.w;
  if (xx >= w || yy >= dm.h) return;
  float m = x[yy * w + xx];
  for (int j = -1; j <= 1; ++j)
    for (int k = -1; k <= 1; ++k) m = fmaxf(m, x[reflectIdx(yy + j, dm.h) * w + reflectIdx(xx + k, w)]);
  out[yy * w + xx] = m;
}

struct BoostP {
  LinP c;
  float s1, th, maskGain;
  int hasSky;
};

__global__ void boostK(const float* i0, const float* i1, const float* i2, const float* L, const float* m,
                       const float* spread, const float* sky, float* o0, float* o1, float* o2, BoostP pr) {
  int x = blockIdx.x * blockDim.x + threadIdx.x, y = blockIdx.y * blockDim.y + threadIdx.y;
  if (x >= pr.c.w || y >= pr.c.h) return;
  unsigned i = unsigned(y) * unsigned(pr.c.w) + unsigned(x);
  float ratio = L[i] / fmaxf(m[i], 1e-9f);
  float g = ratio >= pr.th ? 1 + pr.s1 * (ratio - pr.th) / ratio : 1.0f;
  float wt = fminf(fmaxf(spread[i] * pr.maskGain, 0.0f), 1.0f);
  if (pr.hasSky) wt *= sky[i];
  g = 1 + (g - 1) * wt;
  float lin[3];
  yccToLin(i0[i], i1[i], i2[i], pr.c, lin);
  for (int c = 0; c < 3; ++c) lin[c] *= g;
  linToYcc(lin, pr.c, o0[i], o1[i], o2[i]);
}
} // namespace

namespace {

// 밝게 할 몫 재료: 선형 평균 L, 바탕 m = max(상자 평균, 여덟 방향 둘레). tmp 는 중간 그릇(끝에 m 과 맞바꿈).
void boostBase(const DBuf (&in)[3], const LinP& lp, Dims d, DBuf& L, DBuf& m, DBuf& tmp) {
  int w = d.w, h = d.h;
  linMeanK<<<grid2(w, h, PX), PX, 0, stream()>>>(in[0].f(), in[1].f(), in[2].f(), L.f(), lp);
  int r = std::max(2, int(SL_RADIUS_PER_WIDTH * w));
  boxK<<<grid2(w, h, PX), PX, 0, stream()>>>(L.f(), tmp.f(), d, r, 0);
  boxK<<<grid2(w, h, PX), PX, 0, stream()>>>(tmp.f(), m.f(), d, r, 1);
  DBuf ring = upVec(ringTable(ringRadius(w)));
  ringMaxK<<<grid2(w, h, PX), PX, 0, stream()>>>(L.f(), m.f(), tmp.f(), d, ring.f());
  std::swap(m, tmp);
}

} // namespace

bool boostStars(const Image& ycc, const Color& c, double strength, const Plane* sky, Image& out) {
  VN_PROF("gpu.boostStars");
  CallScope cs("boostStars");
  int h = ycc[0].h, w = ycc[0].w;
  size_t n = ycc[0].size(), bytes = n * sizeof(float);
  YccToRgb1 mx(c.matrix); // 행렬 상수(color.cpp 와 같은 float 값)
  LinP lp{w, h, host::transferCode(c.transfer), mx.kr, mx.kb, mx.kg, mx.cr2, mx.cb2};
  Dims d{w, h};
  DBuf in[3] = {upPlane(ycc[0]), upPlane(ycc[1]), upPlane(ycc[2])};
  // 별 지도 재료: 결 = luma − gaussian(luma, 1.5), 안내 = blur5(luma), 결의 8×8 칸 통계
  std::vector<float> kf;
  for (double v : gaussianKernel(STAR_SCALE)) kf.push_back(float(v));
  DBuf gk = upVec(kf), det(bytes), guide(bytes), tmp(bytes);
  convTile<<<tiles(w, h), TILE, 0, stream()>>>(in[0].f(), tmp.f(), gk.f(), ConvParams{w, h, int(kf.size()) / 2, 0});
  subtractK<<<grid2(w, h, PX), PX, 0, stream()>>>(in[0].f(), tmp.f(), det.f(), d);
  blur5Full<<<grid2(w, h, PX), PX, 0, stream()>>>(in[0].f(), guide.f(), d);
  int bh = h / 8, bw = w / 8, nb = bh * bw;
  std::vector<float> sig(std::max(nb, 1)), br(std::max(nb, 1));
  DBuf so(sig.size() * sizeof(float)), bo(br.size() * sizeof(float));
  launchBlocks(det.f(), guide.f(), w, bw, bh, so.f(), bo.f());
  DBuf L(bytes), m(bytes);
  boostBase(in, lp, d, L, m, tmp);
  Plane gh(h, w, uninit);
  downTo(gh.v.data(), guide, bytes);
  downTo(sig.data(), so, sig.size() * sizeof(float));
  downTo(br.data(), bo, br.size() * sizeof(float));
  finish("boostStars.prep");
  sig.resize(nb);
  std::vector<double> brd(br.begin(), br.begin() + nb);
  auto [xp, fp] = host::starTables(gh, sig, brd);
  DBuf xb = upVec(xp), fb = upVec(fp);
  starCoreK<<<grid2(w, h, PX), PX, 0, stream()>>>(det.f(), guide.f(), tmp.f(), xb.f(), fb.f(), d, int(xp.size()),
                                                  float(STAR_Z));
  max3K<<<grid2(w, h, PX), PX, 0, stream()>>>(tmp.f(), det.f(), d);
  std::vector<float> k1 = host::starMaskTaps();
  DBuf k1b = upVec(k1);
  convTile<<<tiles(w, h), TILE, 0, stream()>>>(det.f(), tmp.f(), k1b.f(), ConvParams{w, h, int(k1.size()) / 2, 0});
  DBuf skyb = sky ? upPlane(*sky) : DBuf(4);
  BoostP bp{lp, float(strength - 1), float(SL_THRESHOLD), float(STAR_MASK_GAIN), sky ? 1 : 0};
  out = Image{outPlane(h, w), outPlane(h, w), outPlane(h, w)};
  DBuf o[3] = {DBuf(bytes), DBuf(bytes), DBuf(bytes)};
  boostK<<<grid2(w, h, PX), PX, 0, stream()>>>(in[0].f(), in[1].f(), in[2].f(), L.f(), m.f(), tmp.f(), skyb.f(),
                                               o[0].f(), o[1].f(), o[2].f(), bp);
  for (int k = 0; k < 3; ++k) emit(out[k], o[k]);
  finish("boostStars");
  return true;
}

} // namespace vn::gpu
