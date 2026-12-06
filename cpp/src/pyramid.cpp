#include "pyramid.h"

#include "filters.h"
#include "gpu/gpu.h"
#include "parallel.h"

namespace vn {

Plane down(const Plane& x) {
  Plane b = blur5(x);
  Plane out((x.h + 1) / 2, (x.w + 1) / 2);
  parallelFor(out.h, [&](int a, int e) {
    for (int y = a; y < e; ++y)
      for (int xx = 0; xx < out.w; ++xx) out.at(y, xx) = b.at(2 * y, 2 * xx);
  });
  return out;
}

Plane up(const Plane& x, int h, int w) {
  Plane full(h, w);
  for (int y = 0; y < x.h; ++y)
    for (int xx = 0; xx < x.w; ++xx) full.at(2 * y, 2 * xx) = x.at(y, xx);
  return mapGrid(blur5(full), [](float v) { return v * 4.0f; });
}

std::vector<Plane> buildPyramid(const Plane& x, int levels) {
  if (gpu::worthIt(x.size())) return gpu::buildPyramid(x, levels);
  std::vector<Plane> bands;
  Plane cur = x;
  for (int i = 0; i < levels - 1; ++i) {
    Plane low = down(cur);
    Plane u = up(low, cur.h, cur.w);
    Plane band(cur.h, cur.w);
    parallelEach(band.size(), [&](size_t k) { band.v[k] = cur.v[k] - u.v[k]; });
    bands.push_back(std::move(band));
    cur = std::move(low);
  }
  bands.push_back(std::move(cur));
  return bands;
}

std::vector<Plane> gaussianLevels(const Plane& x, int levels) {
  if (gpu::worthIt(x.size())) return gpu::gaussianLevels(x, levels);
  std::vector<Plane> out;
  Plane cur = x;
  for (int i = 0; i < levels - 1; ++i) {
    out.push_back(blur5(cur));
    cur = down(cur);
  }
  out.push_back(std::move(cur));
  return out;
}

Plane collapse(const std::vector<Plane>& bands) {
  Plane cur = bands.back();
  for (int i = int(bands.size()) - 2; i >= 0; --i) {
    Plane u = up(cur, bands[i].h, bands[i].w);
    parallelEach(u.size(), [&](size_t k) { u.v[k] = bands[i].v[k] + u.v[k]; });
    cur = std::move(u);
  }
  return cur;
}

} // namespace vn
