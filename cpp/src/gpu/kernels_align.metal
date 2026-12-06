// kernels.metal 뒤에 차례대로 이어 붙는 셰이더(CMake 가 합침 — 앞 파일의 상수·함수를 씀): 이웃 옮기기·조각마다 맞추기.
// ---- 이웃 옮기기 (align.cpp alignRowsFrom): 하늘 변환 쌍선형 + 땅(그대로 또는 통째 밀림), 지도로 섞음 ----

// align.h sampleCubic: 칸 번호는 원본 안으로 자름
static inline void cubic3(device const float* s0, device const float* s1, device const float* s2, int w, int h,
                          int srcOff, int x, int y, float dx, float dy, thread float* v, int nc = 3) {
  float fx0 = floor(dx), fy0 = floor(dy);
  int ix = x + int(fx0), iy = y + int(fy0);
  float tx = dx - fx0, ty = dy - fy0;
  float kx[4] = {((-tx + 2) * tx - 1) * tx / 2, ((3 * tx - 5) * tx * tx + 2) / 2, ((-3 * tx + 4) * tx + 1) * tx / 2,
                 (tx - 1) * tx * tx / 2};
  float ky[4] = {((-ty + 2) * ty - 1) * ty / 2, ((3 * ty - 5) * ty * ty + 2) / 2, ((-3 * ty + 4) * ty + 1) * ty / 2,
                 (ty - 1) * ty * ty / 2};
  int xs[4];
  for (int i = 0; i < 4; ++i) xs[i] = clamp(ix - 1 + i, 0, w - 1);
  device const float* d[3] = {s0, s1, s2};
  for (int c = 0; c < nc; ++c) {
    float acc = 0;
    for (int j = 0; j < 4; ++j) {
      device const float* row = d[c] + uint(clamp(iy - 1 + j, 0, h - 1) - srcOff) * uint(w);
      float r = 0;
      for (int i = 0; i < 4; ++i) r += kx[i] * row[xs[i]];
      acc += ky[j] * r;
    }
    v[c] = acc;
  }
}

// 위치 = 정수 + 이동량 d 로 받아 쌍선형(float 로 큰 좌표를 더하지 않아 소수점 오차 없음). clamp 는 align.cpp sampleAt
// 과 같음.
static inline void sample3(device const float* s0, device const float* s1, device const float* s2, int w, int h,
                           int srcOff, int x, int y, float dx, float dy, thread float* v, int nc = 3) {
  float fx0 = floor(dx), fy0 = floor(dy);
  int ix = x + int(fx0), iy = y + int(fy0);
  float tx = dx - fx0, ty = dy - fy0;
  if (ix < 0) ix = 0, tx = 0;
  if (ix >= w - 1) ix = w - 1, tx = 0;
  if (iy < 0) iy = 0, ty = 0;
  if (iy >= h - 1) iy = h - 1, ty = 0;
  int x1 = min(ix + 1, w - 1), y1 = min(iy + 1, h - 1);
  uint j0 = uint(iy - srcOff) * uint(w), j1 = uint(y1 - srcOff) * uint(w);
  float wy0 = 1 - ty, wx0 = 1 - tx;
  device const float* d[3] = {s0, s1, s2};
  for (int c = 0; c < nc; ++c) {
    float s = d[c][j0 + ix] * wy0 * wx0;
    s += d[c][j0 + x1] * wy0 * tx;
    s += d[c][j1 + ix] * ty * wx0;
    s += d[c][j1 + x1] * ty * tx;
    v[c] = s;
  }
}

