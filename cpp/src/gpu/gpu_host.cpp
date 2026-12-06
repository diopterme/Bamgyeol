#include "gpu_host.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#include "filters.h"
#include "lang.h"
#include "noise_profile.h"
#include "stats.h"

namespace vn::gpu {

namespace {
std::atomic<int> gOn{-1}; // -1 = 아직 안 정함(VN_GPU 를 봄)
} // namespace

void setEnabled(bool on) { gOn = on; }

bool denoiseSupported(const DenoiseKnobs& k) { return k.twoPass && k.edges == 0 && k.starKeep == 0; }

namespace host {

bool wanted() {
  if (gOn.load() < 0) {
    const char* e = std::getenv("VN_GPU");
    int unset = -1;
    gOn.compare_exchange_strong(unset, e && std::atoi(e) != 0);
  }
  return gOn.load() != 0;
}

int transferCode(Transfer t) { return t == Transfer::PQ ? 0 : t == Transfer::HLG ? 1 : 2; }

std::vector<float> toFloats(const std::vector<double>& v) {
  std::vector<float> f;
  for (double x : v) f.push_back(float(x));
  return f;
}

RankPlan planQueries(const SampleSpec& sp, size_t planes, const std::vector<std::pair<int, size_t>>& queries,
                     const std::vector<float>& centers) {
  size_t nq = queries.size();
  // 무리 수 = 표본이 가질 수 있는 무리 전부(질문 없는 무리도 표에 자리가 있어야 커널이 안 넘어 읽음)
  int ng = sp.kind == 0 ? sp.groupsPerPlane * int(planes) : 256;
  for (auto& q : queries) ng = std::max(ng, q.first + 1);
  if (!centers.empty()) ng = std::max(ng, int(centers.size()));
  RankPlan p;
  p.order.resize(nq);
  for (size_t i = 0; i < nq; ++i) p.order[i] = i;
  std::stable_sort(p.order.begin(), p.order.end(),
                   [&](size_t a, size_t b) { return queries[a].first < queries[b].first; });
  p.qStart.assign(ng + 1, 0);
  for (auto& q : queries) ++p.qStart[q.first + 1];
  for (int g = 0; g < ng; ++g) p.qStart[g + 1] += p.qStart[g];
  p.rank.resize(nq);
  for (size_t j = 0; j < nq; ++j) p.rank[j] = queries[p.order[j]].second;
  return p;
}

void narrowRanks(const uint32_t* hist, int pass, std::vector<size_t>& rank, std::vector<uint32_t>& prefix) {
  int nb = 1 << RANK_WIDTHS[pass];
  for (size_t j = 0; j < rank.size(); ++j) { // 순위가 든 칸 찾기
    const uint32_t* h = hist + j * RANK_NB;
    size_t acc = 0;
    int d = 0;
    for (; d < nb; ++d) {
      if (acc + h[d] > rank[j]) break;
      acc += h[d];
    }
    if (d == nb)
      throw std::logic_error(
          vn::tr("GPU 순위 고르기: 순위가 표본 수보다 큼", "GPU rank select: rank exceeds sample count"));
    rank[j] -= acc;
    prefix[j] |= uint32_t(d) << RANK_SHIFTS[pass];
  }
}

std::vector<float> keysToFloats(const std::vector<uint32_t>& prefix) {
  std::vector<float> out(prefix.size());
  for (size_t j = 0; j < prefix.size(); ++j) {
    uint32_t k = prefix[j], u = (k & 0x80000000u) ? (k & 0x7fffffffu) : ~k;
    std::memcpy(&out[j], &u, 4);
  }
  return out;
}

float spread(double sq, double m) { return m > 0 ? float(std::sqrt(sq / m)) : 0.f; }

std::vector<size_t> medianRanks(size_t n) {
  return n % 2 ? std::vector<size_t>{n / 2} : std::vector<size_t>{n / 2 - 1, n / 2};
}

float medianOf(const std::vector<float>& v) { return v.size() == 1 ? v[0] : (v[0] + v[1]) / 2.0f; }

void trimBandStats(std::vector<std::vector<BandStats>>& res, const std::vector<std::vector<std::vector<float>>>& br,
                   int h, int w, int levels) {
  for (int i = 0; i < levels - 1; ++i, h = (h + 1) / 2, w = (w + 1) / 2) {
    size_t nb = size_t(h / 8) * (w / 8); // 칸 없으면 자리만 1칸 잡았던 것 비움
    for (size_t c = 0; c < res.size(); ++c) {
      auto& st = res[c][i];
      st.sigma.resize(nb);
      st.bright.assign(br[c][i].begin(), br[c][i].begin() + nb);
    }
  }
}

double bandBySize(const DenoiseKnobs& k, int i, int n) {
  return i == 0 ? k.bySize[0] : (i == n - 1 ? k.bySize[2] : k.bySize[1]);
}

float bandSharpen(double sharpen, int i, int n) {
  return sharpen != 0 && i > 0 && i < n - 1 ? float(1 + sharpen) : 1.0f;
}

bool symmetricOdd(const std::vector<double>& k, int maxR) {
  int r = int(k.size()) / 2;
  if (r > maxR || k.size() % 2 == 0) return false;
  for (size_t i = 0; i < k.size() / 2; ++i)
    if (k[i] != k[k.size() - 1 - i]) return false;
  return true;
}

void similarNone(const Image& ref, Image& out, Plane& den, Plane* den2) {
  int h = ref[0].h, w = ref[0].w;
  out = ref;
  den = Plane(h, w, 1.0f);
  if (den2) *den2 = Plane(h, w, 1.0f);
}

StarTables starTables(const Plane& guide, const std::vector<float>& sigma, const std::vector<double>& bright) {
  auto edges = brightnessEdges(guide);
  return {toFloats(centers(edges)), toFloats(profileFromStats(sigma, bright, edges))};
}

std::vector<float> starMaskTaps() { return toFloats(gaussianKernel(1.0)); }

const std::vector<float> BLUR5_TAPS = {1 / 16.f, 4 / 16.f, 6 / 16.f, 4 / 16.f, 1 / 16.f};

} // namespace host

} // namespace vn::gpu
