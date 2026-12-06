// numpy 통계와 같은 의미: percentile(선형 보간), median(짝수 = 가운데 둘 평균), interp(밖은 끝값).
#pragma once
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace vn {

// 가운데 절대 편차(MAD) → 정규 분포 σ. double 식에 쓰는 판 — float 판(noise_profile.h MAD_TO_SIGMA)을 넓혀 쓰면
// 1.48259997… 이 돼 값이 달라짐
constexpr double MAD_TO_SIGMA_D = 1.4826;

// v 는 순서가 바뀜(nth_element). q 는 0~100.
double percentileInPlace(std::vector<double>& v, double q);
double percentile(std::vector<double> v, double q);
double percentileSorted(const std::vector<double>& sorted, double q); // 이미 오름차순
// 여러 분위수를 정렬 없이(필요한 순위만 골라 냄). v 순서 바뀜. 값은 percentile 과 같음.
std::vector<double> percentiles(std::vector<float>& v, const std::vector<double>& qs);
double medianInPlace(std::vector<double>& v);
float medianInPlace(std::vector<float>& v); // float 끼리 평균(numpy float32 median 과 같게)
// 작은 n(≤ 32) 가운데 값: 삽입 정렬, 짝수면 float 평균. v 순서 바뀜.
inline float medianSmall(float* v, int n) {
  for (int i = 1; i < n; ++i) {
    float x = v[i];
    int j = i - 1;
    for (; j >= 0 && v[j] > x; --j) v[j + 1] = v[j];
    v[j + 1] = x;
  }
  return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0f;
}
// 아무 n 가운데 값: 작으면 medianSmall(v 순서 바뀜), 크면 사본으로 medianInPlace
inline float medianAny(float* v, int n) {
  if (n <= 32) return medianSmall(v, n);
  std::vector<float> t(v, v + n);
  return medianInPlace(t);
}
// 이웃한 두 순위 값 a ≤ b 사이 분위수 보간(numpy percentile 'linear' 과 같은 식, t = 소수 부분)
inline double lerpPercentile(double a, double b, double t) {
  double d = b - a;
  return t >= 0.5 ? b - d * (1.0 - t) : a + d * t;
}
// Batcher 홀짝 병합 정렬망(n = 2의 거듭제곱 칸)의 비교 교환 짝, 차례대로
std::vector<std::pair<int, int>> batcherPairs(int n);
// 다섯 값의 가운데(NaN 없을 때 medianSmall(v, 5) 와 같은 값): (a,b)(c,d) 짝 정리 후 셋의 가운데
inline float median5(float a, float b, float c, float d, float e) {
  float f = std::max(std::min(a, b), std::min(c, d)), g = std::min(std::max(a, b), std::max(c, d));
  float lo = std::min(f, g), hi = std::max(f, g);
  return std::max(lo, std::min(e, hi));
}
double interp(double x, const std::vector<double>& xp, const std::vector<double>& fp);
std::vector<double> centers(const std::vector<double>& edges);

// np.interp 를 같은 점들에 여러 번: 기울기 미리 계산 + 칸 찾기 표(정확히 같은 값).
class FastInterp {
 public:
  FastInterp(std::vector<double> xp, std::vector<double> fp);
  // 픽셀마다 부르므로 헤더에 둠(펼쳐 넣기)
  double operator()(double x) const {
    size_t n = xp_.size();
    if (std::isnan(x)) return x;
    if (x < xp_[0] || n == 1) return fp_[0];
    if (x >= xp_[n - 1]) return fp_[n - 1];
    int b = int((x - lo_) * scale_);
    int j = bucket_[std::min(std::max(b, 0), int(bucket_.size()) - 1)];
    while (j > 0 && xp_[j] > x) --j; // 표 경계 반올림 보정
    while (xp_[j + 1] <= x) ++j;     // 같은 경계가 여럿이면 마지막(upper_bound − 1)
    double r = slope_[j] * (x - xp_[j]) + fp_[j];
    if (std::isnan(r)) {
      r = slope_[j] * (x - xp_[j + 1]) + fp_[j + 1];
      if (std::isnan(r) && fp_[j] == fp_[j + 1]) r = fp_[j];
    }
    return r;
  }

 private:
  std::vector<double> xp_, fp_, slope_;
  std::vector<int> bucket_; // 칸 시작 j
  double lo_ = 0, scale_ = 0;
};

// 64개 값의 가운데 값과 |값 − 가운데| 의 가운데 값(float, numpy 와 같은 값)을 칸 여러 개 한꺼번에:
// lanes[k][i] = 칸 i 의 k 번째 값(64줄 × n). lanes 는 정렬된 채로 남음.
void median64Lanes(std::vector<std::vector<float>>& lanes, int n, float* med, float* mad);
// np.digitize(x, edges) - 1 : edges[i] <= x < edges[i+1] 인 i (밖이면 -1 또는 edges.size()-1)
int binIndex(double x, const std::vector<double>& edges);
std::vector<double> linspace(double a, double b, int n);
// NaN 칸을 번호 축 선형 보간으로 채움, 전부 NaN 이면 0.
std::vector<double> fillGaps(std::vector<double> v);

} // namespace vn
