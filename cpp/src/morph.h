// 이진 형태학·고리 필터 (scipy.ndimage 와 같은 의미: 밖은 False, 십자 = 연결도 1).
#pragma once
#include <vector>

#include "plane.h"

namespace vn {

Mask dilateCross(const Mask& m, int iterations = 1);
Mask erodeBox(const Mask& m, int n); // n×n, 밖은 False
Mask dilateBox(const Mask& m, int n);
std::vector<int> label4(const Mask& m); // 0 = 바탕, 1.. = 덩어리(4-연결)
std::vector<int> label8(const Mask& m); // 8-연결(대각선도 이음)
bool any(const Mask& m);
// 3×3 에서 가운데 뺀 8 이웃(reflect): 가운데 값 = 정렬 [4](scipy median_filter 짝수 개 규칙), 최댓값
Plane ringMedian(const Plane& p);
Plane ringMaximum(const Plane& p);

} // namespace vn
