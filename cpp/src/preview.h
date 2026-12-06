// 미리보기 세션(화면 조정 탭): 한 장 t 를 설정마다 렌더(Renderer)와 같은 계산으로 만들고 영역만 잘라 화면용 그림으로.
// 겹친 장·노이즈 기록은 설정 두 벌(A/B)까지 기억 → 다듬기 손잡이만 바뀌면 영역만 다시 다듬음(빠름).
// 별 밝게·별 지키기는 장 전체 통계를 써서 켜면 장 전체를 다듬음(느림, 결과는 같음).
// 노이즈 기록은 t 장에서 잼(렌더는 8장마다 다시 재므로 렌더 결과와 아주 조금 다를 수 있음).
#pragma once
#include <deque>
#include <map>
#include <memory>
#include <vector>

#include "color.h"
#include "flicker.h"
#include "noise_profile.h"
#include "plane.h"
#include "render.h"
#include "settings.h"

namespace vn {

struct PreviewSetup {
  Color color;
  int start = 0;         // g·cells 의 0번 = 장 번호 start
  std::vector<double> g; // 화면 전체 깜빡임 곱
  Series cells;          // 부분 깜빡임 칸 곱(비면 1)
  Plane sky;             // 하늘 지도(하늘 맞추기일 때)
  // 카메라 움직임: 렌더처럼 조각 첫 장의 지도를 skyKey 장까지 땅 밀림만큼(skyDrift) 옮겨 씀(-1 = 고정 카메라)
  int skyKey = -1;
  std::pair<double, double> skyDrift{0, 0};
  FixedSky heldSky; // 하늘 움직임 한 번 재서 고정(sky_hold): 잰 값(off = 0 이면 없음)과 잰 장 폭
  int heldW = 0;
};

struct Rect {
  int x = 0, y = 0, w = 0, h = 0;
};

class Preview {
 public:
  explicit Preview(PreviewSetup su) : su_(std::move(su)) {}
  void add(int k, Image raw); // 원본(깜빡임 고치기 전) 보관
  void keep(int lo, int hi);  // [lo, hi) 밖 장은 놓음
  // t 결과의 영역(YCbCr). 앞뒤 장은 넣어 둔 [lo, hi) 안에서(렌더의 lo·hi 와 같게 = 원본 끝에서 잘림).
  Image region(int t, int lo, int hi, const Settings& s, Rect r);
  Image original(int t, Rect r) const; // 원본 영역(깜빡임 고치기 전)
  // 노이즈 기록: t 의 겹친 장에서 자동으로 잰 것(auto), boxes 가 있으면 그 네모(평평한 곳)로 크기를 맞춘 것(manual).
  // 손으로 잰 값 = 자동 표의 모양(밝기·대역별)은 그대로, 채널마다 네모의 고운 대역(NB_FINE_BANDS) σ / 자동 σ 비율의
  // 가운데 값을 곱함. 굵은 대역은 실제 사진(은하수·하늘 밝기 변화)이 섞여 노이즈보다 몇 배 크게 재짐 → 비율에 안 씀.
  std::vector<NoiseProfile> autoProfiles(int t, int lo, int hi, const Settings& s);
  std::vector<NoiseProfile> boxProfiles(int t, int lo, int hi, const Settings& s, const std::vector<Rect>& boxes);
  void fixProfiles(std::vector<NoiseProfile> p); // 비면 자동으로
  // 제자리 물체(steady.h, 넣는 장 크기, 비면 없음 — 렌더 RenderSetup::steady 와 같은 값을 줘야 같은 결과). 바뀌면
  // 기억한 결과를 버림
  void setSteady(Mask m);
  // 자동 기록이 재는 8×8 칸(flatBlocks): t 의 겹친 장 밝기에서
  std::vector<uint8_t> noiseSpots(int t, int lo, int hi, const Settings& s, int& bh, int& bw);

  const Color& color() const { return su_.color; }
  const PreviewSetup& setup() const { return su_; }
  // 깜빡임 곱·하늘 지도 바꿈(넣어 둔 장은 그대로). 기억한 결과는 둠: 깜빡임 곱은 깜빡임 손잡이로, 하늘 지도는 장으로
  // 정해지는데 둘 다 기억의 열쇠(설정·장)에 들어 있음 → A·B 깜빡임 손잡이가 달라도 오갈 때 다시 안 만듦
  void setSetup(PreviewSetup su) { su_ = std::move(su); }

 private:
  Mask steady_; // 제자리 물체(setSteady) — 분석이 바뀌어도(setSetup) 그대로
  struct Entry {
    Settings s;
    int t = 0, lo = 0, hi = 0;
    Image merged;
    Plane sky;
    Plane scale; // 고르게 다듬기 σ 배율 지도(끔이면 빔)
    std::vector<NoiseProfile> profiles;
    bool hasFinal = false; // 장 전체 결과(별 밝게·별 지키기)를 들고 있나 — finalS 설정으로
    Settings finalS;
    Image final;
  };
  Entry& mergedFor(int t, int lo, int hi, const Settings& s);
  const Image& rawAt(int k) const;
  Renderer& rendererFor(const Settings& s);
  PreviewSetup su_;
  // 앞뒤 장을 깜빡임 고치고 별 자리까지 찾아 둔 처리기 — 장을 옮겨도 겹치는 장은 다시 안 함.
  // 깜빡임 곱·칸 수·장치가 같을 때만 다시 씀(하나만: 큰 장은 장마다 수백 MB, 합이 메모리의 1/PV_KEEP_DIV 넘으면 안 들고
  // 있음)
  std::unique_ptr<Renderer> rd_;
  std::vector<double> rdG_, rdCells_;
  int rdCellsC_ = 0, rdCellsN_ = 0;
  bool rdGpu_ = false;
  std::map<int, Image> raw_;
  std::deque<Entry> cache_;         // 앞이 최근
  std::vector<NoiseProfile> fixed_; // 손으로 잰 노이즈 기록(렌더 RenderSetup::fixedProfiles 와 같게)
};

constexpr int NB_MIN_BOX = 64;   // 손으로 재는 네모 최소 크기(lab/noise_tools.measure_box)
constexpr int NB_FINE_BANDS = 2; // 네모에서 노이즈 크기를 재는 고운 대역 수

// 화면용: 1/down 칸 평균 → SDR 8비트 RGB(미리보기 영상과 같은 식) / 선형 RGB(BT.2020, 1 = 보통 흰색 203nit)
std::vector<uint8_t> previewSdr(const Image& ycc, const Color& c, int down, int& outH, int& outW);
std::vector<float> previewLinear(const Image& ycc, const Color& c, int down, int& outH, int& outW);

} // namespace vn
