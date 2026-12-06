// kernels.metal 뒤에 차례대로 이어 붙는 셰이더(CMake 가 합침 — 앞 파일의 상수·함수를 씀): 흐림·칸 통계·별 후보·순위
// 통계.
// ---- 일반 흐림(filters.cpp gaussian·blur5) 타일 판: 대칭 홀수 가중, 반경 ≤ GR, 경계 규칙 ----
static inline int edgeIdx(int i, int n, int mode) { // 0 reflect, 1 mirror, 2 nearest
  if (i >= 0 && i < n) return i;
  if (mode == 2 || n == 1) return i < 0 ? 0 : n - 1;
  if (mode == 0) return reflectIdx(i, n);
  int p = 2 * n - 2, m = i % p;
  if (m < 0) m += p;
  return m < n ? m : p - m;
}

// 세로 먼저, 가로 다음(CPU 판 순서). 더하기 = 가운데 + 먼 짝부터.
kernel void convTile(device const float* x [[buffer(0)]], device float* out [[buffer(1)]],
                     constant float* k [[buffer(2)]], constant ConvParams& pr [[buffer(3)]],
                     uint2 gid [[threadgroup_position_in_grid]], uint2 lid [[thread_position_in_threadgroup]],
                     uint li [[thread_index_in_threadgroup]]) {
  threadgroup float raw[GH][GW];
  threadgroup float vs[TH][GW];
  const int w = pr.w, h = pr.h, r = pr.r, nt = TW * TH;
  const int x0 = int(gid.x) * TW - GR, y0 = int(gid.y) * TH - GR;
  for (int q = int(li); q < GW * GH; q += nt) {
    int ly = q / GW, lx = q % GW;
    raw[ly][lx] = x[edgeIdx(y0 + ly, h, pr.mode) * w + edgeIdx(x0 + lx, w, pr.mode)];
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);
  for (int q = int(li); q < TH * GW; q += nt) {
    int ry = q / GW, c = q % GW, cy = ry + GR;
    float t = raw[cy][c] * k[r];
    for (int j = r; j >= 1; --j) t += (raw[cy - j][c] + raw[cy + j][c]) * k[r - j];
    vs[ry][c] = t;
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);
  int xx = int(gid.x) * TW + int(lid.x), yy = int(gid.y) * TH + int(lid.y);
  if (xx >= w || yy >= h) return;
  int ry = int(lid.y), cx = int(lid.x) + GR;
  float t = vs[ry][cx] * k[r];
  for (int j = r; j >= 1; --j) t += (vs[ry][cx - j] + vs[ry][cx + j]) * k[r - j];
  out[yy * w + xx] = t;
}

// ---- 8×8 칸 가운데 값·MAD (noise_profile.cpp blockStats): 묶음 하나 = 칸 4개(스레드 64개씩) ----
constant int BLK = 8, BLK_N = 64, BLK_PER_TG = 4;

static inline void bitonic64(threadgroup float* v, uint t) { // t = 칸 안 스레드 번호 0..63, v = 그 칸 64개
  for (uint k = 2; k <= 64; k <<= 1)
    for (uint j = k >> 1; j > 0; j >>= 1) {
      uint l = t ^ j;
      if (l > t) {
        float a = v[t], b = v[l];
        bool up = (t & k) == 0;
        if ((a > b) == up) {
          v[t] = b;
          v[l] = a;
        }
      }
      threadgroup_barrier(mem_flags::mem_threadgroup);
    }
}

kernel void blockStats(device const float* band [[buffer(0)]], device const float* guide [[buffer(1)]],
                       device float* sigma [[buffer(2)]], device float* bright [[buffer(3)]],
                       constant BlockParams& pr [[buffer(4)]], uint gid [[threadgroup_position_in_grid]],
                       uint li [[thread_index_in_threadgroup]]) {
  threadgroup float v[BLK_PER_TG][BLK_N];
  threadgroup float g[BLK_PER_TG][BLK_N];
  uint s = li / BLK_N, t = li % BLK_N;
  int b = int(gid) * BLK_PER_TG + int(s);
  bool ok = b < pr.bw * pr.bh;
  int by = ok ? b / pr.bw : 0, bx = ok ? b % pr.bw : 0;
  int y = by * BLK + int(t) / BLK, x = bx * BLK + int(t) % BLK;
  v[s][t] = ok ? band[y * pr.w + x] : 0.0f;
  g[s][t] = ok ? guide[y * pr.w + x] : 0.0f;
  threadgroup_barrier(mem_flags::mem_threadgroup);
  bitonic64(v[s], t);
  float m = (v[s][31] + v[s][32]) / 2.0f;
  threadgroup_barrier(mem_flags::mem_threadgroup);
  v[s][t] = fabs(v[s][t] - m);
  threadgroup_barrier(mem_flags::mem_threadgroup);
  bitonic64(v[s], t);
  if (t == 0 && ok) {
    float sum = 0;
    for (int i = 0; i < BLK_N; ++i) sum += g[s][i];
    sigma[b] = GK_MAD_TO_SIGMA * ((v[s][31] + v[s][32]) / 2.0f);
    bright[b] = sum / float(BLK_N);
  }
}

