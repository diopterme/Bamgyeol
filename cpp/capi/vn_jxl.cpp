// JXL 저장을 앱 안에서(libjxl): cjxl 프로세스 + PFM 파이프 대신. cjxl `-d D -e E --override_bitdepth=B -x color_space=…
// --intensity_target=P` 와 같은 값을 넣어 같은 파일이 나옴. cjxl 프로세스는 그림을 한 벌 더 들어 큰 장에서 메모리가
// 모자라 통째 계산을 못 하게 됨. libjxl 이 없으면(빌드 때 못 찾음) vn_jxl_available() = 0 → Rust 가 cjxl 로.
#include "vn_c.h"
#include "lang.h"
#include "vn_c_impl.h"

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX // CMake 가 MSVC 에 이미 정의
#define NOMINMAX
#endif
#include <windows.h>
#endif
#ifdef VN_HAS_JXL
#include <jxl/encode_cxx.h>
#include <jxl/thread_parallel_runner_cxx.h>
#endif

namespace {

#ifdef VN_HAS_JXL
// 윈도우: 경로는 UTF-8(한글 폴더) → 넓은 글자로, N = 자식 프로세스가 물려받지 않음(같은 때 뜬 djxl 이 쥐고 있으면
// exiftool 이 못 엶)
#ifdef _WIN32
std::wstring widePath(const char* path) {
  int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, nullptr, 0);
  if (n <= 0) return {};
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, w.data(), n);
  return w;
}
#endif

FILE* openOut(const char* path) {
#ifdef _WIN32
  std::wstring w = widePath(path);
  return w.empty() ? nullptr : _wfopen(w.c_str(), L"wbN");
#else
  return std::fopen(path, "wb");
#endif
}

void removeOut(const char* path) {
#ifdef _WIN32
  std::wstring w = widePath(path);
  if (!w.empty()) _wremove(w.c_str());
#else
  std::remove(path);
#endif
}

// 쓰다 실패하면 반쯤 쓴 파일을 지움(이어 하기가 "파일 있음 = 끝남"으로 보지 않게)
struct OutFile {
  FILE* f;
  const char* path;
  bool ok = false;
  ~OutFile() {
    if (ok) return;
    std::fclose(f);
    removeOut(path);
  }
};

// cjxl -x color_space 글(photo.rs jxl_space)과 같은 뜻
JxlColorEncoding colorOf(const std::string& p, const std::string& t) {
  JxlColorEncoding ce{};
  ce.color_space = JXL_COLOR_SPACE_RGB;
  ce.white_point = JXL_WHITE_POINT_D65;
  ce.rendering_intent = JXL_RENDERING_INTENT_RELATIVE;
  if (p == "bt2020")
    ce.primaries = JXL_PRIMARIES_2100;
  else if (p == "p3")
    ce.primaries = JXL_PRIMARIES_P3;
  else if (p == "bt709")
    ce.primaries = JXL_PRIMARIES_SRGB;
  else
    throw std::invalid_argument(vn::tr("JXL 색 상자 없음: ", "Unknown JXL color primaries: ") + p);
  if (t == "pq")
    ce.transfer_function = JXL_TRANSFER_FUNCTION_PQ;
  else if (t == "hlg")
    ce.transfer_function = JXL_TRANSFER_FUNCTION_HLG;
  else if (t == "sdr")
    ce.transfer_function = p == "bt2020" ? JXL_TRANSFER_FUNCTION_709 : JXL_TRANSFER_FUNCTION_SRGB;
  else
    throw std::invalid_argument(vn::tr("JXL 밝기 방식 없음: ", "Unknown JXL transfer function: ") + t);
  if (p == "bt709" && t != "sdr")
    throw std::invalid_argument(vn::tr("JXL 색 공간 없음: ", "Unsupported JXL color space: ") + p + "/" + t);
  return ce;
}

void check(JxlEncoderStatus s, const char* what) {
  if (s != JXL_ENC_SUCCESS)
    throw std::runtime_error(std::string(vn::tr("JXL 저장 실패(", "JXL save failed (")) + what + ")");
}

