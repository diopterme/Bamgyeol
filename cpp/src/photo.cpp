// 사진 묶음 계산: 칸 평균 줄이기, 색 상자·밝기 방식 바꾸기, RAW 현상(LibRaw — lab/rawpath.py·photo_seq.py 와 같은
// 계산).
#include "photo.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <stdexcept>

#include "extras.h"
#include "lang.h"
#include "parallel.h"

#ifdef VN_HAS_LIBRAW
#include <libraw/libraw.h>
#undef small // 윈도우: libraw.h 가 부르는 windows.h(rpcndr.h)가 small 을 char 로 정의 → 인자 이름과 충돌
#endif

namespace vn {

namespace {

// colorio.gamut_matrix: 색 상자 src → dst (선형 빛), D65
using M3 = std::array<std::array<double, 3>, 3>;
M3 inverse(const M3& a) {
  double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
               a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  M3 r;
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) {
      int i1 = (j + 1) % 3, i2 = (j + 2) % 3, j1 = (i + 1) % 3, j2 = (i + 2) % 3;
      r[i][j] = (a[i1][j1] * a[i2][j2] - a[i1][j2] * a[i2][j1]) / det;
    }
  return r;
}
M3 mul(const M3& a, const M3& b) {
  M3 r{};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      for (int k = 0; k < 3; ++k) r[i][j] += a[i][k] * b[k][j];
  return r;
}
M3 rgbToXyz(const std::string& name) {
  static const std::map<std::string, std::array<std::array<double, 2>, 3>> P = {
      {"bt709", {{{0.640, 0.330}, {0.300, 0.600}, {0.150, 0.060}}}},
      {"p3", {{{0.680, 0.320}, {0.265, 0.690}, {0.150, 0.060}}}},
      {"bt2020", {{{0.708, 0.292}, {0.170, 0.797}, {0.131, 0.046}}}}};
  auto it = P.find(name);
  if (it == P.end()) throw std::invalid_argument(vn::tr("모르는 색 상자: ", "Unknown color primaries: ") + name);
  M3 xyz;
  for (int c = 0; c < 3; ++c) {
    auto [x, y] = it->second[c];
    xyz[0][c] = x / y, xyz[1][c] = 1.0, xyz[2][c] = (1 - x - y) / y;
  }
  const double wx = 0.3127, wy = 0.3290;
  std::array<double, 3> white{wx / wy, 1.0, (1 - wx - wy) / wy}, s{};
  M3 inv = inverse(xyz);
  for (int i = 0; i < 3; ++i)
    for (int k = 0; k < 3; ++k) s[i] += inv[i][k] * white[k];
  for (int i = 0; i < 3; ++i)
    for (int c = 0; c < 3; ++c) xyz[i][c] *= s[c];
  return xyz;
}

#ifdef VN_HAS_LIBRAW
constexpr double RAW_NITS = 1000.0; // photo_seq.RAW_NITS: 센서 꽉 참 = 1000nit 로 놓고 PQ 로

void rawCheck(int code, const char* what) {
  if (code != LIBRAW_SUCCESS)
    throw std::runtime_error(std::string("RAW ") + what + vn::tr(" 실패: ", " failed: ") + libraw_strerror(code));
}

// rawpy.Params(use_camera_wb=True, output_color=Rec2020, output_bps=16, gamma=(1,1), no_auto_bright=True, user_flip=0)
// 를 apply_params 가 넣는 값 그대로(나머지는 rawpy 기본값)
void applyParams(LibRaw& lr, bool half) {
  auto& p = lr.imgdata.params;
  p.user_qual = -1;
  p.half_size = half;
  p.four_color_rgb = 0;
  p.dcb_iterations = 0;
  p.dcb_enhance_fl = 0;
  p.fbdd_noiserd = 0;
  p.threshold = 0.0f;
  p.med_passes = 0;
  p.use_camera_wb = 1;
  p.use_auto_wb = 0;
  for (int i = 0; i < 4; ++i) p.user_mul[i] = 0;
  p.output_color = 8; // Rec.2020
  p.output_bps = 16;
  p.user_flip = 0;
  p.user_black = -1;
  p.user_sat = -1;
  p.no_auto_bright = 1;
  p.no_auto_scale = 0;
  p.auto_bright_thr = LIBRAW_DEFAULT_AUTO_BRIGHTNESS_THRESHOLD;
  p.adjust_maximum_thr = 0.75f;
  p.bright = 1.0f;
  p.highlight = 0;
  p.exp_correc = -1; // rawpy: exp_shift 안 주면 -1, 1.0
  p.exp_shift = 1.0f;
  p.exp_preser = 0.0f;
  p.bad_pixels = nullptr;
  p.gamm[0] = 1.0;
  p.gamm[1] = 1.0;
  p.aber[0] = 1.0;
  p.aber[2] = 1.0;
}

// rawpy black_level_per_channel (data_helper.h adjust_bl_ 그대로)
std::array<unsigned, 4> blackPerChannel(LibRaw& lr) {
  auto C = lr.imgdata.rawdata.color;
  unsigned filters = lr.imgdata.idata.filters;
  if (filters > 1000 && (C.cblack[4] + 1) / 2 == 1 && (C.cblack[5] + 1) / 2 == 1) {
    int clrs[4];
    int lastg = -1, gcnt = 0;
    for (int c = 0; c < 4; c++) {
      clrs[c] = lr.FC(c / 2, c % 2);
      if (clrs[c] == 1) {
        gcnt++;
        lastg = c;
      }
    }
    if (gcnt > 1 && lastg >= 0) clrs[lastg] = 3;
    for (int c = 0; c < 4; c++)
      C.cblack[clrs[c]] += C.cblack[6 + c / 2 % C.cblack[4] * C.cblack[5] + c % 2 % C.cblack[5]];
    C.cblack[4] = C.cblack[5] = 0;
  } else if (filters <= 1000 && C.cblack[4] == 1 && C.cblack[5] == 1) {
    for (int c = 0; c < 4; c++) C.cblack[c] += C.cblack[6];
    C.cblack[4] = C.cblack[5] = 0;
  }
  unsigned i = C.cblack[3];
  for (int c = 0; c < 3; c++)
    if (i > C.cblack[c]) i = C.cblack[c];
  for (int c = 0; c < 4; c++) C.cblack[c] -= i;
  C.black += i;
  if (C.cblack[4] && C.cblack[5]) {
    i = C.cblack[6];
    for (unsigned c = 1; c < C.cblack[4] * C.cblack[5]; c++)
      if (i > C.cblack[6 + c]) i = C.cblack[6 + c];
    for (unsigned c = 0; c < C.cblack[4] * C.cblack[5]; c++) C.cblack[6 + c] -= i;
    C.black += i;
  }
  std::array<unsigned, 4> out;
  for (int c = 0; c < 4; c++) out[c] = C.cblack[c] + C.black;
  return out;
}

// rawpath.develop(hot=True, denoise=False): 베이어 평면마다 고장 점 고쳐 센서 값에 다시 써 넣음
void fixHotInPlace(LibRaw& lr) {
  auto& S = lr.imgdata.sizes;
  ushort* raw = lr.imgdata.rawdata.raw_image;
  if (!raw)
    throw std::runtime_error(vn::tr("평평한 베이어 RAW 만 됩니다(이 RAW 는 형식이 다름)",
                                    "Only flat Bayer RAW is supported (this RAW has a different layout)"));
  if (lr.imgdata.idata.filters < 1000)
    throw std::runtime_error(vn::tr("2×2 베이어 RAW 만 됩니다", "Only 2×2 Bayer RAW is supported"));
  int pitch = S.raw_pitch / 2;
  auto vis = [&](int y, int x) -> ushort& { return raw[size_t(y + S.top_margin) * pitch + x + S.left_margin]; };
  auto black = blackPerChannel(lr);
  float white = float(lr.imgdata.rawdata.color.maximum);
  // rawpy raw_pattern: 원본 RAW 좌표 (y, x) 의 COLOR(y − top, x − left), 평면은 보이는 곳 [dy::2, dx::2]
  std::vector<Plane> planes;
  std::vector<std::array<int, 3>> where; // (dy, dx, idx)
  for (int dy = 0; dy < 2; ++dy)
    for (int dx = 0; dx < 2; ++dx) {
      int idx = lr.COLOR(dy - S.top_margin, dx - S.left_margin);
      int h = (S.height - dy + 1) / 2, w = (S.width - dx + 1) / 2;
      float b = float(black[idx]), span = white - b;
      Plane p(h, w, uninit);
      parallelFor(h, [&](int a, int e) {
        for (int y = a; y < e; ++y)
          for (int x = 0; x < w; ++x) p.at(y, x) = (float(vis(2 * y + dy, 2 * x + dx)) - b) / span;
      });
      planes.push_back(std::move(p));
      where.push_back({dy, dx, idx});
    }
  auto hot = findHot(planes);
  auto fixed = fixHot(planes, hot.hot);
  for (size_t k = 0; k < fixed.size(); ++k) {
    auto [dy, dx, idx] = where[k];
    float b = float(black[idx]), span = white - b;
    const Plane& p = fixed[k];
    parallelFor(p.h, [&](int a, int e) {
      for (int y = a; y < e; ++y)
        for (int x = 0; x < p.w; ++x) {
          float v = p.at(y, x) * span + b;
          float r = std::nearbyint(v); // np.round = 짝수 쪽 반올림
          vis(2 * y + dy, 2 * x + dx) = ushort(std::clamp(r, 0.0f, 65535.0f));
        }
    });
  }
}

#endif

} // namespace