// ---- 별 찾기 (stars.cpp starPoints) ----
// out = a − b
kernel void subtract(device const float* a [[buffer(0)]], device const float* b [[buffer(1)]],
                     device float* out [[buffer(2)]], constant Dims& dm [[buffer(3)]],
                     uint2 p [[thread_position_in_grid]]) {
  if (int(p.x) >= dm.w || int(p.y) >= dm.h) return;
  uint i = p.y * uint(dm.w) + p.x;
  out[i] = a[i] - b[i];
}

// 후보 = 3×3 안 최대이고 z = 결 / 노이즈(밝기 표) > minZ (가장자리 2 칸은 뺌)
kernel void starCand(device const float* detail [[buffer(0)]], device const float* guide [[buffer(1)]],
                     device uchar* flag [[buffer(2)]], constant float* xp [[buffer(3)]],
                     constant float* fp [[buffer(4)]], constant Dims& dm [[buffer(5)]], constant int& n [[buffer(6)]],
                     constant float& minZ [[buffer(7)]], uint2 p [[thread_position_in_grid]]) {
  int x = int(p.x), y = int(p.y), w = dm.w;
  if (x >= w || y >= dm.h) return;
  uint i = uint(y * w + x);
  if (x < 2 || y < 2 || x >= w - 2 || y >= dm.h - 2) {
    flag[i] = 0;
    return;
  }
  float d = detail[i], mx = d;
  for (int j = -1; j <= 1; ++j)
    for (int k = -1; k <= 1; ++k) mx = max(mx, detail[(y + j) * w + x + k]);
  float z = d / max(interp(guide[i], xp, fp, n), 1e-12f);
  flag[i] = (mx == d && z > minZ) ? 1 : 0;
}

// ---- (다) 통계 GPU: 순위 고르기(stats.cpp nth_element 와 같은 값)·노이즈 지도·기준 밝기 — gpu_cuda.cu 와 같은 식 ----
static inline uint sortKeyF(float f) {
  if (f == 0) f = 0;
  uint u = as_type<uint>(f);
  return (u & 0x80000000u) ? ~u : (u | 0x80000000u);
}

kernel void rankHist(device const float* p0 [[buffer(0)]], device const float* p1 [[buffer(1)]],
                     device const float* p2 [[buffer(2)]], device const float* p3 [[buffer(3)]],
                     device const float* p4 [[buffer(4)]], device const float* p5 [[buffer(5)]],
                     device const float* p6 [[buffer(6)]], device const float* p7 [[buffer(7)]],
                     device const float* p8 [[buffer(8)]], device const float* p9 [[buffer(9)]],
                     device const float* p10 [[buffer(10)]], device const float* p11 [[buffer(11)]],
                     device const float* p12 [[buffer(12)]], device const float* p13 [[buffer(13)]],
                     device const float* p14 [[buffer(14)]], device const float* p15 [[buffer(15)]],
                     device const uchar* bins [[buffer(16)]], device const float* centers [[buffer(17)]],
                     device const int* qStart [[buffer(18)]], device const uint* prefix [[buffer(19)]],
                     device atomic_uint* hist [[buffer(20)]], constant RankP& a [[buffer(21)]],
                     uint2 gp [[thread_position_in_grid]], uint2 gs [[threads_per_grid]]) {
  ulong s = ulong(gp.y) * ulong(gs.x) + ulong(gp.x);
  if (s >= a.count) return;
  device const float* pl[16] = {p0, p1, p2, p3, p4, p5, p6, p7, p8, p9, p10, p11, p12, p13, p14, p15};
  float v;
  int g;
  if (a.kind == 0) {
    ulong k = s / a.perPlane, t = s % a.perPlane;
    ulong px = (t / ulong(a.w)) * a.step * ulong(a.w) + t % ulong(a.w);
    v = pl[k][px];
    g = int(k) * a.groupsPerPlane + int(bins[t]);
  } else if (a.kind == 2) {
    v = p0[s];
    if (!(fabs(p1[s]) < GK_STILL_K * v)) return;
    g = 0;
  } else {
    ulong k = s * a.step, f = k / a.hw;
    v = pl[f][k % a.hw];
    g = int(bins[s]);
  }
  if (a.tf == 1)
    v = fabs(v);
  else if (a.tf == 2)
    v = fabs(v - centers[g]);
  uint key = sortKeyF(v);
  for (int q = qStart[g]; q < qStart[g + 1]; ++q)
    if ((key & a.maskAbove) == prefix[q])
      atomic_fetch_add_explicit(&hist[uint(q) * 2048u + ((key >> uint(a.shift)) & uint(a.nb - 1))], 1u,
                                memory_order_relaxed);
}

