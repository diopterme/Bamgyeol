"""GPU noiseSigma: 이웃이 전부 같은 장(움직임 없는 곳 0개)이어도 NaN 없이 CPU 판과 같은 바닥값."""
import sys

import numpy as np

import cpp_bridge

vn = cpp_bridge.vncore
if not vn.gpu_available():
    sys.exit("GPU 없음 — 건너뜀")
rng = np.random.default_rng(0)
ref = rng.random((1024, 1280, 3), dtype=np.float32) * 0.2
others = [ref.copy() for _ in range(4)]
vn.set_gpu(False)
cpu = vn.pixel_noise(ref, others)
vn.set_gpu(True)
gpu = vn.pixel_noise(ref, others)
assert np.isfinite(cpu).all(), "CPU NaN"
assert np.isfinite(gpu).all(), f"GPU NaN {np.isnan(gpu).mean():.3f}"
assert np.allclose(cpu, gpu, rtol=1e-4, atol=1e-7), f"차 {np.abs(cpu - gpu).max()}"
print("통과")
