// GPU 판 계산(맥 = Metal, 윈도우 = CUDA, 그 밖 = 없음). 켜면 CPU 판 대신 씀 — float 계산이라 CPU 판과 값이 아주 조금
// 다름. 끄면 CPU 판 그대로. 켜기: setEnabled(true)(설정 device 를 부르는 쪽이 넘김) 또는 VN_GPU=1.
#pragma once
#include <stdexcept>
#include <vector>

#include "align.h"
#include "color.h"
#include "denoise.h"
#include "flow.h"
#include "plane.h"

namespace vn::gpu {

// GPU 메모리를 못 잡음: C ABI 가 VN_ERR_GPU_OOM 으로 알림(렌더가 그 조각을 띠·CPU 로 다시 돌림)
struct OutOfMemory : std::runtime_error {
  using std::runtime_error::runtime_error;
};

bool available(); // 쓸 수 있는 GPU 가 있나
bool enabled();   // available() 이고 켜져 있나
void setEnabled(bool on);
double deviceMemoryGb(); // 따로 달린 카드 메모리(GB), 메모리를 나눠 쓰거나(Metal) 없으면 0

// 결 어긋남 재료: 이웃마다 uniform((이웃 밝기 − 기준 밝기)², 3)
std::vector<Plane> detailEnergy(const Image& ref, const std::vector<const Image*>& others);

// 노이즈 지도 재료(stack_noise.cpp noiseMaps, patch): dy[k] = uniform(이웃 k 밝기 − 기준 밝기, 5) (k < ny),
// dc[c−1] = uniform(이웃 0 색 c − 기준 색 c, 5)
void patchDiffs(const Image& ref, const std::vector<const Image*>& others, size_t ny, std::vector<Plane>& dy,
                std::array<Plane, 2>& dc);

// 깜빡임 곱 넣기(color.cpp applyGainLinear): 선형 빛 × exp(logGain + 칸 지도). cells = 칸 곱(gy×gx, 없으면 nullptr),
// 띠면 ycc 는 장의 [r0, r0 + 줄 수) 줄, fullH = 장 높이.
Image applyGain(const Image& ycc, const Color& c, double logGain, const std::vector<double>* cells, int gy, int gx,
                int fullH, int r0 = 0);

// 한 장 다듬기(denoise.cpp denoiseYcc) — 별 지키기·선 결 지키기 끔, 위너 2번일 때만(그 밖은 CPU 판).
bool denoiseSupported(const DenoiseKnobs& k);
Image denoiseYcc(const Image& ycc, const std::vector<NoiseProfile>& profiles, const DenoiseKnobs& k);

// 이웃 옮기기(align.cpp alignRowsFrom): img = 원본 [srcOff, srcOff + img.h) 줄, 출력 [r0, r1) 줄. t 는 아핀·곡면만.
// refCells(통째일 때만) = 옮긴 뒤 밝기 칸 맞추기까지(even.cpp matchLight 와 같은 값 — CUDA 는 GPU 안에서, 내렸다 다시
// 안 올림). lumaOnly = 밝기(채널 0)만 옮김(색 채널은 빈 평면, 밝기 값은 같음)
Image alignRows(const Image& img, int fullH, int srcOff, const SkyModel& t, const Plane& mask,
                const std::pair<double, double>* ground, int r0, int r1, const PlaneD* refCells = nullptr, int cell = 0,
                const Plane* sharp = nullptr, bool lumaOnly = false);

// 조각마다 옮기기(flow.cpp flowWarpRows 와 같은 식, 밀림 보간만 float). 못 하면 false(부르는 쪽이 CPU 로).
// refCells = alignRows 와 같음(통째일 때만 밝기 칸 맞추기까지).
bool flowWarpRows(const Image& img, int fullH, int srcOff, const BlockFlow& f, int r0, int r1, Image& out,
                  const PlaneD* refCells = nullptr, int cell = 0);
// 조각마다 밀림 찾기(flow.cpp searchCpu 와 같은 값): 조각마다 정수 밀림 (vx, vy) + 그 둘레 차이 합 5개(sads). 못 하면
// false. plan = searchPlan(찾는 거리)(단계마다 찾는 칸, 각각 ≤ LA_SEARCH), bias = 1 + 가만히 두는 정도 / 100.
bool blockSearch(const Plane& refY, const Plane& imgY, const std::vector<int>& plan, float bias, std::vector<int>& vx,
                 std::vector<int>& vy, std::vector<float>& sads);

// 표본에서 무리별 순위 값을 정확히 고름(nth_element 와 같은 값 — 32비트 정렬 키를 11·11·10 비트씩 세어 좁힘).
// 표본 s: kind 0 = 행 표본(평면마다 같은 자리: t = s % perPlane 의 줄 (t / w)·step, 칸 t % w; 무리 =
// 평면·groupsPerPlane + bins[t]),
//         kind 1 = 평면들을 이어 붙인 것에서 step 간격(자리 s·step; 무리 = bins[s]).
// 값 바꾸기 tf: 0 그대로, 1 |v|, 2 |v − centers[무리]|. 질문 = (무리, 순위). 평면 16장까지, 무리 번호 0~255(kind 0 은
// 평면·구간 합쳐서).
struct SampleSpec {
  int kind = 0;
  size_t step = 1;
  int w = 0;
  size_t hw = 0, perPlane = 0, count = 0; // count = 표본 수 전체
  int groupsPerPlane = 0;
};
std::vector<float> rankSelect(const std::vector<const Plane*>& planes, const SampleSpec& sp,
                              const std::vector<uint8_t>& bins, const std::vector<std::pair<int, size_t>>& queries,
                              int tf, const std::vector<float>& centers);
bool rankSelectSupported();

// frameout encodeFrame 의 GPU 판(quantizeYcc·sdrPreview 와 같은 값). 못 하면 false(부르는 쪽이 CPU 로).
bool encodeFrame(const Image& ycc, int bits, double dither, uint64_t seed, Matrix m, int down,
                 std::vector<uint16_t>& codes, std::vector<uint8_t>& prev, int& ph, int& pw);
bool encodeSupported(); // 지금 encodeFrame 을 GPU 로 할 수 있나(10비트 이상)

// stack_noise.cpp backgroundGuide 의 GPU 판(같은 값): 밝기 가운데 값(가운데 장 + 이웃 4장까지) → blur5. 결과는 GPU 에도
// 남김.
Plane backgroundGuide(const Image& ref, const std::vector<const Image*>& others);

// 겹치기 노이즈 σ(stack_noise.cpp noiseScale·noiseMapsOf·capped 의 GPU 판, 보간만 float):
// sy = 표(xs → syT)로 guide 보간, 움직임 없는 곳(|dy0| < 2.5·sy)의 sy 가운데 값 = base(정확한 순위), 그곳의 색 차이
// 퍼짐 sd1·sd2, 상한 = 표(capXs → capSig)로 blur5(luma) 보간 × capMul, psig = 상한으로 줄인 (sy, sy·sd1/base,
// sy·sd2/base) ≥ floor. 돌려줌 psig 세 채널(GPU 에도 남김).
Image noiseSigma(const Plane& guide, const Plane& dy0, const std::array<Plane, 2>& dcs, const Plane& luma,
                 const std::vector<float>& xs, const std::vector<float>& syT, const std::vector<float>& capXs,
                 const std::vector<float>& capSig, float capMul, float floor);

// GPU 메모리가 따로인 판(CUDA): 앞으로 안 바뀔 큰 평면을 GPU 에 남겨 다음 GPU 함수들이 다시 올리지 않게.
// 바로 앞 GPU 함수의 결과(같은 스레드)면 새로 올리지 않고 그 GPU 버퍼를 그대로 남김. 평면 메모리가 작업 공간에 돌아가면
// (pool::put) 저절로 지움. 남긴 뒤 그 평면을 고쳐 쓰면 안 됨. Metal(메모리 공유)·GPU 없음은 아무것도 안 함.
void keep(const Plane& p);
void keep(const Image& im);
// CPU 에서 제자리로 고친 평면의 GPU 사본(남긴 것·바로 앞 결과)을 버림 → 다음 GPU 함수가 고친 값을 새로 올림.
void forget(const Image& im);

// 결과를 GPU 에만(CUDA): 이 범위가 살아 있는 동안 이 스레드에서 부른 옮기기·결 재료·노이즈 재료·노이즈 σ·섞기·고르게
// 다듬기 재료· 다듬기·별 밝게의 큰 결과 평면은 내려받지 않고 GPU 사본만 남김. 평면은 호스트 메모리 없는
// DeviceShell(크기만, 마지막 사본이 놓이면 GPU 쪽도 놓음) → CPU 가 읽기 전에 toHost. 다음 GPU 함수만 쓰는 재료를 내렸다
// 다시 올리는 복사와 그 호스트 메모리를 없앰. Metal·GPU 없음은 아무것도 안 함.
class DeviceOnly {
 public:
  DeviceOnly();
  ~DeviceOnly();
  DeviceOnly(const DeviceOnly&) = delete;
  DeviceOnly& operator=(const DeviceOnly&) = delete;

