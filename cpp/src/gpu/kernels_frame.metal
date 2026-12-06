// kernels.metal 뒤에 차례대로 이어 붙는 셰이더(CMake 가 합침 — 앞 파일의 상수·함수를 씀): 어두운 점 메우기·별 밝게.
// ---- 어두운 점 메우기 (dust.cpp darkMask) ----

// 5×5 가운데 값(reflect): 25칸 가운데만 내는 비교 교환망(dust.cpp makeMedianNet 과 같은 망에서 +무한 칸 비교만 뺌,
// 값은 정렬한 가운데와 같음). 번호가 고정이라 레지스터에서 돎(삽입 정렬은 메모리로 넘쳐 느림).
#define CS(a, b)                                        \
  {                                                     \
    float lo_ = min(v[a], v[b]), hi_ = max(v[a], v[b]); \
    v[a] = lo_;                                         \
    v[b] = hi_;                                         \
  }
static inline float median25(const device float* p, int x, int y, int w, int h) {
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

// 둘레 가운데(밝기) m5, 밝음 = max((y − m5)/s0, |색 − 색 둘레 가운데|/s색)
kernel void darkBrightK(device const float* y [[buffer(0)]], device const float* cb [[buffer(1)]],
                        device const float* cr [[buffer(2)]], device const float* s0 [[buffer(3)]],
                        device const float* s1 [[buffer(4)]], device const float* s2 [[buffer(5)]],
                        device float* m5 [[buffer(6)]], device float* bright [[buffer(7)]],
                        constant DarkP& a [[buffer(8)]], uint2 p [[thread_position_in_grid]]) {
  int x = int(p.x), yy = int(p.y);
  if (x >= a.w || yy >= a.h) return;
  uint i = uint(yy) * uint(a.w) + uint(x);
  float m = median25(y, x, yy, a.w, a.h);
  float b = (y[i] - m) / s0[i];
  b = max(b, fabs(cb[i] - median25(cb, x, yy, a.w, a.h)) / s1[i]);
  b = max(b, fabs(cr[i] - median25(cr, x, yy, a.w, a.h)) / s2[i]);
  m5[i] = m;
  bright[i] = b;
}

// 넓히기 전 메울 자리(0/1): 앞뒤 가운데·둘레보다 k·σ 넘게 어둡고, 둘이 맞고, 9×9 안에 밝은 것 없음
kernel void darkDipK(device const float* y [[buffer(0)]], device const float* med [[buffer(1)]],
                     device const float* m5 [[buffer(2)]], device const float* s0 [[buffer(3)]],
                     device const float* bright [[buffer(4)]], device float* dip [[buffer(5)]],
                     constant DarkP& a [[buffer(6)]], uint2 p [[thread_position_in_grid]]) {
  int x = int(p.x), yy = int(p.y);
  if (x >= a.w || yy >= a.h) return;
  uint i = uint(yy) * uint(a.w) + uint(x);
  bool on = (y[i] - med[i]) / s0[i] < -a.k && (y[i] - m5[i]) / s0[i] < -a.k && fabs(med[i] - m5[i]) / s0[i] < a.agreeK;
  if (on) {
    float near = -INFINITY;
    for (int dy = -4; dy <= 4; ++dy) {
      int r = reflectIdx(yy + dy, a.h) * a.w;
      for (int dx = -4; dx <= 4; ++dx) near = max(near, bright[r + reflectIdx(x + dx, a.w)]);
    }
    on = near < a.nearK;
  }
  dip[i] = on ? 1.0f : 0.0f;
}

// ---- 별 밝게 (pipeline.cpp boostStars = extras.cpp enhanceStars + stars.cpp starMask, float 판) — gpu_cuda.cu 와 같은
// 식 ----

static inline void yccToLin(float Y, float Cb, float Cr, constant LinP& pr, thread float* lin) {
  float rgb[3];
  rgb[0] = Y + pr.cr2 * Cr;
  rgb[2] = Y + pr.cb2 * Cb;
  rgb[1] = (Y - pr.kr * rgb[0] - pr.kb * rgb[2]) / pr.kg;
  const float lr = GK_LUMA2020_R, lb = GK_LUMA2020_B, lg = 1.0f - GK_LUMA2020_R - GK_LUMA2020_B;
  if (pr.transfer == 1) {
    float s[3] = {hlgToScene(rgb[0]), hlgToScene(rgb[1]), hlgToScene(rgb[2])};
    float g = pow(max(lr * s[0] + lg * s[1] + lb * s[2], 1e-9f), GK_HLG_GAMMA_M1);
    for (int c = 0; c < 3; ++c) lin[c] = GK_HLG_PEAK_NITS * s[c] * g;
  } else {
    for (int c = 0; c < 3; ++c)
      lin[c] = pr.transfer == 0 ? pqToNits(rgb[c]) : GK_SDR_WHITE_NITS * pow(clip01(rgb[c]), GK_SDR_GAMMA);
  }
}

kernel void linMean(device const float* i0 [[buffer(0)]], device const float* i1 [[buffer(1)]],
                    device const float* i2 [[buffer(2)]], device float* L [[buffer(3)]],
                    constant LinP& pr [[buffer(4)]], uint2 p [[thread_position_in_grid]]) {
  if (int(p.x) >= pr.w || int(p.y) >= pr.h) return;
  uint i = p.y * uint(pr.w) + p.x;
  float lin[3];
  yccToLin(i0[i], i1[i], i2[i], pr, lin);
  L[i] = (lin[0] + lin[1] + lin[2]) / 3.0f;
}

// 상자 평균 한 방향(nearest). axis 0 = 세로, 1 = 가로
kernel void boxPass(device const float* x [[buffer(0)]], device float* out [[buffer(1)]],
                    constant Dims& dm [[buffer(2)]], constant int& r [[buffer(3)]], constant int& axis [[buffer(4)]],
                    uint2 p [[thread_position_in_grid]]) {
  int xx = int(p.x), yy = int(p.y);
  if (xx >= dm.w || yy >= dm.h) return;
  float s = 0;
  if (axis == 1) {
    device const float* row = x + yy * dm.w;
    for (int j = -r; j <= r; ++j) s += row[min(max(xx + j, 0), dm.w - 1)];
  } else {
    for (int j = -r; j <= r; ++j) s += x[min(max(yy + j, 0), dm.h - 1) * dm.w + xx];
  }
  out[yy * dm.w + xx] = s / float(2 * r + 1);
}

// 별 바탕 = max(상자 평균 m, 여덟 방향 둘레 평균 중 가장 밝은 것). tab = extras.cpp ringTable
kernel void ringMax(device const float* L [[buffer(0)]], device const float* m [[buffer(1)]],
                    device float* out [[buffer(2)]], constant Dims& dm [[buffer(3)]], constant float* tab [[buffer(4)]],
                    uint2 p [[thread_position_in_grid]]) {
  int x = int(p.x), y = int(p.y);
  if (x >= dm.w || y >= dm.h) return;
  float best = m[y * dm.w + x];
  for (int o = 0; o < 8; ++o) {
    int k0 = int(tab[o]), k1 = int(tab[o + 1]);
    float s = 0;
    for (int k = k0; k < k1; ++k)
      s += L[min(max(y + int(tab[9 + 2 * k]), 0), dm.h - 1) * dm.w + min(max(x + int(tab[10 + 2 * k]), 0), dm.w - 1)];
    best = max(best, s / float(k1 - k0));
  }
  out[y * dm.w + x] = best;
}

// 별 핵: 3×3 최대(reflect) 자리 && z > zt 면 clamp((z − zt)/zt + 0.5)
kernel void starCore(device const float* detail [[buffer(0)]], device const float* guide [[buffer(1)]],
                     device float* core [[buffer(2)]], constant float* xp [[buffer(3)]],
                     constant float* fp [[buffer(4)]], constant Dims& dm [[buffer(5)]], constant int& n [[buffer(6)]],
                     constant float& zt [[buffer(7)]], uint2 p [[thread_position_in_grid]]) {
  int x = int(p.x), y = int(p.y), w = dm.w;
  if (x >= w || y >= dm.h) return;
  uint i = uint(y * w + x);
  float d = detail[i], mx = d;
  for (int j = -1; j <= 1; ++j)
    for (int k = -1; k <= 1; ++k) mx = max(mx, detail[reflectIdx(y + j, dm.h) * w + reflectIdx(x + k, w)]);
  float z = d / max(interp(guide[i], xp, fp, n), 1e-12f);
  core[i] = (mx == d && z > zt) ? clamp((z - zt) / zt + 0.5f, 0.0f, 1.0f) : 0.0f;
}

kernel void max3x3(device const float* x [[buffer(0)]], device float* out [[buffer(1)]],
                   constant Dims& dm [[buffer(2)]], uint2 p [[thread_position_in_grid]]) {
  int xx = int(p.x), yy = int(p.y), w = dm.w;
  if (xx >= w || yy >= dm.h) return;
  float m = x[yy * w + xx];
  for (int j = -1; j <= 1; ++j)
    for (int k = -1; k <= 1; ++k) m = max(m, x[reflectIdx(yy + j, dm.h) * w + reflectIdx(xx + k, w)]);
  out[yy * w + xx] = m;
}

kernel void boostApply(device const float* i0 [[buffer(0)]], device const float* i1 [[buffer(1)]],
                       device const float* i2 [[buffer(2)]], device const float* L [[buffer(3)]],
                       device const float* m [[buffer(4)]], device const float* spread [[buffer(5)]],
                       device const float* sky [[buffer(6)]], device float* o0 [[buffer(7)]],
                       device float* o1 [[buffer(8)]], device float* o2 [[buffer(9)]],
                       constant BoostP& pr [[buffer(10)]], uint2 p [[thread_position_in_grid]]) {
  if (int(p.x) >= pr.c.w || int(p.y) >= pr.c.h) return;
  uint i = p.y * uint(pr.c.w) + p.x;
  float ratio = L[i] / max(m[i], 1e-9f);
  float g = ratio >= pr.th ? 1 + pr.s1 * (ratio - pr.th) / ratio : 1.0f;
  float wt = clamp(spread[i] * pr.maskGain, 0.0f, 1.0f);
  if (pr.hasSky) wt *= sky[i];
  g = 1 + (g - 1) * wt;
  float lin[3];
  yccToLin(i0[i], i1[i], i2[i], pr.c, lin);
  const float lr = GK_LUMA2020_R, lb = GK_LUMA2020_B, lg = 1.0f - GK_LUMA2020_R - GK_LUMA2020_B;
  float enc[3];
  for (int c = 0; c < 3; ++c) lin[c] = max(lin[c] * g, 0.0f);
  if (pr.c.transfer == 1) {
    float rel[3];
    for (int c = 0; c < 3; ++c) rel[c] = lin[c] / GK_HLG_PEAK_NITS;
    float yd = lr * rel[0] + lg * rel[1] + lb * rel[2];
    float ys = pow(max(yd, 1e-9f), 1.0f / GK_HLG_GAMMA);
    float f = ys / max(yd, 1e-9f);
    for (int c = 0; c < 3; ++c) enc[c] = sceneToHlg(rel[c] * f);
  } else {
    for (int c = 0; c < 3; ++c)
      enc[c] = pr.c.transfer == 0 ? nitsToPq(lin[c]) : pow(clip01(lin[c] / GK_SDR_WHITE_NITS), 1.0f / GK_SDR_GAMMA);
  }
  float Y = pr.c.kr * enc[0] + pr.c.kg * enc[1] + pr.c.kb * enc[2];
  o0[i] = Y;
  o1[i] = (enc[2] - Y) / pr.c.cb2;
  o2[i] = (enc[0] - Y) / pr.c.cr2;
}
