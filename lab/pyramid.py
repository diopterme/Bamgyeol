"""색 변환(BT.2020 비상수휘도) + 라플라시안 피라미드."""
import numpy as np
from scipy import ndimage

KR, KB = 0.2627, 0.0593
KG = 1.0 - KR - KB
CB_SCALE = 2.0 * (1.0 - KB)
CR_SCALE = 2.0 * (1.0 - KR)
KERNEL = np.array([1, 4, 6, 4, 1], dtype=np.float32) / 16.0


def rgb_to_ycc(rgb):
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    y = KR * r + KG * g + KB * b
    return np.stack([y, (b - y) / CB_SCALE, (r - y) / CR_SCALE], axis=-1)


def ycc_to_rgb(ycc):
    y, cb, cr = ycc[..., 0], ycc[..., 1], ycc[..., 2]
    r = y + CR_SCALE * cr
    b = y + CB_SCALE * cb
    g = (y - KR * r - KB * b) / KG
    return np.stack([r, g, b], axis=-1)


def blur(x):
    tmp = ndimage.convolve1d(x, KERNEL, axis=0, mode="reflect")
    return ndimage.convolve1d(tmp, KERNEL, axis=1, mode="reflect")


def down(x):
    return blur(x)[::2, ::2]


def up(x, shape):
    full = np.zeros(shape, dtype=x.dtype)
    full[::2, ::2] = x
    return blur(full) * 4.0


def build(x, levels):
    """[대역0(가장 고움), …, 대역 levels-2, 남은 저주파]."""
    bands, cur = [], x
    for _ in range(levels - 1):
        low = down(cur)
        bands.append(cur - up(low, cur.shape))
        cur = low
    return bands + [cur]


def gaussian_levels(x, levels):
    """대역마다 같은 크기의 밝기 안내판(흐린 원본)."""
    out, cur = [], x
    for _ in range(levels - 1):
        out.append(blur(cur))
        cur = down(cur)
    return out + [cur]


def collapse(bands):
    cur = bands[-1]
    for band in reversed(bands[:-1]):
        cur = band + up(cur, band.shape)
    return cur
