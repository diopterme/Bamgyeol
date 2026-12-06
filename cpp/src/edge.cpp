#include "edge.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>

#include "morph.h"
#include "parallel.h"
#include "prof.h"
#include "stack.h"

namespace vn {

static int edgeBox(int w) { return std::max(1, int(std::lround(double(EG_BOX) * w / 4096))); }

static bool skyEdge(float v) { return v > EG_LO && v < EG_HI; }

// 하늘 지도 0~1 사이 화소가 있는 줄(둘레 r 포함, 장 폭 전체), 그 줄 안 zone 화소도. 없으면 y0 == y1
static EdgeBand skyBand(const Plane& sky, const Mask* zone, int r) {
  int lo = -1, hi = -1;
  for (int y = 0; y < sky.h; ++y) {
    const float* s = sky.row(y);
    if (std::any_of(s, s + sky.w, skyEdge)) {
      if (lo < 0) lo = y;
      hi = y;
    }
  }
  EdgeBand b;
  if (lo < 0) return b;
  b.y0 = std::max(0, lo - r);
  b.y1 = std::min(sky.h, hi + 1 + r);
  b.x1 = sky.w;
  b.mid = Mask(b.y1 - b.y0, sky.w);
  parallelFor(b.y1 - b.y0, [&](int a, int e) {
    for (int y = a; y < e; ++y) {
      unsigned char* o = b.mid.row(y);
      const float* s = sky.row(y + b.y0);
      const unsigned char* z = zone ? zone->row(y + b.y0) : nullptr;
      for (int x = 0; x < sky.w; ++x) o[x] = skyEdge(s[x]) || (z && z[x]);
    }
  });
  return b;
}

// 띠 줄 밖 zone 화소: 둘레 r 이 닿는 것끼리 한 덩어리, 덩어리마다 네모(덩어리 화소 + 둘레 r)
static void zoneBoxes(const Mask& zone, const EdgeBand& band, int r, std::vector<EdgeBand>& out) {
  Mask z = zone;
  for (int y = band.y0; y < band.y1; ++y) std::fill_n(z.row(y), z.w, 0);
  if (!any(z)) return;
  std::vector<int> lab = label8(dilateBox(z, 2 * r + 1));
  int n = *std::max_element(lab.begin(), lab.end());
  std::vector<EdgeBand> box(n + 1, EdgeBand{z.h, 0, z.w, 0, Mask(), true});
  for (int y = 0; y < z.h; ++y)
    for (int x = 0; x < z.w; ++x)
      if (int l = lab[size_t(y) * z.w + x]) {
        EdgeBand& b = box[l];
        b.y0 = std::min(b.y0, y), b.y1 = std::max(b.y1, y + 1), b.x0 = std::min(b.x0, x), b.x1 = std::max(b.x1, x + 1);
      }
  for (int l = 1; l <= n; ++l) box[l].mid = Mask(box[l].y1 - box[l].y0, box[l].x1 - box[l].x0);
  for (int y = 0; y < z.h; ++y)
    for (int x = 0; x < z.w; ++x)
      if (z.at(y, x)) {
        EdgeBand& b = box[lab[size_t(y) * z.w + x]];
        b.mid.at(y - b.y0, x - b.x0) = 1;
      }
  out.insert(out.end(), std::make_move_iterator(box.begin() + 1), std::make_move_iterator(box.end()));
}

std::vector<EdgeBand> edgeBands(const Plane& sky, const Mask* zone) {
  int r = edgeBox(sky.w);
  std::vector<EdgeBand> out;
  EdgeBand band = skyBand(sky, zone, r);
  if (zone) zoneBoxes(*zone, band, r, out);
  if (band.y1 > band.y0) out.insert(out.begin(), std::move(band));
  return out;
}

bool guardsEdge(const Settings& s) {
  return s.align == Align::Sky && (s.stack == Stack::Mean || s.stack == Stack::Reject || s.stack == Stack::Echo);
}

// k×k 상자 합(밖은 0)
static Plane boxSum(const Plane& d, int k) {
  int r = k / 2, h = d.h, w = d.w;
  Plane t(h, w), out(h, w);
  parallelFor(h, [&](int a, int b) {
    for (int y = a; y < b; ++y) {
      const float* in = d.row(y);
      float* o = t.row(y);
      for (int x = 0; x < w; ++x) {
        double s = 0;
        for (int i = std::max(0, x - r); i <= std::min(w - 1, x + r); ++i) s += in[i];
        o[x] = float(s);
      }
    }
  });
  parallelFor(h, [&](int a, int b) {
    for (int y = a; y < b; ++y) {
      float* o = out.row(y);
      for (int x = 0; x < w; ++x) {
        double s = 0;
        for (int i = std::max(0, y - r); i <= std::min(h - 1, y + r); ++i) s += t.v[size_t(i) * w + x];
        o[x] = float(s);
      }
    }
  });
  return out;
}

// 이웃 한 장에서 (x, y) 화소의 하늘 옮긴 값(sv, 별 둘레는 3차 쪽으로)과 안 옮긴 값(gv, 땅 밀림만)
struct EdgeSampler {
  const float* src[3];
  int h, w;
  const SkyGround& g;
  SkyModel gm; // 땅 밀림(없으면 빔)
  const Plane* sharp;
  EdgeSampler(const Image& img, int h, int w, const SkyGround& g, const Plane* sharp)
      : src{img[0].v.data(), img[1].v.data(), img[2].v.data()},
        h(h),
        w(w),
        g(g),
        gm(g.hasGround ? translation(g.ground.first, g.ground.second) : SkyModel{}),
        sharp(sharp) {}
  void operator()(int x, int y, float* sv, float* gv) const {
    if (g.hasGround) {
      sampleAt(src, 3, h, w, 0, gm.apply(x, y), gv);
    } else {
      size_t i = size_t(y) * w + x;
      for (int c = 0; c < 3; ++c) gv[c] = src[c][i];
    }
    auto q = g.sky.apply(x, y);
    sampleAt(src, 3, h, w, 0, q, sv);
    float a = sharp ? sharp->v[size_t(y) * w + x] : 0.f;
    if (a > AL_SHARP_MIN) {
      float cv[3];
      sampleCubic(src, 3, h, w, 0, q, cv);
      for (int c = 0; c < 3; ++c) sv[c] += a * (cv[c] - sv[c]);
    }
  }
};

// 네모의 고를 화소(eb.mid) 목록: 줄마다 시작(rowStart)·x(xs, 장 좌표)
static void listEdgePixels(const EdgeBand& eb, EdgePick& p) {
  int bh = eb.y1 - eb.y0, bw = eb.x1 - eb.x0;
  p.rowStart.assign(bh + 1, 0);
  for (int y = 0; y < bh; ++y) {
    const unsigned char* m = eb.mid.row(y);
    p.rowStart[y + 1] = p.rowStart[y];
    for (int x = 0; x < bw; ++x)
      if (m[x]) p.xs.push_back(x + eb.x0), ++p.rowStart[y + 1];
  }
}

// 네모 [x0, x1) 칸만(장 폭 전체면 그대로)
static Image colsOf(Image im, int x0, int x1) {
  if (x0 == 0 && x1 == im[0].w) return im;
  for (Plane& c : im) {
    if (c.size() == 0) continue;
    Plane o(c.h, x1 - x0, uninit);
    for (int y = 0; y < c.h; ++y) std::copy(c.row(y) + x0, c.row(y) + x1, o.row(y));
    c = std::move(o);
  }
  return im;
}

// 네모의 1 ÷ 화소 노이즈(밝기). nb = 이웃(지도 값으로 섞은 것)의 네모, 앞 ST_NOISE_NB 장(노이즈 지도가 보는 만큼)
static Plane invNoise(const Image& ref, const EdgeBand& eb, const std::vector<Image>& nb) {
  Image r = colsOf(rowsOf(ref, eb.y0, eb.y1), eb.x0, eb.x1);
  Plane inv = pixelNoise(r, ptrsOf(nb))[0];
  for (auto& v : inv.v) v = 1.f / v;
  return inv;
}

// [a, b) 를 가운데 두고 EG_NOISE_SIDE 까지 넓힘(장 [0, n) 안으로 밀어 넣음) — lab/pipeline.py _grow
static std::pair<int, int> grow(int a, int b, int n) {
  int size = std::min(n, std::max(EG_NOISE_SIDE, b - a));
  a = std::min(std::max(0, a - (size - (b - a)) / 2), n - size);
  return {a, a + size};
}

// 노이즈를 재는 곳: 하늘 띠는 그대로, 제자리 물체 네모는 EG_NOISE_SIDE 까지 넓힘(lab/pipeline.py noise_rect)
static EdgeBand noiseRect(const EdgeBand& eb, int h, int w) {
  EdgeBand r;
  std::tie(r.y0, r.y1) = eb.box ? grow(eb.y0, eb.y1, h) : std::pair{eb.y0, eb.y1};
  std::tie(r.x0, r.x1) = eb.box ? grow(eb.x0, eb.x1, w) : std::pair{eb.x0, eb.x1};
  r.box = eb.box;
  return r;
}

// from 네모에서 잰 평면을 to 네모(from 안)로 자름
static Plane cropTo(Plane p, const EdgeBand& from, const EdgeBand& to) {
  if (from.y0 == to.y0 && from.y1 == to.y1 && from.x0 == to.x0 && from.x1 == to.x1) return p;
  int bw = to.x1 - to.x0;
  Plane o(to.y1 - to.y0, bw, uninit);
  for (int y = 0; y < o.h; ++y) {
    const float* src = p.row(y + to.y0 - from.y0) + (to.x0 - from.x0);
    std::copy(src, src + bw, o.row(y));
  }
  return o;
}

// 이웃 한 장을 네모에서 하늘 지도 값으로 섞은 것(옮긴 쪽 × 지도 + 안 옮긴 쪽 × (1 − 지도), 맞춘 이웃 줄과 같은 식)
static Image boxMixed(const EdgeSampler& sample, const Plane& sky, const EdgeBand& eb) {
  int bh = eb.y1 - eb.y0, bw = eb.x1 - eb.x0;
  Image o{Plane(bh, bw, uninit), Plane(bh, bw, uninit), Plane(bh, bw, uninit)};
  parallelFor(bh, [&](int a, int b) {
    float sv[3], gv[3];
    for (int y = a; y < b; ++y)
      for (int x = 0; x < bw; ++x) {
        sample(x + eb.x0, y + eb.y0, sv, gv);
        float m = sky.at(y + eb.y0, x + eb.x0);
        for (int c = 0; c < 3; ++c) o[c].at(y, x) = m * sv[c] + (1 - m) * gv[c];
      }
  });
  return o;
}

// 고를 화소 둘레(near)마다 (안 옮긴 쪽 어긋남 − 옮긴 쪽 어긋남) ÷ 노이즈: + 면 옮긴 쪽이 지금 장과 맞음
static Plane edgeDiff(const EdgeSampler& sample, const Image& ref, const EdgeBand& eb, const Mask& near,
                      const Plane& inv) {
  int bh = eb.y1 - eb.y0, bw = eb.x1 - eb.x0;
  Plane d(bh, bw);
  parallelFor(bh, [&](int a, int b) {
    float sv[3], gv[3];
    for (int y = a; y < b; ++y) {
      const unsigned char* nr = near.row(y);
      const float* rr = ref[0].row(y + eb.y0) + eb.x0;
      for (int x = 0; x < bw; ++x) {
        if (!nr[x]) continue;
        sample(x + eb.x0, y + eb.y0, sv, gv);
        d.at(y, x) = (std::abs(gv[0] - rr[x]) - std::abs(sv[0] - rr[x])) * inv.at(y, x);
      }
    }
  });
  return d;
}

// 고를 화소마다 둘레 합(z, 상자 k)으로 하늘 지도 값을 옮긴 쪽·안 옮긴 쪽으로 밀어 섞은 값(out, 화소마다 3색)
static void edgeMix(const EdgeSampler& sample, const Plane& z, int k, const Plane& sky, const EdgeBand& eb,
                    const EdgePick& p, std::vector<float>& out) {
  int bh = eb.y1 - eb.y0;
  out.resize(p.xs.size() * 3);
  parallelFor(bh, [&](int a, int b) {
    float sv[3], gv[3];
    for (int y = a; y < b; ++y)
      for (int i = p.rowStart[y]; i < p.rowStart[y + 1]; ++i) {
        int x = p.xs[i];
        sample(x, y + eb.y0, sv, gv);
        double zz = z.at(y, x - eb.x0) / (k * EG_NULL);
        double t = std::clamp((std::abs(zz) - EG_Z0) / (EG_Z1 - EG_Z0), 0.0, 1.0);
        double m = sky.at(y + eb.y0, x);
        float wt = float(m + ((zz > 0 ? 1.0 : 0.0) - m) * t);
        for (int c = 0; c < 3; ++c) out[size_t(i) * 3 + c] = wt * sv[c] + (1 - wt) * gv[c];
      }
  });
}

// 띠·네모마다 1 ÷ 노이즈: 띠는 맞춘 이웃 줄(mixed), 네모는 이웃 원본에서 바로 섞음(이웃 하나씩 한 번만 꺼냄)
static std::vector<Plane> invNoises(const Image& ref, const Plane& sky, const Plane* sharp,
                                    const std::vector<EdgeBand>& bands, size_t n,
                                    const std::function<Image(size_t, int, int)>& mixed,
                                    const std::function<const Image&(size_t, Image&)>& frame,
                                    const std::vector<const SkyGround*>& sg) {
  size_t nn = std::min<size_t>(n, ST_NOISE_NB);
  std::vector<std::vector<Image>> nb(bands.size());
  std::vector<EdgeBand> at;
  for (const EdgeBand& eb : bands) at.push_back(noiseRect(eb, sky.h, sky.w));
  bool anyBox = std::any_of(bands.begin(), bands.end(), [](const EdgeBand& b) { return b.box; });
  for (size_t j = 0; j < nn && anyBox; ++j) {
    Image tmp;
    EdgeSampler sample(frame(j, tmp), sky.h, sky.w, *sg[j], sharp);
    for (size_t b = 0; b < bands.size(); ++b)
      if (bands[b].box) nb[b].push_back(boxMixed(sample, sky, at[b]));
  }
  std::vector<Plane> inv(bands.size());
  for (size_t b = 0; b < bands.size(); ++b) {
    const EdgeBand& eb = bands[b];
    if (!eb.box)
      for (size_t j = 0; j < nn; ++j) nb[b].push_back(colsOf(mixed(j, eb.y0, eb.y1), eb.x0, eb.x1));
    inv[b] = cropTo(invNoise(ref, at[b], nb[b]), at[b], eb);
    nb[b].clear();
  }
  return inv;
}

std::vector<EdgePick> edgePicks(const Image& ref, const Plane& sky, const Plane* sharp,
                                const std::vector<EdgeBand>& bands, size_t n,
                                const std::function<Image(size_t, int, int)>& mixed,
                                const std::function<const Image&(size_t, Image&)>& frame,
                                const std::vector<const SkyGround*>& sg) {
  std::vector<EdgePick> ps(bands.size());
  if (n == 0 || bands.empty()) return ps;
  int k = 2 * edgeBox(sky.w) + 1;
  std::vector<Mask> near(bands.size());
  for (size_t b = 0; b < bands.size(); ++b) {
    ps[b].y0 = bands[b].y0;
    ps[b].y1 = bands[b].y1;
    ps[b].v.resize(n);
    listEdgePixels(bands[b], ps[b]);
    near[b] = dilateBox(bands[b].mid, k);
  }
  std::vector<Plane> inv;
  {
    VN_PROF("edge.noise");
    inv = invNoises(ref, sky, sharp, bands, n, mixed, frame, sg);
  }
  VN_PROF("edge.pick");
  for (size_t j = 0; j < n; ++j) {
    const SkyGround& g = *sg[j];
    if (g.sky.kind == SkyModel::None) continue;
    Image tmp;
    EdgeSampler sample(frame(j, tmp), sky.h, sky.w, g, sharp);
    for (size_t b = 0; b < bands.size(); ++b) {
      Plane z = boxSum(edgeDiff(sample, ref, bands[b], near[b], inv[b]), k);
      edgeMix(sample, z, k, sky, bands[b], ps[b], ps[b].v[j]);
    }
  }
  return ps;
}

static void applyEdge(Image& rows, int r0, const EdgePick& p, size_t k) {
  if (k >= p.v.size() || p.v[k].empty()) return;
  int a = std::max(r0, p.y0), b = std::min(r0 + rows[0].h, p.y1);
  const std::vector<float>& v = p.v[k];
  for (int y = a; y < b; ++y)
    for (int c = 0; c < 3; ++c) {
      if (rows[c].size() == 0) continue; // 밝기만 옮긴 줄(RowSource lumaOnly)
      float* out = rows[c].row(y - r0);
      for (int i = p.rowStart[y - p.y0]; i < p.rowStart[y - p.y0 + 1]; ++i) out[p.xs[i]] = v[size_t(i) * 3 + c];
    }
}

void applyEdges(Image& rows, int r0, const std::vector<EdgePick>& ps, size_t k) {
  for (const EdgePick& p : ps) applyEdge(rows, r0, p, k);
}

bool touchesEdges(const std::vector<EdgePick>& ps, int y0, int y1) {
  return std::any_of(ps.begin(), ps.end(), [&](const EdgePick& p) { return y0 < p.y1 && y1 > p.y0; });
}

} // namespace vn
