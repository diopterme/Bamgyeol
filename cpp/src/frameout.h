// 저장·미리보기용 계산(파일은 안 엶): 코드값 양자화(+디더), 작은 SDR 미리보기.
#pragma once
#include <cstdint>
#include <vector>

#include "color.h"
#include "plane.h"

namespace vn {

// media_out.quantize_ycc: 좁은 범위 코드값, 평면 순서(Y 전부, Cb 전부, Cr 전부).
// dither = 1코드 기준 삼각 분포 결(띠 막기). seed 마다 다른 결(장마다 바꿔 줄 것) — 파이썬과 난수는 다름.
std::vector<uint16_t> quantizeYcc(const Image& ycc, int bits, double dither, uint64_t seed);
// media_out.to_ints: 인터리브 R'G'B' (0~1) → 정수(사진 저장). dither 0 이면 파이썬과 같은 값, 아니면 quantizeYcc 와
// 같은 결(seed). off = rgb 가 장 안 몇 번째 값부터인지(디더 결은 장 안 자리로 정함 → 나눠 불러도 같은 값)
void quantizeRgb(const float* rgb, size_t n, int bits, double dither, uint64_t seed, uint16_t* out, size_t off = 0);
// render_video.sdr_small: down×down 평균 → RGB → PQ 빛 → x/(1+x) → 감마 2.2 → 8비트 (H/down, W/down, 3) 인터리브
std::vector<uint8_t> sdrPreview(const Image& ycc, Matrix m, int down, double exposure, int& outH, int& outW);
// media_in.read_video: 좁은 범위 코드값(평면 순서 Y 전부, Cb 전부, Cr 전부) → 실수 = (코드 − off) / 폭(float 계산).
// cs = media_in.code_scale = (Y 검은점, Y 폭, C 가운데, C 폭)
Image imageFromCodes(const uint16_t* codes, int h, int w, const double cs[4]);
struct PreviewLut {
  static constexpr int BUCKETS = 4096;
  float t[256];               // t[k] = 값이 k 이상이 되는 가장 작은 신호(0~1), 없으면 무한대
  uint8_t start[BUCKETS + 1]; // 신호 b/BUCKETS 의 값(여기서부터 위로 몇 칸만 더 봄)
  explicit PreviewLut(float exposure);
  uint8_t code(float v) const;
};

// 저장 코드값 + 미리보기를 한 번에: GPU 가 되면 GPU(같은 값 — 같은 식·같은 문턱 표), 아니면 위 두 함수.
struct Encoded {
  std::vector<uint16_t> codes; // quantizeYcc 와 같은 모양
  std::vector<uint8_t> prev;   // sdrPreview 와 같은 모양(노출 1)
  int ph = 0, pw = 0;
  int h = 0, w = 0; // 코드값 평면 크기
};
Encoded encodeFrame(const Image& ycc, int bits, double dither, uint64_t seed, Matrix m, int down);

} // namespace vn
