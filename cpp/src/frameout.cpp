#include "frameout.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "gpu/gpu.h"
#include "parallel.h"

namespace vn {

constexpr float PREVIEW_GAMMA = 2.2f; // 미리보기 SDR 화면 감마(render_video.sdr_small)

static uint64_t splitmix(uint64_t x) {
  x += 0x9e3779b97f4a7c15ull;
  x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
  x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
  return x ^ (x >> 31);
}

std::vector<uint16_t> quantizeYcc(const Image& ycc, int bits, double dither, uint64_t seed) {
  double k = std::ldexp(1.0, bits - 8), top = std::ldexp(1.0, bits) - 1;
  const double y0 = 16 * k, ys = 219 * k, c0 = 128 * k, cs = 224 * k; // media_in.code_scale(좁은 범위)
  size_t n = ycc[0].size();
  std::vector<uint16_t> out(3 * n);
  for (int c = 0; c < 3; ++c) {
    float off = float(c ? c0 : y0), scale = float(c ? cs : ys); // 파이썬은 float32 로 계산
    const float* src = ycc[c].v.data();
    uint16_t* dst = out.data() + c * n;
    if (dither == 0) { // float 그대로 반올림(정수라 double 로 한 것과 같은 값) — 벡터로 빠르게
      float ftop = float(top);
      parallelFor(int((n + 65535) / 65536), [&](int a, int b) {
        for (size_t i = size_t(a) * 65536, e = std::min(n, size_t(b) * 65536); i < e; ++i)
          dst[i] = uint16_t(std::clamp(std::nearbyint(src[i] * scale + off), 0.0f, ftop));
      });
      continue;
    }
    parallelEach(n, [&](size_t i) {
      double v = src[i] * scale + off;
      uint64_t r = splitmix(seed * 0x100000001b3ull + c * n + i);
      double u1 = double(r >> 40) / double(1 << 24), u2 = double((r >> 16) & 0xffffff) / double(1 << 24);
      v += dither * (u1 - u2);
      dst[i] = uint16_t(std::clamp(std::nearbyint(v), 0.0, top));
    });
  }
  return out;
}

void quantizeRgb(const float* rgb, size_t n, int bits, double dither, uint64_t seed, uint16_t* out, size_t off) {
  const float top = float(std::ldexp(1.0, bits) - 1);
  parallelEach(n, [&](size_t i) {
    float x = std::clamp(rgb[i], 0.0f, 1.0f) * top; // numpy: float32 × 정수 = float32
    if (dither == 0) {
      out[i] = uint16_t(std::clamp(std::nearbyint(x), 0.0f, top));
      return;
    }
    uint64_t r = splitmix(seed * 0x100000001b3ull + off + i);
    double u1 = double(r >> 40) / double(1 << 24), u2 = double((r >> 16) & 0xffffff) / double(1 << 24);
    out[i] = uint16_t(std::clamp(std::nearbyint(double(x) + dither * (u1 - u2)), 0.0, double(top)));
  });
}

// down×down 평균 → RGB → 문턱 표, 점마다 한 번에(중간 평면 없이). 값은 따로 하던 것과 같음.
Image imageFromCodes(const uint16_t* codes, int h, int w, const double cs[4]) {
  size_t n = size_t(h) * w;
  Image im{Plane(h, w, uninit), Plane(h, w, uninit), Plane(h, w, uninit)};
  for (int c = 0; c < 3; ++c) {
    float off = float(c ? cs[2] : cs[0]), sc = float(c ? cs[3] : cs[1]);
    const uint16_t* s = codes + c * n;
    float* d = im[c].v.data();
    parallelEach(n, [&](size_t i) { d[i] = (float(s[i]) - off) / sc; });
  }
  return im;
}

std::vector<uint8_t> sdrPreview(const Image& ycc, Matrix m, int down, double exposure, int& oh, int& ow) {
  oh = ycc[0].h / down;
  ow = ycc[0].w / down;
  std::vector<uint8_t> out(size_t(oh) * ow * 3);
  PreviewLut lut{float(exposure)}; // 점마다 pow 9번 대신 문턱 표(같은 값)
  YccToRgb1 rgbOf(m);              // preview.to_srgb8 은 PQ 로 봄
  float inv = 1.0f / float(down * down);
  parallelFor(oh, [&](int a, int b) {
    for (int y = a; y < b; ++y)
      for (int x = 0; x < ow; ++x) {
        float v[3];
        for (int c = 0; c < 3; ++c) {
          float s = 0;
          for (int dy = 0; dy < down; ++dy) {
            const float* row = ycc[c].row(y * down + dy) + size_t(x) * down;
            for (int dx = 0; dx < down; ++dx) s += row[dx];
          }
          v[c] = s * inv;
        }
        auto rgb = rgbOf(v[0], v[1], v[2]);
        uint8_t* o = out.data() + (size_t(y) * ow + x) * 3;
        for (int c = 0; c < 3; ++c) o[c] = lut.code(rgb[c]);
      }
  });
  return out;
}

// 미리보기 한 채널: PQ 신호 → 8비트(원래 식). sdrPreview 는 이것과 같은 값을 문턱 표로 냄(시험: lab/cpp_preview_check).
static uint8_t previewCode(float v, float exposure) {
  float l = pqToNitsF(v) / float(SDR_WHITE_NITS) * exposure, mapped = l / (1.0f + l);
  float o = std::pow(mapped, 1.0f / PREVIEW_GAMMA) * 255.0f + 0.5f;
  return uint8_t(std::clamp(o, 0.0f, 255.0f));
}

// previewCode 는 신호를 0~1 로 자른 뒤의 단조 함수 → 0~1 의 양수 float 는 비트 순서 = 크기 순서라 비트로 이분 탐색.
PreviewLut::PreviewLut(float exposure) {
  const uint32_t lo = 0, hi = 0x3f800000; // 0.0f, 1.0f
  auto at = [](uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
  };
  t[0] = 0;
  for (int k = 1; k < 256; ++k) {
    if (previewCode(1.0f, exposure) < k) {
      t[k] = INFINITY;
      continue;
    }
    uint32_t a = lo, b = hi; // 답은 [a, b]
    while (a < b) {
      uint32_t mid = a + (b - a) / 2;
      if (previewCode(at(mid), exposure) >= k)
        b = mid;
      else
        a = mid + 1;
    }
    t[k] = at(a);
  }
  for (int b = 0; b <= BUCKETS; ++b) {
    float v = float(b) / float(BUCKETS);
    start[b] = uint8_t(std::upper_bound(t + 1, t + 256, v) - (t + 1));
  }
}

// 칸 b = ⌊v·BUCKETS⌋ 의 시작 값에서 위로(단조라 정확히 같음)
uint8_t PreviewLut::code(float v) const {
  v = std::min(std::max(v, 0.0f), 1.0f);
  int k = start[int(v * float(BUCKETS))];
  while (k < 255 && v >= t[k + 1]) ++k;
  return uint8_t(k);
}

Encoded encodeFrame(const Image& ycc, int bits, double dither, uint64_t seed, Matrix m, int down) {
  Encoded e;
  e.h = ycc[0].h;
  e.w = ycc[0].w;
  if (gpu::encodeFrame(ycc, bits, dither, seed, m, down, e.codes, e.prev, e.ph, e.pw)) return e;
  gpu::toHost(ycc);
  e.codes = quantizeYcc(ycc, bits, dither, seed);
  if (down >= 1) e.prev = sdrPreview(ycc, m, down, 1.0, e.ph, e.pw); // down 0 = 미리보기 안 만듦
  return e;
}

} // namespace vn
