"""PQ 값을 보통 화면(sRGB)용 PNG로. 비교 그림 저장용이라 정확한 톤매핑은 아님."""
import imageio.v3 as iio
import numpy as np

M1, M2 = 2610 / 16384, 2523 / 4096 * 128
C1, C2, C3 = 3424 / 4096, 2413 / 4096 * 32, 2392 / 4096 * 32
SDR_WHITE_NITS = 203.0


def pq_to_nits(v):
    p = np.power(np.clip(v, 0, 1), 1 / M2)
    return 10000.0 * np.power(np.maximum(p - C1, 0) / (C2 - C3 * p), 1 / M1)


def to_srgb8(pq_rgb, exposure=2.0):
    lin = pq_to_nits(pq_rgb) / SDR_WHITE_NITS * exposure
    mapped = lin / (1.0 + lin)
    return (np.power(mapped, 1 / 2.2) * 255 + 0.5).clip(0, 255).astype(np.uint8)


def save(path, pq_rgb, exposure=2.0):
    iio.imwrite(path, to_srgb8(pq_rgb, exposure))