Image3<float> interleavedToPlanes(const float* rgb, int h, int w) {
  Image3<float> im{Plane(h, w, uninit), Plane(h, w, uninit), Plane(h, w, uninit)};
  float *r = im[0].v.data(), *g = im[1].v.data(), *b = im[2].v.data();
  parallelEach(size_t(h) * w, [&](size_t i) { r[i] = rgb[3 * i], g[i] = rgb[3 * i + 1], b[i] = rgb[3 * i + 2]; });
  return im;
}

// loaders.downscale: factor×factor 칸 평균(남는 줄·칸은 버림). numpy 의 float32 평균과 같은 값 — 위 줄부터 왼쪽부터
// float 로 더하고 float(f·f) 로 나눔(lab 에서 numpy 와 비교해 확인한 순서).
Image3<float> downscale(const Image3<float>& x, int f) {
  if (f == 1) return x;
  int h = x[0].h / f, w = x[0].w / f;
  Image3<float> out{Plane(h, w, uninit), Plane(h, w, uninit), Plane(h, w, uninit)};
  for (int c = 0; c < 3; ++c)
    parallelFor(h, [&](int a, int b) {
      for (int y = a; y < b; ++y)
        for (int xx = 0; xx < w; ++xx) {
          float s = 0;
          for (int dy = 0; dy < f; ++dy)
            for (int dx = 0; dx < f; ++dx) s += x[c].at(y * f + dy, xx * f + dx);
          out[c].at(y, xx) = s / float(f * f);
        }
    });
  return out;
}

