"""조각 처리: 큰 사진(8K 이상)을 겹치는 조각으로 나눠 다듬고 경계를 부드럽게 이어 붙임.
노이즈 표는 사진 전체에서 한 번 재서 모든 조각에 같이 씀(조각마다 재면 조각끼리 세기가 달라짐).
"""
import numpy as np

from denoise import denoise_ycc, measure_ycc

TILE = 1024
OVERLAP = 64


def _ramp(n, overlap, first, last):
    w = np.ones(n, np.float32)
    r = (np.arange(overlap) + 0.5) / overlap
    if not first:
        w[:overlap] = r
    if not last:
        w[-overlap:] = r[::-1]
    return w


def _starts(n, tile, overlap):
    if n <= tile:
        return [0]
    step = tile - overlap
    starts = list(range(0, n - tile, step)) + [n - tile]
    return sorted(set(starts))


def denoise_tiled(ycc, tile=TILE, overlap=OVERLAP, profiles=None, **knobs):
    h, w = ycc.shape[:2]
    profiles = profiles or measure_ycc(ycc)
    out = np.zeros(ycc.shape, np.float32)
    weight = np.zeros((h, w), np.float32)
    ys, xs = _starts(h, tile, overlap), _starts(w, tile, overlap)
    for y in ys:
        for x in xs:
            th, tw = min(tile, h - y), min(tile, w - x)
            piece, _ = denoise_ycc(np.ascontiguousarray(ycc[y:y + th, x:x + tw]), profiles=profiles, **knobs)
            wy = _ramp(th, overlap, y == ys[0], y == ys[-1])
            wx = _ramp(tw, overlap, x == xs[0], x == xs[-1])
            wt = wy[:, None] * wx[None, :]
            out[y:y + th, x:x + tw] += piece * wt[..., None]
            weight[y:y + th, x:x + tw] += wt
    return out / weight[..., None]