 private:
  bool prev_;
};
void toHost(const Plane& p); // 아직 안 내린 GPU 결과면 지금 내림(그 밖은 아무것도 안 함)
void toHost(const Image& im);

// 큰 평면만 GPU 로(작은 건 GPU 로 보내고 받는 시간이 계산보다 큼)
constexpr size_t GPU_MIN_PIXELS = size_t(1) << 20;
bool worthIt(size_t pixels); // enabled() 이고 충분히 큼

// filters.cpp correlate1d 세로 → 가로(대칭 홀수 가중 k, 반경 ≤ 8, edge 0 reflect · 1 mirror · 2 nearest). 못 하면
// false.
bool separable(const Plane& x, const std::vector<double>& k, int edge, Plane& out);
// pyramid.cpp buildPyramid · gaussianLevels
std::vector<Plane> buildPyramid(const Plane& x, int levels);
std::vector<Plane> gaussianLevels(const Plane& x, int levels);
// noise_profile.cpp blockStats: 8×8 칸마다 1.4826·MAD 와 안내판 평균
void blockStats(const Plane& band, const Plane& guide, std::vector<float>& sigma, std::vector<double>& bright);

// noise_profile.cpp measureWith 의 GPU 재료: 채널마다 피라미드 대역 0..levels−2 의 8×8 칸 통계(안내 = luma 의
// gaussianLevels). 돌려줌 [채널][대역] = (σ, 밝기). 피라미드·안내·칸 통계를 한 번에 보냄.
struct BandStats {
  std::vector<float> sigma;
  std::vector<double> bright;
};
std::vector<std::vector<BandStats>> profileStats(const std::vector<const Plane*>& channels, const Plane& luma,
                                                 int levels);

// 별 찾기 재료(stars.cpp starZ): 결 = luma − gaussian(luma, 1.5), 안내 = blur5(luma), 결의 8×8 칸 통계
struct StarPrep {
  Plane detail, guide;
  BandStats blocks;
};
StarPrep starPrep(const Plane& luma, double scale);
// 후보 표시(3×3 최대 && z > minZ, 가장자리 2 칸 제외). noise = 밝기 구간 가운데 xp → σ fp.
std::vector<unsigned char> starCandidates(const StarPrep& sp, const std::vector<float>& xp,
                                          const std::vector<float>& fp, double minZ);

// 밝기 구간 표(가운데 값·퍼짐): guide 로 보간
struct DetailTable {
  std::vector<float> xp, med, sig;
};

// stack_similar.cpp similar 의 섞기(무게 + 더하기). tables 가 비면 결 어긋남 안 씀, es 만 비면 결 재료를 이웃마다 그
// 자리에서 만듦. out = 섞은 장, den = 무게 합, den2 를 주면 무게 제곱 합(가운데 장 1 포함, 고르게 다듬기).
void similarAccumulate(const Image& ref, const std::vector<const Image*>& others, const Image& psig, const Plane& guide,
                       const std::vector<Plane>& es, const std::vector<DetailTable>& tables, double strength,
                       double cut, double allow, const std::vector<double>* frameWeights, Image& out, Plane& den,
                       Plane* den2 = nullptr);

// 고르게 다듬기 재료의 GPU 판(같은 값, CUDA). 못 하면 false(부르는 쪽이 CPU 로).
// noiseCells = even.cpp noiseCells(통째): 구역(32×32)마다 이웃 모두의 |이웃 밝기 − 기준 밝기| 중 kth 번째(0부터, 작은
// 쪽) → out(gh×gw).
bool noiseCells(const Plane& refY, const std::vector<const Plane*>& oY, int gh, int gw, size_t kth,
                std::vector<float>& out);
// evenPred = stack_similar.cpp evenScale 앞: (√den2 / den) × g(가우스로 이은 칸 노이즈)를 장 크기로 늘린 것(double
// 보간, zoomCells 와 같은 식).
bool evenPred(const Plane& den, const Plane& den2, const PlaneD& g, Plane& pred);
// evenFinish = evenScale 끝: clamp(pred / max(표(xp → fp)를 guide 로 보간(FastInterp 와 같은 double 식), floor), lo,
// hi).
bool evenFinish(const Plane& pred, const Plane& guide, const std::vector<double>& xp, const std::vector<double>& fp,
                float floorV, float lo, float hi, Plane& out);

// dust.cpp 어두운 점 메우기 재료의 GPU 판(같은 값): med = 이웃 밝기 가운데 값(medianOf), dip = darkMask 의 넓히기 전
// 자리 (둘레 5×5 가운데·근처 9×9 최대 고정). f = 이 장, s = 노이즈. 이웃 1~5장·큰 장만, 못 하면 false(부르는 쪽이 CPU
// 로).
bool darkDip(const Image& f, const std::vector<const Image*>& nb, const Image& s, float k, float nearK, float agreeK,
             Plane& med, Mask& dip);

// stack_reject.cpp reject 의 화소 단계(가운데 값 → 잘라 평균 iters 번 → 움직이는 곳 시간 무게 평균 쪽으로). frames[0] =
// 기준 장, still = 움직이는 곳 시간 평균에 쓸 장(같은 차례, 없으면 nullptr), move·starFree = 절반 크기 몫(starFree 는
// still 이 있을 때만), stars = 별 둘레 지도(원래 크기, 없으면 nullptr), tw = 장마다 시간 무게. kept 를 주면 남은
// 비율도. 장 수 REJECT_MAX 까지, 못 하면 false.
constexpr size_t REJECT_MAX = 9;
bool rejectPixels(const std::vector<const Image*>& frames, const std::vector<const Image*>* still, const Image& sigma,
                  double k, int iters, const std::vector<double>& tw, const Plane& move, const Plane* starFree,
                  const Plane* stars, Image& out, Image* kept);
// stack_echo.cpp echoWhole 의 GPU 판: base 와 fade[f]·frames[f] 중 밝기가 가장 큰 화소(색까지, fade 0 인 장은 안 읽음).
// 장 REJECT_MAX 까지, 못 하면 false.
bool echoWhole(const Image& base, const std::vector<const Image*>& frames, const std::vector<float>& fade, Image& out);

// pipeline.cpp boostStars 의 GPU 판(float). 못 하면 false.
bool boostStars(const Image& ycc, const Color& c, double strength, const Plane* sky, Image& out);

} // namespace vn::gpu
