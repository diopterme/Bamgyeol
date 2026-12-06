// 단계별 시간 재기: VN_PROF=1 이면 끝날 때 단계마다 합·횟수를 stderr 로(속도 연구용, 결과에는 영향 없음).
#pragma once
#include <chrono>

namespace vn {

bool profOn();
void profAdd(const char* name, double sec);
void profCountThreads(int n); // parallelFor 가 띄운 스레드 수

class ProfScope {
 public:
  explicit ProfScope(const char* name) : name_(name), on_(profOn()) {
    if (on_) t0_ = std::chrono::steady_clock::now();
  }
  ~ProfScope() {
    if (on_) profAdd(name_, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0_).count());
  }

 private:
  const char* name_;
  bool on_;
  std::chrono::steady_clock::time_point t0_;
};

} // namespace vn

#define VN_PROF_CAT2(a, b) a##b
#define VN_PROF_CAT(a, b) VN_PROF_CAT2(a, b)
#define VN_PROF(name) ::vn::ProfScope VN_PROF_CAT(vnProf_, __LINE__)(name)
