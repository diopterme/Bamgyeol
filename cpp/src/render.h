// 영상 흘려 보내기의 창 처리 (lab/render_video.py 의 Window·chunk 안쪽): 장을 하나씩 넣고 가운데 장 결과를 받음.
// 파일 읽기·쓰기(ffmpeg)·미리보기는 밖(지금 파이썬, 나중 Rust)이 맡음.
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <tuple>
#include <vector>

#include "align.h"
#include "color.h"
#include "edge.h"
#include "flow.h"
#include "flicker.h"
#include "frameout.h"
#include "noise_profile.h"
#include "pipeline.h"
#include "settings.h"
#include "stack.h"

namespace vn {

constexpr int RD_PROFILE_EVERY = 8; // 한 장 다듬기용 노이즈 기록은 이만큼마다 다시 잼
// 큰 장(8K 등)은 겹치기를 띠로 나눠 메모리를 줄임. 4K(940만 픽셀)는 통째로.
constexpr long RD_STRIP_PIXELS = 12'000'000;
constexpr int RD_STRIP_ROWS = 1024;

struct RenderSetup {
  Settings s;
  Color color;
  int start = 0;          // g·cells 의 0번 = 영상 장 번호 start
  std::vector<double> g;  // 화면 전체 깜빡임 곱(장마다)
  Series cells;           // 부분 깜빡임 칸 곱(T, 칸) — 비면 1
  Plane sky;              // 하늘 지도(하늘 맞추기일 때)
  bool skyFollow = false; // 카메라가 움직임: 지도는 skyKey 장 것 → 장마다 땅 밀림만큼 옮겨 씀
  int skyKey = 0;
  // 제자리 물체(steady.h steadyObjects, 하늘 지도와 같은 크기, 비면 없음): 가만있는 카메라 하늘 맞추기면 하늘 지도에서
  // 빼고 그 둘레는 경계처럼 고름
  Mask steady;
  int stripRows = -1; // 띠 높이: -1 = 자동(큰 장만), 0 = 통째
  // 띠일 때 맞춘 이웃을 장마다 한 번만 통째로 만들어 들고 띠마다 잘라 씀(띠마다 세 번 맞추던 것, 값 같음).
  // 메모리는 이웃 수 × 장 한 장(실수)만큼 더 — 메모리 계획이 들어갈 때만 켬. 16비트 보관과는 같이 안 씀.
  bool holdAligned = false;
  // GPU 메모리 아껴 쓰기(큰 장 통째, 따로 달린 카드): 원본을 GPU 에 남기지 않고 앞 장 마무리와 다음 장 준비를 겹치지
  // 않음. 큰 장 여러 장이 카드 메모리를 거의 다 써서 안 아끼면 모자람. 값 같음.
  bool gpuLean = false;
  // 16비트 보관: 들고 있는 장을 원본 코드값(uint16)으로 두고 쓸 때마다 깜빡임 고쳐 풀어 씀(값 같음, 메모리 절반, 시간
  // 더 듦). 코드값 → 실수 = (코드 − codeOff) / codeScale (media_in.read_video 와 같은 계산). 코드로 정확히 안 돌아오는
  // 장은 실수로 둠.
  bool compact = false;
  std::array<float, 3> codeOff{}, codeScale{};
  // 16비트 보관 켜기: cs = media_in.code_scale = (Y 검은점, Y 폭, C 가운데, C 폭), C 는 Cb·Cr 둘에
  void useCodes(const double cs[4]) {
    compact = true;
    codeOff = {float(cs[0]), float(cs[2]), float(cs[2])};
    codeScale = {float(cs[1]), float(cs[3]), float(cs[3])};
  }
  std::vector<NoiseProfile>
      fixedProfiles; // 손으로 잰 노이즈 기록(Y·Cb·Cr): 있으면 영상 전체에 이 값, 비면 8장마다 다시 잼
  // 미리보기: 같은 장·같은 정렬 손잡이·같은 하늘 지도면 이웃 맞추기(하늘·땅 맞춤·디딤돌·확인·조각 밀림)를 앞 것
  // 그대로(retune 해도). 섞기 쪽 손잡이만 바꿨을 때 맞추기를 건너뜀. 렌더(장마다 다른 장)는 끔
  bool memoAlign = false;
  // 하늘 움직임 한 번 재서 고정(설정 sky_hold): 잰 값(off = 0 이면 없음 → 장마다 맞추기)과 잰 장 폭
  FixedSky heldSky;
  int heldW = 0;
};

// 겹친 장 마무리: 한 장 다듬기(spatial = pyramid, rows > 0 이면 띠마다) → 별 밝게. 렌더·미리보기 같은 계산.
// onDevice = 렌더 길: 다듬기를 GPU 로 못 하면 먼저 내리고, 결과는 GPU 에만 둠(저장 코드값·별 밝게가 GPU)
Image finishFrame(Image merged, const Plane& scale, const std::vector<NoiseProfile>& prof, const Plane& sky,
                  const Settings& s, const Color& color, int rows, bool onDevice);

class Renderer {
 public:
  explicit Renderer(RenderSetup setup);
  void add(int k, const Image& raw);    // 영상 장 번호 k 의 원본 → 깜빡임 고쳐 보관
  Image process(int t, int lo, int hi); // [lo, hi) 안 앞뒤 장으로 t 결과, 끝나면 앞쪽 장 버림
  // 겹쳐 돌리기: t 를 맡기고 끝난 장의 (장 번호, 결과)를 받음 — 보통은 바로 앞에 맡긴 장(처음엔 없음). t 를 준비(CPU
  // 통계 위주)하는 동안 앞 장의 마무리(GPU 섞기·다듬기)가 뒤 스레드에서 돎. 띠(큰 장)는 겹치지 않고 t 결과를 바로 줌.
  // 결과는 process 와 같음. 다 맡긴 뒤 flush() 로 마지막 결과.
  // out 을 주면 결과 대신 저장 코드값·미리보기(frameout encodeFrame, GPU 면 GPU 에서)를 돌려줌(seed = 그 장 디더 씨앗).
  struct OutSpec {
    int bits = 10;
    double dither = 0;
    uint64_t seed = 0;
    Matrix matrix = Matrix::BT2020;
    int down = 2;
  };
  struct Output {
    Image img;   // out 이 없을 때
    Encoded enc; // out 이 있을 때
    bool encoded = false;
  };
  using Done = std::optional<std::pair<int, Output>>;
  Done submit(int t, int lo, int hi, const OutSpec* out = nullptr);
  Done flush();
  // 미리보기(preview.h): t 의 겹친 장(다듬기 전), 그 장의 하늘 지도, 다듬기 σ 배율 지도(고르게 다듬기, 끔이면 빔).
  // process 의 앞 절반과 같은 계산.
  std::tuple<Image, Plane, Plane> mergedOnly(int t, int lo, int hi);
  // 미리보기가 처리기를 다시 씀: 넣어 둔 장(깜빡임 고친 것·별 자리)은 두고 설정·하늘 지도(움직이지 않는 것으로)만 바꿈.
  // 장마다 쌓는 기억(노이즈 기록·겹치기 통계·하늘 밀림)은 비움 → 새로 만든 처리기와 같은 결과.
  // 넣어 둔 장은 깜빡임 곱·칸 수(flicker_cells)에 따라 다르니 그게 바뀌면 새 처리기를 써야 함.
  void retune(const Settings& s, Plane sky);
  bool has(int k) const {
    std::lock_guard<std::mutex> g(mu_);
    return frames_.count(k) > 0;
  }
  void keepOnly(int lo, int hi);    // [lo, hi) 밖 장은 버림
  void holdSky(FixedSky f, int fw); // sky_hold 일 때 씀. submit 으로 맡긴 장이 남아 있으면 안 됨(flush 먼저)
  void setSteady(Mask m);           // 제자리 물체(RenderSetup::steady). 장을 넣기 전에(맡긴 장이 남아 있으면 안 됨)
  // u−1 장의 땅 점이 u 장 기준 어디로(prepare 가 skyFor 에 넘기는 한 걸음과 같은 계산, 두 장 다 넣은 뒤). 땅이 안
  // 보이면 없음
  std::optional<std::pair<double, double>> groundStep(int u);
  void fixProfiles(std::vector<NoiseProfile> p); // 장을 넣기 전에 부름. 맡긴 장이 남아 있으면 안 됨(flush 먼저)
  ~Renderer();
  size_t held() const {
    std::lock_guard<std::mutex> g(mu_);
    return frames_.size();
  }
  int compactFrames() const { return compactCount_.load(); } // 16비트로 보관한 장 수(지금까지)

