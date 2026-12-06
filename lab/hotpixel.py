"""고장 점(핫픽셀) 자동 수리 — RAW 센서 값(베이어 4평면)에서.

고장 점: 같은 색 이웃 8개보다 혼자 HOT_K·σ 넘게 밝음.
별과 구별: 별은 렌즈가 퍼뜨려 다른 색 칸(R·G·B)에도 같이 찍힘 → 다른 평면 같은 자리도 밝으면 별.
수리: 같은 색 이웃 8개의 가운데 값으로.
"""
import numpy as np
from scipy import ndimage

from noise_profile import MAD_TO_SIGMA

HOT_K = 8.0
STAR_K = 3.0
RING = np.ones((3, 3), bool)
RING[1, 1] = False
N_BINS = 32


def _neighbors(plane):
    return ndimage.median_filter(plane, footprint=RING, mode="reflect")


def _noise_map(plane, med):
    """σ² = a·밝기 + b (센서 노이즈 모양)를 이웃 차이로 맞춤."""
    diff = plane - med
    edges = np.percentile(med, np.linspace(0, 99.9, N_BINS + 1))
    which = np.clip(np.digitize(med, edges) - 1, 0, N_BINS - 1)
    xs, ys = [], []
    for i in range(N_BINS):
        d = diff[which == i]
        if d.size > 500:
            xs.append(med[which == i].mean())
            ys.append((MAD_TO_SIGMA * np.median(np.abs(d - np.median(d)))) ** 2)
    a, b = np.polyfit(xs, ys, 1)
    return np.sqrt(np.maximum(a * np.maximum(med, 0) + b, 1e-12))


def find_hot(planes):
    """planes = {이름: 2D}. 돌려줌: {이름: 고장 점 True 지도}, {이름: 별이라 뺀 수}."""
    z = {}
    for name, p in planes.items():
        med = _neighbors(p)
        z[name] = (p - med) / _noise_map(p, med)
    hot, stars = {}, {}
    for name, p in planes.items():
        peak = (z[name] > HOT_K) & (p >= ndimage.maximum_filter(p, footprint=RING, mode="reflect"))
        others = np.max([ndimage.maximum_filter(z[o], 3) for o in planes if o != name], axis=0)
        is_star = others > STAR_K
        hot[name] = peak & ~is_star
        stars[name] = int((peak & is_star).sum())
    return hot, stars


def fix_hot(planes, hot):
    return {name: np.where(hot[name], _neighbors(p), p) for name, p in planes.items()}
