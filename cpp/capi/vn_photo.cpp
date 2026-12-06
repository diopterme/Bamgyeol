// vn_c.h 사진 부분: R'G'B' 사진 ↔ 엔진 장, RAW 현상(계산은 photo.cpp).
#include <algorithm>
#include <stdexcept>
#include <string>
#include <tuple>

#include "color.h"
#include "frameout.h"
#include "parallel.h"
#include "photo.h"
#include "render.h"
#include "vn_c.h"
#include "vn_c_impl.h"

using namespace vn;
using namespace vn::capi;

namespace {

Image yccOf(const Image3<float>& rgb, const char* matrix) {
  need(matrix, "색 행렬");
  return rgbToYcc(rgb, parseMatrix(matrix));
}

} // namespace

extern "C" {

vn_image* vn_image_from_rgb(const float* rgb, int h, int w, int small, const char* matrix) {
  return guardNew<vn_image>([&] {
    need(rgb, "사진");
    if (h <= 0 || w <= 0 || small < 0) throw std::invalid_argument("사진 크기가 잘못됐습니다");
    if (small == 0) {
      need(matrix, "색 행렬");
      return new vn_image{rgbInterleavedToYcc(rgb, h, w, parseMatrix(matrix))};
    }
    auto im = downscale(interleavedToPlanes(rgb, h, w), std::max(1, w / small));
    return new vn_image{yccOf(im, matrix)};
  });
}

vn_image* vn_image_down(const vn_image* im, int f) {
  return guardNew<vn_image>([&] {
    need(im, "장");
    if (f < 1) throw std::invalid_argument("줄이는 배수가 잘못됐습니다");
    return new vn_image{downscale(im->im, f)};
  });
}

int vn_image_dims(const vn_image* im, int* h, int* w) {
  return guard([&] {
    need(im, "장");
    need(h, "h");
    need(w, "w");
    *h = im->im[0].h;
    *w = im->im[0].w;
  });
}

int vn_image_preview(const vn_image* im, const char* matrix, int down, uint8_t* out) {
  return guard([&] {
    need(im, "장");
    need(out, "출력");
    need(matrix, "색 행렬");
    int ph, pw;
    auto pv = sdrPreview(im->im, parseMatrix(matrix), down, 1.0, ph, pw);
    std::copy(pv.begin(), pv.end(), out);
  });
}

int vn_renderer_add(vn_renderer* r, int k, vn_image* im) {
  return guard([&] {
    need(r, "창 처리기");
    need(im, "장");
    r->r->add(k, im->im);
    im->im = Image{};
  });
}

int vn_renderer_ground_step(vn_renderer* r, int u, int* found, double* dx, double* dy) {
  return guard([&] {
    need(r, "창 처리기");
    need(found, "찾음 표시");
    need(dx, "dx");
    need(dy, "dy");
    auto g = r->r->groundStep(u);
    *found = g ? 1 : 0;
    std::tie(*dx, *dy) = g.value_or(std::pair<double, double>{0, 0});
  });
}

int vn_renderer_keep(vn_renderer* r, int lo, int hi) {
  return guard([&] {
    need(r, "창 처리기");
    r->r->keepOnly(lo, hi);
  });
}

int vn_output_dims(const vn_output* o, int* h, int* w) {
  return guard([&] {
    need(o, "결과");
    need(h, "h");
    need(w, "w");
    if (o->out.encoded) throw std::invalid_argument("저장 코드값으로 만든 결과입니다");
    *h = o->out.img[0].h;
    *w = o->out.img[0].w;
  });
}

int vn_output_rgb(const vn_output* o, const char* matrix, float* out) {
  return guard([&] {
    need(o, "결과");
    need(out, "출력");
    need(matrix, "색 행렬");
    if (o->out.encoded) throw std::invalid_argument("저장 코드값으로 만든 결과입니다");
    yccToRgbInterleaved(o->out.img, parseMatrix(matrix), out); // photo_seq.PhotoWriter.write: float32 계산
  });
}

int vn_output_sdr(const vn_output* o, const char* matrix, int down, uint8_t* out) {
  return guard([&] {
    need(o, "결과");
    need(out, "출력");
    need(matrix, "색 행렬");
    if (o->out.encoded) throw std::invalid_argument("저장 코드값으로 만든 결과입니다");
    int ph, pw;
    auto pv = sdrPreview(o->out.img, parseMatrix(matrix), down, 1.0, ph, pw);
    std::copy(pv.begin(), pv.end(), out);
  });
}

int vn_quantize_rgb_at(const float* rgb, size_t n, int bits, double dither, uint64_t seed, size_t off, uint16_t* out) {
  return guard([&] {
    need(rgb, "사진");
    need(out, "출력");
    if (bits < 1 || bits > 16) throw std::invalid_argument("비트 수는 1~16 이어야 합니다");
    quantizeRgb(rgb, n, bits, dither, seed, out, off);
  });
}

int vn_convert_rgb(float* rgb, size_t pixels, const char* srcTransfer, const char* srcPrimaries,
                   const char* dstTransfer, const char* dstPrimaries, double peakNits) {
  return guard([&] {
    need(rgb, "사진");
    need(srcTransfer, "원본 밝기 방식");
    need(srcPrimaries, "원본 색 상자");
    need(dstTransfer, "저장 밝기 방식");
    need(dstPrimaries, "저장 색 상자");
    auto im = interleavedToPlanes(rgb, 1, int(pixels));
    auto out =
        convertColor(im, parseTransfer(srcTransfer), srcPrimaries, parseTransfer(dstTransfer), dstPrimaries, peakNits);
    const float *r = out[0].v.data(), *g = out[1].v.data(), *b = out[2].v.data();
    parallelEach(pixels, [&](size_t i) { rgb[3 * i] = r[i], rgb[3 * i + 1] = g[i], rgb[3 * i + 2] = b[i]; });
  });
}

int vn_has_raw(void) { return rawSupported() ? 1 : 0; }

int vn_raw_size(const char* path, int* h, int* w) {
  return guard([&] {
    need(path, "RAW 경로");
    need(h, "h");
    need(w, "w");
    std::tie(*h, *w) = rawSize(path);
  });
}

vn_image* vn_raw_image(const char* path, int small) {
  return guardNew<vn_image>([&] {
    need(path, "RAW 경로");
    return new vn_image{rgbToYcc(rawRgb(path, small), Matrix::BT2020)};
  });
}

} // extern "C"
