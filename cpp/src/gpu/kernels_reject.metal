// kernels.metal 뒤에 차례대로 이어 붙는 셰이더(CMake 가 합침 — 앞 파일의 상수·함수를 씀): 강하게 화소 단계·잔상 밝은
// 것만.
// ---- 강하게 화소 단계 (stack_reject.cpp reject): 가운데 값 → 잘라 평균 → 움직이는 곳 시간 무게 평균 쪽으로. double
// 대신 float ----
kernel void rejectK(device const float* f0 [[buffer(0)]], device const float* f1 [[buffer(1)]],
                    device const float* f2 [[buffer(2)]], device const float* f3 [[buffer(3)]],
                    device const float* f4 [[buffer(4)]], device const float* f5 [[buffer(5)]],
                    device const float* f6 [[buffer(6)]], device const float* f7 [[buffer(7)]],
                    device const float* f8 [[buffer(8)]], device const float* t0 [[buffer(9)]],
                    device const float* t1 [[buffer(10)]], device const float* t2 [[buffer(11)]],
                    device const float* t3 [[buffer(12)]], device const float* t4 [[buffer(13)]],
                    device const float* t5 [[buffer(14)]], device const float* t6 [[buffer(15)]],
                    device const float* t7 [[buffer(16)]], device const float* t8 [[buffer(17)]],
                    device const float* sg [[buffer(18)]], device const float* move [[buffer(19)]],
                    device const float* sfree [[buffer(20)]], device const float* stars [[buffer(21)]],
                    device float* out [[buffer(22)]], device float* kept [[buffer(23)]],
                    constant RejP& pr [[buffer(24)]], uint2 p [[thread_position_in_grid]]) {
  if (int(p.x) >= pr.w || int(p.y) >= pr.h) return;
  uint i = p.y * uint(pr.w) + p.x;
  device const float* F[RJ_MAX] = {f0, f1, f2, f3, f4, f5, f6, f7, f8};
  int n = pr.n;
  float v[RJ_MAX], t[RJ_MAX];
  for (int f = 0; f < n; ++f) t[f] = v[f] = F[f][i];
  for (int a = 1; a < n; ++a) { // stats.h medianSmall 과 같은 끼워 넣기 정렬
    float x = t[a];
    int j = a - 1;
    for (; j >= 0 && t[j] > x; --j) t[j + 1] = t[j];
    t[j + 1] = x;
  }
  float center = n % 2 ? t[n / 2] : (t[n / 2 - 1] + t[n / 2]) / 2.0f;
  float ks = pr.k * sg[i];
  for (int it = 0; it < pr.iters; ++it) {
    float lo = center - ks, hi = center + ks, s = 0;
    for (int f = 0; f < n; ++f) s += clamp(v[f], lo, hi);
    center = s / float(n);
  }
  int kp = 0;
  for (int f = 0; f < n; ++f) kp += fabs(v[f] - center) <= ks;
  uint hi2 = (p.y / 2) * uint(pr.halfW) + p.x / 2;
  float am = move[hi2];
  if (am > 0) {
    float tri = 0;
    for (int f = 0; f < n; ++f) tri += pr.tw[f] * v[f];
    if (pr.hasStill) {
      device const float* T[RJ_MAX] = {t0, t1, t2, t3, t4, t5, t6, t7, t8};
      float ts = 0;
      for (int f = 0; f < n; ++f) ts += pr.tw[f] * T[f][i];
      float b = sfree[hi2];
      if (pr.hasStars) b *= 1.0f - stars[i];
      tri += b * (ts - tri);
    }
    center += am * (tri - center);
  }
  out[i] = center;
  if (pr.hasKept) kept[i] = float(kp) / float(n);
}

// ---- 잔상 밝은 것만 (stack_echo.cpp echoWhole): base 와 fade·장 중 밝기 가장 큰 화소. 밝기 평면(isY)에서 고른 장을
// pick 에 적고 색 평면이 따라 씀 ----
kernel void echoWholeK(device const float* f0 [[buffer(0)]], device const float* f1 [[buffer(1)]],
                       device const float* f2 [[buffer(2)]], device const float* f3 [[buffer(3)]],
                       device const float* f4 [[buffer(4)]], device const float* f5 [[buffer(5)]],
                       device const float* f6 [[buffer(6)]], device const float* f7 [[buffer(7)]],
                       device const float* f8 [[buffer(8)]], device const float* base [[buffer(9)]],
                       device float* out [[buffer(10)]], device int* pick [[buffer(11)]],
                       constant EchoP& pr [[buffer(12)]], uint2 p [[thread_position_in_grid]]) {
  if (int(p.x) >= pr.w || int(p.y) >= pr.h) return;
  uint i = p.y * uint(pr.w) + p.x;
  device const float* F[RJ_MAX] = {f0, f1, f2, f3, f4, f5, f6, f7, f8};
  int k = -1;
  if (pr.isY) {
    float best = base[i];
    for (int f = 0; f < pr.n; ++f) {
      if (pr.fade[f] <= 0) continue;
      float c = pr.fade[f] * F[f][i];
      if (c > best) {
        best = c;
        k = f;
      }
    }
    pick[i] = k;
  } else {
    k = pick[i];
  }
  out[i] = k < 0 ? base[i] : pr.fade[k] * F[k][i];
}
