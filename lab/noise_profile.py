"""노이즈 재기: 대역마다, 밝기 구간마다 노이즈 세기(σ) 표 만들기.

방법: 대역 계수를 작은 칸으로 나눠 칸마다 σ(MAD)와 밝기를 잰다.
같은 밝기 구간에서 σ가 낮은 쪽(무늬 없는 평평한 칸)을 노이즈로 본다.
낮은 쪽 백분위는 진짜 σ보다 작게 나오므로 순수 노이즈로 미리 잰 보정 배수를 곱한다.
"""
import numpy as np

from pyramid import build, gaussian_levels

BLOCK = 8
N_BINS = 24
FLAT_PERCENTILE = 20
MIN_BLOCKS = 12
MAD_TO_SIGMA = 1.4826
# 굵은 대역은 칸 수가 적고 진짜 하늘 무늬가 섞여 σ를 2~3배 크게 잼 → 얼룩의 원인.
# 노이즈는 대역 2부터 한 단계마다 거의 절반(백색 0.49, 뭉친 알갱이 0.50~0.54, 진짜 영상 0.51~0.55).
# 그래서 대역 2부터는 바로 위 대역 × COARSE_RATIO 를 넘지 못하게 막는다.
COARSE_FROM = 2
COARSE_RATIO = 0.55


def block_view(x, block):
    h = x.shape[0] // block * block
    w = x.shape[1] // block * block
    return x[:h, :w].reshape(h // block, block, w // block, block).swapaxes(1, 2)


def block_stats(band, guide, block=BLOCK):
    coef = block_view(band, block).reshape(-1, block * block)
    sigma = MAD_TO_SIGMA * np.median(np.abs(coef - np.median(coef, axis=1, keepdims=True)), axis=1)
    bright = block_view(guide, block).reshape(-1, block * block).mean(axis=1)
    return sigma, bright


def _calibration(block=BLOCK, pct=FLAT_PERCENTILE, n=20000, seed=0):
    """순수 노이즈(σ=1)에 같은 칸 측정 → 낮은 백분위가 얼마나 작게 나오는지."""
    rng = np.random.default_rng(seed)
    coef = rng.standard_normal((n, block * block))
    sig = MAD_TO_SIGMA * np.median(np.abs(coef - np.median(coef, axis=1, keepdims=True)), axis=1)
    return 1.0 / np.percentile(sig, pct)


CALIB = _calibration()


def profile_band(band, guide, edges):
    sigma, bright = block_stats(band, guide)
    which = np.digitize(bright, edges) - 1
    out = np.full(len(edges) - 1, np.nan, dtype=np.float64)
    for i in range(len(out)):
        s = sigma[which == i]
        if s.size >= MIN_BLOCKS:
            out[i] = np.percentile(s, FLAT_PERCENTILE) * CALIB
    return _fill_gaps(out)


def _fill_gaps(values):
    ok = np.isfinite(values)
    if not ok.any():
        return np.zeros_like(values)
    idx = np.arange(values.size)
    return np.interp(idx, idx[ok], values[ok])


def brightness_edges(guide, n_bins=N_BINS):
    lo, hi = np.percentile(guide, [0.5, 99.5])
    return np.linspace(lo, hi + 1e-6, n_bins + 1)


def measure(channel, luma, levels, edges=None):
    """channel 하나의 σ표: shape (levels-1, n_bins). 밝기 기준은 luma(Y)."""
    if edges is None:
        edges = brightness_edges(luma)
    bands = build(channel, levels)[:-1]
    guides = gaussian_levels(luma, levels)[:-1]
    measured = [profile_band(b, g, edges) for b, g in zip(bands, guides)]
    capped = measured[:COARSE_FROM]
    for row in measured[COARSE_FROM:]:
        capped.append(np.minimum(row, capped[-1] * COARSE_RATIO))
    return {"edges": edges, "sigma": np.stack(capped)}


def sigma_map(profile, band_index, guide):
    edges = profile["edges"]
    centers = 0.5 * (edges[:-1] + edges[1:])
    return np.interp(guide, centers, profile["sigma"][band_index]).astype(np.float32)
