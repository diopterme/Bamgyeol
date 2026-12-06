#include "stack.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

#include "even.h"
#include "filters.h"
#include "gpu/gpu.h"
#include "noise_profile.h"
#include "parallel.h"
#include "prof.h"
#include "stack_internal.h"
#include "stars.h"
#include "stats.h"

namespace vn {

using namespace stack_detail;

// 장마다 옅게 하는 배: 지나간 장(offset < 0)만 decay^|offset|, 지금·앞으로 올 장 0
static std::vector<float> fadesOf(const std::vector<int>& offsets, double decay, size_t n) {
  std::vector<float> fade(n);
  for (size_t f = 0; f < n; ++f) fade[f] = offsets[f] < 0 ? float(std::pow(decay, -offsets[f])) : 0.f;
  return fade;
}

Image echoWhole(const Image& base, const Frames& frames, const std::vector<int>& offsets, double decay) {
  const size_t n = frames.size(), w = size_t(base[0].w);
  std::vector<float> fade = fadesOf(offsets, decay, n);
  Image out;
  if (n <= gpu::REJECT_MAX && gpu::worthIt(base[0].size()) && gpu::echoWhole(base, frames, fade, out)) return out;
  out = base;
  parallelFor(base[0].h, [&](int y0, int y1) {
    for (size_t i = size_t(y0) * w; i < size_t(y1) * w; ++i) {
      float best = out[0].v[i];
      int pick = -1;
      for (size_t f = 0; f < n; ++f) {
        if (fade[f] <= 0) continue;
        float c = fade[f] * (*frames[f])[0].v[i];
        if (c > best) {
          best = c;
          pick = int(f);
        }
      }
      if (pick < 0) continue;
      for (int c = 0; c < 3; ++c) out[c].v[i] = fade[pick] * (*frames[pick])[c].v[i];
    }
  });
  return out;
}

Image echoLights(const Image& base, const Frames& frames, const std::vector<int>& offsets, double decay,
                 const Image& sigma) {
  Image out = base;
  const size_t n = frames.size(), w = size_t(base[0].w);
  std::vector<float> fade = fadesOf(offsets, decay, n);
  parallelFor(base[0].h, [&](int y0, int y1) {
    std::vector<float> buf(n);
    auto median = [&](int c, size_t i) { // 창 가운데 값(짝수면 가운데 둘 평균 = numpy median)
      for (size_t f = 0; f < n; ++f) buf[f] = (*frames[f])[c].v[i];
      size_t m = n / 2;
      std::nth_element(buf.begin(), buf.begin() + long(m), buf.end());
      return n % 2 ? buf[m] : 0.5f * (*std::max_element(buf.begin(), buf.begin() + long(m)) + buf[m]);
    };
    for (size_t i = size_t(y0) * w; i < size_t(y1) * w; ++i) {
      float best = out[0].v[i], top = -1e30f;
      for (size_t f = 0; f < n; ++f)
        if (fade[f] > 0) top = std::max(top, (*frames[f])[0].v[i]);
      if (top <= best) continue; // 후보 밝기 ≤ 그 장 밝기 → 못 넘음(값 같음, 계산만 건너뜀)
      float bgY = median(0, i), sy = std::max(sigma[0].v[i], ST_SIGMA_FLOOR);
      // 불빛은 base 위에(바탕·base 중 밝은 쪽을 넘는 만큼만) — 바탕 위에 얹으면 걷히는 안개에서 화소마다 갈림(stack.py
      // echo)
      const float baseY = best, under = std::max(bgY, baseY);
      int pick = -1;
      float pickG = 0;
      for (size_t f = 0; f < n; ++f) {
        if (fade[f] <= 0) continue;
        float fy = (*frames[f])[0].v[i];
        float g = std::clamp((fy - bgY - ST_ECHO_GATE * sy) / (ST_ECHO_SOFT * sy), 0.f, 1.f) * fade[f];
        float cand = baseY + g * (fy - under);
        if (g <= 0 || cand <= best) continue;
        best = cand;
        pick = int(f);
        pickG = g;
      }
      if (pick < 0) continue;
      out[0].v[i] = best;
      for (int c = 1; c < 3; ++c) out[c].v[i] += pickG * ((*frames[pick])[c].v[i] - median(c, i));
    }
  });
  return out;
}

Image echoStrips(const Image& base, const Image& ref, int n, const RowSource& src, int stripRows,
                 const std::vector<int>& offsets, double decay, bool lights) {
  std::vector<int> offs{0};
  offs.insert(offs.end(), offsets.begin(), offsets.end());
  if (!lights)
    return perStrip(ref, n, src, stripRows, [&](const Frames& all, const Strip& st) {
      return echoWhole(rowsOf(base, st.a, st.b), all, offs, decay);
    });
  RowsFn sigma = pixelNoiseRows(ref, n, src, stripRows);
  return perStrip(ref, n, src, stripRows, [&](const Frames& all, const Strip& st) {
    return echoLights(rowsOf(base, st.a, st.b), all, offs, decay, sigma(st.a, st.b));
  });
}

} // namespace vn
