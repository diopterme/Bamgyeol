// 이웃마다 하늘 움직임 다듬기: 디딤돌 길(±1 이웃부터 먼 이웃으로 이어 감)·한 번 잰 고정값·고정값 담고 풀기
#include "pipeline.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "lang.h"
#include "parallel.h"
#include "stars.h"
#include "steady.h"

namespace vn {

namespace {

// 디딤돌 길 재료: 지금 장 짝(pr)·이웃마다 짝(pi)과 맞춘 하늘 움직임(got), ±1 이웃 자리(ip, im)
struct SkyChain {
  const Plane& refY;
  const Plane& sky;
  const std::vector<int>& offsets;
  int h, w;
  size_t n;
  Points pr;
  std::vector<Points> pi;
  std::vector<SkyModel> got;
  int ip = -1, im = -1;

  SkyChain(const Plane& refY_, const std::vector<StarCand>& refC, const std::vector<const std::vector<StarCand>*>& nbC,
           const std::vector<int>& offsets_, const Plane& sky_, bool follow, const std::vector<SkyGround>& sg)
      : refY(refY_), sky(sky_), offsets(offsets_), h(refY_.h), w(refY_.w), n(offsets_.size()), pi(n), got(n) {
    pr = skyGridPoints(refC, sky);
    parallelFor(int(n), [&](int a, int b) {
      for (int i = a; i < b; ++i)
        pi[i] = skyGridPoints(*nbC[i], sky, follow && sg[i].hasGround ? sg[i].ground : std::pair<double, double>{0, 0});
    });
    ip = at(1);
    im = at(-1);
  }
  int at(int off) const {
    for (size_t i = 0; i < n; ++i)
      if (offsets[i] == off) return int(i);
    return -1;
  }
  void full(int i) { got[i] = skyAndGround(refY, refY, reachFor(offsets[i]), &pr, &pi[i], AL_CHAIN_ROUNDS).sky; }
  bool ok(int i) const { return i >= 0 && got[i].kind != SkyModel::None; }
  // 1 믿음 / 0 못 믿음 / -1 내다볼 장 없음. 같은 쪽 2배 장, 없으면 반대쪽 같은 간격 장(거울)
  int trust(int i) const {
    int j = at(2 * offsets[i]);
    double ratio = 2;
    if (j < 0) {
      j = at(-offsets[i]);
      ratio = -1;
      if (j < 0) return -1;
    }
    return trusted(got[i], ratio, pr, pi[j]) ? 1 : 0;
  }
  // from 의 움직임을 간격 비로 늘려 i 에서 다듬음
  void chainFrom(int i, int from) { got[i] = chainSky(got[from], double(offsets[i]) / offsets[from], pr, pi[i], h, w); }
};

// ±1 움직임 믿기(파이썬 step_skies): 하늘은 장마다 같은 만큼 돌아 ±1 은 서로 거울 — 어긋나면 다른 장을 내다봐 우연보다
// 잘 맞는 쪽만 거울로, 둘 다 못 믿으면 하늘 안 옮김(낮 구름 결끼리 맞추면 장마다 하늘이 흔들림). ±1 이 한쪽만 있으면
// 그쪽을 내다봐 못 믿을 때 안 옮김. 별 수·렌즈·파일 형식 문턱 없음(별 수 문턱은 JXL 압축 결에 속았음)
// 못 믿으면 false. lone = 한쪽 움직임만으로 옮기면 그 이웃
bool settleNear(SkyChain& c, int& lone) {
  int ip = c.ip, im = c.im;
  if (c.ok(ip) && c.ok(im) && mirrorGap(c.got[ip], c.got[im], c.sky) > AL_MIRROR_GAP) {
    int tp = c.trust(ip), tm = c.trust(im);
    if (tp == 1 && tm != 1) {
      c.got[im] = chainSky(c.got[ip], -1, c.pr, c.pi[im], c.h, c.w);
      lone = ip;
    } else if (tm == 1 && tp != 1) {
      c.got[ip] = chainSky(c.got[im], -1, c.pr, c.pi[ip], c.h, c.w);
      lone = im;
    } else {
      return false;
    }
  } else if (c.ok(ip) != c.ok(im)) {
    lone = c.ok(ip) ? ip : im;
    if (c.trust(lone) == 0) return false;
  }
  return true;
}

// ±1 이 둘 다 없으면(복제 장·끝 장·낮 하늘) 가장 가까운 이웃 하나를 혼자 맞춰 디딤돌로(any).
// 아무 이웃도 못 맞췄거나 대신 맞춘 이웃도 내다봐 못 믿으면 false(낮 하늘)
bool pickStand(SkyChain& c, int& any, int& lone) {
  if (c.ok(c.ip) || c.ok(c.im)) return true;
  std::vector<int> order;
  for (size_t i = 0; i < c.n; ++i)
    if (int(i) != c.ip && int(i) != c.im) order.push_back(int(i));
  std::stable_sort(order.begin(), order.end(),
                   [&](int a, int b) { return std::abs(c.offsets[a]) < std::abs(c.offsets[b]); });
  for (int i : order) {
    c.full(i);
    if (c.ok(i)) {
      any = i;
      break;
    }
  }
  if (any < 0 || c.trust(any) == 0) return false;
  lone = any;
  return true;
}

// 나머지 이웃: 같은 쪽 ±1(비면 반대쪽 거울, 둘 다 없으면 디딤돌)에서 늘려 다듬음.
// 3배 넘게 먼 장(잔상 지나간 6장)은 맞춘 장 중 가장 가까운 같은 쪽 장에서 한 칸씩(파이썬 step_skies 와 같음)
void chainRest(SkyChain& c, int any) {
  int ip = c.ip, im = c.im;
  std::vector<char> far(c.n, 0);
  parallelFor(int(c.n), [&](int a, int b) {
    for (int i = a; i < b; ++i) {
      if (i == ip || i == im || i == any) continue;
      int same = c.offsets[i] > 0 ? ip : im, other = c.offsets[i] > 0 ? im : ip;
      int from = c.ok(same) ? same : c.ok(other) ? other : any; // 한쪽 ±1 이 비면 반대쪽을 거울로(음수 배)
      if (from < 0) continue;
      if (std::abs(double(c.offsets[i]) / c.offsets[from]) > AL_WINDOW_LOOK && from == same) {
        far[i] = 1;
        continue;
      }
      c.chainFrom(i, from);
    }
  });
  std::vector<int> farIdx;
  for (size_t i = 0; i < c.n; ++i)
    if (far[i]) farIdx.push_back(int(i));
  std::sort(farIdx.begin(), farIdx.end(),
            [&](int a, int b) { return std::abs(c.offsets[a]) < std::abs(c.offsets[b]); });
  for (int i : farIdx) {
    int from = -1;
    for (int k = 0; k < int(c.n); ++k)
      if (c.ok(k) && c.offsets[k] * c.offsets[i] > 0 &&
          (from < 0 || std::abs(c.offsets[i] - c.offsets[k]) < std::abs(c.offsets[i] - c.offsets[from])))
        from = k;
    c.chainFrom(i, from);
  }
}

// 하늘 안 옮김(땅 밀림만 남김)
void skyStill(std::vector<SkyGround>& sg) {
  for (SkyGround& g : sg) g.sky = g.hasGround ? translation(0, 0) : SkyModel{};
}

} // namespace

// 디딤돌 길. 하늘을 안 옮기기로 했으면 false
static bool stepSkiesChain(const Plane& refY, const std::vector<StarCand>& refC,
                           const std::vector<const std::vector<StarCand>*>& nbC, const std::vector<int>& offsets,
                           const Plane& sky, bool follow, std::vector<SkyGround>& sg) {
  SkyChain c(refY, refC, nbC, offsets, sky, follow, sg);
  std::vector<int> first;
  for (int i : {c.im, c.ip})
    if (i >= 0) first.push_back(i);
  parallelFor(int(first.size()), [&](int a, int b) {
    for (int k = a; k < b; ++k) c.full(first[k]);
  });
  int lone = -1, any = -1;
  bool keep = settleNear(c, lone) && pickStand(c, any, lone);
  // 디딤돌 움직임이 하늘이 돈 것일 수 없으면 안 옮김: 흘러가는 구름은 ±1 이 거울이라 위 검사를 건너뛰고, 짝 많은 구름
  // 결에 맞춘 곡면이 몇몇 장만 하늘을 옮기면 구름이 앞뒤로 왔다갔다 함(파이썬 step_skies)
  for (int i : {c.ip, c.im, any})
    if (keep && c.ok(i) && !plausibleSky(c.got[i], sky)) keep = false;
  // 한쪽 움직임만으로 옮기면 창 전체를 내다봐 확인: 8K 낮 구름은 ±1 한쪽만 아핀으로 맞고 내다본 장 하나는 우연을 넘어
  // 몇몇 장만 옮겨졌음
  if (keep && lone >= 0 && windowTrusted(c.got[lone], offsets[lone], offsets, c.pr, c.pi) == 0) keep = false;
  if (!keep) {
    skyStill(sg);
    return false;
  }
  chainRest(c, any);
  for (size_t i = 0; i < c.n; ++i)
    if (c.got[i].kind != SkyModel::None) sg[i].sky = c.got[i];
  return true;
}

// 고정값 길: 이웃마다 fixed × 간격에서 출발해 다듬고(chainSky), 그 장 짝이 우연의 AL_LUCK_TIMES 배를 넘으면 씀.
// 절반 넘게 맞아야 이 길로 끝(나머지 장은 안 옮김) — 별이 두 겹 찍힌 장도 디딤돌 내다보기에 안 속음
static bool fixedSkies(const std::vector<StarCand>& refC, const std::vector<const std::vector<StarCand>*>& nbC,
                       const std::vector<int>& offsets, const Plane& sky, const FixedSky& fixed,
                       std::vector<SkyGround>& sg) {
  for (const SkyGround& g : sg)
    if (g.hasGround) return false;
  size_t n = offsets.size();
  Points pr = skyGridPoints(refC, sky);
  std::vector<SkyModel> got(n);
  std::vector<char> ok(n, 0);
  parallelFor(int(n), [&](int a, int b) {
    for (int i = a; i < b; ++i) {
      Points pi = skyGridPoints(*nbC[i], sky);
      got[i] = chainSky(fixed.m, double(offsets[i]) / fixed.off, pr, pi, sky.h, sky.w);
      ok[i] = got[i].kind != SkyModel::None && trusted(got[i], 1, pr, pi);
    }
  });
  if (2 * size_t(std::count(ok.begin(), ok.end(), 1)) <= n) return false;
  for (size_t i = 0; i < n; ++i) sg[i].sky = ok[i] ? got[i] : SkyModel{};
  return true;
}

// 맞은 이웃 중 가장 먼 것(같은 거리면 앞 차례)이 지금 고정값보다 멀거나 같으면 그것으로 바꿈: 먼 간격으로 잰 값일수록
// 정확 (±1 하나로 잰 값을 먼 장에 늘려 대면 빗나감)
static void remember(const std::vector<SkyGround>& sg, const std::vector<int>& offsets, FixedSky& fixed) {
  int far = -1;
  for (size_t i = 0; i < offsets.size(); ++i)
    if (sg[i].sky.kind != SkyModel::None && !sg[i].hasGround &&
        (far < 0 || std::abs(offsets[i]) > std::abs(offsets[far])))
      far = int(i);
  if (far >= 0 && (fixed.off == 0 || std::abs(offsets[far]) >= std::abs(fixed.off)))
    fixed = {sg[far].sky, offsets[far]};
}

void stepSkies(const Plane& refY, const std::vector<StarCand>& refC,
               const std::vector<const std::vector<StarCand>*>& nbC, const std::vector<int>& offsets, const Plane& sky,
               bool follow, std::vector<SkyGround>& sg, FixedSky* fixed) {
  bool canFix = fixed && !follow && !offsets.empty();
  if (canFix && fixed->off != 0 && fixedSkies(refC, nbC, offsets, sky, *fixed, sg)) {
    remember(sg, offsets, *fixed);
    return;
  }
  if (!stepSkiesChain(refY, refC, nbC, offsets, sky, follow, sg) || !canFix) return;
  fixed->off = 0; // 디딤돌 길로 왔으면(고정값이 안 맞음) 새로 잼
  remember(sg, offsets, *fixed);
}

FixedSky measureSky(const std::vector<const Plane*>& ys, int mid, const Plane& skyIn, const Mask* steady) {
  const Plane& ref = *ys.at(mid);
  if (skyIn.h != ref.h || skyIn.w != ref.w)
    throw std::invalid_argument(vn::tr("하늘 지도 크기가 장과 다릅니다", "Sky mask size differs from the frame"));
  Plane carved;
  if (steady) carved = carveSky(skyIn, *steady).sky;
  const Plane& sky = steady ? carved : skyIn;
  size_t n = ys.size();
  std::vector<std::vector<StarCand>> c(n);
  std::vector<Points> pt(n);
  parallelFor(int(n), [&](int a, int b) {
    for (int i = a; i < b; ++i) {
      c[i] = starCands(*ys[i]);
      pt[i] = brightest(c[i]);
    }
  });
  std::vector<int> offsets;
  std::vector<const std::vector<StarCand>*> nbC;
  std::vector<size_t> idx;
  for (size_t i = 0; i < n; ++i)
    if (int(i) != mid) offsets.push_back(int(i) - mid), nbC.push_back(&c[i]), idx.push_back(i);
  std::vector<SkyGround> sg(idx.size());
  parallelFor(int(idx.size()), [&](int a, int b) {
    for (int k = a; k < b; ++k) sg[k] = skyAndGround(ref, *ys[idx[k]], reachFor(offsets[k]), &pt[mid], &pt[idx[k]], 1, false);
  });
  FixedSky fixed;
  stepSkies(ref, c[mid], nbC, offsets, sky, false, sg, &fixed);
  return fixed;
}

SkyModel heldSky(const FixedSky& f, int fw, int w, int gap) {
  SkyModel m = f.m;
  double r = double(w) / fw; // 줄인 장: p' = r·m(p'/r)
  if (r != 1) {
    if (m.kind == SkyModel::Affine) {
      m.m[2] *= r;
      m.m[5] *= r;
    } else if (m.kind == SkyModel::Curved) {
      for (int k = 0; k < AL_CURVE_TERMS; ++k) m.cx[k] *= r, m.cy[k] *= r;
      m.h = int(std::lround(m.h * r));
      m.w = w;
    }
  }
  return scaled(m, double(gap) / f.off);
}

std::vector<double> packSky(const FixedSky& f, int fw, int fh) {
  std::vector<double> v(SKY_MOTION_LEN, 0);
  v[0] = f.m.kind;
  v[1] = f.off;
  v[2] = fw;
  v[3] = fh;
  for (int k = 0; k < 6; ++k) v[4 + k] = f.m.m[k];
  for (int k = 0; k < AL_CURVE_TERMS; ++k) v[10 + k] = f.m.cx[k], v[20 + k] = f.m.cy[k];
  v[30] = f.m.h;
  v[31] = f.m.w;
  return v;
}

FixedSky unpackSky(const double* v, int& fw) {
  FixedSky f;
  int kind = int(v[0]);
  if (kind < SkyModel::None || kind > SkyModel::Curved || v[2] < 1)
    throw std::invalid_argument(vn::tr("하늘 움직임 값이 잘못됐습니다", "Invalid sky motion value"));
  f.m.kind = SkyModel::Kind(kind);
  f.off = int(v[1]);
  fw = int(v[2]);
  for (int k = 0; k < 6; ++k) f.m.m[k] = v[4 + k];
  for (int k = 0; k < AL_CURVE_TERMS; ++k) f.m.cx[k] = v[10 + k], f.m.cy[k] = v[20 + k];
  f.m.h = int(v[30]);
  f.m.w = int(v[31]);
  if (f.m.kind == SkyModel::None) f.off = 0;
  return f;
}

} // namespace vn
