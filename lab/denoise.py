"""한 장 다듬기 v1: Y/Cb/Cr → 피라미드 → 대역마다 위너 줄이기(2번) → 다시 합치기.

손잡이
- luma_amount / chroma_amount: 밝기 노이즈·색 노이즈 지우는 세기 (1.0 = 잰 만큼)
- by_size: (고운 알갱이, 중간, 굵은 얼룩) 크기별 세기 배수
- sharpen: 밝기 중간 대역(윤곽) 키우기, 0 = 안 함
- grain: 지운 밝기 노이즈를 이만큼 되돌려 자연스러운 알갱이 남기기, 0 = 안 남김
- star_keep: 별 자리 밝기를 원래대로 되돌리는 정도, 0 = 끔, 1 = 다 지킴
- edges: 선·결 지키기, 0 = 끔, 1 = 선 방향으로 잰 무늬 세기만 씀
- amount: 전체 세기(다듬은 결과와 원본 섞기), 1 = 다 다듬은 것
- method: "pyramid"(크기별) / "patch"(닮은 조각, NL-means) / "none"
"""
import numpy as np
from scipy import ndimage
from skimage.restoration import denoise_nl_means, estimate_sigma

from noise_profile import measure, sigma_map
from pyramid import build, collapse, gaussian_levels, rgb_to_ycc, ycc_to_rgb
from stars import star_mask

LEVELS = 5
WINDOW = 5
# 2번 판에서 잰 σ를 그대로 쓰면 살짝 과하게 지움. 합성 실험(bench_synthetic) 최적값.
TWO_PASS_SIGMA_SCALE = 0.85
DEFAULT_BY_SIZE = (1.0, 1.0, 1.0)
LINE = 7
LINE_KERNELS = [np.ones((1, LINE)), np.ones((LINE, 1)), np.eye(LINE), np.fliplr(np.eye(LINE))]
LINE_KERNELS = [k / k.sum() for k in LINE_KERNELS]


def wiener_band(band, sigma):
    """칸 주변 에너지가 노이즈만큼이면 0으로, 훨씬 크면(진짜 무늬) 그대로."""
    energy = ndimage.uniform_filter(band * band, WINDOW, mode="reflect")
    gain = np.maximum(energy - sigma * sigma, 0.0) / np.maximum(energy, 1e-12)
    return band * gain


def wiener_with_pilot(band, pilot, sigma, edges=0.0):
    """2번째 판: 1번째 판 결과(초벌)로 진짜 무늬 세기를 더 정확히 보고 줄이기.
    edges: 네 방향 선 모양 창 중 무늬가 가장 센 방향의 값을 섞어 씀 → 가는 선이 덜 지워짐."""
    energy = pilot * pilot
    signal = ndimage.uniform_filter(energy, WINDOW, mode="reflect")
    if edges:
        along = np.max([ndimage.convolve(energy, k, mode="reflect") for k in LINE_KERNELS], axis=0)
        signal = (1 - edges) * signal + edges * along
    return band * (signal / np.maximum(signal + sigma * sigma, 1e-12))


def size_multiplier(band_index, n_bands, by_size):
    if band_index == 0:
        return by_size[0]
    if band_index == n_bands - 1:
        return by_size[2]
    return by_size[1]


def denoise_plane(plane, luma, profile, amount=1.0, by_size=DEFAULT_BY_SIZE,
                  two_pass=True, sharpen=0.0, levels=LEVELS, edges=0.0, scale_levels=None):
    """평면 하나. luma = 같은 크기의 밝기(Y) 평면, profile = noise_profile.measure 결과.
    scale_levels = 대역마다 σ 에 곱할 지도(gaussian_levels(σ 배율 지도)), 없으면 1."""
    bands = build(plane, levels)
    guides = gaussian_levels(luma, levels)
    n = levels - 1
    scale = amount * (TWO_PASS_SIGMA_SCALE if two_pass else 1.0)
    sigmas = [scale * size_multiplier(i, n, by_size) * sigma_map(profile, i, guides[i])
              for i in range(n)]
    if scale_levels is not None:
        sigmas = [s * scale_levels[i] for i, s in enumerate(sigmas)]
    cleaned = [wiener_band(b, s) for b, s in zip(bands[:-1], sigmas)]
    if two_pass:
        cleaned = [wiener_with_pilot(b, p, s, edges) for b, p, s in zip(bands[:-1], cleaned, sigmas)]
    if sharpen:
        cleaned = [b * (1.0 + sharpen) if 0 < i < n - 1 else b for i, b in enumerate(cleaned)]
    return collapse(cleaned + [bands[-1]])


def protect_stars(denoised, luma, star_keep=1.0):
    """별 자리 밝기를 지우기 전으로 되돌림."""
    if not star_keep:
        return denoised
    return denoised + star_keep * star_mask(luma) * (luma - denoised)


def measure_ycc(ycc, levels=LEVELS):
    luma = ycc[..., 0]
    return [measure(ycc[..., c], luma, levels) for c in range(3)]


def denoise_ycc(ycc, profiles=None, luma_amount=1.0, chroma_amount=1.0,
                by_size=DEFAULT_BY_SIZE, sharpen=0.0, grain=0.0, two_pass=True, star_keep=1.0,
                edges=0.0, amount=1.0, method="pyramid", sigma_scale=None):
    """profiles 없으면 그 사진에서 직접 잰다(눈 감고 하기). sigma_scale = 점마다 σ 배율 지도(피라미드만)."""
    if method == "none":
        return ycc, profiles
    if method == "patch":
        out = denoise_patch(ycc, luma_amount, chroma_amount)
        return ycc + amount * (out - ycc), profiles
    if profiles is None:
        profiles = measure_ycc(ycc)
    luma = ycc[..., 0]
    lv = None if sigma_scale is None else gaussian_levels(sigma_scale, LEVELS)
    y = denoise_plane(luma, luma, profiles[0], luma_amount, by_size, two_pass, sharpen, edges=edges, scale_levels=lv)
    y = y + grain * (luma - y)
    y = protect_stars(y, luma, star_keep)
    chroma = [denoise_plane(ycc[..., c], luma, profiles[c], chroma_amount, by_size, two_pass, edges=edges, scale_levels=lv)
              for c in (1, 2)]
    out = np.stack([y] + chroma, axis=-1)
    return ycc + amount * (out - ycc), profiles


def denoise_patch(ycc, luma_amount=1.0, chroma_amount=1.0):
    """닮은 조각 모아 다듬기: 주변에서 닮은 5×5 조각을 찾아 평균(NL-means)."""
    sig = estimate_sigma(ycc, channel_axis=2)
    amounts = (luma_amount, chroma_amount, chroma_amount)
    return np.stack([denoise_nl_means(ycc[..., c], h=0.8 * sig[c] * amounts[c], sigma=sig[c],
                                      patch_size=5, patch_distance=6, fast_mode=True)
                     for c in range(3)], -1).astype(np.float32)


def denoise_rgb(rgb, **knobs):
    out, profiles = denoise_ycc(rgb_to_ycc(rgb.astype(np.float32)), **knobs)
    return ycc_to_rgb(out), profiles
