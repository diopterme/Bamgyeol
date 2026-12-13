// 처리기의 하늘 맞추기: 하늘·땅 움직임, 하늘 지도, 제자리 물체 빼기, 경계 화소 고르기
#include "render_job.h"

#include <stdexcept>

#include "gpu/gpu.h"
#include "lang.h"
#include "parallel.h"
#include "prof.h"
#include "stars.h"
#include "steady.h"

namespace vn {

// 가만있는 카메라 하늘 맞추기일 때만(움직이는 카메라는 물체가 땅과 함께 움직임). 미리보기 처리기는 처음엔 1×1 자리
// 지도로 만들고 retune 에서 진짜 지도를 받음 → 크기가 다르면 그때 뺌
void Renderer::carveSteady() {
  cut_ = Mask();
  cutSamples_.clear();
  if (su_.s.align != Align::Sky || su_.skyFollow || su_.steady.size() == 0) return;
  if (su_.sky.h != su_.steady.h || su_.sky.w != su_.steady.w) {
    if (su_.sky.size() <= 1) return;
    throw std::invalid_argument(
        vn::tr("제자리 물체 지도 크기가 하늘 지도와 다릅니다", "Steady mask size differs from the sky mask"));
  }
  SteadyCut c = carveSky(su_.sky, su_.steady);
  su_.sky = std::move(c.sky);
  cutSamples_ = steadySamples(c.cut);
  if (!cutSamples_.empty()) cut_ = std::move(c.cut);
}

Plane Renderer::sharpOf(int t) {
  const std::vector<StarCand>& c = cands(t);
  if (cut_.size() == 0) return sharpMap(c, h_, w_);
  std::vector<StarCand> off;
  for (const StarCand& k : c)
    if (!su_.steady.at(k.py, k.px)) off.push_back(k);
  return sharpMap(off, h_, w_);
}

int Renderer::zoneReach(const Aligned& al) const {
  if (cutSamples_.empty() || !guardsEdge(su_.s)) return 0;
  std::vector<const SkyModel*> ms;
  for (int j : al.js) ms.push_back(&al.sg.at(j).sky);
  return steadyReach(ms, cutSamples_);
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

std::vector<const SkyGround*> skyGroundsOf(const std::map<int, SkyGround>& sg, const std::vector<int>& js) {
  std::vector<const SkyGround*> out;
  for (int j : js) out.push_back(&sg.at(j));
  return out;
}

const std::vector<EdgeBand>& Renderer::edgeRows(const Plane& sky, int zoneR) {
  if (!edgeBand_ || edgeR_ != zoneR) {
    VN_PROF("edge.bands");
    Mask zone = zoneR > 0 ? steadyZone(cut_, sky, zoneR) : Mask();
    edgeBand_ = edgeBands(sky, zoneR > 0 ? &zone : nullptr);
    edgeR_ = zoneR;
  }
  return *edgeBand_;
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
    got[i] = skyAndGround(ref[0], luma(js[i], tmp), reachFor(js[i] - t), &pt, pj[i], 1, false);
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
    job.sharp = sharpOf(t);
  }
  if (!hold && job.sky.size() && !js.empty()) {
    VN_PROF("align.stepSkies");
    std::vector<const std::vector<StarCand>*> nbC;
    std::vector<SkyGround> got;
    for (int j : js) nbC.push_back(&cands(j)), got.push_back(sg[j]);
    stepSkies(ref[0], cands(t), nbC, offsets, job.sky, su_.skyFollow, got, &fixedSky_);
    for (size_t i = 0; i < js.size(); ++i) sg[js[i]] = got[i];
    VN_PROF("align.sharpMap");
    job.sharp = sharpOf(t);
  }
  if (!hold && job.sky.size()) keepSkies(job, al);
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
    if (const auto& bands = edgeRows(sky, job.zoneR); !bands.empty()) {
      VN_PROF("align.edgePick");
      // 고른 값을 장에 써야 하므로 GPU 에만 있는 이웃(CUDA)을 먼저 내려 둠 — 노이즈 재료를 줄로 안 읽는 네모만 있어도
      for (Image& im : job.owned) gpu::toHost(im);
      auto ep = edgePicks(
          ref, sky, sharp, bands, job.owned.size(),
          [&](size_t k, int y0, int y1) { return rowsOf(job.owned[k], y0, y1); },
          [&](size_t k, Image& tmp) -> const Image& { return view(js[k], tmp); }, skyGroundsOf(sg, js));
      for (size_t k = 0; k < job.owned.size(); ++k) {
        applyEdges(job.owned[k], 0, ep, k);
        gpu::forget(job.owned[k]);
      }
    }
  }
}

void Renderer::setSteady(Mask m) {
  requireIdle(vn::tr("제자리 물체", "steady objects"));
  if (su_.steady.size())
    throw std::invalid_argument(vn::tr("제자리 물체는 한 번만 넣습니다", "Steady objects can be set only once"));
  su_.steady = std::move(m);
  carveSteady();
  skySmall_ = PlaneD();
  edgeBand_.reset();
}

} // namespace vn
