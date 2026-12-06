#include "flow.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "align.h"
#include "gpu/gpu.h"
#include "parallel.h"
#include "prof.h"

namespace vn {

namespace {

Plane down2(const Plane& x) {
  Plane o(x.h / 2, x.w / 2, uninit);
  parallelFor(o.h, [&](int a, int b) {
    for (int y = a; y < b; ++y) {
      const float* r0 = x.row(2 * y);
      const float* r1 = x.row(2 * y + 1);
      float* d = o.row(y);
      for (int i = 0; i < o.w; ++i) d[i] = ((r0[2 * i] + r0[2 * i + 1]) + (r1[2 * i] + r1[2 * i + 1])) / 4.f;
    }
  });
  return o;
}

Plane max2(const Plane& x) {
  Plane o(x.h / 2, x.w / 2, uninit);
  parallelFor(o.h, [&](int a, int b) {
    for (int y = a; y < b; ++y) {
      const float* r0 = x.row(2 * y);
      const float* r1 = x.row(2 * y + 1);
      float* d = o.row(y);
      for (int i = 0; i < o.w; ++i)
        d[i] = std::max(std::max(r0[2 * i], r0[2 * i + 1]), std::max(r1[2 * i], r1[2 * i + 1]));
    }
  });
  return o;
}

Plane minus(const Plane& a, const Plane& b) {
  Plane o(a.h, a.w, uninit);
  for (size_t i = 0; i < o.v.size(); ++i) o.v[i] = a.v[i] - b.v[i];
  return o;
}

// 조각 (by, bx) 를 (cx, cy) 만큼 옮긴 img 와의 차이 합. img 쪽은 가장자리 화소로 늘림(_block_sad 의 clip).
// 세로줄(같은 칸)끼리 따로 더한 뒤 차례로 합침 — GPU 판(kernels.metal bsad)과 더하는 순서가 같아 값도 같음.
float blockSad(const Plane& r, const Plane& im, int by, int bx, int cx, int cy) {
  constexpr int B = LA_BLOCK;
  int y0 = by * B, x0 = bx * B, sx = x0 + cx;
  bool inX = sx >= 0 && sx + B <= im.w;
  float acc[B] = {};
  for (int oy = 0; oy < B; ++oy) {
    const float* rr = r.row(y0 + oy) + x0;
    const float* ir = im.row(std::clamp(y0 + oy + cy, 0, im.h - 1));
    if (inX) {
      const float* is = ir + sx;
      for (int ox = 0; ox < B; ++ox) acc[ox] += std::fabs(rr[ox] - is[ox]);
    } else {
      for (int ox = 0; ox < B; ++ox) acc[ox] += std::fabs(rr[ox] - ir[std::clamp(sx + ox, 0, im.w - 1)]);
    }
  }
  float s = 0;
  for (float v : acc) s += v;
  return s;
}

// 찾기 단계 그림: 1.. 단계(0 = 원본, 복사 안 함) 2×2 평균, rp·ip = 별 남긴 그림(2×2 최대 − 평균, LA_PEAK_FROM.. 단계만,
// 앞은 빈 것)
struct FlowPyramid {
  std::vector<Plane> rs, is, rp, ip;
};

FlowPyramid flowPyramid(const Plane& refY, const Plane& imgY, int levels) {
  FlowPyramid p;
  Plane rmax, imax;
  for (int lv = 1; lv < levels; ++lv) {
    p.rs.push_back(down2(lv == 1 ? refY : p.rs.back()));
    p.is.push_back(down2(lv == 1 ? imgY : p.is.back()));
    rmax = max2(lv == 1 ? refY : rmax);
    imax = max2(lv == 1 ? imgY : imax);
    p.rp.push_back(lv >= LA_PEAK_FROM ? minus(rmax, p.rs.back()) : Plane());
    p.ip.push_back(lv >= LA_PEAK_FROM ? minus(imax, p.is.back()) : Plane());
  }
  return p;
}

// 굵은 단계에서 고른 밀림(vx·vy, 조각 ny × nx — ny = 0 이면 없음): 이 단계 조각 (y, x) 의 출발점 = 부모 조각 밀림 × 2
struct ParentFlow {
  const std::vector<int>& vx;
  const std::vector<int>& vy;
  int ny, nx;
  void base(int y, int x, int& ox, int& oy) const {
    ox = oy = 0;
    if (ny > 0) { // 굵은 단계의 부모 조각(한 단계 = 절반)
      size_t p = size_t(std::min(y / 2, ny - 1)) * nx + std::min(x / 2, nx - 1);
      ox = 2 * vx[p], oy = 2 * vy[p];
    }
  }
};

// 조각마다 후보 차이 합(GPU bmSadTile 과 같은 배치). 후보 k = (dy + S)·side + (dx + S), 마지막 = 0.
// rp·ip 가 있으면 별 남긴 그림 차이 합도 더함
std::vector<float> levelSads(const Plane& r, const Plane& im, const Plane* rp, const Plane* ip, int S,
                             const ParentFlow& par) {
  constexpr int B = LA_BLOCK;
  const int side = 2 * S + 1, nc = side * side + 1;
  int ny = r.h / B, nx = r.w / B;
  std::vector<float> sad(size_t(ny) * nx * nc);
  parallelFor(ny, [&](int a, int b) {
    for (int y = a; y < b; ++y)
      for (int x = 0; x < nx; ++x) {
        int ox, oy;
        par.base(y, x, ox, oy);
        float* o = &sad[(size_t(y) * nx + x) * nc];
        for (int k = 0; k < nc; ++k) {
          int cx = k == nc - 1 ? 0 : ox + k % side - S, cy = k == nc - 1 ? 0 : oy + k / side - S;
          float v = blockSad(r, im, y, x, cx, cy);
          if (rp) v += blockSad(*rp, *ip, y, x, cx, cy);
          o[k] = v;
        }
      }
  });
  return sad;
}

// 둘레 조각 같은 후보 칸 차이 합을 더함(GPU bmAgg 와 같은 순서) → 고르기. 0 밀림이 가장 좋은 것의 bias 배 안이면 0
void pickFlows(const std::vector<float>& sad, int ny, int nx, int S, float bias, const ParentFlow& par,
               std::vector<int>& bx, std::vector<int>& byv) {
  const int side = 2 * S + 1, nc = side * side + 1;
  bx.assign(size_t(ny) * nx, 0);
  byv.assign(size_t(ny) * nx, 0);
  parallelFor(ny, [&](int a, int b) {
    std::vector<float> ag(nc);
    for (int y = a; y < b; ++y)
      for (int x = 0; x < nx; ++x) {
        std::fill(ag.begin(), ag.end(), 0.f);
        for (int j = -LA_AGG; j <= LA_AGG; ++j)
          for (int i = -LA_AGG; i <= LA_AGG; ++i) {
            const float* s = &sad[(size_t(std::clamp(y + j, 0, ny - 1)) * nx + std::clamp(x + i, 0, nx - 1)) * nc];
            for (int k = 0; k < nc; ++k) ag[k] += s[k];
          }
        int ox, oy;
        par.base(y, x, ox, oy);
        float best = std::numeric_limits<float>::infinity();
        int bxv = ox, byy = oy;
        for (int k = 0; k < nc - 1; ++k)
          if (ag[k] < best) best = ag[k], bxv = ox + k % side - S, byy = oy + k / side - S;
        if (ag[nc - 1] <= best * bias) bxv = byy = 0;
        bx[size_t(y) * nx + x] = bxv;
        byv[size_t(y) * nx + x] = byy;
      }
  });
}

// 고른 밀림 둘레(가운데·좌·우·위·아래) 원본 차이 합(소수 자리 맞추기용)
void finalSads(const Plane& refY, const Plane& imgY, const std::vector<int>& vx, const std::vector<int>& vy,
               std::vector<float>& sads) {
  constexpr int B = LA_BLOCK;
  int ny = refY.h / B, nx = refY.w / B;
  sads.resize(size_t(ny) * nx * 5);
  parallelFor(ny, [&](int a, int b) {
    for (int y = a; y < b; ++y)
      for (int x = 0; x < nx; ++x) {
        size_t i = size_t(y) * nx + x;
        int cx = vx[i], cy = vy[i];
        float* o = &sads[i * 5];
        o[0] = blockSad(refY, imgY, y, x, cx, cy);
        o[1] = blockSad(refY, imgY, y, x, cx - 1, cy);
        o[2] = blockSad(refY, imgY, y, x, cx + 1, cy);
        o[3] = blockSad(refY, imgY, y, x, cx, cy - 1);
        o[4] = blockSad(refY, imgY, y, x, cx, cy + 1);
      }
  });
}

void searchCpu(const Plane& refY, const Plane& imgY, const std::vector<int>& plan, float bias, std::vector<int>& vx,
               std::vector<int>& vy, std::vector<float>& sads) {
  constexpr int B = LA_BLOCK;
  const int levels = int(plan.size());
  FlowPyramid pyr = flowPyramid(refY, imgY, levels);
  int pny = 0, pnx = 0;
  for (int lv = levels - 1; lv >= 0; --lv) {
    const Plane& r = lv == 0 ? refY : pyr.rs[lv - 1];
    const Plane& im = lv == 0 ? imgY : pyr.is[lv - 1];
    const bool peak = lv >= LA_PEAK_FROM;
    int ny = r.h / B, nx = r.w / B;
    if (ny == 0 || nx == 0) continue; // 이 단계가 조각보다 작음: 다음 단계는 0 에서 시작
    ParentFlow par{vx, vy, pny, pnx};
    std::vector<float> sad =
        levelSads(r, im, peak ? &pyr.rp[lv - 1] : nullptr, peak ? &pyr.ip[lv - 1] : nullptr, plan[lv], par);
    std::vector<int> bx, byv;
    pickFlows(sad, ny, nx, plan[lv], bias, par, bx, byv);
    vx = std::move(bx);
    vy = std::move(byv);
    pny = ny, pnx = nx;
  }
  finalSads(refY, imgY, vx, vy, sads);
}

double subpixel(double s0, double sm, double sp) {
  double den = sm - 2 * s0 + sp;
  return den > 0 ? std::clamp(0.5 * (sm - sp) / std::max(den, 1e-12), -0.5, 0.5) : 0.0;
}

} // namespace

std::vector<int> searchPlan(int reach) {
  reach = std::max(reach, 1);
  int levels = 1;
  while (levels < LA_MAX_LEVELS && LA_SEARCH * ((1 << levels) - 1) < reach) ++levels;
  int finer = LA_SEARCH * ((1 << (levels - 1)) - 1), step = 1 << (levels - 1);
  std::vector<int> plan(levels, LA_SEARCH);
  plan.back() = std::clamp((reach - finer + step - 1) / step, 1, LA_SEARCH);
  return plan;
}

int localReach(int knob, int window) {
  if (knob > 0) return knob;
  return std::max(LA_REACH, LA_REACH / 2 * ((window - 1) / 2));
}

BlockFlow blockMotion(const Plane& refY, const Plane& imgY, int reach, double still) {
  VN_PROF("align.blockMotion");
  BlockFlow f;
  int ny = refY.h / LA_BLOCK, nx = refY.w / LA_BLOCK;
  if (ny == 0 || nx == 0) return f;
  const std::vector<int> plan = searchPlan(reach);
  const float bias = float(1.0 + still / 100.0);
  std::vector<int> vx, vy;
  std::vector<float> sads; // 조각마다 최선·x−1·x+1·y−1·y+1 차이 합
  if (!(gpu::worthIt(refY.size()) && gpu::blockSearch(refY, imgY, plan, bias, vx, vy, sads))) {
    gpu::toHost(refY);
    gpu::toHost(imgY);
    searchCpu(refY, imgY, plan, bias, vx, vy, sads);
  }
  f.nby = ny, f.nbx = nx;
  f.dx.resize(size_t(ny) * nx);
  f.dy.resize(size_t(ny) * nx);
  for (size_t i = 0; i < f.dx.size(); ++i) { // 최선 둘레 차이 합에 포물선 → 소수점 밀림(±0.5)
    const float* o = &sads[i * 5];
    f.dx[i] = vx[i] + subpixel(o[0], o[1], o[2]);
    f.dy[i] = vy[i] + subpixel(o[0], o[3], o[4]);
  }
  auto [mn, mx] = std::minmax_element(f.dy.begin(), f.dy.end());
  f.minDy = *mn, f.maxDy = *mx;
  return f;
}

// 화소 (x, y) 의 밀림(dense_flow 와 같은 식)
static void flowAt(const BlockFlow& f, int x, int y, float& dx, float& dy) {
  double gy = std::clamp((y + 0.5) / LA_BLOCK - 0.5, 0.0, double(f.nby - 1));
  double gx = std::clamp((x + 0.5) / LA_BLOCK - 0.5, 0.0, double(f.nbx - 1));
  int y0 = int(gy), x0 = int(gx);
  int y1 = std::min(y0 + 1, f.nby - 1), x1 = std::min(x0 + 1, f.nbx - 1);
  double ty = gy - y0, tx = gx - x0;
  size_t i00 = size_t(y0) * f.nbx + x0, i01 = size_t(y0) * f.nbx + x1, i10 = size_t(y1) * f.nbx + x0,
         i11 = size_t(y1) * f.nbx + x1;
  auto mix = [&](const std::vector<double>& v) {
    return float(v[i00] * (1 - ty) * (1 - tx) + v[i01] * (1 - ty) * tx + v[i10] * ty * (1 - tx) + v[i11] * ty * tx);
  };
  dx = mix(f.dx);
  dy = mix(f.dy);
}

void flowSourceRows(const BlockFlow& f, int h, int r0, int r1, int& s0, int& s1) {
  if (f.empty()) {
    s0 = r0, s1 = r1;
    return;
  }
  // 화소 밀림은 조각 밀림의 쌍선형이라 조각 최소·최대 안. float 반올림 몫으로 한 줄씩 더
  s0 = std::clamp(int(std::floor(r0 + f.minDy)) - 1, 0, h - 1);
  s1 = std::clamp(int(std::floor(r1 - 1 + f.maxDy)) + 3, s0 + 1, h);
  s0 = std::min(s0, r0), s1 = std::max(s1, r1);
}

Image flowWarpRows(const Image& img, int fullH, int srcOff, const BlockFlow& f, int r0, int r1) {
  if (f.empty()) return rowsOf(img, r0 - srcOff, r1 - srcOff);
  if (gpu::worthIt(img[0].size())) {
    Image o;
    if (gpu::flowWarpRows(img, fullH, srcOff, f, r0, r1, o)) return o;
  }
  gpu::toHost(img);
  VN_PROF("align.flowWarp");
  int w = img[0].w;
  const float* d[3] = {img[0].v.data(), img[1].v.data(), img[2].v.data()};
  Image out{Plane(r1 - r0, w, uninit), Plane(r1 - r0, w, uninit), Plane(r1 - r0, w, uninit)};
  parallelFor(r1 - r0, [&](int a, int b) {
    float v[3];
    for (int y = a + r0; y < b + r0; ++y)
      for (int x = 0; x < w; ++x) {
        float fx, fy;
        flowAt(f, x, y, fx, fy);
        // 파이썬: 좌표(float32) + 밀림(float32) 을 float32 로 더한 뒤 보간
        sampleAt(d, 3, fullH, w, srcOff, {double(float(x) + fx), double(float(y) + fy)}, v);
        size_t o = size_t(y - r0) * w + x;
        for (int c = 0; c < 3; ++c) out[c].v[o] = v[c];
      }
  });
  return out;
}

Image alignLocal(const Image& img, const BlockFlow& f) { return flowWarpRows(img, img[0].h, 0, f, 0, img[0].h); }

} // namespace vn
