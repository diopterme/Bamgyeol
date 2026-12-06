#include "dust.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <vector>

#include "filters.h"
#include "gpu/gpu.h"
#include "morph.h"
#include "parallel.h"
#include "stats.h"

namespace vn {

Mask onlyThin(const Mask& m) {
  Mask thick = dilateBox(erodeBox(m, DU_THICK), DU_THICK);
  if (!any(thick)) return m;
  auto lab = label4(m);
  std::vector<char> bad(*std::max_element(lab.begin(), lab.end()) + 1, 0);
  for (size_t i = 0; i < thick.size(); ++i)
    if (thick.v[i]) bad[lab[i]] = 1;
  Mask near = dilateCross(thick, 2 * DU_THICK);
  Mask out(m.h, m.w);
  for (size_t i = 0; i < m.size(); ++i) out.v[i] = m.v[i] && !(lab[i] > 0 && bad[lab[i]]) && !near.v[i];
  return out;
}

namespace {

// 이웃 장들 c 채널의 점마다 가운데 값
Plane medianOf(const Frames& nb, int c) {
  int h = (*nb[0])[c].h, w = (*nb[0])[c].w;
  size_t n = nb.size();
  Plane m(h, w);
  parallelFor(h, [&](int a, int b) {
    std::vector<float> v(n);
    for (size_t i = size_t(a) * w; i < size_t(b) * w; ++i) {
      for (size_t k = 0; k < n; ++k) v[k] = (*nb[k])[c].v[i];
      m.v[i] = medianAny(v.data(), int(n));
    }
  });
  return m;
}

// 점 i(이웃 장 안 번호): 앞뒤끼리 일치하나(agree), 이 장이 얼마나 튀나(zp). y = 이 장 밝기, s = 노이즈, z = |y −
// 가운데|/s.
void judge(const Frames& nb, size_t i, float y, double s, double z, double tail, bool pairs, char& agree, double& zp) {
  size_t n = nb.size();
  double lim = DU_AGREE_K * tail * s;
  if (pairs) {
    bool ok = true;
    double best = INFINITY;
    for (size_t k = 0; k < n / 2; ++k) {
      float pa = (*nb[k])[0].v[i], pb = (*nb[n - 1 - k])[0].v[i];
      ok = ok && std::fabs(double(pa - pb)) < lim;
      best = std::min(best, std::fabs(double(y - (pa + pb) / 2.f)) / s);
    }
    agree = ok;
    zp = best;
  } else {
    float lo = (*nb[0])[0].v[i], hi = lo;
    for (size_t k = 1; k < n; ++k) lo = std::min(lo, (*nb[k])[0].v[i]), hi = std::max(hi, (*nb[k])[0].v[i]);
    agree = double(hi - lo) < lim;
    zp = z;
  }
}

// 줄 지도 + 점 판정 → 지울 자리(키우기 → 굵은 덩어리 빼기 → 넓히기)
Mask finishMask(Mask lines, const Mask& hit, const Mask& grow) {
  for (size_t i = 0; i < lines.size(); ++i) lines.v[i] = lines.v[i] || hit.v[i];
  for (int it = 0; it < DU_MAX_GROW; ++it) {
    Mask d = dilateCross(lines);
    for (size_t i = 0; i < lines.size(); ++i) lines.v[i] = (d.v[i] && grow.v[i]) || lines.v[i];
  }
  return dilateCross(onlyThin(lines));
}

} // namespace

DustResult findDust(const Image& frame, const Frames& nb, const Image& sigma, bool careful) {
  int h = frame[0].h, w = frame[0].w;
  size_t n = nb.size(), hw = size_t(h) * w;
  DustResult r;
  for (int c = 0; c < 3; ++c) r.med[c] = medianOf(nb, c);
  const Plane &y = frame[0], &my = r.med[0];
  std::vector<double> s(hw), z(hw);
  for (size_t i = 0; i < hw; ++i) {
    s[i] = sigma[0].v[i];
    z[i] = std::fabs(double(y.v[i] - my.v[i])) / s[i];
  }
  double tail = std::max(1.0, percentile(z, DU_TAIL_PCT) / DU_GAUSS_Q99);
  std::vector<char> agree(hw);
  std::vector<double> zp(hw);
  bool pairs = careful && n >= 2;
  for (size_t i = 0; i < hw; ++i) judge(nb, i, y.v[i], s[i], z[i], tail, pairs, agree[i], zp[i]);
  PlaneD lz(h, w);
  for (size_t i = 0; i < hw; ++i) lz.v[i] = (agree[i] ? double(y.v[i] - my.v[i]) : 0.0) / (tail * s[i]);
  Mask hit(h, w), grow(h, w);
  for (size_t i = 0; i < hw; ++i) {
    hit.v[i] = zp[i] > DU_DUST_K * tail && agree[i];
    grow.v[i] = zp[i] > DU_GROW_K * tail && agree[i];
  }
  r.mask = finishMask(findLines(lz), hit, grow);
  return r;
}

Image removeDust(const Image& frame, const Frames& nb, const Image& sigma, bool careful, Mask* maskOut) {
  DustResult d = findDust(frame, nb, sigma, careful);
  Image out = frame;
  for (int c = 0; c < 3; ++c)
    for (size_t i = 0; i < d.mask.size(); ++i)
      if (d.mask.v[i]) out[c].v[i] = d.med[c].v[i];
  if (maskOut) *maskOut = std::move(d.mask);
  return out;
}

static double lineClip(const PlaneD& z, size_t i) { return std::clamp(z.v[i], -DU_LINE_CLIP, DU_LINE_CLIP); }

// 각도 ai 로 짧은 선을 따라 더한 점수(np.roll 순환 밀기)의 [y0, y1) 줄
static PlaneD lineSumRows(const PlaneD& zin, int ai, int y0, int y1) {
  int h = zin.h, w = zin.w, half = DU_LINE_LEN / 2;
  double a = std::numbers::pi * ai / DU_LINE_ANGLES;
  PlaneD acc(y1 - y0, w);
  for (int k = -half; k <= half; ++k) {
    // round 는 파이썬처럼 짝수 쪽(nearbyint)
    int sy = int(std::nearbyint(k * std::sin(a))), sx = int(std::nearbyint(k * std::cos(a)));
    parallelFor(y1 - y0, [&](int r0, int r1) {
      for (int r = r0; r < r1; ++r) {
        size_t yy = size_t(((y0 + r - sy) % h + h) % h);
        for (int x = 0; x < w; ++x) acc.at(r, x) += lineClip(zin, yy * w + ((x - sx) % w + w) % w);
      }
    });
  }
  return acc;
}

// 각도마다 점수 퍼짐(spread). 한 번에(whole)면 각도 합을 다시 안 만들고 바로 최대(|합| ÷ 퍼짐)를 bestWhole 에 쌓음
static std::vector<double> lineSpreads(const PlaneD& zin, int rows, bool whole, PlaneD& bestWhole) {
  int h = zin.h, w = zin.w;
  std::vector<double> spread(DU_LINE_ANGLES);
  std::vector<double> ab(size_t(h) * w);
  for (int ai = 0; ai < DU_LINE_ANGLES; ++ai) {
    for (int y0 = 0; y0 < h; y0 += rows) {
      PlaneD acc = lineSumRows(zin, ai, y0, std::min(h, y0 + rows));
      for (size_t i = 0; i < acc.size(); ++i) ab[size_t(y0) * w + i] = std::fabs(acc.v[i]);
    }
    std::vector<double> tmp = whole ? ab : std::vector<double>();
    spread[ai] = MAD_TO_SIGMA_D * medianInPlace(whole ? tmp : ab) + 1e-9;
    if (whole)
      for (size_t i = 0; i < ab.size(); ++i) bestWhole.v[i] = std::max(bestWhole.v[i], ab[i] / spread[ai]);
  }
  return spread;
}

// 줄 찾기: 각도마다 짧은 선을 따라 더한 점수(np.roll 순환 밀기)가 퍼짐의 DU_LINE_K 배를 넘는 곳 + 둘레.
// rows < 장 높이면 띠마다(각도마다 두 번 계산 — 장 전체 각도별 합을 안 듦), 아니면 한 번에. 더하는 순서는 같아 값 같음.
static Mask linesIn(const PlaneD& zin, int rows) {
  int h = zin.h, w = zin.w, half = DU_LINE_LEN / 2;
  bool whole = rows >= h;
  PlaneD bestWhole(whole ? h : 0, w);
  std::vector<double> spread = lineSpreads(zin, rows, whole, bestWhole);
  Mask hit(h, w);
  if (whole) {
    for (size_t i = 0; i < hit.size(); ++i) hit.v[i] = bestWhole.v[i] > DU_LINE_K;
  } else {
    for (int y0 = 0; y0 < h; y0 += rows) {
      int y1 = std::min(h, y0 + rows);
      PlaneD best(y1 - y0, w);
      for (int ai = 0; ai < DU_LINE_ANGLES; ++ai) {
        PlaneD acc = lineSumRows(zin, ai, y0, y1);
        for (size_t i = 0; i < acc.size(); ++i) best.v[i] = std::max(best.v[i], std::fabs(acc.v[i]) / spread[ai]);
      }
      for (size_t i = 0; i < best.size(); ++i) hit.v[size_t(y0) * w + i] = best.v[i] > DU_LINE_K;
    }
  }
  Mask d = dilateCross(hit, half / 2);
  for (size_t i = 0; i < d.size(); ++i) d.v[i] = d.v[i] && std::fabs(lineClip(zin, i)) > DU_LINE_KEEP_Z;
  return d;
}

Mask findLines(const PlaneD& z) { return linesIn(z, z.h); }

static std::vector<Image> nbRows(const RowSource& src, int n, const Strip& st) {
  std::vector<Image> o;
  for (int k = 0; k < n; ++k) o.push_back(src(k, st.a, st.b));
  return o;
}

// 장 전체 |밝기 − 이웃 가운데 값| ÷ σ 의 꼬리(findDust 의 tail 과 같은 계산, 띠마다 모아서)
static double dustTail(const Image& frame, int n, const RowSource& src, const RowsFn& sigma,
                       const std::vector<Strip>& ss) {
  int w = frame[0].w;
  std::vector<double> z(frame[0].size());
  for (const Strip& st : ss) {
    auto o = nbRows(src, n, st);
    Plane my = medianOf(ptrsOf(o), 0);
    Image sg = sigma(st.a, st.b);
    size_t off = size_t(st.a) * w;
    for (size_t i = 0; i < my.size(); ++i)
      z[off + i] = std::fabs(double(frame[0].v[off + i] - my.v[i])) / double(sg[0].v[i]);
  }
  return std::max(1.0, percentileInPlace(z, DU_TAIL_PCT) / DU_GAUSS_Q99);
}

// 잡티 자리(mask)를 이웃 가운데 값으로 채움(잡티 없는 띠는 이웃을 안 읽음)
static Image fillDust(const Image& frame, const Mask& mask, int n, const RowSource& src, const std::vector<Strip>& ss) {
  int w = frame[0].w;
  Image out = frame;
  for (const Strip& st : ss) {
    size_t off = size_t(st.a) * w, len = size_t(st.b - st.a) * w;
    if (std::none_of(mask.v.begin() + off, mask.v.begin() + off + len, [](unsigned char v) { return v; })) continue;
    auto o = nbRows(src, n, st);
    Frames nb = ptrsOf(o);
    for (int c = 0; c < 3; ++c) {
      Plane med = medianOf(nb, c);
      for (size_t i = 0; i < len; ++i)
        if (mask.v[off + i]) out[c].v[off + i] = med.v[i];
    }
  }
  return out;
}

Image removeDustStrips(const Image& frame, int n, const RowSource& src, const RowsFn& sigma, bool careful,
                       int stripRows) {
  int h = frame[0].h, w = frame[0].w;
  auto ss = stripsOf(h, stripRows);
  bool pairs = careful && n >= 2;
  double tail = dustTail(frame, n, src, sigma, ss);
  PlaneD lz(h, w);
  Mask hit(h, w), grow(h, w);
  for (const Strip& st : ss) {
    auto o = nbRows(src, n, st);
    Frames nb = ptrsOf(o);
    Plane my = medianOf(nb, 0);
    Image sg = sigma(st.a, st.b);
    size_t off = size_t(st.a) * w;
    for (size_t i = 0; i < my.size(); ++i) {
      size_t g = off + i;
      float y = frame[0].v[g];
      double s = sg[0].v[i], z = std::fabs(double(y - my.v[i])) / s, zp;
      char agree;
      judge(nb, i, y, s, z, tail, pairs, agree, zp);
      lz.v[g] = (agree ? double(y - my.v[i]) : 0.0) / (tail * s);
      hit.v[g] = zp > DU_DUST_K * tail && agree;
      grow.v[g] = zp > DU_GROW_K * tail && agree;
    }
  }
  Mask lines = linesIn(lz, stripRows);
  lz = PlaneD();
  Mask mask = finishMask(std::move(lines), hit, grow);
  return fillDust(frame, mask, n, src, ss);
}

namespace {

// n×n 가운데 값만 내는 비교 교환 목록: Batcher 정렬망(2의 거듭제곱 칸, 남는 칸 = +무한) 중 가운데 칸에 닿는 것만.
// 점마다 정렬(nth_element)보다 줄 단위 min/max 라 컴파일러가 묶어 계산함(빠름).
struct MedianNet {
  std::vector<std::pair<int, int>> cmp;
  int lanes = 0;
};

MedianNet makeMedianNet(int count) {
  int n = 1;
  while (n < count) n <<= 1;
  std::vector<std::pair<int, int>> all = batcherPairs(n);
  std::vector<char> need(n, 0);
  need[count / 2] = 1;
  MedianNet net;
  for (auto it = all.rbegin(); it != all.rend(); ++it)
    if (need[it->first] || need[it->second]) {
      need[it->first] = need[it->second] = 1;
      net.cmp.push_back(*it);
    }
  std::reverse(net.cmp.begin(), net.cmp.end());
  net.lanes = n;
  return net;
}

// scipy median_filter(size=DU_DARK_DIP), reflect 가장자리
Plane medianBox(const Plane& p) {
  static const MedianNet net = makeMedianNet(DU_DARK_DIP * DU_DARK_DIP);
  const int n = DU_DARK_DIP;
  Plane out(p.h, p.w);
  int r = n / 2, w = p.w;
  parallelFor(p.h, [&](int y0, int y1) {
    std::vector<std::vector<float>> lane(net.lanes, std::vector<float>(w, INFINITY));
    std::vector<float> pad(w + 2 * r);
    for (int y = y0; y < y1; ++y) {
      int k = 0;
      for (int dy = -r; dy <= r; ++dy) {
        const float* row = p.row(edgeIndex(y + dy, p.h, Edge::Reflect));
        for (int x = -r; x < w + r; ++x) pad[x + r] = row[edgeIndex(x, w, Edge::Reflect)];
        for (int dx = 0; dx < n; ++dx, ++k) std::copy(pad.begin() + dx, pad.begin() + dx + w, lane[k].begin());
      }
      for (auto [i, j] : net.cmp) {
        float* a = lane[i].data();
        float* b = lane[j].data();
        for (int x = 0; x < w; ++x) {
          float lo = std::min(a[x], b[x]), hi = std::max(a[x], b[x]);
          a[x] = lo;
          b[x] = hi;
        }
      }
      std::copy(lane[n * n / 2].begin(), lane[n * n / 2].end(), out.row(y));
    }
  });
  return out;
}

Plane maximumBox(const Plane& p, int n) {
  int r = n / 2;
  Plane a(p.h, p.w), out(p.h, p.w);
  parallelFor(p.h, [&](int y0, int y1) {
    for (int y = y0; y < y1; ++y)
      for (int x = 0; x < p.w; ++x) {
        float m = -INFINITY;
        for (int dx = -r; dx <= r; ++dx) m = std::max(m, p.at(y, edgeIndex(x + dx, p.w, Edge::Reflect)));
        a.at(y, x) = m;
      }
  });
  parallelFor(p.h, [&](int y0, int y1) {
    for (int y = y0; y < y1; ++y)
      for (int x = 0; x < p.w; ++x) {
        float m = -INFINITY;
        for (int dy = -r; dy <= r; ++dy) m = std::max(m, a.at(edgeIndex(y + dy, p.h, Edge::Reflect), x));
        out.at(y, x) = m;
      }
  });
  return out;
}

// 메울 자리(넓히기 전). f = 이 장(Y·Cb·Cr), med = 앞뒤 가운데 밝기, s = 노이즈 — 모두 같은 줄 범위.
Mask darkDip(const Image& f, const Plane& med, const Image& s, double k) {
  float kf = float(k);
  const Plane& y = f[0];
  Plane m5 = medianBox(y);
  Plane local(y.h, y.w), bright(y.h, y.w);
  parallelEach(y.size(), [&](size_t i) { bright.v[i] = local.v[i] = (y.v[i] - m5.v[i]) / s[0].v[i]; });
  for (int c = 1; c < 3; ++c) { // 색 불빛(빨간 항공등은 밝기로는 둘레보다 어두움)
    Plane mc = medianBox(f[c]);
    parallelEach(y.size(),
                 [&](size_t i) { bright.v[i] = std::max(bright.v[i], std::fabs(f[c].v[i] - mc.v[i]) / s[c].v[i]); });
  }
  Plane near = maximumBox(bright, DU_DARK_NEAR);
  Mask dip(y.h, y.w);
  parallelEach(y.size(), [&](size_t i) {
    dip.v[i] = (y.v[i] - med.v[i]) / s[0].v[i] < -kf && local.v[i] < -kf && near.v[i] < DU_DARK_NEAR_K &&
               std::fabs(med.v[i] - m5.v[i]) / s[0].v[i] < DU_DARK_AGREE_K;
  });
  return dip;
}

// 앞뒤 가운데 밝기 my + 메울 자리(넓힌 뒤). GPU 가 되면 GPU 판(같은 값)
Mask darkMask(const Image& f, const Frames& nb, const Image& s, double k, Plane& my) {
  Mask dip;
  if (!gpu::darkDip(f, nb, s, float(k), DU_DARK_NEAR_K, DU_DARK_AGREE_K, my, dip)) {
    my = medianOf(nb, 0);
    dip = darkDip(f, my, s, k);
  }
  return dilateCross(dip, 1);
}

// 메울 자리만 앞뒤 가운데 값으로: out 의 dst 번째부터 len 점 ← nb·my·mask 의 off 번째부터(색은 그 자리만 가운데 값)
void fillAt(Image& out, size_t dst, const Frames& nb, const Plane& my, const Mask& mask, size_t off, size_t len) {
  size_t n = nb.size();
  std::vector<float> v(n);
  for (size_t i = 0; i < len; ++i) {
    if (!mask.v[off + i]) continue;
    out[0].v[dst + i] = my.v[off + i];
    for (int c = 1; c < 3; ++c) {
      for (size_t k = 0; k < n; ++k) v[k] = (*nb[k])[c].v[off + i];
      out[c].v[dst + i] = medianAny(v.data(), int(n));
    }
  }
}

} // namespace

Image fillDark(const Image& frame, const Frames& nb, const Image& sigma, double k, Mask* maskOut) {
  Plane my;
  Mask mask = darkMask(frame, nb, sigma, k, my);
  Image out = frame;
  fillAt(out, 0, nb, my, mask, 0, mask.size());
  if (maskOut) *maskOut = std::move(mask);
  return out;
}

Image fillDarkStrips(const Image& frame, int n, const RowSource& src, const RowsFn& sigma, double k, int stripRows) {
  int w = frame[0].w;
  Image out = frame;
  for (const Strip& st : stripsOf(frame[0].h, stripRows)) {
    std::vector<Image> o;
    for (int j = 0; j < n; ++j) o.push_back(src(j, st.lo, st.hi));
    Frames nb = ptrsOf(o);
    Plane my;
    Mask mask = darkMask(rowsOf(frame, st.lo, st.hi), nb, sigma(st.lo, st.hi), k, my);
    fillAt(out, size_t(st.a) * w, nb, my, mask, size_t(st.a - st.lo) * w, size_t(st.b - st.a) * w);
  }
  return out;
}

} // namespace vn
