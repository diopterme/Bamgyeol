#include "prof.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>

namespace vn {

namespace {
struct Store {
  std::mutex m;
  std::map<std::string, std::pair<double, long>> t;
  std::atomic<long> threads{0}, calls{0};
  ~Store() {
    if (t.empty() && !calls) return;
    std::fprintf(stderr, "[vn_prof] 단계 합(초) 횟수\n");
    for (auto& [k, v] : t) std::fprintf(stderr, "[vn_prof] %-28s %9.3f %7ld\n", k.c_str(), v.first, v.second);
    std::fprintf(stderr, "[vn_prof] parallelFor 호출 %ld, 띄운 스레드 %ld\n", calls.load(), threads.load());
  }
};
Store& store() {
  static Store s;
  return s;
}
} // namespace

bool profOn() {
  static const bool on = std::getenv("VN_PROF") != nullptr;
  return on;
}

void profAdd(const char* name, double sec) {
  auto& s = store();
  std::lock_guard<std::mutex> g(s.m);
  auto& v = s.t[name];
  v.first += sec;
  ++v.second;
}

void profCountThreads(int n) {
  if (!profOn()) return;
  store().calls++;
  store().threads += n;
}

} // namespace vn
