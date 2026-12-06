#include "render.h"

#include <cmath>
#include <stdexcept>
#include <string>

#include "denoise.h"
#include "even.h"
#include "gpu/gpu.h"
#include "lang.h"
#include "parallel.h"
#include "prof.h"
#include "stars.h"

namespace vn {

Renderer::Renderer(RenderSetup setup) : su_(std::move(setup)) {
  validate(su_.s);
  if (su_.cells.t && su_.cells.c % su_.s.flicker_cells != 0)
    throw std::invalid_argument(vn::tr("부분 깜빡임 칸 곱 크기가 flicker_cells 와 안 맞습니다",
                                       "Local flicker cell gain size does not match flicker_cells"));
  requireSupported(su_.s);
  if (su_.s.align == Align::Sky && su_.sky.size() == 0)
    throw std::invalid_argument(vn::tr("하늘 맞추기에는 하늘 지도가 필요합니다", "Sky alignment needs a sky mask"));
}

// 16비트 보관: 원본 → 코드값(q). 코드로 정확히 안 돌아오는 화소가 하나라도 있으면 false(q 는 채우다 만 것)
static bool packCodes(const Image& raw, const RenderSetup& su, std::array<std::vector<uint16_t>, 3>& q) {
  for (int c = 0; c < 3; ++c) {
    float off = su.codeOff[c], sc = su.codeScale[c];
    q[c].resize(raw[c].size());
    for (size_t p = 0; p < q[c].size(); ++p) {
      float v = raw[c].v[p];
      double code = std::nearbyint(double(v) * sc + off);
      if (!(code >= 0 && code <= 65535)) return false;
      q[c][p] = uint16_t(code);
      if ((float(q[c][p]) - off) / sc != v) return false;
    }
  }
  return true;
}

// 원본 → 깜빡임 고친 장(lg = 화면 전체 log 곱, cells = 부분 깜빡임 칸 곱, 비면 없음)
static Image gainedFrame(const Image& raw, const RenderSetup& su, double lg, const std::vector<double>& cells, int h,
                         int w) {
  if (gpu::enabled()) {
    int gx = su.s.flicker_cells, gy = su.cells.c / gx;
    Image f = gpu::applyGain(raw, su.color, lg, cells.empty() ? nullptr : &cells, gy, gx, h);
    if (!su.gpuLean) gpu::keep(f); // 창에 있는 동안 GPU 에 남김(CUDA: 별 찾기·옮기기·겹치기가 다시 안 올림)
    return f;
  }
  Plane map = cells.empty() ? Plane(h, w) : gainMap(cells, su.cells.c / su.s.flicker_cells, su.s.flicker_cells, h, w);
  return applyGainLinear(raw, su.color, lg, &map); // 칸 곱이 없어도 log(1)=0 지도(파이썬과 같은 계산)
}

// render_video.deflickered: log 곱 = log(g) + 칸 지도 → 선형에서 곱하고 되돌림(곱이 1 이어도 왕복은 함).
// 다른 스레드(영상 읽기)에서 불러도 됨: 계산은 잠금 없이, 목록에 넣을 때만 잠금. 하늘 맞추기면 별 자리도 여기서 미리
// 찾음.
void Renderer::add(int k, const Image& raw) {
  VN_PROF("render.add(깜빡임 곱)");
  int i = k - su_.start;
  if (i < 0 || i >= int(su_.g.size()))
    throw std::invalid_argument(vn::tr("깜빡임 기록 범위 밖 장입니다", "Frame is outside the flicker record"));
  Held hd;
  hd.lg = std::log(su_.g[i]);
  if (su_.cells.t)
    hd.cells.assign(su_.cells.v.begin() + size_t(i) * su_.cells.c, su_.cells.v.begin() + size_t(i + 1) * su_.cells.c);
  int h = raw[0].h, w = raw[0].w;
  h_ = h;
  w_ = w;
  bool compact = su_.compact && packCodes(raw, su_, hd.q);
  if (su_.compact && !compact) hd.q = {};
  if (!compact) hd.f = gainedFrame(raw, su_, hd.lg, hd.cells, h, w);
  std::optional<std::vector<StarCand>> cs;
  if (!compact && su_.s.align == Align::Sky) {
    VN_PROF("align.starPoints");
    cs = starCands(hd.f[0]);
  }
  std::lock_guard<std::mutex> g(mu_);
  if (compact) ++compactCount_;
  frames_[k] = std::move(hd);
  if (cs) {
    stars_[k] = brightest(*cs);
    cands_[k] = std::move(*cs);
  }
  small_.erase(k);
}

Image Renderer::rows(int k, int r0, int r1) const {
  const Held& h = heldAt(k);
  if (!h.isCompact()) return rowsOf(h.f, r0, r1);
  Image raw;
  for (int c = 0; c < 3; ++c) {
    raw[c] = Plane(r1 - r0, w_);
    float off = su_.codeOff[c], sc = su_.codeScale[c];
    const uint16_t* src = h.q[c].data() + size_t(r0) * w_;
    parallelEach(raw[c].size(), [&](size_t p) { raw[c].v[p] = (float(src[p]) - off) / sc; });
  }
  if (gpu::enabled()) {
    int gx = su_.s.flicker_cells, gy = su_.cells.c / gx;
    return gpu::applyGain(raw, su_.color, h.lg, h.cells.empty() ? nullptr : &h.cells, gy, gx, h_, r0);
  }
  Plane map = h.cells.empty()
                  ? Plane(r1 - r0, w_)
                  : gainMap(h.cells, su_.cells.c / su_.s.flicker_cells, su_.s.flicker_cells, h_, w_, r0, r1);
  return applyGainLinear(raw, su_.color, h.lg, &map);
}

const Image& Renderer::view(int k, Image& tmp) const {
  const Held& h = heldAt(k);
  if (!h.isCompact()) return h.f;
  tmp = rows(k, 0, h_);
  return tmp;
}

const Plane& Renderer::luma(int k, Plane& y) const {
  const Held& h = heldAt(k);
  if (!h.isCompact()) return h.f[0];
  y = Plane(h_, w_);
  for (int r0 = 0; r0 < h_; r0 += RD_STRIP_ROWS) {
    int r1 = std::min(h_.load(), r0 + RD_STRIP_ROWS);
    Image part = rows(k, r0, r1);
    std::copy(part[0].v.begin(), part[0].v.end(), y.row(r0));
  }
  return y;
}

int Renderer::stripRows(int h, int w) const {
  if (su_.stripRows >= 0) return su_.stripRows;
  return long(h) * w > RD_STRIP_PIXELS ? RD_STRIP_ROWS : 0;
}

const Points& Renderer::stars(int k) {
  cands(k);
  std::lock_guard<std::mutex> g(mu_);
  return stars_.at(k);
}

const std::vector<StarCand>& Renderer::cands(int k) {
  {
    std::lock_guard<std::mutex> g(mu_);
    auto it = cands_.find(k);
    if (it != cands_.end()) return it->second;
  }
  Plane tmp;
  std::vector<StarCand> c;
  {
    VN_PROF("align.starPoints");
    c = starCands(luma(k, tmp));
  }
  std::lock_guard<std::mutex> g(mu_);
  auto it = cands_.find(k); // 그새 다른 스레드가 넣었으면 그것
  if (it != cands_.end()) return it->second;
  stars_[k] = brightest(c);
  return cands_.emplace(k, std::move(c)).first->second;
}

const PlaneD& Renderer::smallY(int k) {
  {
    std::lock_guard<std::mutex> g(mu_);
    auto it = small_.find(k);
    if (it != small_.end()) return it->second;
  }
  Plane tmp;
  PlaneD p = shrinkMean(luma(k, tmp), checkStep(w_));
  std::lock_guard<std::mutex> g(mu_);
  return small_.emplace(k, std::move(p)).first->second;
}

// 카메라가 움직이면 하늘 지도도 땅과 함께 밀림: t−1 → t 땅 밀림을 이어 붙여 key 장 지도를 옮김.
// 그 장 사이 땅을 못 찾으면 앞 걸음 그대로(일정한 속도로 도는 카메라).
Plane Renderer::skyFor(int t, const std::map<int, SkyGround>& sg) {
  if (!su_.skyFollow) return su_.sky;
  if (t == su_.skyKey) {
    drift_ = {0, 0};
  } else {
    if (t != lastT_ + 1)
      throw std::invalid_argument(vn::tr("움직이는 하늘 지도는 key 장부터 차례로 처리해야 합니다",
                                         "A moving sky mask must be processed in order from the key frame"));
    auto it = sg.find(t - 1);
    if (it != sg.end() && it->second.hasGround) step_ = {-it->second.ground.first, -it->second.ground.second};
    drift_ = {drift_.first + step_.first, drift_.second + step_.second};
  }
  lastT_ = t;
  return warpPlane(su_.sky, translation(-drift_.first, -drift_.second));
}

static std::vector<const SkyGround*> skyGroundsOf(const std::map<int, SkyGround>& sg, const std::vector<int>& js) {
  std::vector<const SkyGround*> out;
  for (int j : js) out.push_back(&sg.at(j));
  return out;
}

const std::optional<EdgeBand>& Renderer::edgeRows(const Plane& sky) {
  if (!edgeBand_) edgeBand_ = edgeBand(sky);
  return *edgeBand_;
}

struct Renderer::Job {
  int t = 0;
  // 16비트 보관이면 풀어 쓴 가운데 장. ref 가 가리키므로 Job 이 옮겨져도 주소가 그대로여야 함(make_shared 로 옮김)
  std::unique_ptr<Image> refOwned = std::make_unique<Image>();
  const Image* ref = nullptr;
  std::vector<Image> owned; // 맞춘 이웃(또는 16비트에서 풀어 쓴 장)
  Frames nb;
  Plane sky;
  Plane sharp; // 별 둘레(하늘 쪽을 3차로 옮기는 곳), 하늘 맞추기일 때만
  std::unique_ptr<Image>
      cleaned;  // 잡티 지우기·어두운 점 메우기 한 가운데 장(GPU 섬세하게 — 섞기는 이것 기준, Job 이 옮겨져도 그대로)
  Image merged; // 준비에서 겹치기까지 끝난 경우
  Plane scale;  // 고르게 다듬기 σ 배율 지도(끔이면 빔)
  std::shared_ptr<SimilarPrep> prep; // GPU 섬세하게: 섞기는 마무리에서
  std::optional<OutSpec> out;        // 있으면 마무리에서 저장 코드값·미리보기까지
  int nbCount = 0;                   // 섞은 이웃 수(바뀌면 노이즈 표를 다시 잼)
};

Image finishFrame(Image merged, const Plane& scale, const std::vector<NoiseProfile>& prof, const Plane& sky,
                  const Settings& s, const Color& color, int rows, bool onDevice) {
  Image final;
  if (s.spatial != Spatial::Pyramid) {
    final = std::move(merged);
  } else {
    DenoiseKnobs k = denoiseKnobs(s);
    if (scale.size()) k.sigmaScale = &scale;
    bool onGpu = rows == 0 && gpu::enabled() && gpu::denoiseSupported(k);
    if (onDevice && !onGpu) {
      gpu::toHost(merged);
      gpu::toHost(scale);
    }
    VN_PROF("denoise");
    std::optional<gpu::DeviceOnly> dev; // 다듬은 장은 별 밝게·저장 코드값(GPU)이 씀
    if (onDevice) dev.emplace();
    final = rows > 0 ? denoiseStrips(merged, prof, k, rows) : denoiseYcc(merged, prof, k);
  }
  VN_PROF("boostStars");
  std::optional<gpu::DeviceOnly> dev;
  if (onDevice) dev.emplace();
  return boostStars(std::move(final), s, color, s.align == Align::Sky ? &sky : nullptr);
}

// 준비할 장 t 의 이웃 고르기: [lo, hi) 안 겹칠 범위, 같은 장(복제 장)은 뺌(pipeline distinct)
std::vector<int> Renderer::neighborsOf(int t, int lo, int hi) {
  const Settings& s = su_.s;
  std::vector<int> js;
  for (int j = t - reach(s); j <= t + ahead(s); ++j) {
    if (j < lo || j >= hi || j == t) continue;
    js.push_back(j);
  }
  std::vector<const PlaneD*> ys;
  for (int j : js) ys.push_back(&smallY(j));
  std::vector<int> keep;
  for (size_t i : distinct(smallY(t), ys)) keep.push_back(js[i]);
  return keep;
}

// 이웃마다 하늘·땅 움직임(al.sg). 별 자리(기억해 둠)는 먼저 차례로, 이웃마다 하늘 맞추기는 동시에(난수 씨앗이 호출마다
// 같아 결과 같음)
void Renderer::skyGrounds(const Job& job, Aligned& al) {
  const Image& ref = *job.ref;
  const int t = job.t;
  const std::vector<int>& js = al.js;
  const Points& pt = stars(t);
  std::vector<const Points*> pj;
  for (int j : js) pj.push_back(&stars(j));
  std::vector<SkyGround> got(js.size());
  VN_PROF("align.skyAndGround");
  auto one = [&](int i) {
    Plane tmp;
    got[i] = skyAndGround(ref[0], luma(js[i], tmp), reachFor(js[i] - t), &pt, pj[i]);
    if (got[i].sky.kind != SkyModel::None) smallY(js[i]); // 확인용으로 미리(동시에)
  };
  if (su_.compact) { // 16비트 보관(메모리 마지막 수단)이면 밝기 장을 한 번에 여럿 풀지 않게 차례로
    for (size_t i = 0; i < js.size(); ++i) one(int(i));
  } else {
    parallelFor(int(js.size()), [&](int a, int b) {
      for (int i = a; i < b; ++i) one(i);
    });
  }
  for (size_t i = 0; i < js.size(); ++i) al.sg[js[i]] = got[i];
}

// 옮겨 본 하늘이 안 옮긴 것보다 크게 어긋나면 안 옮김(새벽처럼 별 대신 엉뚱한 무늬로 맞춘 경우)
void Renderer::keepSkies(const Job& job, Aligned& al) {
  VN_PROF("align.keepSky");
  int k = checkStep(w_);
  const PlaneD& refS = smallY(job.t);
  PlaneD moving; // 카메라가 움직이면 지도도 장마다 다름
  if (su_.skyFollow)
    moving = shrinkMean(job.sky, k);
  else if (skySmall_.size() == 0)
    skySmall_ = shrinkMean(job.sky, k);
  const PlaneD& maskS = su_.skyFollow ? moving : skySmall_;
  for (int j : al.js) {
    SkyGround& g = al.sg[j];
    if (g.sky.kind != SkyModel::None) g.sky = keepSkySmall(refS, smallY(j), maskS, k, g.sky, g.hasGround);
  }
}

// 하늘 맞추기: 이웃마다 하늘·땅 움직임 → 하늘 지도 → (고정값 / 디딤돌) → 옮긴 게 더 나쁘면 안 옮김
void Renderer::measureSky(Job& job, Aligned& al, bool hold) {
  const Image& ref = *job.ref;
  const int t = job.t;
  const std::vector<int>& js = al.js;
  const std::vector<int>& offsets = al.offsets;
  std::map<int, SkyGround>& sg = al.sg;
  skyGrounds(job, al);
  {
    VN_PROF("align.skyFor");
    job.sky = skyFor(t, sg);
  }
  if (hold && job.sky.size()) {
    // 한 번 재서 고정: 잰 움직임을 간격만큼 늘려 그대로(구름·해 질 녘·새벽에도, 아래 '옮긴 게 더 나쁘면 안 옮김' 검사도
    // 안 함)
    for (size_t i = 0; i < js.size(); ++i) sg[js[i]].sky = heldSky(su_.heldSky, su_.heldW, w_, offsets[i]);
    job.sharp = sharpMap(cands(t), ref[0].h, ref[0].w);
  }
  if (!hold && job.sky.size() && !js.empty()) {
    VN_PROF("align.stepSkies");
    std::vector<const std::vector<StarCand>*> nbC;
    std::vector<SkyGround> got;
    for (int j : js) nbC.push_back(&cands(j)), got.push_back(sg[j]);
    stepSkies(ref[0], cands(t), nbC, offsets, job.sky, su_.skyFollow, got, &fixedSky_);
    for (size_t i = 0; i < js.size(); ++i) sg[js[i]] = got[i];
    VN_PROF("align.sharpMap");
    job.sharp = sharpMap(cands(t), ref[0].h, ref[0].w);
  }
  if (!hold && job.sky.size()) keepSkies(job, al);
}

// 조각마다 맞추기: 이웃마다 조각 밀림
void Renderer::measureFlows(const Job& job, Aligned& al) {
  const Settings& s = su_.s;
  const Image& ref = *job.ref;
  const std::vector<int>& js = al.js;
  std::vector<BlockFlow>& flows = al.flows;
  {
    VN_PROF("align.blockMotion");
    int far = searchReach(s);
    auto one = [&](size_t i) {
      Plane tmp;
      flows[i] = blockMotion(ref[0], luma(js[i], tmp), far, s.local_still);
    };
    if (gpu::enabled() && !su_.compact) { // 이웃마다 다른 스레드(자기 GPU 큐)로 동시에
      std::vector<std::future<void>> fs;
      for (size_t i = 0; i < js.size(); ++i) fs.push_back(std::async(std::launch::async, one, i));
      for (auto& f : fs) f.get();
    } else {
      for (size_t i = 0; i < js.size(); ++i) one(i);
    }
  }
}

// 맞추기 앞부분(이웃 고르기·움직임 재기). 같은 장·같은 손잡이면 기억해 둔 것을 씀(memoAlign)
Renderer::Aligned Renderer::alignFront(Job& job, int lo, int hi) {
  const Settings& s = su_.s;
  const int t = job.t;
  Aligned al;
  al.js = neighborsOf(t, lo, hi);
  for (int j : al.js) al.offsets.push_back(j - t);
  al.flows.resize(al.js.size());
  // 맞추기에 드는 손잡이(이웃 범위·정렬 방식·조각 밀림 손잡이)
  bool hold = s.align == Align::Sky && s.sky_hold && su_.heldSky.off != 0;
  std::string memoKey = choiceName(s.align) + std::string(hold ? "+hold" : "") + "|" + std::to_string(reach(s)) + "|" +
                        std::to_string(ahead(s)) + "|" + std::to_string(s.local_reach) + "|" +
                        std::to_string(s.local_still);
  bool memoHit = su_.memoAlign && memo_.t == t && memo_.lo == lo && memo_.hi == hi && memo_.key == memoKey &&
                 memo_.js == al.js && memo_.skyIn.h == su_.sky.h && memo_.skyIn.w == su_.sky.w &&
                 memo_.skyIn.v == su_.sky.v;
  if (memoHit) {
    al.sg = memo_.sg;
    job.sky = memo_.sky;
    job.sharp = memo_.sharp;
    al.flows = memo_.flows;
    return al;
  }
  if (s.align == Align::Sky) measureSky(job, al, hold);
  if (s.align == Align::Local) measureFlows(job, al);
  if (su_.memoAlign) memo_ = AlignMemo{t, lo, hi, memoKey, su_.sky, al.js, al.sg, job.sky, job.sharp, al.flows};
  return al;
}

// 이웃마다 통째로 맞춤(밝기 칸 맞추기까지). 하늘 맞추기는 띠 크기로 나눠 이어 붙임(줄마다 따로라 값 같음)
std::vector<Image> Renderer::warpHeld(Job& job, const Aligned& al, int nrows) {
  const Settings& s = su_.s;
  const Image& ref = *job.ref;
  const std::vector<int>& js = al.js;
  const Plane* sharp = job.sharp.size() ? &job.sharp : nullptr;
  int cell = s.stack == Stack::Similar ? s.light_match : 0;
  PlaneD refCells = cell > 0 ? cellMeans(ref[0], cell) : PlaneD();
  int h = ref[0].h;
  auto one = [&](size_t i) {
    const Image& f = heldAt(js[i]).f;
    Image o = s.align == Align::Local ? alignLocal(f, al.flows[i]) : f;
    if (s.align == Align::Sky) {
      const SkyGround& g = al.sg.at(js[i]);
      for (int a = 0; a < h; a += nrows) {
        int b = std::min(h, a + nrows);
        Image part = alignSkyGroundRows(f, g.sky, job.sky, g.groundPtr(), a, b, sharp);
        for (int c = 0; c < 3; ++c) std::copy(part[c].v.begin(), part[c].v.end(), o[c].row(a));
      }
    }
    if (cell > 0) matchLight(refCells, o, cell);
    return o;
  };
  std::vector<Image> held(js.size());
  VN_PROF("align.warp");
  if (gpu::enabled()) { // 이웃마다 다른 스레드(자기 GPU 큐)로 동시에. 하늘 지도는 먼저 올려 둠(띠마다 다시 안 올림)
    if (s.align == Align::Sky) gpu::keep(job.sky);
    if (sharp) gpu::keep(job.sharp);
    std::vector<std::future<Image>> fs;
    for (size_t i = 0; i < js.size(); ++i) fs.push_back(std::async(std::launch::async, one, i));
    for (size_t i = 0; i < js.size(); ++i) held[i] = fs[i].get();
  } else {
    for (size_t i = 0; i < js.size(); ++i) held[i] = one(i);
  }
  return held;
}

// 띠 처리(맞춘 이웃 들고): 이웃을 한 번만 맞춰(밝기 칸 맞추기까지) 들고 띠마다 잘라 씀. 맞추기는 띠 크기로 나눠 이어
// 붙임(줄마다 따로라 값 같음) — 큰 장을 통째 한 번에 맞추면 GPU 에서 띠로 나눈 것보다 느리고 메모리도 더 씀.
void Renderer::mergeHeldStrips(Job& job, const Aligned& al, int nrows, bool wantStill) {
  const Settings& s = su_.s;
  const Image& ref = *job.ref;
  const std::vector<int>& js = al.js;
  const Plane& sky = job.sky;
  const Plane* sharp = job.sharp.size() ? &job.sharp : nullptr;
  const std::map<int, SkyGround>& sg = al.sg;
  std::vector<Image> held = warpHeld(job, al, nrows);
  if (guardsEdge(s) && sky.size()) {
    if (auto band = edgeRows(sky)) {
      VN_PROF("align.edgePick");
      EdgePick ep = edgePick(
          ref, sky, sharp, *band, held.size(), [&](size_t k) { return rowsOf(held[k], band->y0, band->y1); },
          [&](size_t k, Image&) -> const Image& { return heldAt(js[k]).f; }, skyGroundsOf(sg, js));
      for (size_t k = 0; k < held.size(); ++k) applyEdge(held[k], 0, ep, k);
    }
  }
  RowSource src = [&held](int k, int y0, int y1, bool) { return rowsOf(held[k], y0, y1); };
  RowSource still = [&](int k, int y0, int y1, bool lumaOnly) {
    return stillNeighborRows(heldAt(js[k]).f, sg.at(js[k]), sky, y0, y1, lumaOnly);
  };
  Settings sm = s;
  sm.light_match = 0; // 위에서 맞춤
  VN_PROF("merge(띠, 맞춘 이웃 들고)");
  MergeResult mr = mergeStrips(ref, int(js.size()), src, sm, al.offsets, nrows, &simCache_,
                               wantStill ? &still : nullptr, wantStill ? sharp : nullptr);
  job.merged = std::move(mr.out);
  job.scale = std::move(mr.scale);
}

// 이웃 k 의 [y0, y1) 줄을 그때 맞춤(16비트 보관이면 필요한 줄만 풀어 씀)
Image Renderer::lazyRows(const Job& job, const Aligned& al, int k, int y0, int y1, bool lumaOnly) const {
  VN_PROF("strips.src(이웃 줄 맞추기)");
  const Settings& s = su_.s;
  const Plane* sharp = job.sharp.size() ? &job.sharp : nullptr;
  int j = al.js[k];
  if (s.align == Align::Local) {
    const BlockFlow& flow = al.flows[k];
    const Held& hd = heldAt(j);
    if (!hd.isCompact()) return flowWarpRows(hd.f, h_, 0, flow, y0, y1);
    int s0, s1;
    flowSourceRows(flow, h_, y0, y1, s0, s1);
    return flowWarpRows(rows(j, s0, s1), h_, s0, flow, y0, y1);
  }
  if (s.align != Align::Sky) return rows(j, y0, y1);
  const SkyGround& g = al.sg.at(j);
  const Held& hd = heldAt(j);
  if (!hd.isCompact()) return alignSkyGroundRows(hd.f, g.sky, job.sky, g.groundPtr(), y0, y1, sharp, lumaOnly);
  return alignSkyGroundRowsFrom([&](int a, int b) { return rows(j, a, b); }, h_, w_, g.sky, job.sky, g.groundPtr(), y0,
                                y1, sharp, lumaOnly);
}

// 하늘 안 옮긴 이웃 k 의 [y0, y1) 줄(땅 밀림만)
Image Renderer::lazyStillRows(const Job& job, const Aligned& al, int k, int y0, int y1, bool lumaOnly) const {
  int j = al.js[k];
  const SkyGround& g = al.sg.at(j);
  const Held& hd = heldAt(j);
  if (!hd.isCompact()) return stillNeighborRows(hd.f, g, job.sky, y0, y1, lumaOnly);
  if (!g.hasGround) return rows(j, y0, y1);
  return alignSkyGroundRowsFrom([&](int a, int b) { return rows(j, a, b); }, h_, w_,
                                translation(g.ground.first, g.ground.second), job.sky, g.groundPtr(), y0, y1, nullptr,
                                lumaOnly);
}

// 띠 처리(띠마다 이웃 줄을 그때 맞춤, 16비트 보관 포함)
void Renderer::mergeLazyStrips(Job& job, const Aligned& al, int nrows, bool wantStill) {
  const Settings& s = su_.s;
  const Image& ref = *job.ref;
  const std::vector<int>& js = al.js;
  const Plane& sky = job.sky;
  const Plane* sharp = job.sharp.size() ? &job.sharp : nullptr;
  RowSource src = [&](int k, int y0, int y1, bool lumaOnly) { return lazyRows(job, al, k, y0, y1, lumaOnly); };
  RowSource still = [&](int k, int y0, int y1, bool lumaOnly) { return lazyStillRows(job, al, k, y0, y1, lumaOnly); };
  std::optional<EdgePick> eg;
  if (guardsEdge(s) && sky.size()) {
    if (auto band = edgeRows(sky)) {
      VN_PROF("align.edgePick");
      eg = edgePick(
          ref, sky, sharp, *band, js.size(), [&](size_t k) { return src(int(k), band->y0, band->y1); },
          [&](size_t k, Image& tmp) -> const Image& { return view(js[k], tmp); }, skyGroundsOf(al.sg, js));
    }
  }
  RowSource guarded = [&](int k, int y0, int y1, bool lumaOnly) {
    Image im = src(k, y0, y1, lumaOnly);
    if (eg && y0 < eg->y1 && y1 > eg->y0) {
      gpu::toHost(im);
      applyEdge(im, y0, *eg, size_t(k));
      gpu::forget(im);
    }
    return im;
  };
  VN_PROF("merge(띠, 맞추기 포함)");
  MergeResult mr = mergeStrips(ref, int(js.size()), eg ? guarded : src, s, al.offsets, nrows, &simCache_,
                               wantStill ? &still : nullptr, wantStill ? sharp : nullptr);
  job.merged = std::move(mr.out);
  job.scale = std::move(mr.scale);
}

// 통째 길에서 무엇을 GPU 에 둘지
struct WholePlan {
  bool split = false;    // 섞기(GPU 섬세하게)를 마무리로 미룸
  bool devOnly = false;  // 옮긴 이웃은 GPU 에만
  bool gpuStack = false; // 강하게·잔상 밝은 것만 섞기가 GPU
  bool warpGpu = false;  // 이웃 옮기기를 이웃마다 다른 스레드(자기 GPU 큐)로
};

static WholePlan wholePlan(const Settings& s, size_t n, bool compact) {
  // 섬세하게 + GPU + 색 창 넓히기 없음 = 보통 렌더: (잡티·메우기는 여기서) 섞기(GPU)는 마무리로 미룸. 그 밖은 여기서
  // 겹치기까지.
  WholePlan pl;
  pl.split =
      gpu::enabled() && s.stack == Stack::Similar && n > 0 && !(s.chroma_window > s.window && int(n) > s.window - 1);
  // 미루는 길에서 옮긴 이웃은 GPU 함수만 씀 → GPU 에만 둠(CPU 판으로 가는 곳은 그 자리에서 toHost).
  // 잡티·메우기는 장 전체를 CPU 에서 봄.
  pl.devOnly = pl.split && !(s.dust || s.dark_fill > 0);
  // 강하게·잔상 밝은 것만도 섞기가 GPU(stack_reject.cpp reject·stack_echo.cpp echoWhole) → 옮긴 이웃은 GPU 에만.
  // 강하게는 CPU 가 읽는 밝기(움직임 몫·노이즈)와 첫 이웃 색(노이즈)만 아래에서 내림. 장 수가 GPU 판 한도를 넘으면 CPU
  // 판이라 그대로.
  pl.gpuStack = gpu::enabled() && !(s.dust || s.dark_fill > 0) && n + 1 <= gpu::REJECT_MAX &&
                (s.stack == Stack::Reject || (s.stack == Stack::Echo && !s.echo_clean && !s.echo_lights));
  pl.devOnly = pl.devOnly || pl.gpuStack;
  // GPU 면 이웃 옮기기를 이웃마다 다른 스레드(자기 GPU 큐)로 동시에 보냄(기다림을 한 번으로). 결과는 차례로 한 것과
  // 같음.
  pl.warpGpu = (s.align == Align::Sky || s.align == Align::Local) && gpu::enabled() && !compact;
  return pl;
}

// 조각마다 맞추기 이웃 하나를 GPU 로: 밝기 칸 맞추기까지 GPU 함수 안에서(하늘·땅 길과 같음: CUDA 는 내렸다 다시 안
// 올림)
static Image warpLocalGpu(const Image& f, const BlockFlow& flow, const PlaneD& refCells, int cell, bool devOnly) {
  Image w;
  bool done = false;
  if (!flow.empty() && gpu::worthIt(f[0].size())) {
    std::optional<gpu::DeviceOnly> dev;
    if (devOnly) dev.emplace();
    done = gpu::flowWarpRows(f, f[0].h, 0, flow, 0, f[0].h, w, &refCells, cell);
  }
  if (!done) {
    w = alignLocal(f, flow);
    if (cell > 0) matchLight(refCells, w, cell);
  }
  gpu::keep(w);
  return w;
}

// 하늘 맞추기 이웃 하나를 GPU 로: 밝기 칸 맞추기까지 GPU 함수 안에서(CUDA: 옮긴 장을 내려 맞춘 뒤 다시 올리지 않음, 값
// 같음). 두 쪽 다 새 Image 여야 함: 한쪽이 const 참조면 결과가 복사돼 keep 이 GPU 결과를 못 빌리고 다시 올림(느려짐)
static Image warpSkyGpu(const Image& f, const SkyGround& g, const Plane& sky, const Plane* sharp,
                        const PlaneD& refCells, int cell, bool devOnly) {
  bool none = g.sky.kind == SkyModel::None;
  Image w;
  if (none) {
    w = alignSkyGround(f, g.sky, sky, g.groundPtr(), sharp);
    matchLight(refCells, w, cell);
  } else {
    std::optional<gpu::DeviceOnly> dev;
    if (devOnly) dev.emplace();
    w = gpu::alignRows(f, f[0].h, 0, g.sky, sky, g.groundPtr(), 0, f[0].h, &refCells, cell, sharp);
    dev.reset();
  }
  gpu::keep(w);
  return w;
}

// 하늘 안 옮긴 이웃 하나(강하게 + 하늘 맞추기). 땅 밀림이 없고 f 가 보관한 장 그대로면 f, 아니면 keep 에 만듦
static const Image* stillOf(const Image& f, const Image& owned, const SkyGround& g, const Plane& sky, Image& keep) {
  if (!g.hasGround && &f != &owned) return &f;
  keep = stillNeighbor(f, g, sky);
  return &keep;
}

// CPU 로 이웃 i 하나 옮기기(+ 밝기 칸 맞추기) → job.owned[i]·job.nb. f = 보관한 장(16비트 보관이면 owned[i] 에 풀어 쓴
// 것)
void Renderer::warpOneCpu(Job& job, const Aligned& al, size_t i, const Image& f, const PlaneD& refCells, int cell) {
  const Settings& s = su_.s;
  const Plane* sharp = job.sharp.size() ? &job.sharp : nullptr;
  if (s.align == Align::Sky) {
    const SkyGround& g = al.sg.at(al.js[i]);
    VN_PROF("align.warp");
    job.owned[i] = alignSkyGround(f, g.sky, job.sky, g.groundPtr(), sharp);
    if (cell > 0) matchLight(refCells, job.owned[i], cell);
    job.nb.push_back(&job.owned[i]);
  } else if (s.align == Align::Local) {
    VN_PROF("align.warp");
    job.owned[i] = alignLocal(f, al.flows[i]);
    if (cell > 0) matchLight(refCells, job.owned[i], cell);
    job.nb.push_back(&job.owned[i]);
  } else if (cell > 0) {
    if (&f != &job.owned[i]) job.owned[i] = f;
    matchLight(refCells, job.owned[i], cell);
    job.nb.push_back(&job.owned[i]);
  } else {
    job.nb.push_back(&f);
  }
}

// 통째 길: 이웃을 옮겨(밝기 칸 맞추기까지) job.owned·job.nb 에. 강하게 + 하늘 맞추기면 하늘 안 옮긴 이웃도(stillNb)
void Renderer::warpNeighbors(Job& job, const Aligned& al, bool warpGpu, bool devOnly, bool wantStill,
                             std::vector<Image>& stillOwned, Frames& stillNb) {
  const Settings& s = su_.s;
  const Image& ref = *job.ref;
  const std::vector<int>& js = al.js;
  const Plane& sky = job.sky;
  const Plane* sharp = job.sharp.size() ? &job.sharp : nullptr;
  job.owned.resize(js.size());
  if (warpGpu && s.align == Align::Sky) gpu::keep(job.sky); // 이웃 4장이 같은 하늘 지도를 씀
  if (warpGpu && sharp) gpu::keep(job.sharp);
  // 밝기 칸 맞추기(섬세하게): 옮긴 이웃을 제자리에서 맞춤(GPU 에 남기기 전에) → merge 에는 끈 설정으로
  int cell = s.stack == Stack::Similar ? s.light_match : 0;
  PlaneD refCells = cell > 0 ? cellMeans(ref[0], cell) : PlaneD();
  std::vector<std::future<Image>> warped(js.size());
  stillOwned.resize(js.size());
  for (size_t i = 0; i < js.size(); ++i) {
    const Image& f = view(js[i], job.owned[i]);
    // 옮기기 전에(16비트 보관이면 f 가 곧 덮일 owned[i])
    if (wantStill) stillNb.push_back(stillOf(f, job.owned[i], al.sg.at(js[i]), sky, stillOwned[i]));
    if (warpGpu && s.align == Align::Local) {
      warped[i] = std::async(std::launch::async, [&f, &fl = al.flows[i], &refCells, cell, devOnly] {
        return warpLocalGpu(f, fl, refCells, cell, devOnly);
      });
    } else if (warpGpu && s.align == Align::Sky) {
      const SkyGround& g = al.sg.at(js[i]);
      warped[i] = std::async(std::launch::async, [&f, &g, &sky, sharp, &refCells, cell, devOnly] {
        return warpSkyGpu(f, g, sky, sharp, refCells, cell, devOnly);
      });
    } else {
      warpOneCpu(job, al, i, f, refCells, cell);
    }
  }
  if (warpGpu) {
    VN_PROF("align.warp");
    for (size_t i = 0; i < js.size(); ++i) {
      job.owned[i] = warped[i].get();
      job.nb.push_back(&job.owned[i]);
    }
  }
}

// 통째 길 경계 화소 고르기(옮긴 이웃을 내려 고른 뒤 GPU 사본은 버림)
void Renderer::pickEdgesWhole(Job& job, const Aligned& al) {
  const Settings& s = su_.s;
  const Image& ref = *job.ref;
  const std::vector<int>& js = al.js;
  const Plane& sky = job.sky;
  const Plane* sharp = job.sharp.size() ? &job.sharp : nullptr;
  const std::map<int, SkyGround>& sg = al.sg;
  if (guardsEdge(s) && sky.size() && job.owned.size() == job.nb.size()) {
    if (auto band = edgeRows(sky)) {
      VN_PROF("align.edgePick");
      EdgePick ep = edgePick(
          ref, sky, sharp, *band, job.owned.size(),
          [&](size_t k) {
            gpu::toHost(job.owned[k]);
            return rowsOf(job.owned[k], band->y0, band->y1);
          },
          [&](size_t k, Image& tmp) -> const Image& { return view(js[k], tmp); }, skyGroundsOf(sg, js));
      for (size_t k = 0; k < job.owned.size(); ++k) {
        applyEdge(job.owned[k], 0, ep, k);
        gpu::forget(job.owned[k]);
      }
    }
  }
}

// 통째: 이웃을 옮겨(GPU 면 동시에) job.nb 에 → 경계 화소 고르기 → 겹치기(GPU 섬세하게면 통계·표까지만)
void Renderer::mergeWhole(Job& job, const Aligned& al, bool wantStill) {
  const Settings& s = su_.s;
  const Image& ref = *job.ref;
  const Plane* sharp = job.sharp.size() ? &job.sharp : nullptr;
  const std::vector<int>& offsets = al.offsets;
  WholePlan pl = wholePlan(s, al.js.size(), su_.compact);
  const bool split = pl.split, gpuStack = pl.gpuStack;
  std::vector<Image> stillOwned;
  Frames stillNb;
  warpNeighbors(job, al, pl.warpGpu, pl.devOnly, wantStill, stillOwned, stillNb);
  pickEdgesWhole(job, al);
  if (gpuStack && s.stack == Stack::Reject && !job.nb.empty()) {
    for (const Image* f : job.nb) gpu::toHost((*f)[0]);
    gpu::toHost((*job.nb[0])[1]);
    gpu::toHost((*job.nb[0])[2]);
  }
  job.nbCount = int(job.nb.size());
  if (split) {
    VN_PROF("merge(통째)");
    if (s.dust || s.dark_fill > 0) {
      job.cleaned = std::make_unique<Image>(cleanRef(ref, job.nb, s));
      job.ref = job.cleaned.get();
    }
    job.prep = similarPrepare(*job.ref, job.nb, s.strength, s.ghost_cut, nullptr, 0.0, &simCache_, s.even_denoise,
                              su_.gpuLean);
  } else {
    VN_PROF("merge(통째)");
    Settings sm = s;
    sm.light_match = 0; // 위에서 맞춤
    MergeResult mr = merge(ref, job.nb, sm, nullptr, &offsets, &simCache_, wantStill ? &stillNb : nullptr,
                           wantStill ? sharp : nullptr);
    job.merged = std::move(mr.out);
    job.scale = std::move(mr.scale);
    job.owned.clear();
    job.nb.clear();
  }
}

// 준비: 별 자리·하늘 맞추기·이웃 옮기기 + 겹치기(GPU 섬세하게면 통계·표까지만).
Renderer::Job Renderer::prepare(int t, int lo, int hi) {
  const Settings& s = su_.s;
  Job job;
  job.t = t;
  job.ref = &view(t, *job.refOwned);
  const Image& ref = *job.ref;
  if (su_.gpuLean && !su_.compact) gpu::keep(ref); // 아껴 쓰기: 이 장만 마무리까지 GPU 에 둠
  Aligned al = alignFront(job, lo, hi);
  // 강하게 + 하늘 맞추기: 움직이는 곳(구름) 시간 평균은 하늘 안 옮긴 이웃으로(stack.h reject still).
  // 하늘을 옮긴 이웃이 없으면 안 옮긴 이웃 = 맞춘 이웃이라 값이 같음 → 건너뜀(헛계산)
  bool wantStill =
      s.stack == Stack::Reject && s.align == Align::Sky && job.sky.size() > 0 &&
      std::any_of(al.js.begin(), al.js.end(), [&](int j) { return al.sg.at(j).sky.kind != SkyModel::None; });
  int nrows = stripRows(ref[0].h, ref[0].w);
  if (nrows > 0 && su_.holdAligned && !su_.compact)
    mergeHeldStrips(job, al, nrows, wantStill);
  else if (nrows > 0)
    mergeLazyStrips(job, al, nrows, wantStill);
  else
    mergeWhole(job, al, wantStill);
  return job;
}

// 마무리: (미룬 섞기) → 한 장 다듬기 → 별 밝게. 준비와 다른 스레드에서 돌 수 있음(이 장·이웃은 job 이 쥐거나 아직 안
// 버림). 미룬 섞기(GPU 섬세하게)를 끝내고 겹친 장을 돌려줌(배율 지도는 job.scale 로)
Image Renderer::mergedOf(Job& job) {
  if (!job.prep) return std::move(job.merged);
  SimilarResult sr;
  {
    gpu::DeviceOnly dev; // 섞은 장은 다듬기(GPU)가 씀 — CPU 가 읽을 때만 toHost
    sr = similarFinish(*job.ref, job.nb, *job.prep, false);
  }
  job.scale = std::move(sr.scale);
  return std::move(sr.out);
}

Renderer::Output Renderer::finish(Job& job) {
  const Settings& s = su_.s;
  Image merged = mergedOf(job);
  job.prep.reset();
  job.owned.clear();
  job.nb.clear();
  if (!su_.fixedProfiles.empty()) {
    profiles_ = su_.fixedProfiles;
  } else if (profiles_.empty() || done_ % RD_PROFILE_EVERY == 0 ||
             // 처음·끝은 이웃 수가 달라 다시 잼 — 안 그러면 첫 장 표를 여러 장 동안 써 첫 장들은 지나치게 매끈하고 끝
             // 장은 노이즈가 남음
             job.nbCount != profNb_) {
    VN_PROF("denoise.measureYcc");
    profNb_ = job.nbCount;
    gpu::toHost(merged[0]); // 밝기 구간 경계는 CPU 가 셈
    profiles_ = measureYcc(merged);
  }
  ++done_;
  int rows = stripRows(merged[0].h, merged[0].w);
  Image final = finishFrame(std::move(merged), job.scale, profiles_, job.sky, s, su_.color, rows, true);
  if (su_.gpuLean && !su_.compact) gpu::forget(heldAt(job.t).f);
  Output o;
  if (job.out) {
    VN_PROF("encodeFrame");
    o.enc = encodeFrame(final, job.out->bits, job.out->dither, job.out->seed, job.out->matrix, job.out->down);
    o.encoded = true;
  } else {
    gpu::toHost(final);
    o.img = std::move(final);
  }
  return o;
}

void Renderer::requireIdle(const char* what) const {
  if (pending_.valid())
    throw std::logic_error(std::string(what) +
                           vn::tr(": submit 으로 맡긴 장이 남아 있습니다(flush 먼저)",
                                  ": frames handed over with submit are still pending (flush first)"));
}

void Renderer::holdSky(FixedSky f, int fw) {
  requireIdle(vn::tr("하늘 움직임 고정", "fix sky motion"));
  su_.heldSky = f;
  su_.heldW = fw;
}

void Renderer::fixProfiles(std::vector<NoiseProfile> p) {
  requireIdle(vn::tr("노이즈 기록 고정", "fix noise profile"));
  su_.fixedProfiles = std::move(p);
  profiles_.clear();
}

void Renderer::retune(const Settings& s, Plane sky) {
  requireIdle(vn::tr("처리기 다시 쓰기", "reuse renderer"));
  if (s.flicker_cells != su_.s.flicker_cells)
    throw std::invalid_argument(
        vn::tr("칸 수가 다르면 새 처리기를 써야 합니다", "A different cell count needs a new renderer"));
  validate(s);
  requireSupported(s);
  if (s.align == Align::Sky && sky.size() == 0)
    throw std::invalid_argument(vn::tr("하늘 맞추기에는 하늘 지도가 필요합니다", "Sky alignment needs a sky mask"));
  su_.s = s;
  su_.sky = std::move(sky);
  su_.skyFollow = false;
  skySmall_ = PlaneD();
  fixedSky_ = FixedSky();
  edgeBand_.reset();
  profiles_.clear();
  simCache_ = SimilarCache();
  done_ = 0;
  lastT_ = -1;
  drift_ = step_ = {0, 0};
}

std::optional<std::pair<double, double>> Renderer::groundStep(int u) {
  Plane a, b;
  SkyGround g = skyAndGround(luma(u, a), luma(u - 1, b), reachFor(-1), &stars(u), &stars(u - 1));
  if (!g.hasGround) return std::nullopt;
  return g.ground;
}

void Renderer::keepOnly(int lo, int hi) {
  std::lock_guard<std::mutex> g(mu_);
  for (auto it = frames_.begin(); it != frames_.end();) {
    if (it->first >= lo && it->first < hi) {
      ++it;
      continue;
    }
    stars_.erase(it->first);
    cands_.erase(it->first);
    small_.erase(it->first);
    it = frames_.erase(it);
  }
}

void Renderer::dropBefore(int k) {
  std::lock_guard<std::mutex> g(mu_);
  for (auto it = frames_.begin(); it != frames_.end() && it->first < k;) {
    stars_.erase(it->first);
    cands_.erase(it->first);
    small_.erase(it->first);
    it = frames_.erase(it);
  }
}

std::tuple<Image, Plane, Plane> Renderer::mergedOnly(int t, int lo, int hi) {
  requireIdle(vn::tr("미리보기 겹치기", "preview stacking"));
  Job job = prepare(t, lo, hi);
  Image merged = mergedOf(job);
  gpu::toHost(merged);
  gpu::toHost(job.scale);
  return {std::move(merged), std::move(job.sky), std::move(job.scale)};
}

Image Renderer::process(int t, int lo, int hi) {
  VN_PROF("render.process 전체");
  requireIdle(vn::tr("한 장 처리", "single frame"));
  Job job = prepare(t, lo, hi);
  Image final = std::move(finish(job).img);
  dropBefore(t - reach(su_.s) + 1);
  return final;
}

Renderer::Done Renderer::submit(int t, int lo, int hi, const OutSpec* out) {
  VN_PROF("render.process 전체");
  auto job = std::make_shared<Job>(prepare(t, lo, hi)); // 앞 장 마무리는 그동안 뒤에서 돎
  if (out) job->out = *out;
  Done prev;
  if (pending_.valid()) prev = std::make_pair(pendingT_, pending_.get());
  if (stripRows(h_, w_) > 0 || su_.gpuLean) {
    // 띠(큰 장)·아껴 쓰기: 겹쳐 돌리면 큰 버퍼·메모리 대역을 다퉈 오히려 느림, 결과를 한 장 늦게 주면 큰 장을
    // 하나 더 들고 있음 → 바로 마무리하고 바로 줌(process 와 같음)
    Output final = finish(*job);
    dropBefore(t - reach(su_.s) + 1);
    return std::make_pair(t, std::move(final));
  }
  // 앞 장 마무리가 끝났으니 이제 버려도 됨(이 장 마무리가 쓰는 장 t − reach 부터는 남김)
  dropBefore(t - reach(su_.s));
  pendingT_ = t;
  pending_ = std::async(std::launch::async, [this, job] { return finish(*job); });
  return prev;
}

Renderer::Done Renderer::flush() {
  if (!pending_.valid()) return std::nullopt;
  Output last = pending_.get();
  dropBefore(pendingT_ - reach(su_.s) + 1);
  return std::make_pair(pendingT_, std::move(last));
}

Renderer::~Renderer() {
  if (pending_.valid()) pending_.wait();
}

} // namespace vn
