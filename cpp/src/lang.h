// 사용자에게 보일 오류 글의 언어. Rust 쪽(rust/src/lang.rs)이 정해 VN_LANG(ko/en)에 적어 둠, 없으면(파이썬 lab) 한국어.
#pragma once
#include <cstdlib>
#include <cstring>

namespace vn {
inline bool langKo() {
  static const bool ko = [] {
    const char* v = std::getenv("VN_LANG");
    return !v || std::strcmp(v, "en") != 0;
  }();
  return ko;
}
// tr("멈췄습니다", "Stopped")
inline const char* tr(const char* ko, const char* en) { return langKo() ? ko : en; }
} // namespace vn
