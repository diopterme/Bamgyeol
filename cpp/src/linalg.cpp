#include "linalg.h"

#include <cmath>

namespace vn {

std::vector<double> lstsq(std::vector<double> a, std::vector<double> b, int m, int n) {
  if (m < n) return {};
  auto A = [&](int i, int j) -> double& { return a[size_t(i) * n + j]; };
  double scale = 0;
  for (double v : a) scale = std::max(scale, std::fabs(v));
  for (int k = 0; k < n; ++k) {
    double norm = 0;
    for (int i = k; i < m; ++i) norm += A(i, k) * A(i, k);
    norm = std::sqrt(norm);
    if (norm <= 1e-12 * std::max(scale, 1.0)) return {};
    double alpha = A(k, k) > 0 ? -norm : norm;
    A(k, k) -= alpha; // v = x - alpha·e1 (A(k..m, k) 에 보관)
    double vv = 0;
    for (int i = k; i < m; ++i) vv += A(i, k) * A(i, k);
    for (int j = k + 1; j < n; ++j) {
      double d = 0;
      for (int i = k; i < m; ++i) d += A(i, k) * A(i, j);
      double f = 2 * d / vv;
      for (int i = k; i < m; ++i) A(i, j) -= f * A(i, k);
    }
    double d = 0;
    for (int i = k; i < m; ++i) d += A(i, k) * b[i];
    double f = 2 * d / vv;
    for (int i = k; i < m; ++i) b[i] -= f * A(i, k);
    A(k, k) = alpha; // R 대각
  }
  std::vector<double> x(n);
  for (int k = n - 1; k >= 0; --k) {
    double s = b[k];
    for (int j = k + 1; j < n; ++j) s -= A(k, j) * x[j];
    x[k] = s / A(k, k);
  }
  return x;
}

} // namespace vn
