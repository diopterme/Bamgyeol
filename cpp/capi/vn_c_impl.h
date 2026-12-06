// vn_c.cpp·vn_photo.cpp 가 같이 쓰는 핸들 모양과 오류 처리(밖으로는 안 보임).
#pragma once
#include <memory>
#include <stdexcept>
#include <string>

#include "gpu/gpu.h"
#include "lang.h"
#include "preview.h"
#include "vn_c.h"
#include "render.h"
#include "settings.h"

struct vn_settings {
  vn::Settings s;
};
struct vn_image {
  vn::Image im;
};
struct vn_renderer {
  std::unique_ptr<vn::Renderer> r;
};
struct vn_preview {
  std::unique_ptr<vn::Preview> p;
};
struct vn_output {
  int frame = 0;
  vn::Renderer::Output out;
};

namespace vn::capi {

inline thread_local std::string lastError;
inline thread_local int lastCode = 0; // 이 스레드의 마지막 실패 번호(VN_ERR_*)

// 예외를 오류 문장으로: 0 = 성공, VN_ERR_FAILED·VN_ERR_GPU_OOM = 실패
template <class F>
int guard(F f) {
  try {
    f();
    return 0;
  } catch (const gpu::OutOfMemory& e) {
    lastError = e.what();
    lastCode = VN_ERR_GPU_OOM;
  } catch (const std::exception& e) {
    lastError = e.what();
    lastCode = VN_ERR_FAILED;
  } catch (...) {
    lastError = vn::tr("알 수 없는 오류", "Unknown error");
    lastCode = VN_ERR_FAILED;
  }
  return lastCode;
}

template <class T, class F>
T* guardNew(F f) {
  T* out = nullptr;
  guard([&] { out = f(); });
  return out;
}

inline void need(const void* p, const char* what) {
  if (!p) throw std::invalid_argument(std::string(what) + vn::tr(" 이(가) 비었습니다", " is empty"));
}

} // namespace vn::capi
