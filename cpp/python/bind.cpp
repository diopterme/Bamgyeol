// vncore: lab 파이썬 함수와 같은 이름·인자·반환 모양. 묶음별 등록은 bind_<묶음>.cpp.
#include "bind_common.h"

using namespace vn;

PYBIND11_MODULE(vncore, m) {
  m.def("set_threads", &setThreadCount, py::arg("n"));
  m.def("set_serial_here", &setSerialHere, py::arg("on"));
  m.def("gpu_encode_supported", &gpu::encodeSupported);
  m.def("threads", &threadCount);
  m.def("gpu_available", &gpu::available);
  m.def("gpu_enabled", &gpu::enabled);
  m.def("set_gpu", &gpu::setEnabled, py::arg("on"));

  bind::bindColor(m);
  bind::bindFilters(m);
  bind::bindDenoise(m);
  bind::bindStack(m);
  bind::bindFlicker(m);
  bind::bindAlign(m);
  bind::bindExtras(m);
  bind::bindPipeline(m);
  bind::bindRender(m);
  bind::bindFrameOut(m);
}
