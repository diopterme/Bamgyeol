"""하늘 얼룩 지우기(빛공해): 하늘 칸마다 바탕 밝기를 재서 완만한 면(2차 곡면)을 맞추고 뺀다.

실제 빛 양(선형)에서 채널마다. 별·은하수처럼 바탕보다 밝은 칸은 맞출 때 빼서 안 지워지게.
땅은 sky 지도로 제외(땅까지 빼면 산이 어두워짐).
"""
import numpy as np

from noise_profile import MAD_TO_SIGMA

CELLS = 24
DEGREE = 2
CLIP_HI, CLIP_LO = 1.5, 3.0   # 바탕보다 밝은 칸은 엄하게(은하수), 어두운 칸은 느슨하게 뺌
ITERS = 5


def _cells(img, sky):
    h, w = img.shape
    ys, xs, vals = [], [], []
    for i in range(CELLS):
        for j in range(CELLS):
            r = slice(i * h // CELLS, (i + 1) * h // CELLS)
            c = slice(j * w // CELLS, (j + 1) * w // CELLS)
            if sky is not None and sky[r, c].mean() < 0.95:
                continue
            ys.append((i + 0.5) / CELLS * 2 - 1)
            xs.append((j + 0.5) / CELLS * 2 - 1)
            vals.append(np.median(img[r, c]))
    return np.array(xs), np.array(ys), np.array(vals)


def _terms(x, y):
    return np.stack([x ** i * y ** j for i in range(DEGREE + 1) for j in range(DEGREE + 1 - i)], -1)


def fit_background(img, sky=None):
    """돌려줌: 이 채널의 바탕 면(같은 크기)."""
    x, y, v = _cells(img, sky)
    if v.size < 3 * len(_terms(np.zeros(1), np.zeros(1))[0]):
        raise ValueError("하늘 칸이 너무 적어 바탕을 잴 수 없습니다")
    keep = np.ones(v.size, bool)
    for _ in range(ITERS):
        coef, *_ = np.linalg.lstsq(_terms(x[keep], y[keep]), v[keep], rcond=None)
        res = v - _terms(x, y) @ coef
        s = MAD_TO_SIGMA * np.median(np.abs(res[keep]))
        keep = (res < CLIP_HI * s) & (res > -CLIP_LO * s)
    h, w = img.shape
    gy, gx = np.meshgrid(np.linspace(-1, 1, h), np.linspace(-1, 1, w), indexing="ij")
    return (_terms(gx.ravel(), gy.ravel()) @ coef).reshape(h, w).astype(np.float32)


def remove_gradient(lin_rgb, sky=None, strength=1.0):
    """바탕 면에서 그 평균을 뺀 만큼(기울기만)을 지움. 전체 밝기는 그대로."""
    out = []
    weight = 1.0 if sky is None else sky
    for c in range(lin_rgb.shape[2]):
        bg = fit_background(lin_rgb[..., c], sky)
        ref = bg.mean() if sky is None else (bg * sky).sum() / sky.sum()
        out.append(lin_rgb[..., c] - strength * weight * (bg - ref))
    return np.stack(out, -1)
