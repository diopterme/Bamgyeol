#include "edge.h"

#include <algorithm>
#include <cmath>

#include "morph.h"
#include "parallel.h"
#include "stack.h"

namespace vn {

static int edgeBox(int w) { return std::max(1, int(std::lround(double(EG_BOX) * w / 4096))); }

std::optional<EdgeBand> edgeBand(const Plane& sky) {
  int lo = -1, hi = -1;
  for (int y = 0; y < sky.h; ++y) {
    const float* r = sky.row(y);
    for (int x = 0; x < sky.w; ++x)
      if (r[x] > EG_LO && r[x] < EG_HI) {
        if (lo < 0) lo = y;
        hi = y;
        break;
      }
  }
  if (lo < 0) return std::nullopt;
  int r = edgeBox(sky.w);
  EdgeBand b;
  b.y0 = std::max(0, lo - r);
  b.y1 = std::min(sky.h, hi + 1 + r);
  b.mid = Mask(b.y1 - b.y0, sky.w);
  for (int y = b.y0; y < b.y1; ++y) {
    const float* s = sky.row(y);
    unsigned char* o = b.mid.row(y - b.y0);
    for (int x = 0; x < sky.w; ++x) o[x] = s[x] > EG_LO && s[x] < EG_HI;
  }
  return b;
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

// 경계 띠의 고를 화소(eb.mid) 목록: 줄마다 시작(rowStart)·x(xs)
static void listEdgePixels(const EdgeBand& eb, int w, EdgePick& p) {
  int bh = eb.y1 - eb.y0;
  p.rowStart.assign(bh + 1, 0);
  for (int y = 0; y < bh; ++y) {
    const unsigned char* m = eb.mid.row(y);
    p.rowStart[y + 1] = p.rowStart[y];
    for (int x = 0; x < w; ++x)
      if (m[x]) p.xs.push_back(x), ++p.rowStart[y + 1];
  }
}

// 경계 띠의 1 ÷ 화소 노이즈(밝기). mixed(k) = 이웃 k 의 띠 줄
static Plane invNoise(const Image& ref, const EdgeBand& eb, size_t n, const std::function<Image(size_t)>& mixed) {
  Image r = rowsOf(ref, eb.y0, eb.y1);
  std::vector<Image> nb(n);
  for (size_t k = 0; k < n; ++k) nb[k] = mixed(k);
  Plane inv = pixelNoise(r, ptrsOf(nb))[0];
  for (auto& v : inv.v) v = 1.f / v;
  return inv;
}

// 경계 둘레(near)마다 (안 옮긴 쪽 어긋남 − 옮긴 쪽 어긋남) ÷ 노이즈: + 면 옮긴 쪽이 지금 장과 맞음
static Plane edgeDiff(const EdgeSampler& sample, const Image& ref, const EdgeBand& eb, const Mask& near,
                      const Plane& inv) {
  int bh = eb.y1 - eb.y0, w = sample.w;
  Plane d(bh, w);
  parallelFor(bh, [&](int a, int b) {
    float sv[3], gv[3];
    for (int y = a; y < b; ++y) {
      const unsigned char* nr = near.row(y);
      const float* rr = ref[0].row(y + eb.y0);
      for (int x = 0; x < w; ++x) {
        if (!nr[x]) continue;
        sample(x, y + eb.y0, sv, gv);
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
        double zz = z.at(y, x) / (k * EG_NULL);
        double t = std::clamp((std::abs(zz) - EG_Z0) / (EG_Z1 - EG_Z0), 0.0, 1.0);
        double m = sky.at(y + eb.y0, x);
        float wt = float(m + ((zz > 0 ? 1.0 : 0.0) - m) * t);
        for (int c = 0; c < 3; ++c) out[size_t(i) * 3 + c] = wt * sv[c] + (1 - wt) * gv[c];
      }
  });
}

EdgePick edgePick(const Image& ref, const Plane& sky, const Plane* sharp, const EdgeBand& eb, size_t n,
                  const std::function<Image(size_t)>& mixed, const std::function<const Image&(size_t, Image&)>& frame,
                  const std::vector<const SkyGround*>& sg) {
  EdgePick p;
  p.y0 = eb.y0;
  p.y1 = eb.y1;
  int bh = eb.y1 - eb.y0, w = sky.w, h = sky.h;
  if (n == 0 || bh <= 0) return p;
  listEdgePixels(eb, w, p);
  Plane inv = invNoise(ref, eb, n, mixed);
  int k = 2 * edgeBox(w) + 1;
  Mask near = dilateBox(eb.mid, k);
  p.v.resize(n);
  for (size_t j = 0; j < n; ++j) {
    const SkyGround& g = *sg[j];
    if (g.sky.kind == SkyModel::None) continue;
    Image tmp;
    EdgeSampler sample(frame(j, tmp), h, w, g, sharp);
    Plane z = boxSum(edgeDiff(sample, ref, eb, near, inv), k);
    edgeMix(sample, z, k, sky, eb, p, p.v[j]);
  }
  return p;
}

void applyEdge(Image& rows, int r0, const EdgePick& p, size_t k) {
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

} // namespace vn
