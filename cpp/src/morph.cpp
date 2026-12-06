#include "morph.h"

#include <algorithm>

#include "filters.h"
#include "parallel.h"

namespace vn {

Mask dilateCross(const Mask& m, int iterations) {
  Mask cur = m;
  for (int it = 0; it < iterations; ++it) {
    Mask out(m.h, m.w);
    for (int y = 0; y < m.h; ++y)
      for (int x = 0; x < m.w; ++x)
        out.at(y, x) = cur.at(y, x) || (y > 0 && cur.at(y - 1, x)) || (y + 1 < m.h && cur.at(y + 1, x)) ||
                       (x > 0 && cur.at(y, x - 1)) || (x + 1 < m.w && cur.at(y, x + 1));
    cur = std::move(out);
  }
  return cur;
}

// 1차원 n칸 창(가운데 n/2)의 전부/하나라도. 밖은 False.
static Mask box1d(const Mask& m, int n, int axis, bool all) {
  Mask out(m.h, m.w);
  int before = n / 2, after = n - before - 1;
  int lines = axis == 1 ? m.h : m.w, len = axis == 1 ? m.w : m.h;
  for (int l = 0; l < lines; ++l) {
    std::vector<int> pre(len + 1, 0);
    for (int i = 0; i < len; ++i) pre[i + 1] = pre[i] + (axis == 1 ? m.at(l, i) : m.at(i, l));
    for (int i = 0; i < len; ++i) {
      int a = i - before, b = i + after;
      int cnt = pre[std::min(b, len - 1) + 1] - pre[std::max(a, 0)];
      bool v = all ? (a >= 0 && b < len && cnt == n) : cnt > 0;
      (axis == 1 ? out.at(l, i) : out.at(i, l)) = v;
    }
  }
  return out;
}

Mask erodeBox(const Mask& m, int n) { return box1d(box1d(m, n, 0, true), n, 1, true); }
Mask dilateBox(const Mask& m, int n) { return box1d(box1d(m, n, 0, false), n, 1, false); }

bool any(const Mask& m) {
  return std::any_of(m.v.begin(), m.v.end(), [](unsigned char v) { return v; });
}

// 덩어리 번호(0 = 바탕, 1.. 차례): eight = 대각선도 이음
static std::vector<int> labelOf(const Mask& m, bool eight) {
  std::vector<int> lab(m.size(), 0);
  std::vector<int> stack;
  int next = 0;
  for (size_t s = 0; s < m.size(); ++s) {
    if (!m.v[s] || lab[s]) continue;
    lab[s] = ++next;
    stack.push_back(int(s));
    while (!stack.empty()) {
      int i = stack.back();
      stack.pop_back();
      int y = i / m.w, x = i % m.w;
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
          if ((!dy && !dx) || (!eight && dy && dx)) continue;
          int qy = y + dy, qx = x + dx;
          if (qy < 0 || qy >= m.h || qx < 0 || qx >= m.w) continue;
          size_t j = size_t(qy) * m.w + qx;
          if (m.v[j] && !lab[j]) {
            lab[j] = next;
            stack.push_back(int(j));
          }
        }
    }
  }
  return lab;
}

std::vector<int> label4(const Mask& m) { return labelOf(m, false); }
std::vector<int> label8(const Mask& m) { return labelOf(m, true); }

template <class F>
static Plane ring(const Plane& p, F reduce) {
  Plane out(p.h, p.w);
  parallelFor(p.h, [&](int a, int b) {
    float v[8];
    for (int y = a; y < b; ++y)
      for (int x = 0; x < p.w; ++x) {
        int k = 0;
        for (int dy = -1; dy <= 1; ++dy)
          for (int dx = -1; dx <= 1; ++dx)
            if (dy || dx) v[k++] = p.at(edgeIndex(y + dy, p.h, Edge::Reflect), edgeIndex(x + dx, p.w, Edge::Reflect));
        out.at(y, x) = reduce(v);
      }
  });
  return out;
}

Plane ringMedian(const Plane& p) {
  return ring(p, [](float* v) {
    std::nth_element(v, v + 4, v + 8);
    return v[4];
  });
}

Plane ringMaximum(const Plane& p) {
  return ring(p, [](float* v) { return *std::max_element(v, v + 8); });
}

} // namespace vn
