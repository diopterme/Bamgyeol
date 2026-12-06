#pragma once
#include <algorithm>
#include <functional>

#include "prof.h"

namespace vn {

int threadCount();
void setThreadCount(int n);
// 띄워 둔 일꾼으로 job(0..t−1) 을 나눠 돌림(부르는 스레드도 하나 맡음). 일꾼 안에서 또 부르면 그 자리에서 차례로.
void runChunks(int t, const std::function<void(int)>& job);
// 이 스레드의 parallelFor 를 일꾼 없이 차례로(뒤 스레드의 저장·미리보기가 본 계산의 일꾼을 빼앗지 않게).
void setSerialHere(bool on);

// [0, n) 를 스레드 수만큼 연속 구간으로 나눠 f(begin, end) 실행.
template <class F>
void parallelFor(int n, F f) {
  int workers = std::min(threadCount(), n);
  if (workers <= 1) {
    if (n > 0) f(0, n);
    return;
  }
  int t = workers; // 더 잘게 나누기(일꾼당 여러 조각)는 오히려 느림(메모리 대역폭에 묶임)
  profCountThreads(t);
  runChunks(t, [&](int i) { f(int(long(n) * i / t), int(long(n) * (i + 1) / t)); });
}

// 픽셀 반복문용: [0, n) 을 스레드 수만큼 나눠 f(i) — 작은 배열은 그냥 한 스레드.
template <class F>
void parallelEach(size_t n, F f) {
  const size_t chunk = 1 << 16;
  if (n < 2 * chunk || threadCount() <= 1) {
    for (size_t i = 0; i < n; ++i) f(i);
    return;
  }
  int blocks = int((n + chunk - 1) / chunk);
  parallelFor(blocks, [&](int a, int b) {
    size_t e = std::min(n, size_t(b) * chunk);
    for (size_t i = size_t(a) * chunk; i < e; ++i) f(i);
  });
}

} // namespace vn