// colorio.convert: 원본 색·밝기 방식 → 저장 설정(HDR→SDR 이면 확장 라인하르트로 눌러 넣음). 값은 numpy 와 끝자리가 조금
// 다를 수 있음.
Image3<float> convertColor(const Image3<float>& rgb, Transfer st, const std::string& sp, Transfer dt,
                           const std::string& dp, double peakNits) {
  Image3<float> nits = toNits(rgb, st);
  if (sp != dp) {
    M3 m = mul(inverse(rgbToXyz(dp)), rgbToXyz(sp));
    float f[3][3];
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) f[i][j] = float(m[i][j]);
    float *r = nits[0].v.data(), *g = nits[1].v.data(), *b = nits[2].v.data();
    parallelEach(nits[0].size(), [&](size_t i) {
      float v0 = r[i], v1 = g[i], v2 = b[i];
      r[i] = f[0][0] * v0 + f[0][1] * v1 + f[0][2] * v2;
      g[i] = f[1][0] * v0 + f[1][1] * v1 + f[1][2] * v2;
      b[i] = f[2][0] * v0 + f[2][1] * v1 + f[2][2] * v2;
    });
  }
  const float white = float(vn::SDR_WHITE_NITS);
  const bool tone = st != Transfer::SDR && dt == Transfer::SDR;
  const float peak = float(std::max(peakNits / 203.0, 1.0 + 1e-6));
  for (auto& p : nits)
    for (float& v : p.v) {
      v = std::max(v, 0.0f);
      if (tone) {
        float x = v / white;
        v = std::max(white * x * (1 + x / (peak * peak)) / (1 + x), 0.0f);
      }
    }
  return fromNits(nits, dt);
}

