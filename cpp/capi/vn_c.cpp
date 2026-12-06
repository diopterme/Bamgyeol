// vn_c.h 구현: C++ 엔진을 감싸 예외를 오류 문장으로 바꿈. 계산은 bind.cpp(파이썬 판)와 같은 함수·같은 순서.
#include "vn_c.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <sstream>
#include <string>
#include <type_traits>

#include "align.h"
#include "color.h"
#include "flicker.h"
#include "frameout.h"
#include "gpu/gpu.h"
#include "parallel.h"
#include "pipeline.h"
#include "pool.h"
#include "render.h"
#include "settings.h"
#include "skymap.h"
#include "vn_c_impl.h"

using namespace vn;
using namespace vn::capi;

namespace {

// 글자 → 설정 값(형마다)
void parseInto(int& v, const std::string& t, const std::string& key) {
  size_t used = 0;
  long x = std::stol(t, &used);
  if (used != t.size()) throw std::invalid_argument(key + "는 정수여야 합니다: " + t);
  v = int(x);
}
void parseInto(double& v, const std::string& t, const std::string& key) {
  size_t used = 0;
  v = std::stod(t, &used);
  if (used != t.size()) throw std::invalid_argument(key + "는 숫자여야 합니다: " + t);
}
void parseInto(bool& v, const std::string& t, const std::string& key) {
  if (t == "true" || t == "1")
    v = true;
  else if (t == "false" || t == "0")
    v = false;
  else
    throw std::invalid_argument(key + "는 참·거짓이어야 합니다: " + t);
}
void parseInto(std::string& v, const std::string& t, const std::string&) { v = t; }
template <class E, class = std::enable_if_t<std::is_enum_v<E>>>
void parseInto(E& v, const std::string& t, const std::string&) {
  parseChoice(t, v);
}
void parseInto(Triple& v, const std::string& t, const std::string& key) {
  std::stringstream ss(t);
  std::string part;
  std::vector<std::string> parts;
  while (std::getline(ss, part, ',')) parts.push_back(part);
  if (parts.size() != 3) throw std::invalid_argument(key + "는 숫자 3개여야 합니다: " + t);
  for (int i = 0; i < 3; ++i) parseInto(v[i], parts[i], key);
}

std::string show(int v) { return std::to_string(v); }
std::string show(bool v) { return v ? "true" : "false"; }
std::string show(const std::string& v) { return v; }
template <class E, class = std::enable_if_t<std::is_enum_v<E>>>
std::string show(E v) {
  return choiceName(v);
}
std::string show(double v) {
  char b[64];
  std::snprintf(b, sizeof b, "%.17g", v);
  return b;
}
std::string show(const Triple& v) { return show(v[0]) + "," + show(v[1]) + "," + show(v[2]); }

Color colorOf(const char* transfer, const char* matrix) {
  need(transfer, "밝기 방식");
  need(matrix, "색 행렬");
  return Color{parseTransfer(transfer), parseMatrix(matrix)};
}

Image fromCodes(const uint16_t* codes, int h, int w, const double* cs) {
  need(codes, "코드값");
  need(cs, "code_scale");
  if (h <= 0 || w <= 0) throw std::invalid_argument("장 크기가 잘못됐습니다");
  return imageFromCodes(codes, h, w, cs);
}

Renderer::OutSpec specOf(const vn_outspec& o) {
  need(o.matrix, "색 행렬");
  return Renderer::OutSpec{o.bits, o.dither, o.seed, parseMatrix(o.matrix), o.down};
}

vn_output* wrap(Renderer::Done& got) {
  if (!got) return nullptr;
  auto* o = new vn_output;
  o->frame = got->first;
  o->out = std::move(got->second);
  return o;
}

// 크기가 음수면 복사 범위가 뒤집혀 버퍼 밖을 씀
void checkAnalysis(int t, const double* cells, int cellsC, const float* sky, int skyH, int skyW) {
  if (t < 0) throw std::invalid_argument("장 수가 잘못됐습니다");
  if (cells && cellsC < 0) throw std::invalid_argument("칸 수가 잘못됐습니다");
  if (sky && (skyH < 0 || skyW < 0)) throw std::invalid_argument("하늘 지도 크기가 잘못됐습니다");
}

// 깜빡임 곱·칸·하늘 지도 넣기(미리보기·렌더 같음): 없는 것은 비움
template <class Setup>
void copyAnalysis(Setup& su, const double* g, int t, const double* cells, int cellsC, const float* sky, int skyH,
                  int skyW) {
  need(g, "깜빡임 곱");
  checkAnalysis(t, cells, cellsC, sky, skyH, skyW);
  su.g.assign(g, g + t);
  su.cells = Series();
  if (cells) {
    su.cells = Series(t, cellsC);
    std::copy_n(cells, size_t(t) * cellsC, su.cells.v.data());
  }
  su.sky = Plane();
  if (sky) {
    su.sky = Plane(skyH, skyW, uninit);
    std::copy_n(sky, su.sky.size(), su.sky.v.data());
  }
}

void fillAnalysis(PreviewSetup& su, const double* g, int t, const double* cells, int cellsC, const float* sky, int skyH,
                  int skyW, int skyKey) {
  copyAnalysis(su, g, t, cells, cellsC, sky, skyH, skyW);
  su.skyKey = skyKey;
}
} // namespace

