// kernels.metal 뒤에 차례대로 이어 붙는 셰이더(CMake 가 합침 — 앞 파일의 상수·함수를 씀): 깜빡임 곱 넣기·한 장 다듬기.
// ---- 깜빡임 곱 넣기 (color.cpp applyGainLinear): YCbCr → 선형 빛 × exp(log 곱 + 칸 지도) → 다시 인코딩 ----

static inline float clip01(float v) { return min(max(v, 0.0f), 1.0f); }
static inline float pqToNits(float v) {
  float p = pow(clip01(v), 1.0f / PQ_M2);
  return GK_PQ_PEAK_NITS * pow(max(p - PQ_C1, 0.0f) / (PQ_C2 - PQ_C3 * p), 1.0f / PQ_M1);
}
static inline float nitsToPq(float n) {
  float y = pow(max(n, 0.0f) / GK_PQ_PEAK_NITS, PQ_M1);
  return pow((PQ_C1 + PQ_C2 * y) / (1.0f + PQ_C3 * y), PQ_M2);
}
static inline float hlgToScene(float v) {
  v = clip01(v);
  return v <= 0.5f ? v * v / 3.0f : (exp((v - HLG_C) / HLG_A) + HLG_B) / 12.0f;
}
static inline float sceneToHlg(float e) {
  e = clip01(e);
  return e <= 1.0f / 12 ? sqrt(3.0f * e) : HLG_A * log(max(12.0f * e - HLG_B, 1e-12f)) + HLG_C;
}

// 칸 지도(flicker.cpp gainMap): 칸 가운데 사이 쌍선형, 끝은 끝 칸 값
static inline float cellMap(constant float* lc, int gy, int gx, int y, int x, int h, int w) {
  float cy = clamp((float(y) + 0.5f) * float(gy) / float(h) - 0.5f, 0.0f, float(gy - 1));
  float cx = clamp((float(x) + 0.5f) * float(gx) / float(w) - 0.5f, 0.0f, float(gx - 1));
  int y0 = int(floor(cy)), y1 = min(y0 + 1, gy - 1), x0 = int(floor(cx)), x1 = min(x0 + 1, gx - 1);
  float fy = cy - float(y0), fx = cx - float(x0);
  return (1 - fy) * ((1 - fx) * lc[y0 * gx + x0] + fx * lc[y0 * gx + x1]) +
         fy * ((1 - fx) * lc[y1 * gx + x0] + fx * lc[y1 * gx + x1]);
}

kernel void applyGain(device const float* i0 [[buffer(0)]], device const float* i1 [[buffer(1)]],
                      device const float* i2 [[buffer(2)]], device float* y0 [[buffer(3)]],
                      device float* y1 [[buffer(4)]], device float* y2 [[buffer(5)]], constant float* lc [[buffer(6)]],
                      constant GainParams& pr [[buffer(7)]], uint2 p [[thread_position_in_grid]]) {
  int x = int(p.x), y = int(p.y);
  if (x >= pr.w || y >= pr.h) return;
  uint i = uint(y * pr.w + x);
  float Y = i0[i], Cb = i1[i], Cr = i2[i];
  float rgb[3];
  rgb[0] = Y + pr.cr2 * Cr;
  rgb[2] = Y + pr.cb2 * Cb;
  rgb[1] = (Y - pr.kr * rgb[0] - pr.kb * rgb[2]) / pr.kg;
  // 선형 빛 (HLG 시스템 감마는 BT.2020 밝기 가중)
  const float lr = GK_LUMA2020_R, lb = GK_LUMA2020_B, lg = 1.0f - GK_LUMA2020_R - GK_LUMA2020_B;
  float lin[3];
  if (pr.transfer == 1) {
    float s[3] = {hlgToScene(rgb[0]), hlgToScene(rgb[1]), hlgToScene(rgb[2])};
    float g = pow(max(lr * s[0] + lg * s[1] + lb * s[2], 1e-9f), GK_HLG_GAMMA_M1);
    for (int c = 0; c < 3; ++c) lin[c] = GK_HLG_PEAK_NITS * s[c] * g;
  } else {
    for (int c = 0; c < 3; ++c)
      lin[c] = pr.transfer == 0 ? pqToNits(rgb[c]) : GK_SDR_WHITE_NITS * pow(clip01(rgb[c]), GK_SDR_GAMMA);
  }
  float lgn = pr.logGain + (pr.gy > 0 ? cellMap(lc, pr.gy, pr.gx, y + pr.r0, x, pr.fullH, pr.w) : 0.0f);
  float gain = exp(lgn);
  float enc[3];
  for (int c = 0; c < 3; ++c) lin[c] = max(lin[c] * gain, 0.0f);
  if (pr.transfer == 1) {
    float rel[3];
    for (int c = 0; c < 3; ++c) rel[c] = max(lin[c] / GK_HLG_PEAK_NITS, 0.0f);
    float yd = lr * rel[0] + lg * rel[1] + lb * rel[2];
    float ys = pow(max(yd, 1e-9f), 1.0f / GK_HLG_GAMMA);
    float f = ys / max(yd, 1e-9f);
    for (int c = 0; c < 3; ++c) enc[c] = sceneToHlg(rel[c] * f);
  } else {
    for (int c = 0; c < 3; ++c)
      enc[c] = pr.transfer == 0 ? nitsToPq(lin[c]) : pow(clip01(lin[c] / GK_SDR_WHITE_NITS), 1.0f / GK_SDR_GAMMA);
  }
  float yy = pr.kr * enc[0] + pr.kg * enc[1] + pr.kb * enc[2];
  y0[i] = yy;
  y1[i] = (enc[2] - yy) / pr.cb2;
  y2[i] = (enc[0] - yy) / pr.cr2;
}

