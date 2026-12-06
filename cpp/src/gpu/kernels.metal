// GPU 판 계산(Metal). CPU 판(filters.cpp·stack_*.cpp)과 같은 식, 단 float 만(Metal 에 double 없음) → 값이 아주 조금
// 다름. 이 파일 = 앞머리(공용 함수). 셰이더 소스 = gpu_consts.h + gpu_params.h + kernels.metal +
// kernels_*.metal(CMakeLists 차례).
#include <metal_stdlib>
using namespace metal;

// filters.cpp edgeIndex(Edge::Reflect): d c b a|a b c d
static inline int reflectIdx(int i, int n) {
  if (i >= 0 && i < n) return i;
  if (n == 1) return 0;
  int p = 2 * n, m = i % p;
  if (m < 0) m += p;
  return m < n ? m : p - 1 - m;
}

// np.interp(x, xp, fp): 밖은 끝값, 같은 경계가 여럿이면 마지막 칸
static inline float interp(float x, constant float* xp, constant float* fp, int n) {
  if (x < xp[0] || n == 1) return fp[0];
  if (x >= xp[n - 1]) return fp[n - 1];
  int j = 0;
  while (xp[j + 1] <= x) ++j;
  return fp[j] + (fp[j + 1] - fp[j]) / (xp[j + 1] - xp[j]) * (x - xp[j]);
}