extern "C" {

int vn_abi_version(void) { return VN_ABI_VERSION; }
const char* vn_last_error(void) { return capi::lastError.c_str(); }
int vn_last_error_code(void) { return capi::lastCode; }

void vn_set_threads(int n) { setThreadCount(n); }
void vn_set_serial_here(int on) { setSerialHere(on != 0); }
int vn_gpu_available(void) { return gpu::available(); }
void vn_set_gpu(int on) { gpu::setEnabled(on != 0); }
int vn_gpu_encode_supported(void) { return gpu::encodeSupported(); }
double vn_gpu_memory_gb(void) { return gpu::deviceMemoryGb(); }

double vn_total_memory_gb(void) { return double(pool::totalMemoryBytes()) / double(1ull << 30); }

vn_settings* vn_settings_new(void) {
  return guardNew<vn_settings>([] { return new vn_settings; });
}
void vn_settings_free(vn_settings* s) { delete s; }

int vn_settings_set(vn_settings* s, const char* key, const char* value) {
  return guard([&] {
    need(s, "설정");
    need(key, "설정 이름");
    need(value, "설정 값");
    std::string k = key, v = value;
#define VN_SET(T, name, def)    \
  if (k == #name) {             \
    parseInto(s->s.name, v, k); \
    return;                     \
  }
    VN_SETTINGS_FIELDS(VN_SET)
#undef VN_SET
    throw std::invalid_argument("모르는 설정: " + k);
  });
}

const char* vn_settings_schema(void) { return settingsSchema(); }

int vn_settings_validate(const vn_settings* s) {
  return guard([&] {
    need(s, "설정");
    validate(s->s);
  });
}

int vn_settings_get(const vn_settings* s, const char* key, char* buf, size_t len) {
  int size = -1;
  guard([&] {
    need(s, "설정");
    need(key, "설정 이름");
    std::string k = key, v;
    bool found = false;
#define VN_GET(T, name, def) \
  if (k == #name) {          \
    v = show(s->s.name);     \
    found = true;            \
  }
    VN_SETTINGS_FIELDS(VN_GET)
#undef VN_GET
    if (!found) throw std::invalid_argument("모르는 설정: " + k);
    if (buf && len) {
      size_t n = std::min(len - 1, v.size());
      std::memcpy(buf, v.data(), n);
      buf[n] = 0;
    }
    size = int(v.size());
  });
  return size;
}

int vn_reach(const vn_settings* s) { return s ? reach(s->s) : 0; }
int vn_ahead(const vn_settings* s) { return s ? ahead(s->s) : 0; }

vn_image* vn_image_from_codes(const uint16_t* codes, int h, int w, const double code_scale[4]) {
  return guardNew<vn_image>([&] { return new vn_image{fromCodes(codes, h, w, code_scale)}; });
}
void vn_image_free(vn_image* im) { delete im; }

int vn_luma_small(const vn_image* im, const char* transfer, const char* matrix, float* out) {
  return guard([&] {
    need(im, "장");
    need(out, "출력");
    Image lin = toLinear(im->im, colorOf(transfer, matrix));
    // render_video.lin_luma_small: numpy float32 계산 순서 그대로
    const float kr = 0.2627f, kg = 0.6780f, kb = 0.0593f;
    const float *r = lin[0].v.data(), *g = lin[1].v.data(), *b = lin[2].v.data();
    parallelEach(lin[0].size(), [&](size_t i) {
      float a = kr * r[i];
      float c = kg * g[i];
      float s = a + c;
      float d = kb * b[i];
      out[i] = s + d;
    });
  });
}

int vn_flicker_grid(int h, int w, const vn_settings* s, int* gy, int* gx) {
  return guard([&] {
    need(s, "설정");
    need(gy, "gy");
    need(gx, "gx");
    auto [y, x] = gridFor(h, w, s->s.flicker_cells);
    *gy = y;
    *gx = x;
  });
}

int vn_flicker_analysis(const float* lumas, int t, int h, int w, const vn_settings* s, double* gOut, double* cellsOut) {
  return guard([&] {
    need(lumas, "밝기");
    need(s, "설정");
    need(gOut, "깜빡임 곱 자리");
    need(cellsOut, "칸 곱 자리");
    if (t <= 0 || h <= 0 || w <= 0) throw std::invalid_argument("밝기 장 수·크기가 잘못됐습니다");
    const Settings& st = s->s;
    size_t n = size_t(h) * w;
    std::vector<const float*> planes(t); // 받은 밝기를 그대로 씀(장 수만큼 사본 안 만듦)
    for (int i = 0; i < t; ++i) planes[i] = lumas + i * n;
    std::vector<double> g(t, 1.0);
    if (st.flicker) {
      Series cellLv(t, FL_GY * FL_GX);
      parallelFor(t, [&](int a, int b) {
        for (int i = a; i < b; ++i) {
          PlaneD l(h, w);
          for (size_t q = 0; q < n; ++q) l.v[q] = planes[i][q];
          auto c = level(l, FL_GY, FL_GX);
          std::copy(c.begin(), c.end(), cellLv.v.begin() + size_t(i) * cellLv.c);
        }
      });
      auto lg = globalFromCells(cellLv, st.flicker_window);
      for (int i = 0; i < t; ++i) g[i] = std::exp(lg[i]);
    }
    std::copy(g.begin(), g.end(), gOut);
    auto [gy, gx] = gridFor(h, w, st.flicker_cells);
    size_t cn = size_t(t) * gy * gx;
    if (st.flicker && st.flicker_local) {
      std::pair<int, int> grid;
      Series cells = localFlicker(planes, h, w, g, st, &grid);
      if (cells.v.size() != cn) throw std::logic_error("부분 깜빡임 칸 수가 맞지 않습니다");
      std::copy(cells.v.begin(), cells.v.end(), cellsOut);
    } else {
      std::fill(cellsOut, cellsOut + cn, 1.0);
    }
    // 곱이 망가졌으면 조용히 검정 장을 만들지 말고 여기서 멈춤
    auto bad = [](double v) { return !(std::isfinite(v) && v > 0); };
    if (std::any_of(gOut, gOut + t, bad) || std::any_of(cellsOut, cellsOut + cn, bad))
      throw std::runtime_error("깜빡임 분석 값이 잘못됐습니다(숫자가 아님). 원본 밝기를 확인하세요");
  });
}

int vn_find_sky(const vn_image* const* frames, int n, int mid, float* out) {
  return guard([&] {
    need(frames, "장 목록");
    need(out, "출력");
    if (mid < 0 || mid >= n || !frames[mid]) throw std::invalid_argument("가운데 장이 없습니다");
    Frames f(n, nullptr);
    for (int j = 0; j < n; ++j) f[j] = frames[j] ? &frames[j]->im : nullptr;
    Plane sky = findSky(f, mid);
    std::copy(sky.v.begin(), sky.v.end(), out);
  });
}

int vn_ground_moves(const vn_image* ref, const vn_image* img, int gap, int* moved) {
  return guard([&] {
    need(ref, "기준 장");
    need(img, "장");
    need(moved, "결과");
    *moved = skyAndGround(ref->im[0], img->im[0], reachFor(gap)).hasGround ? 1 : 0;
  });
}

int vn_sky_map_points(const vn_image* ref, const vn_image* img, int gap, const double* xy, int n, double* out,
                      int* found) {
  return guard([&] {
    need(ref, "기준 장");
    need(img, "장");
    need(xy, "점");
    need(out, "결과");
    need(found, "찾음 표시");
    if (n < 0) throw std::invalid_argument("점 개수가 잘못됐습니다");
    SkyModel m = skyTransform(ref->im[0], img->im[0], reachFor(gap));
    *found = m.kind != SkyModel::None;
    for (int i = 0; i < n; ++i) {
      auto p = *found ? m.apply(xy[2 * i], xy[2 * i + 1]) : std::make_pair(xy[2 * i], xy[2 * i + 1]);
      out[2 * i] = p.first, out[2 * i + 1] = p.second;
    }
  });
}

int vn_sky_split(const vn_image* ref, const vn_image* img, int gap, float* out) {
  return guard([&] {
    need(ref, "기준 장");
    need(img, "장");
    need(out, "결과");
    Plane m = skyMap(ref->im[0], {&img->im[0]}, reachFor(gap));
    std::copy_n(m.v.data(), m.size(), out);
  });
}

vn_preview* vn_preview_new(const char* transfer, const char* matrix, int start, const double* g, int t,
                           const double* cells, int cellsC, const float* sky, int skyH, int skyW, int skyKey) {
  return guardNew<vn_preview>([&] {
    PreviewSetup su;
    su.color = colorOf(transfer, matrix);
    su.start = start;
    fillAnalysis(su, g, t, cells, cellsC, sky, skyH, skyW, skyKey);
    return new vn_preview{std::make_unique<Preview>(std::move(su))};
  });
}

int vn_preview_analysis(vn_preview* p, const double* g, int t, const double* cells, int cellsC, const float* sky,
                        int skyH, int skyW, int skyKey, double driftX, double driftY) {
  return guard([&] {
    need(p, "미리보기");
    PreviewSetup su = p->p->setup();
    fillAnalysis(su, g, t, cells, cellsC, sky, skyH, skyW, skyKey);
    su.skyDrift = {driftX, driftY};
    p->p->setSetup(std::move(su));
  });
}

void vn_preview_free(vn_preview* p) { delete p; }

namespace {
constexpr int PF_BANDS = DN_LEVELS - 1;
constexpr size_t PF_CH = size_t(NP_BINS + 1) + size_t(PF_BANDS) * NP_BINS; // 채널 하나의 수 개수

void profilesOut(const std::vector<NoiseProfile>& ps, double* out) {
  for (int c = 0; c < 3; ++c) {
    const auto& p = ps.at(c);
    if (p.edges.size() != size_t(NP_BINS + 1) || p.sigma.size() != size_t(PF_BANDS))
      throw std::runtime_error("노이즈 기록 크기가 다릅니다");
    double* d = out + c * PF_CH;
    std::copy(p.edges.begin(), p.edges.end(), d);
    for (int b = 0; b < PF_BANDS; ++b) std::copy(p.sigma[b].begin(), p.sigma[b].end(), d + NP_BINS + 1 + b * NP_BINS);
  }
}

std::vector<NoiseProfile> profilesIn(const double* in) {
  std::vector<NoiseProfile> ps(3);
  for (int c = 0; c < 3; ++c) {
    const double* d = in + c * PF_CH;
    ps[c].edges.assign(d, d + NP_BINS + 1);
    for (int i = 0; i < NP_BINS; ++i)
      if (!(ps[c].edges[i + 1] >= ps[c].edges[i]))
        throw std::invalid_argument("노이즈 기록의 밝기 경계가 망가졌습니다");
    for (int b = 0; b < PF_BANDS; ++b) {
      ps[c].sigma.emplace_back(d + NP_BINS + 1 + b * NP_BINS, d + NP_BINS + 1 + (b + 1) * NP_BINS);
      for (double v : ps[c].sigma.back())
        if (!(v >= 0) || !std::isfinite(v)) throw std::invalid_argument("노이즈 기록의 값이 망가졌습니다");
    }
  }
  return ps;
}
} // namespace

void vn_profile_size(int* nb, int* nbins) {
  if (nb) *nb = PF_BANDS;
  if (nbins) *nbins = NP_BINS;
}

int vn_preview_profiles(vn_preview* p, const vn_settings* s, int t, int lo, int hi, const int* boxes, int n,
                        double* autoOut, double* boxOut) {
  return guard([&] {
    need(p, "미리보기");
    need(s, "설정");
    need(autoOut, "자동 기록 자리");
    profilesOut(p->p->autoProfiles(t, lo, hi, s->s), autoOut);
    if (n > 0) {
      need(boxes, "네모");
      need(boxOut, "손 기록 자리");
      std::vector<Rect> rs;
      for (int i = 0; i < n; ++i)
        rs.push_back(Rect{boxes[4 * i], boxes[4 * i + 1], boxes[4 * i + 2], boxes[4 * i + 3]});
      profilesOut(p->p->boxProfiles(t, lo, hi, s->s, rs), boxOut);
    }
  });
}

int vn_preview_noise_spots(vn_preview* p, const vn_settings* s, int t, int lo, int hi, uint8_t* out, int cap, int* h,
                           int* w) {
  return guard([&] {
    need(p, "미리보기");
    need(s, "설정");
    need(h, "h");
    need(w, "w");
    auto v = p->p->noiseSpots(t, lo, hi, s->s, *h, *w);
    if (!out) return;
    if (int(v.size()) > cap) throw std::invalid_argument("노이즈 재는 곳 자리가 작습니다");
    std::copy(v.begin(), v.end(), out);
  });
}

int vn_preview_fix_profiles(vn_preview* p, const double* data) {
  return guard([&] {
    need(p, "미리보기");
    p->p->fixProfiles(data ? profilesIn(data) : std::vector<NoiseProfile>{});
  });
}

int vn_renderer_fix_profiles(vn_renderer* r, const double* data) {
  return guard([&] {
    need(r, "창 처리기");
    need(data, "노이즈 기록");
    r->r->fixProfiles(profilesIn(data));
  });
}

int vn_renderer_hold_sky(vn_renderer* r, const double* v) {
  return guard([&] {
    need(r, "창 처리기");
    need(v, "하늘 움직임");
    int fw = 0;
    FixedSky f = unpackSky(v, fw);
    r->r->holdSky(f, fw);
  });
}

int vn_preview_hold_sky(vn_preview* p, const double* v) {
  return guard([&] {
    need(p, "미리보기");
    PreviewSetup su = p->p->setup();
    su.heldSky = FixedSky();
    su.heldW = 0;
    if (v) su.heldSky = unpackSky(v, su.heldW);
    p->p->setSetup(std::move(su));
  });
}

int vn_measure_sky(const vn_image* const* frames, int n, int mid, const float* sky, double* out, int* found) {
  return guard([&] {
    need(frames, "장 목록");
    need(sky, "하늘 지도");
    need(out, "출력");
    need(found, "찾음 표시");
    if (mid < 0 || mid >= n) throw std::invalid_argument("가운데 장이 없습니다");
    std::vector<const Plane*> ys;
    for (int j = 0; j < n; ++j) {
      need(frames[j], "장");
      ys.push_back(&frames[j]->im[0]);
    }
    const Plane& ref = *ys[mid];
    Plane m(ref.h, ref.w, uninit);
    std::copy_n(sky, m.size(), m.v.data());
    FixedSky f = measureSky(ys, mid, m);
    std::vector<double> v = packSky(f, ref.w, ref.h);
    std::copy(v.begin(), v.end(), out);
    *found = f.off != 0;
  });
}

int vn_preview_add(vn_preview* p, int k, vn_image* im) {
  return guard([&] {
    need(p, "미리보기");
    need(im, "장");
    p->p->add(k, std::move(im->im));
    im->im = Image{};
  });
}

int vn_preview_keep(vn_preview* p, int lo, int hi) {
  return guard([&] {
    need(p, "미리보기");
    p->p->keep(lo, hi);
  });
}

int vn_preview_region(vn_preview* p, const vn_settings* s, int t, int lo, int hi, int x, int y, int w, int h, int down,
                      int original, uint8_t* sdr, float* linear, int* outH, int* outW) {
  return guard([&] {
    need(p, "미리보기");
    need(outH, "out_h");
    need(outW, "out_w");
    if (down < 1) throw std::invalid_argument("down 은 1 이상이어야 합니다");
    Rect r{x, y, w, h};
    Image im;
    if (original) {
      im = p->p->original(t, r);
    } else {
      need(s, "설정");
      im = p->p->region(t, lo, hi, s->s, r);
    }
    const Color& c = p->p->color();
    int oh = 0, ow = 0;
    if (sdr) {
      auto v = previewSdr(im, c, down, oh, ow);
      std::copy(v.begin(), v.end(), sdr);
    }
    if (linear) {
      auto v = previewLinear(im, c, down, oh, ow);
      std::copy(v.begin(), v.end(), linear);
    }
    *outH = h / down;
    *outW = w / down;
  });
}

vn_renderer* vn_renderer_new(const vn_settings* s, const char* transfer, const char* matrix, int start, const double* g,
                             int t, const double* cells, int cellsC, const float* sky, int skyH, int skyW, int skyKey,
                             int stripRows, int holdAligned, int gpuLean, const double* compactScale) {
  return guardNew<vn_renderer>([&] {
    need(s, "설정");
    RenderSetup su;
    copyAnalysis(su, g, t, cells, cellsC, sky, skyH, skyW);
    su.s = s->s;
    validate(su.s);
    su.color = colorOf(transfer, matrix);
    su.start = start;
    if (skyKey >= 0) {
      su.skyFollow = true;
      su.skyKey = skyKey;
    }
    su.stripRows = stripRows;
    su.holdAligned = holdAligned != 0;
    su.gpuLean = gpuLean != 0;
    if (compactScale) su.useCodes(compactScale);
    return new vn_renderer{std::make_unique<Renderer>(std::move(su))};
  });
}

void vn_renderer_free(vn_renderer* r) { delete r; }

int vn_renderer_add_codes(vn_renderer* r, int k, const uint16_t* codes, int h, int w, const double codeScale[4],
                          const char* matrix, int down, uint8_t* preview) {
  return guard([&] {
    need(r, "창 처리기");
    need(matrix, "색 행렬");
    if (down < 0) throw std::invalid_argument("미리보기 줄임은 0 이상이어야 합니다");
    Image im = fromCodes(codes, h, w, codeScale);
    if (down > 0) { // 0 = 원본 미리보기 안 만듦(완성 작업)
      need(preview, "미리보기");
      int ph, pw;
      auto pv = sdrPreview(im, parseMatrix(matrix), down, 1.0, ph, pw);
      std::copy(pv.begin(), pv.end(), preview);
    }
    r->r->add(k, im);
  });
}

int vn_renderer_submit(vn_renderer* r, int t, int lo, int hi, const vn_outspec* out, vn_output** done) {
  return guard([&] {
    need(r, "창 처리기");
    need(done, "결과 자리");
    *done = nullptr;
    Renderer::OutSpec spec;
    if (out) spec = specOf(*out);
    auto got = r->r->submit(t, lo, hi, out ? &spec : nullptr);
    *done = wrap(got);
  });
}

int vn_renderer_flush(vn_renderer* r, vn_output** done) {
  return guard([&] {
    need(r, "창 처리기");
    need(done, "결과 자리");
    *done = nullptr;
    auto got = r->r->flush();
    *done = wrap(got);
  });
}

int vn_output_frame(const vn_output* o) { return o ? o->frame : -1; }

int vn_output_encode(vn_output* o, int bits, double dither, uint64_t seed, const char* matrix, int down) {
  return guard([&] {
    need(o, "결과");
    need(matrix, "색 행렬");
    if (o->out.encoded) throw std::invalid_argument("이미 저장 코드값으로 만든 결과입니다");
    o->out.enc = encodeFrame(o->out.img, bits, dither, seed, parseMatrix(matrix), down);
    o->out.img = Image{};
    o->out.encoded = true;
  });
}

const uint16_t* vn_output_codes(const vn_output* o, int* h, int* w) {
  if (!o || !o->out.encoded) return nullptr;
  if (h) *h = o->out.enc.h;
  if (w) *w = o->out.enc.w;
  return o->out.enc.codes.data();
}

const uint8_t* vn_output_preview(const vn_output* o, int* ph, int* pw) {
  if (!o || !o->out.encoded) return nullptr;
  if (ph) *ph = o->out.enc.ph;
  if (pw) *pw = o->out.enc.pw;
  return o->out.enc.prev.data();
}

void vn_output_free(vn_output* o) { delete o; }

} // extern "C"