kernel void interpK(device const float* g [[buffer(0)]], device float* out [[buffer(1)]],
                    constant float* xp [[buffer(2)]], constant float* fp [[buffer(3)]],
                    constant Interp1& a [[buffer(4)]], uint2 gp [[thread_position_in_grid]],
                    uint2 gs [[threads_per_grid]]) {
  uint i = gp.y * gs.x + gp.x;
  if (i >= a.count) return;
  float v = interp(g[i], xp, fp, a.n);
  out[i] = a.mul != 1.0f ? v * a.mul : v;
}

// 묶음(256 스레드)마다 부분 합: 움직임 없는 곳 개수·색 차이 합(second 면 (dc − mu)² 합)
kernel void stillSums(device const float* sy [[buffer(0)]], device const float* dy0 [[buffer(1)]],
                      device const float* dc1 [[buffer(2)]], device const float* dc2 [[buffer(3)]],
                      device float* part [[buffer(4)]], constant StillP& a [[buffer(5)]],
                      uint gid [[threadgroup_position_in_grid]], uint li [[thread_index_in_threadgroup]]) {
  threadgroup float s1[256], s2[256];
  threadgroup uint cn[256];
  uint i = gid * 256u + li;
  float x = 0, y = 0;
  uint c = 0;
  if (i < a.count && fabs(dy0[i]) < GK_STILL_K * sy[i]) {
    c = 1;
    if (a.second) {
      x = (dc1[i] - a.mu1) * (dc1[i] - a.mu1);
      y = (dc2[i] - a.mu2) * (dc2[i] - a.mu2);
    } else {
      x = dc1[i];
      y = dc2[i];
    }
  }
  s1[li] = x, s2[li] = y, cn[li] = c;
  threadgroup_barrier(mem_flags::mem_threadgroup);
  for (uint st = 128; st > 0; st >>= 1) {
    if (li < st) {
      s1[li] += s1[li + st];
      s2[li] += s2[li + st];
      cn[li] += cn[li + st];
    }
    threadgroup_barrier(mem_flags::mem_threadgroup);
  }
  if (li == 0) {
    part[gid * 3] = s1[0];
    part[gid * 3 + 1] = s2[0];
    part[gid * 3 + 2] = float(cn[0]);
  }
}

kernel void psigK(device const float* sy [[buffer(0)]], device const float* cap [[buffer(1)]],
                  device float* o0 [[buffer(2)]], device float* o1 [[buffer(3)]], device float* o2 [[buffer(4)]],
                  constant PsigP& a [[buffer(5)]], uint2 gp [[thread_position_in_grid]],
                  uint2 gs [[threads_per_grid]]) {
  uint i = gp.y * gs.x + gp.x;
  if (i >= a.count) return;
  float v = sy[i];
  float m0 = v, m1 = v * a.sd1 / a.base, m2 = v * a.sd2 / a.base;
  float scale = min(1.0f, cap[i] / max(m0, a.floorV));
  o0[i] = max(m0 * scale, a.floorV);
  o1[i] = max(m1 * scale, a.floorV);
  o2[i] = max(m2 * scale, a.floorV);
}

// 밝기 가운데 값(stats.h median5 / medianSmall 과 같은 값)
kernel void medianK(device const float* p0 [[buffer(0)]], device const float* p1 [[buffer(1)]],
                    device const float* p2 [[buffer(2)]], device const float* p3 [[buffer(3)]],
                    device const float* p4 [[buffer(4)]], device float* out [[buffer(5)]],
                    constant MedP& a [[buffer(6)]], uint2 gp [[thread_position_in_grid]],
                    uint2 gs [[threads_per_grid]]) {
  uint i = gp.y * gs.x + gp.x;
  if (i >= a.count) return;
  device const float* p[5] = {p0, p1, p2, p3, p4};
  if (a.n == 5) {
    float x0 = p0[i], x1 = p1[i], x2 = p2[i], x3 = p3[i], x4 = p4[i];
    float f = max(min(x0, x1), min(x2, x3)), g = min(max(x0, x1), max(x2, x3));
    float lo = min(f, g), hi = max(f, g);
    out[i] = max(lo, min(x4, hi));
    return;
  }
  float v[5];
  for (int k = 0; k < a.n; ++k) v[k] = p[k][i];
  for (int k = 1; k < a.n; ++k) {
    float x = v[k];
    int j = k - 1;
    for (; j >= 0 && v[j] > x; --j) v[j + 1] = v[j];
    v[j + 1] = x;
  }
  out[i] = a.n % 2 ? v[a.n / 2] : (v[a.n / 2 - 1] + v[a.n / 2]) / 2.0f;
}
