"""별 밝게.

실제 빛 양(선형)에서 L=(R+G+B)/3, 바탕 m 보다 5% 넘게 밝은 점을
g = 1 + (s−1)·(L/m − 1.05)/(L/m) 배로 세 채널 같이 키움. 별을 찾지 않으므로 노이즈 점·땅의 불빛도 같이 커짐
→ only_stars면 별 지도(stars.star_mask) × 하늘 지도 안에서만 키움.
바탕 m = max(둘레 상자 평균(반지름 = 폭/245), 둘레 여덟 방향(반지름 = 폭·5/4096) 평균 중 가장 밝은 것):
별은 모든 방향이 어두워 그대로, 능선 옆 하늘 화소는 하늘 쪽 방향이 밝아 안 키움(하늘 지도 없을 때 경계 자글거림 막음).
"""
import math

import numpy as np
from scipy import ndimage

from stars import star_mask

THRESHOLD = 1.05
RADIUS_PER_WIDTH = 20 / 4900
RING_PER_WIDTH = 5 / 4096


def ring_octants(radius):
    """둘레 반지름 radius 화소를 여덟 방향(상하좌우·대각이 가운데)으로 나눔 → [(dy, dx)…] 8개. C++ ringTable 과 같은 차례."""
    out = [[] for _ in range(8)]
    for dy in range(-radius, radius + 1):
        for dx in range(-radius, radius + 1):
            if max(abs(dy), abs(dx)) == radius:
                o = int(math.floor((math.atan2(dy, dx) + math.pi * 9 / 8) / (math.pi / 4))) % 8
                out[o].append((dy, dx))
    return out


def background(L):
    """별 바탕: 상자 평균과 여덟 방향 둘레 평균 중 가장 밝은 것."""
    h, w = L.shape
    r = max(2, int(RADIUS_PER_WIDTH * w))
    m = ndimage.uniform_filter(L, 2 * r + 1, mode="nearest")
    R = max(3, int(RING_PER_WIDTH * w + 0.5))
    P = np.pad(L, R, mode="edge")
    for sel in ring_octants(R):
        m = np.maximum(m, sum(P[R + dy:R + dy + h, R + dx:R + dx + w] for dy, dx in sel) / len(sel))
    return m


def gain(lin_rgb, strength):
    """곱할 값 (H, W). strength 1 = 그대로."""
    L = lin_rgb.mean(axis=-1)
    m = background(L)
    ratio = L / np.maximum(m, 1e-9)
    return np.where(ratio >= THRESHOLD, 1 + (strength - 1) * (ratio - THRESHOLD) / ratio, 1.0)


def enhance(lin_rgb, luma_code, strength, only_stars=True, sky=None):
    """lin_rgb = 선형 RGB, luma_code = 별 찾기용 밝기(PQ 값 Y). sky = 1 하늘 지도(없으면 전체)."""
    g = gain(lin_rgb, strength)
    if only_stars:
        w = star_mask(luma_code)
        if sky is not None:
            w = w * sky
        g = 1 + (g - 1) * w
    return lin_rgb * g[..., None].astype(lin_rgb.dtype)
