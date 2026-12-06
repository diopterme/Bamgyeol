// scipy.ndimage 필터와 같은 의미(경계 규칙·창 위치·계산 정밀도). 계산은 double, 저장은 입력 형.
#pragma once
#include <vector>

#include "plane.h"

namespace vn {

enum class Edge { Reflect, Mirror, Nearest }; // reflect = d c b a|a b c d, mirror = d c b|a b c d

int edgeIndex(int i, int n, Edge e);

// 홀수 길이 가중치(가운데 기준) 상관. axis 0 = 세로, 1 = 가로.
template <class T>
Grid<T> correlate1d(const Grid<T>& x, const std::vector<double>& k, int axis, Edge e = Edge::Reflect);
template <class T>
Grid<T> blur5(const Grid<T>& x); // 피라미드 [1 4 6 4 1]/16 두 방향
template <class T>
Grid<T> gaussian(const Grid<T>& x, double sigma, Edge e = Edge::Reflect);
template <class T>
Grid<T> uniform1d(const Grid<T>& x, int n, int axis, Edge e = Edge::Reflect);
template <class T>
Grid<T> uniform(const Grid<T>& x, int n, Edge e = Edge::Reflect);
template <class T>
Grid<T> maximum3(const Grid<T>& x);
// n칸 선 평균: (y + j·dy, x + j·dx), j = -n/2..n/2 (ndimage.convolve 선 모양 창, reflect)
template <class T>
Grid<T> lineMean(const Grid<T>& x, int n, int dy, int dx);

std::vector<double> gaussianKernel(double sigma);

} // namespace vn
