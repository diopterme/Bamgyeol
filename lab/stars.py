"""별(작은 밝은 점) 찾기 → 그 자리는 덜 지우도록 지킴 표시(0~1).

방법: 밝기에서 살짝 흐린 것을 빼면 작은 점만 남는다. 그 값이 그 밝기의 노이즈보다
STAR_Z배 이상 크고 주변에서 가장 밝은 점이면 별로 본다.
노이즈 수준이라 안 보이는 희미한 별은 한 장으로는 못 가림 → 여러 장 겹치기 몫.
"""
import numpy as np
from scipy import ndimage

from noise_profile import brightness_edges, profile_band
from pyramid import blur

STAR_Z = 4.0          # 합성 실험: 3.5면 잘못 찾기 늘고, 4.5면 밝은 별 놓침
STAR_SCALE = 1.5      # 이 크기보다 작은 점만 남기는 흐리기 세기(픽셀)
MASK_GAIN = 2.5       # 찾은 점 둘레 1~2픽셀까지 지킴이 닿도록 키움


def star_z(luma):
    """작은 점 세기를 그 밝기의 노이즈로 나눈 값(z)과 점 성분(detail)."""
    detail = luma - ndimage.gaussian_filter(luma, STAR_SCALE)
    guide = blur(luma)
    edges = brightness_edges(guide)
    centers = 0.5 * (edges[:-1] + edges[1:])
    noise = np.interp(guide, centers, profile_band(detail, guide, edges))
    return detail / np.maximum(noise, 1e-12), detail


def star_cands(luma, min_z=STAR_Z * 1.5):
    """별 후보 전부, 밝은 순(같은 밝기는 행 우선): 돌려줌 (점 (x, y) 3×3 무게중심, 화소 (px, py) 정수, 결 값)."""
    z, detail = star_z(luma)
    peak = (ndimage.maximum_filter(detail, 3) == detail) & (z > min_z)
    peak[:2, :] = peak[-2:, :] = False
    peak[:, :2] = peak[:, -2:] = False
    ys, xs = np.nonzero(peak)
    order = np.argsort(-detail[ys, xs], kind="stable")
    ys, xs = ys[order], xs[order]
    win = np.stack([detail[ys + dy, xs + dx] for dy in (-1, 0, 1) for dx in (-1, 0, 1)], -1)
    win = np.clip(win, 0, None) + 1e-12
    off = np.array([-1, 0, 1] * 3, dtype=np.float64)
    fx = (win * off).sum(-1) / win.sum(-1)
    fy = (win * np.repeat([-1.0, 0, 1], 3)).sum(-1) / win.sum(-1)
    return np.stack([xs + fx, ys + fy], -1), np.stack([xs, ys], -1), detail[ys, xs]


def star_points(luma, count=400, min_z=STAR_Z * 1.5):
    """밝은 별 위치 (x, y) — 3×3 무게중심으로 픽셀보다 곱게. 밝은 순 최대 count개."""
    return star_cands(luma, min_z)[0][:count]


def star_mask(luma):
    z, detail = star_z(luma)
    peak = (ndimage.maximum_filter(detail, 3) == detail) & (z > STAR_Z)
    core = np.where(peak, np.clip((z - STAR_Z) / STAR_Z + 0.5, 0, 1), 0.0)
    spread = ndimage.gaussian_filter(ndimage.maximum_filter(core, 3), 1.0)
    return np.clip(spread * MASK_GAIN, 0, 1).astype(np.float32)