kernel void alignRows(device const float* s0 [[buffer(0)]], device const float* s1 [[buffer(1)]],
                      device const float* s2 [[buffer(2)]], device const float* mask [[buffer(3)]],
                      device float* o0 [[buffer(4)]], device float* o1 [[buffer(5)]], device float* o2 [[buffer(6)]],
                      device const float* sharp [[buffer(7)]], constant WarpParams& pr [[buffer(8)]],
                      uint2 p [[thread_position_in_grid]]) {
  int x = int(p.x), yr = int(p.y);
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
  float m = mask[uint(y) * uint(pr.maskW) + uint(x)];
  float sv[3] = {0, 0, 0}, gv[3] = {0, 0, 0};
  if (m != 0.0f) {
    sample3(s0, s1, s2, w, h, pr.srcOff, x, y, dx, dy, sv, pr.nc);
    float k = pr.hasSharp ? sharp[uint(y) * uint(pr.maskW) + uint(x)] : 0.0f;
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
      uint i = uint(y - pr.srcOff) * uint(w) + uint(x);
      gv[0] = s0[i];
      if (pr.nc == 3) gv[1] = s1[i], gv[2] = s2[i];
    }
  }
  uint o = uint(yr) * uint(w) + uint(x);
  float r[3];
  for (int c = 0; c < 3; ++c) r[c] = m == 1.0f ? sv[c] : m == 0.0f ? gv[c] : m * sv[c] + (1 - m) * gv[c];
  o0[o] = r[0];
  if (pr.nc == 3) o1[o] = r[1], o2[o] = r[2];
}

// ---- 조각마다 맞추기 (flow.cpp): 2배 줄이기 → 단계마다 후보 81개 + 0 차이 합 → 고르기 → 둘레 차이 합, 옮기기 ----
kernel void down2K(device const float* x [[buffer(0)]], device float* out [[buffer(1)]],
                   constant Down2Params& pr [[buffer(2)]], uint2 p [[thread_position_in_grid]]) {
  int i = int(p.x), y = int(p.y);
  if (i >= pr.w || y >= pr.h) return;
  device const float* r0 = x + uint(2 * y) * uint(pr.inW);
  device const float* r1 = r0 + pr.inW;
  out[uint(y) * uint(pr.w) + uint(i)] = ((r0[2 * i] + r0[2 * i + 1]) + (r1[2 * i] + r1[2 * i + 1])) / 4.f;
}

// 2×2 최대(별 남긴 그림 재료) · 최대 − 평균
kernel void max2K(device const float* x [[buffer(0)]], device float* out [[buffer(1)]],
                  constant Down2Params& pr [[buffer(2)]], uint2 p [[thread_position_in_grid]]) {
  int i = int(p.x), y = int(p.y);
  if (i >= pr.w || y >= pr.h) return;
  device const float* r0 = x + uint(2 * y) * uint(pr.inW);
  device const float* r1 = r0 + pr.inW;
  out[uint(y) * uint(pr.w) + uint(i)] = max(max(r0[2 * i], r0[2 * i + 1]), max(r1[2 * i], r1[2 * i + 1]));
}
kernel void peakK(device const float* mx [[buffer(0)]], device const float* mn [[buffer(1)]],
                  device float* out [[buffer(2)]], constant Down2Params& pr [[buffer(3)]],
                  uint2 p [[thread_position_in_grid]]) {
  if (int(p.x) >= pr.w || int(p.y) >= pr.h) return;
  uint i = p.y * uint(pr.w) + p.x;
  out[i] = mx[i] - mn[i];
}

constant int LB = 16; // flow.h LA_BLOCK

// flow.cpp blockSad 와 같은 더하기 순서(세로줄마다 따로 → 차례로 합침)
static inline float bsad(device const float* r, device const float* im, int w, int h, int by, int bx, int cx, int cy) {
  int y0 = by * LB, x0 = bx * LB, sx = x0 + cx;
  float acc[LB];
  for (int k = 0; k < LB; ++k) acc[k] = 0;
  for (int oy = 0; oy < LB; ++oy) {
    device const float* rr = r + uint(y0 + oy) * uint(w) + uint(x0);
    device const float* ir = im + uint(clamp(y0 + oy + cy, 0, h - 1)) * uint(w);
    for (int ox = 0; ox < LB; ++ox) acc[ox] += fabs(rr[ox] - ir[clamp(sx + ox, 0, w - 1)]);
  }
  float s = 0;
  for (int k = 0; k < LB; ++k) s += acc[k];
  return s;
}

static inline int2 baseOf(device const int2* parent, constant BmParams& pr, int bx, int by) {
  if (pr.pny == 0) return int2(0, 0);
  return parent[uint(min(by / 2, pr.pny - 1)) * uint(pr.pnx) + uint(min(bx / 2, pr.pnx - 1))] * 2;
}