 private:
  struct Held {
    Image f;                                // 깜빡임 고친 장(16비트 보관이 아닐 때)
    std::array<std::vector<uint16_t>, 3> q; // 16비트 보관: 원본 코드값
    double lg = 0;                          // 화면 전체 깜빡임 log 곱
    std::vector<double> cells;              // 부분 깜빡임 칸 곱(없으면 빔)
    bool isCompact() const { return !q[0].empty(); }
  };
  Image rows(int k, int r0, int r1) const;    // 깜빡임 고친 k 장의 [r0, r1) 줄
  const Image& view(int k, Image& tmp) const; // 깜빡임 고친 k 장 통째(16비트면 tmp 에 풀어 씀)
  const Plane& luma(int k, Plane& tmp) const; // 깜빡임 고친 밝기만(16비트면 띠씩 tmp 에 풀어 씀)
  int frameH() const { return h_; }
  const Points& stars(int k);
  const std::vector<StarCand>& cands(int k); // 별 후보 전부(stars = 그중 밝은 400)
  const PlaneD& smallY(int k); // k 장 밝기를 checkStep 칸 평균으로 줄인 것(옮겨 본 결과 확인용, 기억해 둠)
  int stripRows(int h, int w) const;
  Plane skyFor(int t, const std::map<int, SkyGround>& sg);
  struct Job; // 한 장: 준비가 끝난 것(마무리 전)
  Job prepare(int t, int lo, int hi);
  struct Aligned {                // 준비의 맞추기 앞부분 결과
    std::vector<int> js, offsets; // 이웃 장 번호, 지금 장과의 간격
    std::map<int, SkyGround> sg;  // 이웃마다 하늘·땅 움직임(하늘 맞추기)
    std::vector<BlockFlow> flows; // 이웃마다 조각 밀림(조각마다 맞추기)
  };
  std::vector<int> neighborsOf(int t, int lo, int hi);
  Aligned alignFront(Job& job, int lo, int hi);
  void measureSky(Job& job, Aligned& al, bool hold);
  void skyGrounds(const Job& job, Aligned& al);
  void keepSkies(const Job& job, Aligned& al);
  void measureFlows(const Job& job, Aligned& al);
  std::vector<Image> warpHeld(Job& job, const Aligned& al, int nrows);
  void mergeHeldStrips(Job& job, const Aligned& al, int nrows, bool wantStill);
  Image lazyRows(const Job& job, const Aligned& al, int k, int y0, int y1, bool lumaOnly) const;
  Image lazyStillRows(const Job& job, const Aligned& al, int k, int y0, int y1, bool lumaOnly) const;
  void mergeLazyStrips(Job& job, const Aligned& al, int nrows, bool wantStill);
  void mergeWhole(Job& job, const Aligned& al, bool wantStill);
  void warpOneCpu(Job& job, const Aligned& al, size_t i, const Image& f, const PlaneD& refCells, int cell);
  void warpNeighbors(Job& job, const Aligned& al, bool warpGpu, bool devOnly, bool wantStill,
                     std::vector<Image>& stillOwned, Frames& stillNb);
  void pickEdgesWhole(Job& job, const Aligned& al);
  Output finish(Job& job);
  Image mergedOf(Job& job); // 미룬 섞기까지 끝낸 겹친 장(배율 지도는 job.scale 로)
  void dropBefore(int t);
  void requireIdle(const char* what) const; // submit 으로 맡긴 장(뒤 스레드 마무리)이 남아 있으면 throw
  std::future<Output> pending_;             // 뒤 스레드에서 도는 앞 장 마무리
  int pendingT_ = -1;
  RenderSetup su_;
  std::map<int, Held> frames_;
  // add(영상 읽는 뒤 스레드)가 쓰고 다른 스레드가 잠금 없이 읽음
  std::atomic<int> h_{0}, w_{0}, compactCount_{0};
  std::map<int, Points> stars_;
  std::map<int, std::vector<StarCand>> cands_;
  std::map<int, PlaneD> small_;
  PlaneD skySmall_; // 가만있는 카메라 하늘 지도를 줄인 것(옮겨 본 결과 확인용, retune 때 비움)
  std::optional<std::vector<EdgeBand>> edgeBand_; // 경계 고르기 화소(하늘 지도·구역 폭이 같은 동안, retune 때 비움)
  int edgeR_ = 0;                                 // 그때 제자리 물체 고르기 구역 폭
  const std::vector<EdgeBand>& edgeRows(const Plane& sky, int zoneR);
  Mask cut_;                                    // 하늘 지도에서 뺀 제자리 물체 화소(비면 없음)
  std::vector<std::pair<int, int>> cutSamples_; // 구역 폭 잴 뺀 화소
  void carveSteady();                           // 받은 하늘 지도(su_.sky)에서 제자리 물체를 뺌(받을 때마다 한 번)
  Plane sharpOf(int t);                         // 별 둘레 지도(제자리 물체 위 후보는 뺌)
  int zoneReach(const Aligned& al) const;       // 이 장의 제자리 물체 고르기 구역 폭
  FixedSky fixedSky_; // 가만있는 카메라: 한 번 잰 하늘 움직임(장마다 디딤돌 대신 출발점, retune 때 비움)
  // frames_·stars_ 목록 자체(넣기·찾기·버리기)를 지킴: add 는 영상 읽는 뒤 스레드에서도 불림. 원소 참조는 넣고 빼도
  // 그대로라 찾은 뒤엔 잠금 없이 읽음(버리기는 그 장을 쓰는 일이 다 끝난 뒤에만).
  mutable std::mutex mu_;
  const Held& heldAt(int k) const {
    std::lock_guard<std::mutex> g(mu_);
    return frames_.at(k);
  }
  std::vector<NoiseProfile> profiles_;
  SimilarCache simCache_; // GPU 판 겹치기 통계(몇 장마다 다시 잼)
  int done_ = 0;
  int profNb_ = -1; // 노이즈 표를 잰 장의 이웃 수
  int lastT_ = -1;
  std::pair<double, double> drift_{0, 0}, step_{0, 0}; // key 장의 점이 t 장에서 drift 만큼 옮겨 있음
  struct AlignMemo {                                   // memoAlign: 마지막 장의 이웃 맞추기
    int t = -1, lo = 0, hi = 0;
    std::string key;
    Plane skyIn;
    std::vector<int> js;
    std::map<int, SkyGround> sg;
    Plane sky, sharp;
    std::vector<BlockFlow> flows;
  };
  AlignMemo memo_;
};

} // namespace vn
