#include "preview.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>

#include "denoise.h"
#include "frameout.h"
#include "gpu/gpu.h"
#include "lang.h"
#include "parallel.h"
#include "pipeline.h"
#include "pool.h"
#include "pyramid.h"
#include "render.h"

namespace vn {

namespace {

constexpr size_t PV_CACHE = 2; // 설정 A·B
// 깜빡임 고친 앞뒤 장을 다음 계산까지 들고 있는 한도 = 컴퓨터 메모리의 이만큼 분의 1. 원본 장과 두 벌이라 크면 메모리가
// 모자라 오히려 느림 → 넘으면 그때그때 만들고 놓음
constexpr size_t PV_KEEP_DIV = 10;

// 미리보기 결과와 상관없는 손잡이(저장·장치): 바뀌어도 다시 계산 안 함
const std::set<std::string> IGNORED = {"deband",   "jxl_effort", "jpg_quality",  "heic_quality",
                                       "avif_crf", "avif_speed", "jxl_distance", "device"};
// 겹친 뒤에 쓰는 손잡이: 바뀌면 다시 다듬기만
const std::set<std::string> FINISH = {"spatial", "luma_amount", "chroma_amount", "amount",    "by_size",
                                      "edges",   "sharpen",     "grain",         "star_keep", "star_boost"};

bool same(const Settings& a, const Settings& b, bool finishToo) {
#define VN_EQ(T, name, def) \
  if (!IGNORED.count(#name) && (finishToo || !FINISH.count(#name)) && !(a.name == b.name)) return false;
  VN_SETTINGS_FIELDS(VN_EQ)
#undef VN_EQ
  return true;
}

Image crop(const Image& im, Rect r) {
  Image out;
  for (int c = 0; c < 3; ++c) {
    out[c] = Plane(r.h, r.w, uninit);
    for (int y = 0; y < r.h; ++y) std::copy_n(im[c].row(r.y + y) + r.x, r.w, out[c].row(y));
  }
  return out;
}

// 별 밝게·별 지키기는 장 전체 통계(별 자리 문턱·장 폭에 맞춘 반경) → 영역만으로는 같은 결과가 안 나옴
bool needsWhole(const Settings& s) { return s.star_boost > 1.0 || (s.spatial == Spatial::Pyramid && s.star_keep != 0); }

DenoiseKnobs knobsWith(const Settings& s, const Plane& scale) {
  DenoiseKnobs k = denoiseKnobs(s);
  if (scale.size()) k.sigmaScale = &scale;
  return k;
}

// Renderer::finish 와 같은 계산(띠 여부도 렌더 자동 규칙대로)
Image finishWhole(const Image& merged, const Plane& scale, const std::vector<NoiseProfile>& prof, const Plane& sky,
                  const Settings& s, const Color& color) {
  int rows = long(merged[0].h) * merged[0].w > RD_STRIP_PIXELS ? RD_STRIP_ROWS : 0;
  return finishFrame(merged, scale, prof, sky, s, color, rows, false);
}

} // namespace

void Preview::add(int k, Image raw) { raw_[k] = std::move(raw); }

void Preview::keep(int lo, int hi) {
  for (auto it = raw_.begin(); it != raw_.end();)
    it = (it->first < lo || it->first >= hi) ? raw_.erase(it) : std::next(it);
  if (rd_) rd_->keepOnly(lo, hi);
}

Renderer& Preview::rendererFor(const Settings& s) {
  bool gpu = gpu::enabled();
  if (rd_ && rdG_ == su_.g && rdCells_ == su_.cells.v && rdCellsC_ == su_.cells.c && rdCellsN_ == s.flicker_cells &&
      rdGpu_ == gpu) {
    rd_->holdSky(su_.heldSky, su_.heldW);
    return *rd_;
  }
  rd_.reset(); // 먼저 놓아 큰 장 두 벌을 같이 들지 않게
  RenderSetup rs;
  rs.s = s;
  rs.color = su_.color;
  rs.start = su_.start;
  rs.g = su_.g;
  rs.cells = su_.cells;
  rs.sky = su_.sky.size() ? su_.sky : Plane(1, 1); // 하늘 지도는 retune 에서 장마다
  rs.memoAlign = true;
  rs.steady = steady_;
  rs.heldSky = su_.heldSky;
  rs.heldW = su_.heldW; // 섞기 쪽 손잡이만 바꾸면 이웃 맞추기는 앞 것 그대로
  rd_ = std::make_unique<Renderer>(std::move(rs));
  rdG_ = su_.g;
  rdCells_ = su_.cells.v;
  rdCellsC_ = su_.cells.c;
  rdCellsN_ = s.flicker_cells;
  rdGpu_ = gpu;
  return *rd_;
}

void Preview::setSteady(Mask m) {
  if (m.h == steady_.h && m.w == steady_.w && m.v == steady_.v) return;
  steady_ = std::move(m);
  rd_.reset();
  cache_.clear();
}

const Image& Preview::rawAt(int k) const {
  auto it = raw_.find(k);
  if (it == raw_.end())
    throw std::invalid_argument(vn::tr("미리보기에 ", "Preview does not have frame ") + std::to_string(k) +
                                vn::tr(" 장이 없습니다", ""));
  return it->second;
}

Preview::Entry& Preview::mergedFor(int t, int lo, int hi, const Settings& s) {
  for (auto it = cache_.begin(); it != cache_.end(); ++it) {
    if (it->t != t || it->lo != lo || it->hi != hi || !same(it->s, s, false)) continue;
    if (it != cache_.begin()) {
      Entry e = std::move(*it);
      cache_.erase(it);
      cache_.push_front(std::move(e));
    }
    return cache_.front();
  }
  if (su_.skyKey >= 0 && t != su_.skyKey)
    throw std::invalid_argument(
        vn::tr("카메라가 움직이는 영상은 보는 장까지 옮긴 하늘 지도로 미리보기를 다시 만들어야 합니다",
               "With a moving camera, the preview must be rebuilt with the sky mask moved to the viewed frame"));
  Renderer& r = rendererFor(s);
  // 렌더 skyFor 와 같은 계산: 조각 첫 장 지도를 땅 밀림만큼 옮김
  const auto& d = su_.skyDrift;
  r.retune(s, su_.skyKey >= 0 && su_.sky.size() ? warpPlane(su_.sky, translation(-d.first, -d.second)) : su_.sky);
  for (int k = std::max(lo, t - reach(s)); k < std::min(hi, t + ahead(s) + 1); ++k)
    if (!r.has(k)) r.add(k, rawAt(k));
  Entry e;
  e.s = s;
  e.t = t;
  e.lo = lo;
  e.hi = hi;
  std::tie(e.merged, e.sky, e.scale) = r.mergedOnly(t, lo, hi);
  if (r.held() * e.merged[0].size() * 3 * sizeof(float) > pool::totalMemoryBytes() / PV_KEEP_DIV) rd_.reset();
  e.profiles = measureYcc(e.merged);
  cache_.push_front(std::move(e));
  while (cache_.size() > PV_CACHE) cache_.pop_back();
  return cache_.front();
}

Image Preview::region(int t, int lo, int hi, const Settings& s, Rect r) {
  validate(s);
  if (t < lo || t >= hi)
    throw std::invalid_argument(
        vn::tr("보는 장이 앞뒤 장 범위 밖입니다", "Viewed frame is outside the neighbor range"));
  const Image& ref = rawAt(t);
  int H = ref[0].h, W = ref[0].w;
  if (r.w <= 0 || r.h <= 0 || r.x < 0 || r.y < 0 || r.x + r.w > W || r.y + r.h > H)
    throw std::invalid_argument(vn::tr("미리보기 영역이 장 밖입니다", "Preview area is outside the frame"));
  Entry& e = mergedFor(t, lo, hi, s);
  const auto& prof = fixed_.empty() ? e.profiles : fixed_;
  if (needsWhole(s)) {
    if (!e.hasFinal || !same(e.finalS, s, true)) {
      e.final = finishWhole(e.merged, e.scale, prof, e.sky, s, su_.color);
      e.finalS = s;
      e.hasFinal = true;
    }
    return crop(e.final, r);
  }
  if (s.spatial != Spatial::Pyramid) return crop(e.merged, r);
  // 영역 + 둘레 여백만 다듬음(띠 다듬기와 같은 여백 = 장 전체를 다듬은 값과 같음)
  Rect m{std::max(0, r.x - DN_STRIP_MARGIN), std::max(0, r.y - DN_STRIP_MARGIN), 0, 0};
  m.w = std::min(W, r.x + r.w + DN_STRIP_MARGIN) - m.x;
  m.h = std::min(H, r.y + r.h + DN_STRIP_MARGIN) - m.y;
  Plane sp;
  if (e.scale.size()) {
    sp = Plane(m.h, m.w, uninit);
    for (int y = 0; y < m.h; ++y) std::copy_n(e.scale.row(m.y + y) + m.x, m.w, sp.row(y));
  }
  Image part = denoiseYcc(crop(e.merged, m), prof, knobsWith(s, sp));
  return crop(part, Rect{r.x - m.x, r.y - m.y, r.w, r.h});
}

namespace {

float madSigma(const Plane& b) {
  // 가장자리 4칸은 버림(피라미드 가장자리 영향), σ = 1.4826 × 중간값(|x − 중간값|)
  std::vector<float> v;
  for (int y = 4; y < b.h - 4; ++y) v.insert(v.end(), b.row(y) + 4, b.row(y) + b.w - 4);
  if (v.empty()) return 0;
  auto mid = [](std::vector<float>& a) {
    std::nth_element(a.begin(), a.begin() + a.size() / 2, a.end());
    return a[a.size() / 2];
  };
  std::vector<float> c = v;
  float m = mid(c);
  for (auto& x : v) x = std::fabs(x - m);
  return MAD_TO_SIGMA * mid(v);
}

// 자동 표에서 밝기 bright 의 대역 σ(구간 가운데 사이 직선 보간, 끝은 그대로 — np.interp 와 같게)
double profileAt(const NoiseProfile& p, int band, double bright) {
  const auto& sg = p.sigma[band];
  int n = int(sg.size());
  std::vector<double> c(n);
  for (int i = 0; i < n; ++i) c[i] = 0.5 * (p.edges[i] + p.edges[i + 1]);
  if (bright <= c[0]) return sg[0];
  if (bright >= c[n - 1]) return sg[n - 1];
  int i = int(std::upper_bound(c.begin(), c.end(), bright) - c.begin()) - 1;
  double f = (bright - c[i]) / (c[i + 1] - c[i]);
  return sg[i] + f * (sg[i + 1] - sg[i]);
}

} // namespace

std::vector<NoiseProfile> Preview::autoProfiles(int t, int lo, int hi, const Settings& s) {
  validate(s);
  return mergedFor(t, lo, hi, s).profiles;
}

std::vector<NoiseProfile> Preview::boxProfiles(int t, int lo, int hi, const Settings& s,
                                               const std::vector<Rect>& boxes) {
  validate(s);
  if (boxes.empty()) throw std::invalid_argument(vn::tr("잴 네모가 없습니다", "No boxes to measure"));
  Entry& e = mergedFor(t, lo, hi, s);
  int H = e.merged[0].h, W = e.merged[0].w;
  int bands = int(e.profiles[0].sigma.size());
  // ratio[c] = 네모·고운 대역마다 (잰 σ / 자동 σ)
  std::vector<std::vector<double>> ratio(3);
  for (const Rect& r : boxes) {
    if (r.w < NB_MIN_BOX || r.h < NB_MIN_BOX)
      throw std::invalid_argument(vn::tr("네모가 너무 작습니다(64×64 이상)", "Box is too small (64×64 or larger)"));
    if (r.x < 0 || r.y < 0 || r.x + r.w > W || r.y + r.h > H)
      throw std::invalid_argument(vn::tr("네모가 장 밖입니다", "Box is outside the frame"));
    Image c = crop(e.merged, r);
    double bright = 0;
    for (float v : c[0].v) bright += v;
    bright /= double(c[0].size());
    for (int ch = 0; ch < 3; ++ch) {
      auto pyr = buildPyramid(c[ch], bands + 1);
      for (int b = 0; b < std::min(NB_FINE_BANDS, bands); ++b) {
        double a = profileAt(e.profiles[ch], b, bright);
        if (a > 0) ratio[ch].push_back(madSigma(pyr[b]) / a);
      }
    }
  }
  std::vector<NoiseProfile> out = e.profiles;
  for (int ch = 0; ch < 3; ++ch) {
    auto& rs = ratio[ch];
    if (rs.empty()) continue;
    std::nth_element(rs.begin(), rs.begin() + rs.size() / 2, rs.end());
    double k = rs[rs.size() / 2];
    for (auto& band : out[ch].sigma)
      for (auto& v : band) v *= k;
  }
  return out;
}

std::vector<uint8_t> Preview::noiseSpots(int t, int lo, int hi, const Settings& s, int& bh, int& bw) {
  validate(s);
  return flatBlocks(mergedFor(t, lo, hi, s).merged[0], bh, bw);
}

void Preview::fixProfiles(std::vector<NoiseProfile> p) {
  fixed_ = std::move(p);
  for (auto& e : cache_) e.hasFinal = false; // 장 전체 결과는 노이즈 기록으로 만든 것 → 다시
}

Image Preview::original(int t, Rect r) const {
  const Image& im = rawAt(t);
  if (r.w <= 0 || r.h <= 0 || r.x < 0 || r.y < 0 || r.x + r.w > im[0].w || r.y + r.h > im[0].h)
    throw std::invalid_argument(vn::tr("미리보기 영역이 장 밖입니다", "Preview area is outside the frame"));
  return crop(im, r);
}

std::vector<uint8_t> previewSdr(const Image& ycc, const Color& c, int down, int& outH, int& outW) {
  return sdrPreview(ycc, c.matrix, down, 1.0, outH, outW);
}

std::vector<float> previewLinear(const Image& ycc, const Color& c, int down, int& outH, int& outW) {
  outH = ycc[0].h / down;
  outW = ycc[0].w / down;
  Image small{Plane(outH, outW, uninit), Plane(outH, outW, uninit), Plane(outH, outW, uninit)};
  float inv = 1.0f / float(down * down);
  for (int ch = 0; ch < 3; ++ch)
    parallelFor(outH, [&](int a, int b) {
      for (int y = a; y < b; ++y)
        for (int x = 0; x < outW; ++x) {
          float s = 0;
          for (int dy = 0; dy < down; ++dy) {
            const float* row = ycc[ch].row(y * down + dy) + size_t(x) * down;
            for (int dx = 0; dx < down; ++dx) s += row[dx];
          }
          small[ch].at(y, x) = s * inv;
        }
    });
  Image lin = toLinear(small, c);
  std::vector<float> out(size_t(outH) * outW * 3);
  const float white = float(SDR_WHITE_NITS); // 보통 흰색 = 1
  parallelEach(size_t(outH) * outW, [&](size_t i) {
    for (int ch = 0; ch < 3; ++ch) out[i * 3 + ch] = lin[ch].v[i] / white;
  });
  return out;
}

} // namespace vn