// 단계마다 후보 차이 합: 묶음 하나 = 조각 하나. 후보 k = (dy + S)(2S + 1) + (dx + S), 마지막 = 0(S = pr.search ≤ BM_S).
// 후보가 같은 바탕(base) ± S 라 이웃 장 (16 + 2·BM_S)² 칸과 기준 조각을 묶음 메모리에 한 번만 올리고 스레드마다 후보
// 하나(마지막 스레드 = 0, 장에서 바로). 더하는 순서는 bsad 와 같음.
constant int BM_S = 4;               // flow.h LA_SEARCH(단계마다 찾는 칸 최대)
constant int BM_WIN = LB + 2 * BM_S; // 24
kernel void bmSadTile(device const float* r [[buffer(0)]], device const float* im [[buffer(1)]],
                      device const int2* parent [[buffer(2)]], device float* sad [[buffer(3)]],
                      constant BmParams& pr [[buffer(4)]], uint2 g [[threadgroup_position_in_grid]],
                      uint2 tl [[thread_position_in_threadgroup]], uint2 tn [[threads_per_threadgroup]]) {
  uint t = tl.x, nt = tn.x;
  threadgroup float rb[LB * LB];
  threadgroup float wb[BM_WIN * BM_WIN];
  int bx = int(g.x), by = int(g.y);
  int y0 = by * LB, x0 = bx * LB;
  int2 base = baseOf(parent, pr, bx, by);
  for (uint i = t; i < uint(LB * LB); i += nt) rb[i] = r[uint(y0 + int(i) / LB) * uint(pr.w) + uint(x0 + int(i) % LB)];
  for (uint i = t; i < uint(BM_WIN * BM_WIN); i += nt) {
    int yy = clamp(y0 + base.y - BM_S + int(i) / BM_WIN, 0, pr.h - 1),
        xx = clamp(x0 + base.x - BM_S + int(i) % BM_WIN, 0, pr.w - 1);
    wb[i] = im[uint(yy) * uint(pr.w) + uint(xx)];
  }
  threadgroup_barrier(mem_flags::mem_threadgroup);
  int side = 2 * pr.search + 1, nc = side * side + 1, k = int(t), off = BM_S - pr.search;
  if (k >= nc) return;
  float v;
  if (k == nc - 1) {
    v = bsad(r, im, pr.w, pr.h, by, bx, 0, 0);
  } else {
    int dx = k % side + off, dy = k / side + off; // 묶음 칸 안 자리(= 후보 + BM_S)
    float acc[LB];
    for (int q = 0; q < LB; ++q) acc[q] = 0;
    for (int oy = 0; oy < LB; ++oy) {
      threadgroup const float* rr = rb + oy * LB;
      threadgroup const float* ww = wb + (oy + dy) * BM_WIN + dx;
      for (int ox = 0; ox < LB; ++ox) acc[ox] += fabs(rr[ox] - ww[ox]);
    }
    v = 0;
    for (int q = 0; q < LB; ++q) v += acc[q];
  }
  sad[(uint(by) * uint(pr.nx) + uint(bx)) * uint(nc) + uint(k)] = v;
}

// 조각마다 후보 차이 합(평균 그림 a + 별 남긴 그림 b) 을 둘레 조각 같은 후보 칸과 더함. 순서는 flow.cpp searchCpu 와
// 같음.
constant int BM_AGG = 1; // flow.h LA_AGG
kernel void bmAgg(device const float* a [[buffer(0)]], device const float* b [[buffer(1)]],
                  device float* out [[buffer(2)]], constant BmParams& pr [[buffer(3)]],
                  constant int& hasB [[buffer(4)]], uint2 p [[thread_position_in_grid]]) {
  int bx = int(p.x), by = int(p.y);
  if (bx >= pr.nx || by >= pr.ny) return;
  int side = 2 * pr.search + 1, nc = side * side + 1;
  for (int k = 0; k < nc; ++k) {
    float acc = 0;
    for (int j = -BM_AGG; j <= BM_AGG; ++j)
      for (int i = -BM_AGG; i <= BM_AGG; ++i) {
        uint n =
            (uint(clamp(by + j, 0, pr.ny - 1)) * uint(pr.nx) + uint(clamp(bx + i, 0, pr.nx - 1))) * uint(nc) + uint(k);
        float v = a[n];
        if (hasB) v += b[n];
        acc += v;
      }
    out[(uint(by) * uint(pr.nx) + uint(bx)) * uint(nc) + uint(k)] = acc;
  }
}

