#include "parallel.h"

#include <atomic>
#include <condition_variable>
#include <exception>
#include <memory>
#include <utility>
#include <mutex>
#include <thread>
#include <vector>

namespace vn {

static std::atomic<int> gThreads{1};

int threadCount() { return gThreads.load(); }
void setThreadCount(int n) { gThreads = n < 1 ? int(std::max(1u, std::thread::hardware_concurrency())) : n; }

namespace {

thread_local bool tInJob = false;
thread_local bool tSerial = false;

// 부를 때마다 스레드를 새로 띄우던 것(4K 장당 약 4,500개)을 대신함. 일꾼 수는 부를 때 필요한 만큼 늘림.
class Pool {
 public:
  ~Pool() {
    {
      std::lock_guard<std::mutex> g(m_);
      stop_ = true;
    }
    cv_.notify_all();
    for (auto& th : workers_) th.join();
  }

  void run(int t, const std::function<void(int)>& job) {
    std::lock_guard<std::mutex> one(dispatch_); // 바깥 스레드 둘이 동시에 부르면 차례로
    grow(std::min(t, threadCount()) - 1);
    {
      std::lock_guard<std::mutex> g(m_);
      job_ = &job;
      total_ = t;
      next_ = 1; // 0번은 부른 스레드가
      left_ = t;
      ++gen_;
    }
    cv_.notify_all();
    work(0);
    std::unique_lock<std::mutex> g(m_);
    doneCv_.wait(g, [&] { return left_ == 0; });
    job_ = nullptr;
    // 일꾼에서 난 예외(메모리 못 잡음 등)는 부른 쪽에서 다시 던짐 — 일꾼 스레드에서 새면 프로세스가 문구 없이 죽음
    if (err_) std::rethrow_exception(std::exchange(err_, nullptr));
  }

 private:
  void grow(int n) {
    while (int(workers_.size()) < n) workers_.emplace_back([this] { loop(); });
  }

  void work(int i) {
    tInJob = true;
    std::exception_ptr e;
    try {
      (*job_)(i);
    } catch (...) {
      e = std::current_exception();
    }
    tInJob = false; // 예외가 나도 되돌림(남으면 이 스레드는 그 뒤 늘 한 스레드로만 돎)
    std::lock_guard<std::mutex> g(m_);
    if (e && !err_) err_ = e;
    if (--left_ == 0) doneCv_.notify_one();
  }

  void loop() {
    long seen = 0;
    std::unique_lock<std::mutex> g(m_);
    for (;;) {
      cv_.wait(g, [&] { return stop_ || (gen_ != seen && next_ < total_); });
      if (stop_) return;
      int i = next_++;
      if (next_ >= total_) seen = gen_;
      g.unlock();
      work(i);
      g.lock();
    }
  }

  std::mutex dispatch_, m_;
  std::condition_variable cv_, doneCv_;
  std::vector<std::thread> workers_;
  const std::function<void(int)>* job_ = nullptr;
  int total_ = 0, next_ = 0, left_ = 0;
  long gen_ = 0;
  bool stop_ = false;
  std::exception_ptr err_;
};

Pool& pool() {
  static Pool p;
  return p;
}

} // namespace

void runChunks(int t, const std::function<void(int)>& job) {
  if (tInJob || tSerial || t <= 1) {
    for (int i = 0; i < t; ++i) job(i);
    return;
  }
  pool().run(t, job);
}

void setSerialHere(bool on) { tSerial = on; }

} // namespace vn
