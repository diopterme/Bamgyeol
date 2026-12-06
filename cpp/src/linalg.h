#pragma once
#include <vector>

namespace vn {

// 최소제곱 A x ≈ b (A: m×n 행 우선, m ≥ n). Householder QR. 계수 부족이면 빈 벡터.
std::vector<double> lstsq(std::vector<double> a, std::vector<double> b, int m, int n);

} // namespace vn
