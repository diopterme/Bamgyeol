// GPU 없는 판(Metal·CUDA 둘 다 아닌 빌드): 늘 CPU 판을 씀.
#include "gpu.h"
#include "lang.h"

#include <stdexcept>

namespace vn::gpu {

bool available() { return false; }
bool enabled() { return false; }
double deviceMemoryGb() { return 0; }
void setEnabled(bool) {}

std::vector<Plane> detailEnergy(const Image&, const std::vector<const Image*>&) {
  throw std::logic_error(vn::tr("GPU 없음", "No GPU"));
}

void patchDiffs(const Image&, const std::vector<const Image*>&, size_t, std::vector<Plane>&, std::array<Plane, 2>&) {
  throw std::logic_error(vn::tr("GPU 없음", "No GPU"));
}

Image applyGain(const Image&, const Color&, double, const std::vector<double>*, int, int, int, int) {
  throw std::logic_error(vn::tr("GPU 없음", "No GPU"));
}

bool denoiseSupported(const DenoiseKnobs&) { return false; }
Image denoiseYcc(const Image&, const std::vector<NoiseProfile>&, const DenoiseKnobs&) {
  throw std::logic_error(vn::tr("GPU 없음", "No GPU"));
}

Image alignRows(const Image&, int, int, const SkyModel&, const Plane&, const std::pair<double, double>*, int, int,
                const PlaneD*, int, const Plane*, bool) {
  throw std::logic_error(vn::tr("GPU 없음", "No GPU"));
}

bool worthIt(size_t) { return false; }
bool noiseCells(const Plane&, const std::vector<const Plane*>&, int, int, size_t, std::vector<float>&) { return false; }
bool evenPred(const Plane&, const Plane&, const PlaneD&, Plane&) { return false; }
bool evenFinish(const Plane&, const Plane&, const std::vector<double>&, const std::vector<double>&, float, float, float,
                Plane&) {
  return false;
}
bool darkDip(const Image&, const std::vector<const Image*>&, const Image&, float, float, float, Plane&, Mask&) {
  return false;
}
std::vector<float> rankSelect(const std::vector<const Plane*>&, const SampleSpec&, const std::vector<uint8_t>&,
                              const std::vector<std::pair<int, size_t>>&, int, const std::vector<float>&) {
  throw std::logic_error(vn::tr("GPU 없음", "No GPU"));
}
bool encodeFrame(const Image&, int, double, uint64_t, Matrix, int, std::vector<uint16_t>&, std::vector<uint8_t>&, int&,
                 int&) {
  return false; // CPU 판이 함
}
bool encodeSupported() { return false; }
Plane backgroundGuide(const Image&, const std::vector<const Image*>&) {
  throw std::logic_error(vn::tr("GPU 없음", "No GPU"));
}
Image noiseSigma(const Plane&, const Plane&, const std::array<Plane, 2>&, const Plane&, const std::vector<float>&,
                 const std::vector<float>&, const std::vector<float>&, const std::vector<float>&, float, float) {
  throw std::logic_error(vn::tr("GPU 없음", "No GPU"));
}
bool rankSelectSupported() { return false; }
void keep(const Plane&) {}
void keep(const Image&) {}
void forget(const Image&) {}
DeviceOnly::DeviceOnly() : prev_(false) {}
DeviceOnly::~DeviceOnly() {}
void toHost(const Plane&) {}
void toHost(const Image&) {}
bool separable(const Plane&, const std::vector<double>&, int, Plane&) { return false; }
std::vector<Plane> buildPyramid(const Plane&, int) { throw std::logic_error(vn::tr("GPU 없음", "No GPU")); }
std::vector<Plane> gaussianLevels(const Plane&, int) { throw std::logic_error(vn::tr("GPU 없음", "No GPU")); }
void blockStats(const Plane&, const Plane&, std::vector<float>&, std::vector<double>&) {
  throw std::logic_error(vn::tr("GPU 없음", "No GPU"));
}

std::vector<std::vector<BandStats>> profileStats(const std::vector<const Plane*>&, const Plane&, int) {
  throw std::logic_error(vn::tr("GPU 없음", "No GPU"));
}

StarPrep starPrep(const Plane&, double) { throw std::logic_error(vn::tr("GPU 없음", "No GPU")); }
std::vector<unsigned char> starCandidates(const StarPrep&, const std::vector<float>&, const std::vector<float>&,
                                          double) {
  throw std::logic_error(vn::tr("GPU 없음", "No GPU"));
}

void similarAccumulate(const Image&, const std::vector<const Image*>&, const Image&, const Plane&,
                       const std::vector<Plane>&, const std::vector<DetailTable>&, double, double, double,
                       const std::vector<double>*, Image&, Plane&, Plane*) {
  throw std::logic_error(vn::tr("GPU 없음", "No GPU"));
}

bool boostStars(const Image&, const Color&, double, const Plane*, Image&) { return false; }
bool rejectPixels(const std::vector<const Image*>&, const std::vector<const Image*>*, const Image&, double, int,
                  const std::vector<double>&, const Plane&, const Plane*, const Plane*, Image&, Image*) {
  return false;
}
bool echoWhole(const Image&, const std::vector<const Image*>&, const std::vector<float>&, Image&) { return false; }
bool flowWarpRows(const Image&, int, int, const BlockFlow&, int, int, Image&, const PlaneD*, int) { return false; }
bool blockSearch(const Plane&, const Plane&, const std::vector<int>&, float, std::vector<int>&, std::vector<int>&,
                 std::vector<float>&) {
  return false;
}

} // namespace vn::gpu