void save(const char* path, const float* rgb, int h, int w, int bits, int effort, double distance, double peak,
          const std::string& prim, const std::string& tr) {
  auto enc = JxlEncoderMake(nullptr);
  auto runner = JxlThreadParallelRunnerMake(nullptr, JxlThreadParallelRunnerDefaultNumWorkerThreads());
  check(JxlEncoderSetParallelRunner(enc.get(), JxlThreadParallelRunner, runner.get()), vn::tr("일꾼", "workers"));
  JxlBasicInfo bi;
  JxlEncoderInitBasicInfo(&bi);
  bi.xsize = uint32_t(w);
  bi.ysize = uint32_t(h);
  bi.bits_per_sample = uint32_t(bits); // cjxl --override_bitdepth
  bi.exponent_bits_per_sample = 0;
  bi.num_color_channels = 3;
  bi.uses_original_profile = distance == 0 ? JXL_TRUE : JXL_FALSE;
  if (peak > 0) bi.intensity_target = float(peak);
  check(JxlEncoderSetBasicInfo(enc.get(), &bi), vn::tr("기본 정보", "basic info"));
  JxlColorEncoding ce = colorOf(prim, tr);
  check(JxlEncoderSetColorEncoding(enc.get(), &ce), vn::tr("색", "color"));
  JxlEncoderFrameSettings* fs = JxlEncoderFrameSettingsCreate(enc.get(), nullptr);
  if (distance == 0) check(JxlEncoderSetFrameLossless(fs, JXL_TRUE), vn::tr("손실 없음", "lossless"));
  check(JxlEncoderSetFrameDistance(fs, float(distance)), vn::tr("화질 거리", "distance"));
  check(JxlEncoderFrameSettingsSetOption(fs, JXL_ENC_FRAME_SETTING_EFFORT, effort), vn::tr("꼼꼼함", "effort"));
  JxlBitDepth bd{JXL_BIT_DEPTH_FROM_PIXEL_FORMAT, 0, 0};
  check(JxlEncoderSetFrameBitDepth(fs, &bd), vn::tr("비트", "bit depth"));
  JxlPixelFormat pf{3, JXL_TYPE_FLOAT, JXL_LITTLE_ENDIAN, 0};
  check(JxlEncoderAddImageFrame(fs, &pf, rgb, size_t(h) * w * 3 * sizeof(float)), vn::tr("장 넣기", "add frame"));
  JxlEncoderCloseInput(enc.get());
  OutFile out{openOut(path), path};
  if (!out.f) {
    out.ok = true; // 못 만들었으니 지울 것도 없음
    throw std::runtime_error(std::string(vn::tr("파일을 못 만듦: ", "Could not create file: ")) + path);
  }
  std::vector<uint8_t> buf(1 << 22);
  for (;;) {
    uint8_t* next = buf.data();
    size_t avail = buf.size();
    JxlEncoderStatus st = JxlEncoderProcessOutput(enc.get(), &next, &avail);
    size_t got = size_t(next - buf.data());
    if (got && std::fwrite(buf.data(), 1, got, out.f) != got)
      throw std::runtime_error(std::string(vn::tr("파일 쓰기 실패: ", "File write failed: ")) + path);
    if (st == JXL_ENC_NEED_MORE_OUTPUT) continue;
    if (st != JXL_ENC_SUCCESS) throw std::runtime_error(vn::tr("JXL 저장 실패(압축)", "JXL save failed (encode)"));
    break;
  }
  out.ok = true;
  if (std::fclose(out.f) != 0) {
    removeOut(path);
    throw std::runtime_error(std::string(vn::tr("파일 닫기 실패: ", "File close failed: ")) + path);
  }
}
#endif

} // namespace

extern "C" {

int vn_jxl_available(void) {
#ifdef VN_HAS_JXL
  return 1;
#else
  return 0;
#endif
}

int vn_jxl_save(const char* path, const float* rgb, int h, int w, int bits, int effort, double distance, double peak,
                const char* primaries, const char* transfer) {
  return vn::capi::guard([&] {
    if (!path || !rgb || !primaries || !transfer || h <= 0 || w <= 0)
      throw std::invalid_argument(vn::tr("JXL 저장: 빈 값", "JXL save: empty value"));
#ifdef VN_HAS_JXL
    save(path, rgb, h, w, bits, effort, distance, peak, primaries, transfer);
#else
    throw std::runtime_error(vn::tr("이 판엔 앱 안 JXL 저장이 없습니다", "This build has no built-in JXL saving"));
#endif
  });
}

} // extern "C"
