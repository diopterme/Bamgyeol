// vn_c.h 사진 부분: R'G'B' 사진 ↔ 엔진 장, RAW 현상(계산은 photo.cpp).
#include <algorithm>
#include <stdexcept>
#include <string>
#include <tuple>

#include "color.h"
#include "frameout.h"
#include "lang.h"
#include "parallel.h"
#include "photo.h"
#include "render.h"
#include "vn_c.h"
#include "vn_c_impl.h"

using namespace vn;
using namespace vn::capi;

namespace {

Image yccOf(const Image3<float>& rgb, const char* matrix) {
  need(matrix, vn::tr("색 행렬", "color matrix"));
  return rgbToYcc(rgb, parseMatrix(matrix));
}

} // namespace

extern "C" {

vn_image* vn_image_from_rgb(const float* rgb, int h, int w, int small, const char* matrix) {
  return guardNew<vn_image>([&] {
    need(rgb, vn::tr("사진", "photo"));
    if (h <= 0 || w <= 0 || small < 0)
      throw std::invalid_argument(vn::tr("사진 크기가 잘못됐습니다", "Invalid photo size"));
    if (small == 0) {
      need(matrix, vn::tr("색 행렬", "color matrix"));
      return new vn_image{rgbInterleavedToYcc(rgb, h, w, parseMatrix(matrix))};
    }
    auto im = downscale(interleavedToPlanes(rgb, h, w), std::max(1, w / small));
    return new vn_image{yccOf(im, matrix)};
  });
}

vn_image* vn_image_down(const vn_image* im, int f) {
  return guardNew<vn_image>([&] {
    need(im, vn::tr("장", "frame"));
    if (f < 1) throw std::invalid_argument(vn::tr("줄이는 배수가 잘못됐습니다", "Invalid downscale factor"));
    return new vn_image{downscale(im->im, f)};
  });
}

int vn_image_dims(const vn_image* im, int* h, int* w) {
  return guard([&] {
    need(im, vn::tr("장", "frame"));
    need(h, "h");
    need(w, "w");
    *h = im->im[0].h;
    *w = im->im[0].w;
  });
}

int vn_image_preview(const vn_image* im, const char* matrix, int down, uint8_t* out) {
  return guard([&] {
    need(im, vn::tr("장", "frame"));
    need(out, vn::tr("출력", "output"));
    need(matrix, vn::tr("색 행렬", "color matrix"));
    int ph, pw;
    auto pv = sdrPreview(im->im, parseMatrix(matrix), down, 1.0, ph, pw);
    std::copy(pv.begin(), pv.end(), out);
  });
}

int vn_renderer_add(vn_renderer* r, int k, vn_image* im) {
  return guard([&] {
    need(r, vn::tr("창 처리기", "renderer"));
    need(im, vn::tr("장", "frame"));
    r->r->add(k, im->im);
    im->im = Image{};
  });
}

int vn_renderer_ground_step(vn_renderer* r, int u, int* found, double* dx, double* dy) {
  return guard([&] {
    need(r, vn::tr("창 처리기", "renderer"));
    need(found, vn::tr("찾음 표시", "found flags"));
    need(dx, "dx");
    need(dy, "dy");
    auto g = r->r->groundStep(u);
    *found = g ? 1 : 0;
    std::tie(*dx, *dy) = g.value_or(std::pair<double, double>{0, 0});
  });
}

int vn_renderer_keep(vn_renderer* r, int lo, int hi) {
  return guard([&] {
    need(r, vn::tr("창 처리기", "renderer"));
    r->r->keepOnly(lo, hi);
  });
}

int vn_output_dims(const vn_output* o, int* h, int* w) {
  return guard([&] {
    need(o, vn::tr("결과", "result"));
    need(h, "h");
    need(w, "w");
    if (o->out.encoded)
      throw std::invalid_argument(vn::tr("저장 코드값으로 만든 결과입니다", "Result is encoded to output code values"));
    *h = o->out.img[0].h;
    *w = o->out.img[0].w;
  });
}

int vn_output_rgb(const vn_output* o, const char* matrix, float* out) {
  return guard([&] {
    need(o, vn::tr("결과", "result"));
    need(out, vn::tr("출력", "output"));
    need(matrix, vn::tr("색 행렬", "color matrix"));
    if (o->out.encoded)
      throw std::invalid_argument(vn::tr("저장 코드값으로 만든 결과입니다", "Result is encoded to output code values"));
    yccToRgbInterleaved(o->out.img, parseMatrix(matrix), out); // photo_seq.PhotoWriter.write: float32 계산
  });
}

int vn_output_sdr(const vn_output* o, const char* matrix, int down, uint8_t* out) {
  return guard([&] {
    need(o, vn::tr("결과", "result"));
    need(out, vn::tr("출력", "output"));
    need(matrix, vn::tr("색 행렬", "color matrix"));
    if (o->out.encoded)
      throw std::invalid_argument(vn::tr("저장 코드값으로 만든 결과입니다", "Result is encoded to output code values"));
    int ph, pw;
    auto pv = sdrPreview(o->out.img, parseMatrix(matrix), down, 1.0, ph, pw);
    std::copy(pv.begin(), pv.end(), out);
  });
}

int vn_quantize_rgb_at(const float* rgb, size_t n, int bits, double dither, uint64_t seed, size_t off, uint16_t* out) {
  return guard([&] {
    need(rgb, vn::tr("사진", "photo"));
    need(out, vn::tr("출력", "output"));
    if (bits < 1 || bits > 16)
      throw std::invalid_argument(vn::tr("비트 수는 1~16 이어야 합니다", "Bit depth must be 1 to 16"));
    quantizeRgb(rgb, n, bits, dither, seed, out, off);
  });
}

int vn_convert_rgb(float* rgb, size_t pixels, const char* srcTransfer, const char* srcPrimaries,
                   const char* dstTransfer, const char* dstPrimaries, double peakNits) {
  return guard([&] {
    need(rgb, vn::tr("사진", "photo"));
    need(srcTransfer, vn::tr("원본 밝기 방식", "source transfer function"));
    need(srcPrimaries, vn::tr("원본 색 상자", "source color primaries"));
    need(dstTransfer, vn::tr("저장 밝기 방식", "output transfer function"));
    need(dstPrimaries, vn::tr("저장 색 상자", "output color primaries"));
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
    need(path, vn::tr("RAW 경로", "RAW path"));
    need(h, "h");
    need(w, "w");
    std::tie(*h, *w) = rawSize(path);
  });
}

vn_image* vn_raw_image(const char* path, int small) {
  return guardNew<vn_image>([&] {
    need(path, vn::tr("RAW 경로", "RAW path"));
    return new vn_image{rgbToYcc(rawRgb(path, small), Matrix::BT2020)};
  });
}

} // extern "C"
