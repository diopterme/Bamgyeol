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

std::vector<Strip> stripsOf(int h, int rows) {
  std::vector<Strip> out;
  for (int a = 0; a < h; a += rows) {
    int b = std::min(h, a + rows);
    out.push_back({a, b, std::max(0, a - ST_STRIP_MARGIN), std::min(h, b + ST_STRIP_MARGIN)});
  }
  return out;
}

Image meanStrips(const Image& ref, int n, const RowSource& src, int stripRows) {
  return perStrip(ref, n, src, stripRows, [](const Frames& all, const Strip&) { return meanFrames(all); });
}

Image chromaFrom(const Image& base, const Image& wide) {
  Plane sm = starMask(base[0]);
  Image out = base;
  for (int c = 1; c < 3; ++c)
    parallelEach(sm.size(), [&](size_t i) { out[c].v[i] = wide[c].v[i] + sm.v[i] * (base[c].v[i] - wide[c].v[i]); });
  return out;
}

Image meanFrames(const Frames& frames) {
  Image out;
  for (int c = 0; c < 3; ++c) {
    out[c] = (*frames[0])[c];
    for (size_t f = 1; f < frames.size(); ++f)
      parallelEach(out[c].size(), [&](size_t i) { out[c].v[i] += (*frames[f])[c].v[i]; });
    float n = float(frames.size());
    for (auto& v : out[c].v) v /= n;
  }
  return out;
}

Image trails(const Frames& frames) {
  int h = (*frames[0])[0].h, w = (*frames[0])[0].w;
  Image out{Plane(h, w), Plane(h, w), Plane(h, w)};
  parallelEach(size_t(h) * w, [&](size_t i) {
    size_t best = 0;
    for (size_t f = 1; f < frames.size(); ++f)
      if ((*frames[f])[0].v[i] > (*frames[best])[0].v[i]) best = f;
    for (int c = 0; c < 3; ++c) out[c].v[i] = (*frames[best])[c].v[i];
  });
  return out;
}

} // namespace vn