// ---- 한 장 다듬기 (denoise.cpp, pyramid.cpp) ----

// out = a + t × (b − a)
kernel void mixTo(device const float* a [[buffer(0)]], device const float* b [[buffer(1)]],
                  device float* out [[buffer(2)]], constant Dims& dm [[buffer(3)]], constant float& t [[buffer(4)]],
                  uint2 p [[thread_position_in_grid]]) {
  if (int(p.x) >= dm.w || int(p.y) >= dm.h) return;
  uint i = p.y * uint(dm.w) + p.x;
  out[i] = a[i] + t * (b[i] - a[i]);
}

constant float K5[5] = {1.0f / 16, 4.0f / 16, 6.0f / 16, 4.0f / 16, 1.0f / 16};

// 2D [1 4 6 4 1]/16 흐림 값(y, x), reflect — 세로 먼저 더한 뒤 가로(CPU 판 순서)
static inline float blur5At(device const float* x, int h, int w, int y, int xx) {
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

// 흐림 (같은 크기)
kernel void blur5Full(device const float* x [[buffer(0)]], device float* out [[buffer(1)]],
                      constant Dims& dm [[buffer(2)]], uint2 p [[thread_position_in_grid]]) {
  if (int(p.x) >= dm.w || int(p.y) >= dm.h) return;
  out[p.y * uint(dm.w) + p.x] = blur5At(x, dm.h, dm.w, int(p.y), int(p.x));
}

// 줄이기 = 흐림 후 짝수 자리 (out 크기 dm, 원본 크기 src)
kernel void down5(device const float* x [[buffer(0)]], device float* out [[buffer(1)]], constant Dims& dm [[buffer(2)]],
                  constant Dims& src [[buffer(3)]], uint2 p [[thread_position_in_grid]]) {
  if (int(p.x) >= dm.w || int(p.y) >= dm.h) return;
  out[p.y * uint(dm.w) + p.x] = blur5At(x, src.h, src.w, 2 * int(p.y), 2 * int(p.x));
}

constant int WH = 2; // 위너 창 5 의 반
constant int WW = TW + 2 * WH, WHH = TH + 2 * WH;

// box5(src²) 를 타일에서: 결과는 출력 스레드의 값
static inline float boxSq5Tile(threadgroup float (&raw)[WHH][WW], threadgroup float (&hs)[WHH][TW],
                               device const float* src, int w, int h, uint2 gid, uint2 lid, uint li) {
  const int nt = TW * TH, x0 = int(gid.x) * TW - WH, y0 = int(gid.y) * TH - WH;
  for (int q = int(li); q < WW * WHH; q += nt) {
    int ly = q / WW, lx = q % WW;
    float v = src[reflectIdx(y0 + ly, h) * w + reflectIdx(x0 + lx, w)];
    raw[ly][lx] = v * v;
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);
  for (int q = int(li); q < WHH * TW; q += nt) {
    int ly = q / TW, c = q % TW;
    float s = 0;
    for (int j = 0; j < 5; ++j) s += raw[ly][c + j];
    hs[ly][c] = s / 5.0f;
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);
  float s = 0;
  for (int j = 0; j < 5; ++j) s += hs[int(lid.y) + j][lid.x];
  return s / 5.0f;
}

// 위너 1번: band × max(E − σ², 0)/max(E, 1e-12), E = box5(band²), σ = m × interp(guide)
kernel void wiener1Tile(device const float* band [[buffer(0)]], device const float* guide [[buffer(1)]],
                        device float* out [[buffer(2)]], device const float* scl [[buffer(3)]],
                        constant float* xp [[buffer(4)]], constant float* fp [[buffer(5)]],
                        constant WienerParams& pr [[buffer(6)]], uint2 gid [[threadgroup_position_in_grid]],
                        uint2 lid [[thread_position_in_threadgroup]], uint li [[thread_index_in_threadgroup]]) {
  threadgroup float raw[WHH][WW];
  threadgroup float hs[WHH][TW];
  float e = boxSq5Tile(raw, hs, band, pr.w, pr.h, gid, lid, li);
  int x = int(gid.x) * TW + int(lid.x), y = int(gid.y) * TH + int(lid.y);
  if (x >= pr.w || y >= pr.h) return;
  uint i = uint(y * pr.w + x);
  float s = pr.m * interp(guide[i], xp, fp, pr.n);
  if (pr.sc) s *= scl[i];
  out[i] = band[i] * (max(e - s * s, 0.0f) / max(e, 1e-12f));
}

// 위너 2번: band × S/max(S + σ², 1e-12) × f, S = box5(pilot²)
kernel void wiener2Tile(device const float* band [[buffer(0)]], device const float* pilot [[buffer(1)]],
                        device const float* guide [[buffer(2)]], device float* out [[buffer(3)]],
                        device const float* scl [[buffer(4)]], constant float* xp [[buffer(5)]],
                        constant float* fp [[buffer(6)]], constant WienerParams& pr [[buffer(7)]],
                        uint2 gid [[threadgroup_position_in_grid]], uint2 lid [[thread_position_in_threadgroup]],
                        uint li [[thread_index_in_threadgroup]]) {
  threadgroup float raw[WHH][WW];
  threadgroup float hs[WHH][TW];
  float sig = boxSq5Tile(raw, hs, pilot, pr.w, pr.h, gid, lid, li);
  int x = int(gid.x) * TW + int(lid.x), y = int(gid.y) * TH + int(lid.y);
  if (x >= pr.w || y >= pr.h) return;
  uint i = uint(y * pr.w + x);
  float n = pr.m * interp(guide[i], xp, fp, pr.n);
  if (pr.sc) n *= scl[i];
  float v = band[i] * (sig / max(sig + n * n, 1e-12f));
  out[i] = pr.f != 1.0f ? v * pr.f : v;
}

// 늘리기(반 크기 low 를 짝수 자리에 놓고 흐림 × 4) 후 out = a ± up: 늘린 격자를 둘레 2 까지 공유 메모리에 놓고 세로 →
// 가로
kernel void upAddTile(device const float* low [[buffer(0)]], device const float* a [[buffer(1)]],
                      device float* out [[buffer(2)]], constant Dims& dm [[buffer(3)]],
                      constant Dims& lowD [[buffer(4)]], constant float& sign [[buffer(5)]],
                      uint2 gid [[threadgroup_position_in_grid]], uint2 lid [[thread_position_in_threadgroup]],
                      uint li [[thread_index_in_threadgroup]]) {
  threadgroup float raw[WHH][WW];
  threadgroup float vs[TH][WW];
  const int w = dm.w, h = dm.h, nt = TW * TH, x0 = int(gid.x) * TW - WH, y0 = int(gid.y) * TH - WH;
  for (int q = int(li); q < WW * WHH; q += nt) {
    int ly = q / WW, lx = q % WW;
    int r = reflectIdx(y0 + ly, h), c = reflectIdx(x0 + lx, w);
    raw[ly][lx] = ((r | c) & 1) == 0 ? low[(r >> 1) * lowD.w + (c >> 1)] : 0.0f;
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);
  for (int q = int(li); q < TH * WW; q += nt) { // 세로 먼저(CPU 판 순서)
    int r = q / WW, c = q % WW;
    float t = raw[r + 2][c] * K5[2];
    t += (raw[r][c] + raw[r + 4][c]) * K5[0];
    t += (raw[r + 1][c] + raw[r + 3][c]) * K5[1];
    vs[r][c] = t;
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);
  int x = int(gid.x) * TW + int(lid.x), y = int(gid.y) * TH + int(lid.y);
  if (x >= w || y >= h) return;
  int r = int(lid.y), c = int(lid.x);
  float s = vs[r][c + 2] * K5[2];
  s += (vs[r][c] + vs[r][c + 4]) * K5[0];
  s += (vs[r][c + 1] + vs[r][c + 3]) * K5[1];
  float up = s * 4.0f;
  uint i = uint(y * w + x);
  out[i] = sign > 0 ? a[i] + up : a[i] - up;
}