#ifdef VN_HAS_LIBRAW
bool rawSupported() { return true; }

std::pair<int, int> rawSize(const char* path) {
  LibRaw lr;
  rawCheck(lr.open_file(path), vn::tr("열기", "open"));
  return {lr.imgdata.sizes.height, lr.imgdata.sizes.width};
}

// 현상 → R'G'B'(PQ, 흰색 = RAW_NITS). small > 0 이면 반 크기 현상 뒤 폭이 small 언저리가 되게 칸 평균(분석용, 고장 점
// 안 고침).
Image3<float> rawRgb(const char* path, int small) {
  auto lr = std::make_unique<LibRaw>();
  rawCheck(lr->open_file(path), vn::tr("열기", "open"));
  rawCheck(lr->unpack(), vn::tr("풀기", "unpack"));
  if (!small) fixHotInPlace(*lr);
  applyParams(*lr, small > 0);
  rawCheck(lr->dcraw_process(), vn::tr("현상", "develop"));
  if (lr->error_count() > 0)
    throw std::runtime_error(
        vn::tr("RAW 자료가 망가졌거나 지원 안 하는 형식입니다", "RAW data is corrupted or in an unsupported format"));
  int err = 0;
  libraw_processed_image_t* img = lr->dcraw_make_mem_image(&err);
  if (!img)
    throw std::runtime_error(std::string(vn::tr("RAW 그림 만들기 실패: ", "RAW image creation failed: ")) +
                             libraw_strerror(err));
  std::unique_ptr<libraw_processed_image_t, void (*)(libraw_processed_image_t*)> hold(img, LibRaw::dcraw_clear_mem);
  if (img->colors != 3 || img->bits != 16)
    throw std::runtime_error(vn::tr("RAW 현상 결과가 16비트 RGB 가 아닙니다", "RAW develop result is not 16-bit RGB"));
  int h = img->height, w = img->width;
  const uint16_t* d = reinterpret_cast<const uint16_t*>(img->data);
  Image3<float> lin{Plane(h, w, uninit), Plane(h, w, uninit), Plane(h, w, uninit)};
  const float nits = float(RAW_NITS);
  for (int c = 0; c < 3; ++c) {
    float* o = lin[c].v.data();
    parallelEach(size_t(h) * w, [&](size_t i) { o[i] = (float(d[3 * i + c]) / 65535.0f) * nits; });
  }
  hold.reset();
  lr.reset();
  Image3<float> rgb = fromNits(lin, Transfer::PQ);
  if (small > 0) rgb = downscale(rgb, std::max(1, w / small));
  return rgb;
}
#else
bool rawSupported() { return false; }

[[noreturn]] static void noRaw() {
  throw std::runtime_error(
      vn::tr("이 판은 RAW 를 못 읽습니다(LibRaw 없이 만듦)", "This build cannot read RAW (built without LibRaw)"));
}
std::pair<int, int> rawSize(const char*) { noRaw(); }
Image3<float> rawRgb(const char*, int) { noRaw(); }
#endif

} // namespace vn