kernel void bmPick(device const float* sad [[buffer(0)]], device const int2* parent [[buffer(1)]],
                   device int2* vec [[buffer(2)]], constant BmParams& pr [[buffer(3)]],
                   constant float& bias [[buffer(4)]], uint2 p [[thread_position_in_grid]]) {
  int bx = int(p.x), by = int(p.y);
  if (bx >= pr.nx || by >= pr.ny) return;
  int side = 2 * pr.search + 1, nc = side * side + 1;
  device const float* s = sad + (uint(by) * uint(pr.nx) + uint(bx)) * uint(nc);
  int2 base = baseOf(parent, pr, bx, by), bestV = base;
  float best = INFINITY;
  for (int k = 0; k < nc - 1; ++k)
    if (s[k] < best) best = s[k], bestV = base + int2(k % side - pr.search, k / side - pr.search);
  if (s[nc - 1] <= best * bias) bestV = int2(0, 0);
  vec[uint(by) * uint(pr.nx) + uint(bx)] = bestV;
}

// 원본 단계: 조각마다 (vx, vy, 최선, x−1, x+1, y−1, y+1) 7개
kernel void bmAround(device const float* r [[buffer(0)]], device const float* im [[buffer(1)]],
                     device const int2* vec [[buffer(2)]], device float* out [[buffer(3)]],
                     constant BmParams& pr [[buffer(4)]], uint2 p [[thread_position_in_grid]]) {
  int bx = int(p.x) / 5, k = int(p.x) % 5, by = int(p.y);
  if (bx >= pr.nx || by >= pr.ny) return;
  uint i = uint(by) * uint(pr.nx) + uint(bx);
  int2 c = vec[i];
  const int2 d[5] = {int2(0, 0), int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
  out[i * 7 + 2 + uint(k)] = bsad(r, im, pr.w, pr.h, by, bx, c.x + d[k].x, c.y + d[k].y);
  if (k == 0) out[i * 7] = float(c.x), out[i * 7 + 1] = float(c.y);
}

// flow.cpp flowWarpRows: 조각 중심 밀림을 쌍선형으로 늘려(float) 쌍선형 옮기기
kernel void flowWarp(device const float* s0 [[buffer(0)]], device const float* s1 [[buffer(1)]],
                     device const float* s2 [[buffer(2)]], device const float* fdx [[buffer(3)]],
                     device const float* fdy [[buffer(4)]], device float* o0 [[buffer(5)]],
                     device float* o1 [[buffer(6)]], device float* o2 [[buffer(7)]],
                     constant FlowParams& pr [[buffer(8)]], uint2 p [[thread_position_in_grid]]) {
  int x = int(p.x), yr = int(p.y);
  if (x >= pr.w || yr >= pr.rows) return;
  int y = yr + pr.r0;
  float gy = clamp((float(y) + 0.5f) / float(LB) - 0.5f, 0.0f, float(pr.nby - 1));
  float gx = clamp((float(x) + 0.5f) / float(LB) - 0.5f, 0.0f, float(pr.nbx - 1));
  int y0 = int(gy), x0 = int(gx), y1 = min(y0 + 1, pr.nby - 1), x1 = min(x0 + 1, pr.nbx - 1);
  float ty = gy - float(y0), tx = gx - float(x0);
  uint i00 = uint(y0) * uint(pr.nbx) + uint(x0), i01 = uint(y0) * uint(pr.nbx) + uint(x1);
  uint i10 = uint(y1) * uint(pr.nbx) + uint(x0), i11 = uint(y1) * uint(pr.nbx) + uint(x1);
  float w00 = (1 - ty) * (1 - tx), w01 = (1 - ty) * tx, w10 = ty * (1 - tx), w11 = ty * tx;
  float dx = fdx[i00] * w00 + fdx[i01] * w01 + fdx[i10] * w10 + fdx[i11] * w11;
  float dy = fdy[i00] * w00 + fdy[i01] * w01 + fdy[i10] * w10 + fdy[i11] * w11;
  float v[3];
  sample3(s0, s1, s2, pr.w, pr.fullH, pr.srcOff, x, y, dx, dy, v);
  uint o = uint(yr) * uint(pr.w) + uint(x);
  o0[o] = v[0], o1[o] = v[1], o2[o] = v[2];
}
