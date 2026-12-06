// kernels.metal 뒤에 차례대로 이어 붙는 셰이더(CMake 가 합침 — 앞 파일의 상수·함수를 씀): 겹치기(닮음 무게·쌓기) 타일.
// ---- 겹치기 (stack_similar.cpp similar): 타일 판으로 메모리 왕복 줄임 ----

// 결 어긋남 재료를 한 번에: 3×3 평균 of (이웃 밝기 − 기준 밝기)², reflect
kernel void detailEnergy3(device const float* r0 [[buffer(0)]], device const float* o0 [[buffer(1)]],
                          device float* e [[buffer(2)]], constant Dims& dm [[buffer(3)]],
                          uint2 p [[thread_position_in_grid]]) {
  int x = int(p.x), y = int(p.y);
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

constant int TW = 32, TH = 16, HALO = 7; // 출력 32×16, 둘레 7(조각 평균 15 의 반)
constant int LW = TW + 2 * HALO, LH = TH + 2 * HALO;

// stack_similar.cpp similarWeightsG 의 무게(흐리기 전)를 타일 하나에서: 차이 → 조각 평균 5(세 채널)·15(밝기) → 무게
kernel void similarWeightTile(device const float* r0 [[buffer(0)]], device const float* r1 [[buffer(1)]],
                              device const float* r2 [[buffer(2)]], device const float* o0 [[buffer(3)]],
                              device const float* o1 [[buffer(4)]], device const float* o2 [[buffer(5)]],
                              device const float* e [[buffer(6)]], device const float* s0 [[buffer(7)]],
                              device const float* s1 [[buffer(8)]], device const float* s2 [[buffer(9)]],
                              device const float* guide [[buffer(10)]], device float* wt [[buffer(11)]],
                              constant float* xp [[buffer(12)]], constant float* med [[buffer(13)]],
                              constant float* sig [[buffer(14)]], constant WeightParams& pr [[buffer(15)]],
                              uint2 gid [[threadgroup_position_in_grid]], uint2 lid [[thread_position_in_threadgroup]],
                              uint li [[thread_index_in_threadgroup]]) {
  threadgroup float raw[3][LH][LW];
  threadgroup float h5[3][TH + 4][TW];
  threadgroup float h15[LH][TW];
  const int w = pr.w, h = pr.h, nt = TW * TH;
  const int x0 = int(gid.x) * TW - HALO, y0 = int(gid.y) * TH - HALO;
  for (int k = int(li); k < LW * LH; k += nt) {
    int ly = k / LW, lx = k % LW;
    int i = reflectIdx(y0 + ly, h) * w + reflectIdx(x0 + lx, w);
    raw[0][ly][lx] = o0[i] - r0[i];
    raw[1][ly][lx] = o1[i] - r1[i];
    raw[2][ly][lx] = o2[i] - r2[i];
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);
  for (int k = int(li); k < LH * TW; k += nt) {
    int ly = k / TW, c = k % TW;
    float s = 0;
    for (int j = 0; j < 15; ++j) s += raw[0][ly][c + j];
    h15[ly][c] = s / 15.0f;
  }
  for (int k = int(li); k < 3 * (TH + 4) * TW; k += nt) {
    int ch = k / ((TH + 4) * TW), rem = k % ((TH + 4) * TW), r = rem / TW, c = rem % TW;
    float s = 0;
    for (int j = 0; j < 5; ++j) s += raw[ch][r + HALO - 2][c + HALO - 2 + j];
    h5[ch][r][c] = s / 5.0f;
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);
  int x = int(gid.x) * TW + int(lid.x), y = int(gid.y) * TH + int(lid.y);
  if (x >= w || y >= h) return;
  uint i = uint(y * w + x);
  float dd[3];
  for (int ch = 0; ch < 3; ++ch) {
    float s = 0;
    for (int j = 0; j < 5; ++j) s += h5[ch][int(lid.y) + j][lid.x];
    dd[ch] = s / 5.0f;
  }
  float c15 = 0;
  for (int j = 0; j < 15; ++j) c15 += h15[int(lid.y) + j][lid.x];
  c15 /= 15.0f;
  float a = pr.allow;
  float ss[3] = {s0[i], s1[i], s2[i]};
  float acc = 0;
  for (int ch = 0; ch < 3; ++ch) {
    float s = ss[ch];
    if (a != 0) s = sqrt(s * s + a * a);
    float q = dd[ch] / s;
    acc += q * q;
  }
  float z = sqrt(acc / 3.0f);
  if (pr.hasDetail) {
    float g = guide[i];
    float m = interp(g, xp, med, pr.bins), sg = interp(g, xp, sig, pr.bins);
    z = max(z, max(e[i] - m, 0.0f) / max(sg, 1e-12f));
  }
  float pc = ss[0] * 0.7f;
  float cm = fabs(c15) / max(sqrt(pc * pc + a * a), 1e-5f);
  float zz = max(z, cm);
  float r = pr.t / max(zz, 1e-6f);
  wt[i] = zz > pr.cut ? 0.0f : min(1.0f, r * r);
}

// 이웃 4장까지 한 번에 더하기(쓰지 않는 칸은 cnt 로 거름). n0..n2, den 은 이어 더함.
// first 면 s0..s2(가운데 장)에서 시작하고 den = 1, 아니면 s 는 n 과 같은 버퍼.
kernel void accumulate4(
    device float* n0 [[buffer(0)]], device float* n1 [[buffer(1)]], device float* n2 [[buffer(2)]],
    device float* den [[buffer(3)]], device const float* s0 [[buffer(4)]], device const float* s1 [[buffer(5)]],
    device const float* s2 [[buffer(6)]], device const float* a0 [[buffer(7)]], device const float* a1 [[buffer(8)]],
    device const float* a2 [[buffer(9)]], device const float* aw [[buffer(10)]], device const float* b0 [[buffer(11)]],
    device const float* b1 [[buffer(12)]], device const float* b2 [[buffer(13)]], device const float* bw [[buffer(14)]],
    device const float* c0 [[buffer(15)]], device const float* c1 [[buffer(16)]], device const float* c2 [[buffer(17)]],
    device const float* cw [[buffer(18)]], device const float* d0 [[buffer(19)]], device const float* d1 [[buffer(20)]],
    device const float* d2 [[buffer(21)]], device const float* dw [[buffer(22)]], device float* den2 [[buffer(23)]],
    constant Dims& dm [[buffer(24)]], constant int& cnt [[buffer(25)]], constant int& last [[buffer(26)]],
    constant int& first [[buffer(27)]], constant int& sq [[buffer(28)]], uint2 p [[thread_position_in_grid]]) {
  if (int(p.x) >= dm.w || int(p.y) >= dm.h) return;
  uint i = p.y * uint(dm.w) + p.x;
  float x0 = s0[i], x1 = s1[i], x2 = s2[i], dn = first ? 1.0f : den[i];
  float q = sq ? (first ? 1.0f : den2[i]) : 0.0f; // sq = 무게 제곱 합도(고르게 다듬기)
  float w;
  w = aw[i];
  x0 += w * a0[i];
  x1 += w * a1[i];
  x2 += w * a2[i];
  dn += w;
  q += w * w;
  if (cnt > 1) {
    w = bw[i];
    x0 += w * b0[i];
    x1 += w * b1[i];
    x2 += w * b2[i];
    dn += w;
    q += w * w;
  }
  if (cnt > 2) {
    w = cw[i];
    x0 += w * c0[i];
    x1 += w * c1[i];
    x2 += w * c2[i];
    dn += w;
    q += w * w;
  }
  if (cnt > 3) {
    w = dw[i];
    x0 += w * d0[i];
    x1 += w * d1[i];
    x2 += w * d2[i];
    dn += w;
    q += w * w;
  }
  if (sq) den2[i] = q;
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

constant int GR = 8; // 무게 흐림 반경 = int(4 × ST_WEIGHT_BLUR + 0.5)
constant int GW = TW + 2 * GR, GH = TH + 2 * GR;

// 무게 흐림(가우시안 2D, reflect) + min(무게, 흐린 무게) × 장 무게를 타일 하나에서
kernel void blurMinTile(device const float* wt [[buffer(0)]], device float* out [[buffer(1)]],
                        constant Dims& dm [[buffer(2)]], constant float* k [[buffer(3)]],
                        constant float& fw [[buffer(4)]], uint2 gid [[threadgroup_position_in_grid]],
                        uint2 lid [[thread_position_in_threadgroup]], uint li [[thread_index_in_threadgroup]]) {
  threadgroup float raw[GH][GW];
  threadgroup float hs[GH][TW];
  const int w = dm.w, h = dm.h, nt = TW * TH;
  const int x0 = int(gid.x) * TW - GR, y0 = int(gid.y) * TH - GR;
  for (int q = int(li); q < GW * GH; q += nt) {
    int ly = q / GW, lx = q % GW;
    raw[ly][lx] = wt[reflectIdx(y0 + ly, h) * w + reflectIdx(x0 + lx, w)];
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);
  for (int q = int(li); q < GH * TW; q += nt) {
    int ly = q / TW, c = q % TW;
    float s = 0;
    for (int j = 0; j <= 2 * GR; ++j) s += raw[ly][c + j] * k[j];
    hs[ly][c] = s;
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);
  int x = int(gid.x) * TW + int(lid.x), y = int(gid.y) * TH + int(lid.y);
  if (x >= w || y >= h) return;
  float s = 0;
  for (int j = 0; j <= 2 * GR; ++j) s += hs[int(lid.y) + j][lid.x] * k[j];
  out[y * w + x] = min(raw[int(lid.y) + GR][int(lid.x) + GR], s) * fw;
}

constant int BH = 2; // 조각 평균 5 의 반
constant int BW5 = TW + 2 * BH, BH5 = TH + 2 * BH;

// uniform(이웃 − 기준, 5) 한 채널, reflect (노이즈 지도 재료)
kernel void boxDiff5Tile(device const float* r [[buffer(0)]], device const float* o [[buffer(1)]],
                         device float* out [[buffer(2)]], constant Dims& dm [[buffer(3)]],
                         uint2 gid [[threadgroup_position_in_grid]], uint2 lid [[thread_position_in_threadgroup]],
                         uint li [[thread_index_in_threadgroup]]) {
  threadgroup float raw[BH5][BW5];
  threadgroup float hs[BH5][TW];
  const int w = dm.w, h = dm.h, nt = TW * TH;
  const int x0 = int(gid.x) * TW - BH, y0 = int(gid.y) * TH - BH;
  for (int q = int(li); q < BW5 * BH5; q += nt) {
    int ly = q / BW5, lx = q % BW5;
    int i = reflectIdx(y0 + ly, h) * w + reflectIdx(x0 + lx, w);
    raw[ly][lx] = o[i] - r[i];
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);
  for (int q = int(li); q < BH5 * TW; q += nt) {
    int ly = q / TW, c = q % TW;
    float s = 0;
    for (int j = 0; j < 5; ++j) s += raw[ly][c + j];
    hs[ly][c] = s / 5.0f;
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);
  int x = int(gid.x) * TW + int(lid.x), y = int(gid.y) * TH + int(lid.y);
  if (x >= w || y >= h) return;
  float s = 0;
  for (int j = 0; j < 5; ++j) s += hs[int(lid.y) + j][lid.x];
  out[y * w + x] = s / 5.0f;
}
