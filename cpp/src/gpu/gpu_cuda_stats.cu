// CUDA 판 순위·통계: 순위 고르기(rankSelect), 배경 안내(backgroundGuide), 노이즈 σ(noiseSigma).
// 다른 파일도 띄우는 medianK 가 여기 있음.

#include "gpu_cuda.cuh"

namespace vn::gpu {

using namespace cu;

namespace {

// ---- 순위 고르기 (stats.cpp nth_element 와 같은 값) ----
__device__ __forceinline__ unsigned sortKeyF(float f) {
  if (f == 0) f = 0; // −0 과 +0 을 같은 키로(stats.cpp sortKey 와 같게)
  unsigned u = __float_as_uint(f);
  return (u & 0x80000000u) ? ~u : (u | 0x80000000u);
}

constexpr int RANK_MAX_PLANES = 16; // 겹칠 장 최대 15 → 이웃 14
struct RankArgs {
  const float* pl[RANK_MAX_PLANES];
  const unsigned char* bins;
  int kind, w, groupsPerPlane, tf;
  unsigned long long step, perPlane, hw, count;
  const float* centers;
  const int* qStart; // 무리마다 첫 질문 번호(무리 수 + 1 개)
  const unsigned* prefix;
  unsigned maskAbove;
  int shift, nb;
  unsigned* hist; // [질문][2048]
};

__global__ void rankHist(RankArgs a) {
  unsigned long long s = blockIdx.x * (unsigned long long)blockDim.x + threadIdx.x;
  if (s >= a.count) return;
  float v;
  int g;
  if (a.kind == 0) {
    unsigned long long k = s / a.perPlane, t = s % a.perPlane;
    unsigned long long px = (t / a.w) * a.step * a.w + t % a.w;
    v = a.pl[k][px];
    g = int(k) * a.groupsPerPlane + a.bins[t];
  } else if (a.kind == 2) { // 움직임 없는 곳의 sy: pl[0] = sy, pl[1] = dy0
    v = a.pl[0][s];
    if (!(fabsf(a.pl[1][s]) < GK_STILL_K * v)) return;
    g = 0;
  } else {
    unsigned long long k = s * a.step, f = k / a.hw;
    v = a.pl[f][k % a.hw];
    g = a.bins[s];
  }
  if (a.tf == 1)
    v = fabsf(v);
  else if (a.tf == 2)
    v = fabsf(v - a.centers[g]);
  unsigned key = sortKeyF(v);
  for (int q = a.qStart[g]; q < a.qStart[g + 1]; ++q)
    if ((key & a.maskAbove) == a.prefix[q]) atomicAdd(&a.hist[q * 2048 + ((key >> a.shift) & unsigned(a.nb - 1))], 1u);
}

__global__ void interpK(const float* g, float* out, const float* xp, const float* fp, int n, unsigned long long count,
                        float mul) {
  unsigned long long i = blockIdx.x * (unsigned long long)blockDim.x + threadIdx.x;
  if (i >= count) return;
  float v = interp(g[i], xp, fp, n);
  out[i] = mul != 1.0f ? v * mul : v;
}

// 움직임 없는 곳 개수·색 차이 합(블록마다 부분 합 → 본체가 double 로 더함). mu 를 주면 (dc − mu)² 합.
__global__ void stillSums(const float* sy, const float* dy0, const float* dc1, const float* dc2,
                          unsigned long long count, int second, float mu1, float mu2, float* part) {
  __shared__ float s1[256], s2[256];
  __shared__ unsigned cn[256];
  unsigned long long i = blockIdx.x * (unsigned long long)blockDim.x + threadIdx.x;
  float a = 0, b = 0;
  unsigned c = 0;
  if (i < count && fabsf(dy0[i]) < GK_STILL_K * sy[i]) {
    c = 1;
    if (second) {
      a = (dc1[i] - mu1) * (dc1[i] - mu1);
      b = (dc2[i] - mu2) * (dc2[i] - mu2);
    } else {
      a = dc1[i];
      b = dc2[i];
    }
  }
  s1[threadIdx.x] = a, s2[threadIdx.x] = b, cn[threadIdx.x] = c;
  __syncthreads();
  for (unsigned st = 128; st > 0; st >>= 1) {
    if (threadIdx.x < st) {
      s1[threadIdx.x] += s1[threadIdx.x + st];
      s2[threadIdx.x] += s2[threadIdx.x + st];
      cn[threadIdx.x] += cn[threadIdx.x + st];
    }
    __syncthreads();
  }
  if (threadIdx.x == 0) {
    part[blockIdx.x * 3] = s1[0];
    part[blockIdx.x * 3 + 1] = s2[0];
    part[blockIdx.x * 3 + 2] = float(cn[0]);
  }
}

// psig = cappedWith((sy, sy·r1, sy·r2), cap)
__global__ void psigK(const float* sy, const float* cap, float* o0, float* o1, float* o2, unsigned long long count,
                      float sd1, float sd2, float base, float floorV) {
  unsigned long long i = blockIdx.x * (unsigned long long)blockDim.x + threadIdx.x;
  if (i >= count) return;
  float v = sy[i];
  float m[3] = {v, v * sd1 / base, v * sd2 / base};
  float scale = fminf(1.0f, cap[i] / fmaxf(m[0], floorV));
  o0[i] = fmaxf(m[0] * scale, floorV);
  o1[i] = fmaxf(m[1] * scale, floorV);
  o2[i] = fmaxf(m[2] * scale, floorV);
}

} // namespace

namespace cu {

__global__ void medianK(MedPtrs m, int n, float* out, unsigned long long count) {
  unsigned long long i = blockIdx.x * (unsigned long long)blockDim.x + threadIdx.x;
  if (i >= count) return;
  if (n == 5) {
    float a = m.p[0][i], b = m.p[1][i], c = m.p[2][i], d = m.p[3][i], e = m.p[4][i];
    float f = fmaxf(fminf(a, b), fminf(c, d)), g = fminf(fmaxf(a, b), fmaxf(c, d));
    float lo = fminf(f, g), hi = fmaxf(f, g);
    out[i] = fmaxf(lo, fminf(e, hi));
    return;
  }
  float v[5];
  for (int k = 0; k < n; ++k) v[k] = m.p[k][i];
  for (int k = 1; k < n; ++k) {
    float x = v[k];
    int j = k - 1;
    for (; j >= 0 && v[j] > x; --j) v[j + 1] = v[j];
    v[j + 1] = x;
  }
  out[i] = n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0f;
}

} // namespace cu

namespace {
// 순위 고르기 본체: a 의 표본·값 바꾸기는 채워 둔 것. qStart = 무리별 질문 시작, rank = 질문(무리 순)마다 순위.
std::vector<float> rankCore(RankArgs a, const std::vector<int>& qStart, std::vector<size_t> rank,
                            const std::vector<float>& centers) {
  size_t nq = rank.size();
  std::vector<uint32_t> prefix(nq, 0u);
  DBuf qsB = upload(qStart.data(), qStart.size() * sizeof(int));
  std::vector<float> cen = centers.empty() ? std::vector<float>{0.f} : centers;
  DBuf cenB = upload(cen.data(), cen.size() * sizeof(float));
  DBuf preB(nq * sizeof(unsigned));
  const int NB = host::RANK_NB;
  DBuf histB(nq * NB * sizeof(unsigned));
  std::vector<uint32_t> hist(nq * NB);
  a.centers = cenB.f();
  a.qStart = static_cast<const int*>(qsB.p);
  a.prefix = static_cast<const unsigned*>(preB.p);
  a.hist = static_cast<unsigned*>(histB.p);
  unsigned maskAbove = 0;
  for (int pass = 0; pass < host::RANK_PASSES; ++pass) {
    int nb = 1 << host::RANK_WIDTHS[pass];
    check(cudaMemcpyAsync(preB.p, prefix.data(), nq * sizeof(unsigned), cudaMemcpyHostToDevice, stream()),
          vn::tr("올리기", "upload"));
    check(cudaMemsetAsync(histB.p, 0, nq * NB * sizeof(unsigned), stream()), vn::tr("지우기", "clear"));
    a.maskAbove = maskAbove, a.shift = host::RANK_SHIFTS[pass], a.nb = nb;
    rankHist<<<unsigned((a.count + 255) / 256), 256, 0, stream()>>>(a);
    downTo(hist.data(), histB, nq * NB * sizeof(unsigned));
    finish("rankSelect");
    host::narrowRanks(hist.data(), pass, rank, prefix);
    maskAbove |= unsigned(nb - 1) << host::RANK_SHIFTS[pass];
  }
  return host::keysToFloats(prefix);
}
} // namespace

bool rankSelectSupported() { return enabled(); }

std::vector<float> rankSelect(const std::vector<const Plane*>& planes, const SampleSpec& sp,
                              const std::vector<uint8_t>& bins, const std::vector<std::pair<int, size_t>>& queries,
                              int tf, const std::vector<float>& centers) {
  VN_PROF("gpu.rankSelect");
  CallScope cs("rankSelect");
  if (planes.empty() || planes.size() > size_t(RANK_MAX_PLANES))
    throw std::logic_error(vn::tr("GPU 순위 고르기: 평면 1~16장", "GPU rank select: 1 to 16 planes"));
  size_t nq = queries.size();
  std::vector<float> out(nq);
  if (nq == 0) return out;
  // 무리별 질문 묶기(질문 순서는 무리 순으로 정렬해 두고 원래 자리로 되돌림)
  host::RankPlan plan = host::planQueries(sp, planes.size(), queries, centers);
  std::vector<DBuf> pl;
  RankArgs a{};
  for (size_t k = 0; k < planes.size(); ++k) {
    pl.push_back(upPlane(*planes[k]));
    a.pl[k] = pl.back().f();
  }
  DBuf binB = upload(bins.data(), bins.size());
  a.bins = static_cast<const unsigned char*>(binB.p);
  a.kind = sp.kind, a.w = sp.w, a.groupsPerPlane = sp.groupsPerPlane, a.tf = tf;
  a.step = sp.step, a.perPlane = sp.perPlane, a.hw = sp.hw, a.count = sp.count;
  std::vector<float> got = rankCore(a, plan.qStart, plan.rank, centers);
  for (size_t j = 0; j < nq; ++j) out[plan.order[j]] = got[j];
  return out;
}

Plane backgroundGuide(const Image& ref, const std::vector<const Image*>& others) {
  VN_PROF("gpu.backgroundGuide");
  CallScope cs("backgroundGuide");
  int h = ref[0].h, w = ref[0].w;
  size_t n = ref[0].size(), bytes = n * sizeof(float), m = std::min<size_t>(4, others.size());
  std::vector<DBuf> in;
  MedPtrs mp{};
  in.push_back(upPlane(ref[0]));
  mp.p[0] = in.back().f();
  for (size_t k = 0; k < m; ++k) {
    in.push_back(upPlane((*others[k])[0]));
    mp.p[k + 1] = in.back().f();
  }
  DBuf med(bytes), out(bytes);
  medianK<<<unsigned((n + 255) / 256), 256, 0, stream()>>>(mp, int(m + 1), med.f(), n);
  DBuf k5B = upVec(host::BLUR5_TAPS);
  convTile<<<tiles(w, h), TILE, 0, stream()>>>(med.f(), out.f(), k5B.f(), ConvParams{w, h, 2, 0});
  Plane g(h, w, uninit);
  downTo(g.v.data(), out, bytes);
  recordOut(g, out);
  finish("backgroundGuide");
  return g;
}

Image noiseSigma(const Plane& guide, const Plane& dy0, const std::array<Plane, 2>& dcs, const Plane& luma,
                 const std::vector<float>& xs, const std::vector<float>& syT, const std::vector<float>& capXs,
                 const std::vector<float>& capSig, float capMul, float floorV) {
  VN_PROF("gpu.noiseSigma");
  CallScope cs("noiseSigma");
  int h = guide.h, w = guide.w;
  size_t n = guide.size(), bytes = n * sizeof(float);
  unsigned blocks = unsigned((n + 255) / 256);
  DBuf g = upPlane(guide), d0 = upPlane(dy0), c1 = upPlane(dcs[0]), c2 = upPlane(dcs[1]), lu = upPlane(luma);
  DBuf xsB = upVec(xs), syB = upVec(syT), cxB = upVec(capXs), csB = upVec(capSig);
  DBuf sy(bytes);
  interpK<<<blocks, 256, 0, stream()>>>(g.f(), sy.f(), xsB.f(), syB.f(), int(xs.size()), n, 1.0f);
  // 움직임 없는 곳: 개수·색 차이 평균 → 퍼짐
  DBuf part(size_t(blocks) * 3 * sizeof(float));
  std::vector<float> ph(size_t(blocks) * 3);
  auto sums = [&](int second, float mu1, float mu2, double& a, double& b, double& m) {
    stillSums<<<blocks, 256, 0, stream()>>>(sy.f(), d0.f(), c1.f(), c2.f(), n, second, mu1, mu2, part.f());
    downTo(ph.data(), part, ph.size() * sizeof(float));
    finish("noiseSigma");
    a = b = m = 0;
    for (unsigned k = 0; k < blocks; ++k) a += ph[k * 3], b += ph[k * 3 + 1], m += ph[k * 3 + 2];
  };
  double s1, s2, m, v1, v2, m2;
  sums(0, 0, 0, s1, s2, m);
  double mu1 = s1 / m, mu2 = s2 / m;
  sums(1, float(mu1), float(mu2), v1, v2, m2);
  // 움직임 없는 곳이 없으면(이웃이 전부 같은 장) CPU 판(stack_similar.cpp similarPrepare)처럼 색 비 0·가운데 값 0 →
  // 바닥
  float sd1 = host::spread(v1, m), sd2 = host::spread(v2, m);
  // 움직임 없는 곳 sy 의 가운데 값(정확한 순위)
  size_t still = size_t(m);
  float base = 0;
  if (still > 0) {
    RankArgs a{};
    a.pl[0] = sy.f(), a.pl[1] = d0.f();
    a.kind = 2, a.count = n;
    std::vector<size_t> r = host::medianRanks(still);
    base = host::medianOf(rankCore(a, {0, int(r.size())}, r, {}));
  }
  base = float(std::max(double(base), double(floorV)));
  // 상한 = 표 보간(blur5(luma)) × capMul
  DBuf lb(bytes), cap(bytes);
  DBuf k5B = upVec(host::BLUR5_TAPS);
  convTile<<<tiles(w, h), TILE, 0, stream()>>>(lu.f(), lb.f(), k5B.f(), ConvParams{w, h, 2, 0});
  interpK<<<blocks, 256, 0, stream()>>>(lb.f(), cap.f(), cxB.f(), csB.f(), int(capXs.size()), n, capMul);
  Image out{outPlane(h, w), outPlane(h, w), outPlane(h, w)};
  DBuf o[3] = {DBuf(bytes), DBuf(bytes), DBuf(bytes)};
  psigK<<<blocks, 256, 0, stream()>>>(sy.f(), cap.f(), o[0].f(), o[1].f(), o[2].f(), n, sd1, sd2, base, floorV);
  for (int c = 0; c < 3; ++c) emit(out[c], o[c]);
  finish("noiseSigma");
  return out;
}

} // namespace vn::gpu
