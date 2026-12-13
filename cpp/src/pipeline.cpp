#include "pipeline.h"

#include "edge.h"
#include "lang.h"
#include "parallel.h"
#include "prof.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "denoise.h"
#include "dust.h"
#include "even.h"
#include "extras.h"
#include "flow.h"
#include "gpu/gpu.h"
#include "skymap.h"
#include "stars.h"

namespace vn {

std::vector<Image> deflicker(const std::vector<Image>& frames, const Color& color, const Settings& s,
                             FlickerRecord* rec) {
  std::vector<Plane> lumas;
  for (auto& f : frames) lumas.push_back(linLuma(f, color, PL_DOWN));
  Series cellLv(int(frames.size()), FL_GY * FL_GX);
  for (size_t i = 0; i < lumas.size(); ++i) {
    PlaneD l(lumas[i].h, lumas[i].w);
    for (size_t k = 0; k < l.size(); ++k) l.v[k] = lumas[i].v[k];
    auto lv = level(l, FL_GY, FL_GX);
    std::copy(lv.begin(), lv.end(), cellLv.v.begin() + i * cellLv.c);
  }
  auto g = globalFromCells(cellLv, s.flicker_window);
  for (auto& v : g) v = std::exp(v);
  Series cells;
  std::pair<int, int> grid{0, 0};
  if (s.flicker_local) {
    std::vector<const float*> p;
    for (auto& l : lumas) p.push_back(l.v.data());
    cells = localFlicker(p, lumas[0].h, lumas[0].w, g, s, &grid);
  }
  std::vector<Image> out;
  for (size_t i = 0; i < frames.size(); ++i) {
    const Image& f = frames[i];
    double lg = std::log(g[i]);
    Plane map;
    if (cells.t) {
      std::vector<double> c(cells.v.begin() + i * cells.c, cells.v.begin() + (i + 1) * cells.c);
      map = gainMap(c, grid.first, grid.second, f[0].h, f[0].w);
    }
    out.push_back(applyGainLinear(f, color, lg, cells.t ? &map : nullptr));
  }
  if (rec) *rec = {g, cells, grid.first, grid.second};
  return out;
}

namespace {
// 부분 깜빡임 한 번: 장마다 지나가는 것 메운 밝기(coarse 가 있으면 그 굵은 칸 곱 지도를 곱한 것)로 칸 밝기·두 반·모양
// 차이. 장 수만큼 들지 않고 앞뒤 FL_MATCH_REACH 장 모양 판만 들고 지나감(긴 영상 메모리). 값은 다 들고 하던 것과 같음.
struct Pass {
  Series lv, halves;
  std::vector<double> sd;
};

Pass partialPass(const std::vector<const float*>& raw, int h, int w, const std::vector<double>& g, int gy, int gx,
                 const Series* coarse, int cgy, int cgx) {
  const int t = int(raw.size()), R = FL_MATCH_REACH, nd = 2 * R + 1;
  const int nc = gy * gx, k = std::max(1, int(std::nearbyint(double(w) / PL_SHAPE_WIDTH)));
  Pass o{Series(t, nc), Series(t, nc),
         std::vector<double>(size_t(t) * nd * nc, std::numeric_limits<double>::infinity())};
  std::vector<PlaneD> lg(t); // 모양 판: 쓸 일이 끝난 장은 비움
  const int B = std::max(16, threadCount());
  for (int f0 = 0; f0 < t; f0 += B) {
    const int f1 = std::min(t, f0 + B);
    parallelFor(f1 - f0, [&](int a, int b) {
      for (int f = f0 + a; f < f0 + b; ++f) {
        Plane l = withoutPassingAt(raw, h, w, f);
        PlaneD d(h, w);
        if (coarse) {
          std::vector<double> c(coarse->v.begin() + size_t(f) * coarse->c,
                                coarse->v.begin() + size_t(f + 1) * coarse->c);
          Plane m = gainMap(c, cgy, cgx, h, w);
          for (size_t q = 0; q < d.size(); ++q) d.v[q] = double(l.v[q]) * std::exp(double(m.v[q]));
        } else {
          for (size_t q = 0; q < d.size(); ++q) d.v[q] = l.v[q];
        }
        std::vector<double> hv;
        auto c = level(d, gy, gx, &hv);
        for (int j = 0; j < nc; ++j) o.lv.at(f, j) = c[j] * g[f], o.halves.at(f, j) = hv[j];
        PlaneD p((h + k - 1) / k, (w + k - 1) / k);
        for (int y = 0; y < p.h; ++y)
          for (int x = 0; x < p.w; ++x) p.at(y, x) = d.at(y * k, x * k) * g[f];
        lg[f] = shapeLog(p);
      }
    });
    // 이번 묶음의 장 b 와 그 앞 R 장 a 의 짝 (a, b) 둘 다 이제 있음 → 양쪽 칸 차이
    parallelFor(f1 - f0, [&](int a, int b) {
      for (int fb = f0 + a; fb < f0 + b; ++fb)
        for (int fa = std::max(0, fb - R); fa <= fb; ++fa) {
          cellShapeDiff(lg[fa], lg[fb], gy, gx, &o.sd[(size_t(fa) * nd + (fb - fa + R)) * nc]);
          if (fa != fb) cellShapeDiff(lg[fb], lg[fa], gy, gx, &o.sd[(size_t(fb) * nd + (fa - fb + R)) * nc]);
        }
    });
    for (int f = std::max(0, f0 - R); f < f1 - R; ++f) lg[f] = PlaneD();
  }
  return o;
}
} // namespace

Series localFlicker(const std::vector<const float*>& raw, int h, int w, const std::vector<double>& g, const Settings& s,
                    std::pair<int, int>* grid) {
  // 잔 칸(> FL_GX)이면 두 단계: 굵은 칸으로 고친 뒤 잔 칸 나머지에서 노이즈·움직임 몫을 뺌(lab/pipeline.py
  // local_flicker)
  const int R = FL_MATCH_REACH;
  auto [cgy, cgx] = gridFor(h, w, std::min(s.flicker_cells, FL_GX));
  Pass a = partialPass(raw, h, w, g, cgy, cgx, nullptr, 0, 0);
  Series coarse = shrink(matchedGainsFromDiff(a.lv, a.sd, R, s.real_change, s.flicker_limit, 0.0), cellNoise(a.halves));
  if (s.flicker_cells <= FL_GX) {
    if (grid) *grid = {cgy, cgx};
    return coarse;
  }
  a = Pass();
  auto [gy, gx] = gridFor(h, w, s.flicker_cells);
  if (grid) *grid = {gy, gx};
  Pass b = partialPass(raw, h, w, g, gy, gx, &coarse, cgy, cgx);
  Series d = matchedGainsFromDiff(b.lv, b.sd, R, s.real_change, s.flicker_limit, 0.0);
  for (double& v : d.v) v = std::log(v);
  d = fineResidual(d, cellNoise(b.halves), b.sd, R);
  // 굵은 칸 곱 지도를 잔 칸 가운데 화소에서 읽어 더함(곱 하나로 넘김)
  const int t = d.t;
  for (int f = 0; f < t; ++f) {
    std::vector<double> c(coarse.v.begin() + size_t(f) * coarse.c, coarse.v.begin() + size_t(f + 1) * coarse.c);
    for (int i = 0; i < gy; ++i) {
      int yc = (i * h / gy + (i + 1) * h / gy) / 2;
      Plane row = gainMap(c, cgy, cgx, h, w, yc, yc + 1);
      for (int j = 0; j < gx; ++j) {
        int xc = (j * w / gx + (j + 1) * w / gx) / 2;
        d.at(f, i * gx + j) = std::exp(d.at(f, i * gx + j) + double(row.at(0, xc)));
      }
    }
  }
  return d;
}

Image boostStars(Image img, const Settings& s, const Color& color, const Plane* sky) {
  if (s.star_boost <= 1.0) return img;
  if (gpu::worthIt(img[0].size())) { // float 판(CPU 판과 끝자리만 다름), 큰 장에서 훨씬 빠름
    Image o;
    if (gpu::boostStars(img, color, s.star_boost, sky, o)) return o;
  }
  gpu::toHost(img);
  return fromLinear(enhanceStars(toLinear(img, color), img[0], s.star_boost, true, sky), color);
}

// 색 창은 섬세하게에서만 씀(merge 도 similar 일 때만 넓은 창) — 다른 방식에서 창이 조용히 넓어지지 않게.
// 잔상은 지나간 쪽 window − 1 장만 → 가장 먼 장 거리가 같은 대칭 창(2·window − 1)으로 봄(움직임 정렬 찾는 거리).
int span(const Settings& s) {
  if (s.stack == Stack::Echo) return 2 * s.window - 1;
  return std::max(s.window, s.stack == Stack::Similar ? s.chroma_window : 0);
}

int reach(const Settings& s) { return span(s) / 2; }

int searchReach(const Settings& s) { return localReach(s.local_reach, span(s)); }

int ahead(const Settings& s) { return s.stack == Stack::Echo ? 0 : reach(s); }

static std::vector<bool> innerMask(size_t n, int half, const std::vector<int>* offsets) {
  std::vector<bool> keep(n);
  if (offsets) {
    for (size_t i = 0; i < n; ++i) keep[i] = std::abs((*offsets)[i]) <= half;
  } else {
    size_t start = (n - 2 * half) / 2;
    for (size_t i = 0; i < n; ++i) keep[i] = i >= start && i < start + 2 * half;
  }
  return keep;
}

double reachFor(int gap) { return std::max(double(AL_VOTE_RADIUS), double(PL_SKY_PX_PER_FRAME * std::abs(gap))); }

Plane findSky(const Frames& frames, int mid) {
  std::vector<const Plane*> near;
  for (int j : {mid - PL_MASK_REACH, mid + PL_MASK_REACH}) {
    j = std::clamp(j, 0, int(frames.size()) - 1);
    const Plane* p = &(*frames[j])[0];
    if (j != mid && (near.empty() || near.back() != p)) near.push_back(p);
  }
  return skyMap((*frames[mid])[0], near, reachFor(PL_MASK_REACH));
}

std::vector<size_t> distinct(const PlaneD& ref, const std::vector<const PlaneD*>& ys) {
  double m = 0;
  for (double v : ref.v) m += std::fabs(v);
  double n = double(std::max<size_t>(1, ref.size())), lim = PL_DUP_FRAC * m / n;
  std::vector<size_t> keep;
  for (size_t i = 0; i < ys.size(); ++i) {
    double d = 0;
    for (size_t p = 0; p < ref.size(); ++p) d += std::fabs(ref.v[p] - ys[i]->v[p]);
    if (d / n > lim) keep.push_back(i);
  }
  return keep;
}

static std::vector<int> timeIndex(int n, int t, const Settings& s) {
  std::vector<int> idx;
  for (int j = t - reach(s); j <= t + ahead(s); ++j)
    if (j >= 0 && j < n && j != t) idx.push_back(j);
  return idx;
}

// 겹칠 이웃 번호(시간 순, 같은 장은 뺌)
static std::vector<int> neighborIndex(const Frames& frames, int t, const Settings& s) {
  std::vector<int> idx = timeIndex(int(frames.size()), t, s);
  int k = checkStep((*frames[t])[0].w);
  PlaneD ref = shrinkMean((*frames[t])[0], k);
  std::vector<PlaneD> ys;
  std::vector<const PlaneD*> yp;
  for (int j : idx) ys.push_back(shrinkMean((*frames[j])[0], k));
  for (const PlaneD& y : ys) yp.push_back(&y);
  std::vector<int> out;
  for (size_t i : distinct(ref, yp)) out.push_back(idx[i]);
  return out;
}

Image stillNeighbor(const Image& img, const SkyGround& g, const Plane& sky) {
  if (!g.hasGround) return img;
  return alignSkyGround(img, translation(g.ground.first, g.ground.second), sky, g.groundPtr(), nullptr);
}

Image stillNeighborRows(const Image& img, const SkyGround& g, const Plane& sky, int y0, int y1, bool lumaOnly) {
  if (!g.hasGround) return rowsOf(img, y0, y1);
  return alignSkyGroundRows(img, translation(g.ground.first, g.ground.second), sky, g.groundPtr(), y0, y1, nullptr,
                            lumaOnly);
}

// 하늘·땅 경계 화소: 이웃마다 하늘 옮긴 것·안 옮긴 것 중 지금 장과 맞는 쪽으로(렌더 prepare 와 같은 길, 파이썬
// edge_pick)
static void pickEdges(const Image& ref, const Plane& sky, const Plane& sharp, const Frames& frames,
                      const std::vector<int>& js, const std::vector<SkyGround>& sg, std::vector<Image>& out) {
  auto bands = edgeBands(sky);
  if (bands.empty()) return;
  std::vector<const SkyGround*> sgp;
  for (const SkyGround& g : sg) sgp.push_back(&g);
  auto ep = edgePicks(
      ref, sky, &sharp, bands, out.size(), [&](size_t k, int y0, int y1) { return rowsOf(out[k], y0, y1); },
      [&](size_t k, Image&) -> const Image& { return *frames[js[k]]; }, sgp);
  for (size_t k = 0; k < out.size(); ++k) applyEdges(out[k], 0, ep, k);
}

std::vector<Image> alignedNeighbors(const Frames& frames, int t, const Settings& s, const Plane* sky,
                                    const std::vector<Points>* points, const std::vector<int>* idx,
                                    std::vector<Image>* still) {
  const Image& ref = *frames[t];
  std::vector<Image> out;
  std::vector<int> js = idx ? *idx : timeIndex(int(frames.size()), t, s);
  if (s.align == Align::Sky) {
    if (!sky)
      throw std::invalid_argument(vn::tr("하늘 맞추기에는 하늘 지도가 필요합니다", "Sky alignment needs a sky mask"));
    std::vector<SkyGround> sg(js.size());
    Points pRef;
    for (size_t i = 0; i < js.size(); ++i) {
      int j = js[i];
      if (points) {
        sg[i] = skyAndGround(ref[0], (*frames[j])[0], reachFor(j - t), &(*points)[t], &(*points)[j], 1, false);
      } else {
        if (pRef.empty()) pRef = starPoints(ref[0]);
        sg[i] = skyAndGround(ref[0], (*frames[j])[0], reachFor(j - t), &pRef, nullptr, 1, false);
      }
    }
    std::vector<StarCand> refC = starCands(ref[0]);
    std::vector<std::vector<StarCand>> nbC;
    std::vector<const std::vector<StarCand>*> nbP;
    std::vector<int> offsets;
    for (int j : js) nbC.push_back(starCands((*frames[j])[0])), offsets.push_back(j - t);
    for (auto& c : nbC) nbP.push_back(&c);
    stepSkies(ref[0], refC, nbP, offsets, *sky, false, sg);
    Plane sharp = sharpMap(refC, ref[0].h, ref[0].w);
    for (size_t i = 0; i < js.size(); ++i) {
      int j = js[i];
      sg[i].sky = keepSky(ref[0], (*frames[j])[0], sg[i].sky, *sky, sg[i].hasGround);
      out.push_back(alignSkyGround(*frames[j], sg[i].sky, *sky, sg[i].groundPtr(), &sharp));
      if (still) still->push_back(stillNeighbor(*frames[j], sg[i], *sky));
    }
    if (guardsEdge(s) && sky->size()) pickEdges(ref, *sky, sharp, frames, js, sg, out);
    return out;
  }
  for (int j : js) {
    if (s.align == Align::Local) {
      int far = searchReach(s);
      out.push_back(alignLocal(*frames[j], blockMotion(ref[0], (*frames[j])[0], far, s.local_still)));
    } else {
      out.push_back(*frames[j]);
    }
  }
  return out;
}

Image cleanRef(const Image& refIn, const Frames& others, const Settings& s) {
  Image sigma;
  {
    VN_PROF("merge.pixelNoise");
    sigma = pixelNoise(refIn, others);
  }
  Image cleaned;
  if (s.dust) {
    VN_PROF("merge.dust");
    cleaned = removeDust(refIn, others, sigma, s.dust_mode == DustMode::Careful);
  }
  if (s.dark_fill > 0) {
    VN_PROF("merge.fillDark");
    cleaned = fillDark(s.dust ? cleaned : refIn, others, sigma, s.dark_fill);
  }
  return cleaned;
}

// merge 의 한 겹(색 창 나누기·밝기 칸 맞추기 뒤): 잡티 지우기 → 어두운 점 메우기 → 겹치기
static MergeResult mergeOne(const Image& refIn, const Frames& others, const Settings& s,
                            const std::vector<double>* frameW, SimilarCache* cache, int refAt, const Frames* still,
                            const Plane* stars);

// 기준 장 앞(시간) 이웃 수 — 강하게 구름 흐름 막기가 시간 순으로 봄. 모르면 -1(가운데로 봄)
// 잔상 이웃 자리. 없으면 지나간 장으로 봄(파이썬 merge 와 같게).
static std::vector<int> offsetsOr(const std::vector<int>* offsets, size_t n) {
  if (offsets) return *offsets;
  std::vector<int> past;
  for (int d = -int(n); d < 0; ++d) past.push_back(d);
  return past;
}

static int refAtOf(const std::vector<int>* offsets) {
  if (!offsets) return -1;
  return int(std::count_if(offsets->begin(), offsets->end(), [](int o) { return o < 0; }));
}

static MergeResult unchanged(const Image& ref) {
  MergeResult r;
  r.out = ref;
  return r;
}

// 섬세하게이고 색 창이 겹칠 창보다 넓고 이웃이 겹칠 창보다 많으면: 밝기는 좁은 창, 색은 넓은 창
static bool splitsChroma(const Settings& s, size_t n) {
  return s.chroma_window > s.window && int(n) > s.window - 1 && s.stack == Stack::Similar;
}

// 잔상 바탕(echo_clean)을 만들 섬세하게 설정
static Settings echoBase(const Settings& s) {
  Settings sim = s;
  sim.stack = Stack::Similar;
  return sim;
}

// 잔상: 바탕 위에 지나간 장 옅게 해 밝은 것만(echo_lights 면 불빛만 떼어)
static Image echoOver(const Image& base, const Image& refIn, const Frames& others, const Settings& s,
                      const std::vector<int>* offsets) {
  Frames all{&refIn};
  all.insert(all.end(), others.begin(), others.end());
  std::vector<int> offs{0};
  auto nb = offsetsOr(offsets, others.size());
  offs.insert(offs.end(), nb.begin(), nb.end());
  if (!s.echo_lights) { // 밝은 것만 남기기(기본)
    VN_PROF("echo.whole");
    return echoWhole(base, all, offs, s.echo_decay);
  }
  Image sigma;
  {
    VN_PROF("echo.sigma");
    sigma = pixelNoise(refIn, others);
  }
  VN_PROF("echo.lights");
  return echoLights(base, all, offs, s.echo_decay, sigma);
}

// 밝기는 좁은 창(이웃 중 가운데 쪽), 색은 넓은 창(이웃 전부)
static MergeResult mergeSplitChroma(const Image& refIn, const Frames& others, const Settings& s,
                                    const std::vector<double>* frameW, const std::vector<int>* offsets,
                                    SimilarCache* cache) {
  auto keep = innerMask(others.size(), s.window / 2, offsets);
  Frames inner;
  std::vector<double> innerW;
  for (size_t i = 0; i < others.size(); ++i)
    if (keep[i]) {
      inner.push_back(others[i]);
      if (frameW) innerW.push_back((*frameW)[i]);
    }
  Settings narrow = s;
  narrow.chroma_window = 0;
  MergeResult base = merge(refIn, inner, narrow, frameW ? &innerW : nullptr, nullptr, cache);
  narrow.even_denoise = 0; // 넓은 창은 색만 씀
  MergeResult wide = merge(refIn, others, narrow, frameW, nullptr, cache);
  base.out = chromaFrom(base.out, wide.out);
  return base;
}

MergeResult merge(const Image& refIn, const Frames& others, const Settings& s, const std::vector<double>* frameW,
                  const std::vector<int>* offsets, SimilarCache* cache, const Frames* still, const Plane* stars) {
  if (others.empty() || s.stack == Stack::None) return unchanged(refIn);
  if (s.stack == Stack::Echo) { // 바탕 = 섬세하게(echo_clean) 또는 지금 장 원본
    MergeResult r =
        s.echo_clean ? merge(refIn, others, echoBase(s), frameW, offsets, cache, still, stars) : unchanged(refIn);
    r.out = echoOver(r.out, refIn, others, s, offsets);
    return r;
  }
  if (splitsChroma(s, others.size())) return mergeSplitChroma(refIn, others, s, frameW, offsets, cache);
  std::vector<Image> matched; // 밝기 칸 맞추기(섬세하게): 이웃 사본을 맞춰 씀
  Frames othersM = others;
  if (s.stack == Stack::Similar && s.light_match > 0) {
    VN_PROF("merge.lightMatch");
    PlaneD refCells = cellMeans(refIn[0], s.light_match);
    matched.reserve(others.size());
    for (size_t i = 0; i < others.size(); ++i) {
      matched.push_back(*others[i]);
      matchLight(refCells, matched.back(), s.light_match);
      othersM[i] = &matched.back();
    }
  }
  return mergeOne(refIn, othersM, s, frameW, cache, refAtOf(offsets), still, stars);
}

static MergeResult mergeOne(const Image& refIn, const Frames& others, const Settings& s,
                            const std::vector<double>* frameW, SimilarCache* cache, int refAt, const Frames* still,
                            const Plane* stars) {
  MergeResult r;
  bool clean = s.dust || s.dark_fill > 0;
  Image cleaned = clean ? cleanRef(refIn, others, s) : Image(); // 안 하면 가운데 장을 복사 없이 그대로
  const Image& ref = clean ? cleaned : refIn;
  if (s.stack == Stack::Mean) {
    Frames all{&ref};
    all.insert(all.end(), others.begin(), others.end());
    r.out = meanFrames(all);
  } else if (s.stack == Stack::Reject) {
    Frames all{&ref};
    all.insert(all.end(), others.begin(), others.end());
    Frames allStill{&ref};
    if (still) allStill.insert(allStill.end(), still->begin(), still->end());
    // 남은 비율 지도는 안 만듦(렌더·미리보기는 안 씀, 검사 도구는 reject 를 바로 부름)
    auto rj = reject(all, pixelNoise(ref, others), s.reject_k, ST_REJECT_ITERS, refAt, still ? &allStill : nullptr,
                     stars, false);
    r.out = std::move(rj.out);
  } else {
    VN_PROF("merge.similar");
    auto sm = similar(ref, others, s.strength, s.ghost_cut, frameW, 0.0, cache, s.even_denoise);
    r.out = std::move(sm.out);
    r.blend = std::move(sm.den);
    r.scale = std::move(sm.scale);
  }
  return r;
}

// merge 의 띠 처리판 중 한 겹(색 창 나누기 없이): 잡티 지우기 → 어두운 점 메우기 → 겹치기. 남은 비율·섞인 장 수 지도는
// 안 만듦.
static MergeResult mergeStripsOne(const Image& refIn, int n, const RowSource& srcIn, const Settings& s, int stripRows,
                                  SimilarCache* cache, int refAt = -1, const RowSource* still = nullptr,
                                  const Plane* stars = nullptr) {
  std::vector<PlaneD> gains; // 밝기 칸 맞추기(섬세하게): 장 전체 칸 평균이 있어야 해서 이웃을 한 번 더 훑음
  RowSource src = srcIn;
  if (s.stack == Stack::Similar && s.light_match > 0 && n > 0) {
    VN_PROF("strips.lightMatch");
    gains = lightGainsFrom(refIn[0], n, srcIn, s.light_match, stripRows);
    int h = refIn[0].h, w = refIn[0].w;
    src = [&srcIn, &gains, h, w](int k, int y0, int y1, bool lumaOnly) {
      Image im = srcIn(k, y0, y1, lumaOnly);
      applyLight(im, gains[k], h, w, y0);
      return im;
    };
  }
  Image dusted;
  bool clean = s.dust || s.dark_fill > 0;
  if (clean) {
    RowsFn sigma = pixelNoiseRows(refIn, n, src, stripRows); // 잡티 지우기 전 장 기준(파이썬과 같게)
    if (s.dust) {
      VN_PROF("strips.dust");
      dusted = removeDustStrips(refIn, n, src, sigma, s.dust_mode == DustMode::Careful, stripRows);
    }
    if (s.dark_fill > 0) {
      VN_PROF("strips.fillDark");
      dusted = fillDarkStrips(s.dust ? dusted : refIn, n, src, sigma, s.dark_fill, stripRows);
    }
  }
  const Image& ref = clean ? dusted : refIn;
  MergeResult r;
  if (s.stack == Stack::Mean)
    r.out = meanStrips(ref, n, src, stripRows);
  else if (s.stack == Stack::Reject)
    r.out = rejectStrips(ref, n, src, stripRows, s.reject_k, refAt, still, stars);
  else {
    VN_PROF("strips.similar");
    auto sm = similarStrips(ref, n, src, stripRows, s.strength, s.ghost_cut, nullptr, false, cache, s.even_denoise);
    r.out = std::move(sm.out);
    r.scale = std::move(sm.scale);
  }
  return r;
}

MergeResult mergeStrips(const Image& ref, int n, const RowSource& src, const Settings& s,
                        const std::vector<int>& offsets, int stripRows, SimilarCache* cache, const RowSource* still,
                        const Plane* stars) {
  if (n == 0 || s.stack == Stack::None) return unchanged(ref);
  if (s.stack == Stack::Echo) { // 바탕 = 섬세하게(echo_clean) 또는 지금 장 원본, 그 위에 지나간 장 옅게 해 밝은
                                // 것만(echo_lights 면 불빛만 떼어)
    MergeResult r =
        s.echo_clean ? mergeStrips(ref, n, src, echoBase(s), offsets, stripRows, cache, still, stars) : unchanged(ref);
    r.out = echoStrips(r.out, ref, n, src, stripRows, offsets, s.echo_decay, s.echo_lights);
    return r;
  }
  if (splitsChroma(s, size_t(n))) {
    auto keep = innerMask(size_t(n), s.window / 2, &offsets);
    std::vector<int> idx;
    for (int i = 0; i < n; ++i)
      if (keep[i]) idx.push_back(i);
    RowSource inner = [&](int k, int y0, int y1, bool lumaOnly) { return src(idx[k], y0, y1, lumaOnly); };
    MergeResult base = mergeStripsOne(ref, int(idx.size()), inner, s, stripRows, cache);
    Settings ws = s;
    ws.even_denoise = 0; // 넓은 창은 색만 씀
    MergeResult wide = mergeStripsOne(ref, n, src, ws, stripRows, cache);
    base.out = chromaFrom(base.out, wide.out);
    return base;
  }
  return mergeStripsOne(ref, n, src, s, stripRows, cache, refAtOf(&offsets), still, stars);
}

DenoiseKnobs denoiseKnobs(const Settings& s) {
  DenoiseKnobs k;
  k.lumaAmount = s.luma_amount;
  k.chromaAmount = s.chroma_amount;
  k.bySize = s.by_size;
  k.sharpen = s.sharpen;
  k.grain = s.grain;
  k.edges = s.edges;
  k.amount = s.amount;
  k.starKeep = s.star_keep;
  return k;
}

void requireSupported(const Settings& s) {
  if (s.spatial == Spatial::Patch)
    throw std::invalid_argument(vn::tr("닮은 조각 다듬기(patch)는 아직 C++ 코어에 없습니다",
                                       "Patch smoothing (patch) is not in the C++ core yet"));
}

Image spatial(const Image& img, const Settings& s, const Plane* scale) {
  if (s.spatial == Spatial::None) return img;
  requireSupported(s);
  DenoiseKnobs k = denoiseKnobs(s);
  if (scale && scale->size()) k.sigmaScale = scale;
  return denoiseYcc(img, measureYcc(img), k);
}

FrameResult processFrame(const Frames& frames, int t, const Settings& s, const Plane* sky,
                         const std::vector<double>* frameW) {
  std::vector<int> idx = neighborIndex(frames, t, s), offsets;
  for (int j : idx) offsets.push_back(j - t);
  bool wantStill = s.stack == Stack::Reject && s.align == Align::Sky;
  std::vector<Image> still;
  auto nb = alignedNeighbors(frames, t, s, sky, nullptr, &idx, wantStill ? &still : nullptr);
  Frames stillP = ptrsOf(still);
  FrameResult r;
  Plane stars = wantStill ? sharpMap(starCands((*frames[t])[0]), (*frames[t])[0].h, (*frames[t])[0].w) : Plane();
  r.info = merge(*frames[t], ptrsOf(nb), s, frameW, &offsets, nullptr, wantStill ? &stillP : nullptr,
                 wantStill ? &stars : nullptr);
  r.merged = r.info.out;
  r.out = spatial(r.merged, s, &r.info.scale);
  return r;
}

} // namespace vn
