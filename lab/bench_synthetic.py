"""합성 노이즈 실험대: 깨끗한 정답 + 가짜 노이즈 → 여러 방법으로 지우기 → 점수(PSNR·SSIM).
실행: ../.venv/bin/python bench_synthetic.py <jxl 파일> <출력 폴더>
"""
import json
import os
import sys
import time

import numpy as np
from scipy import ndimage
from skimage.metrics import peak_signal_noise_ratio, structural_similarity
from skimage.restoration import denoise_nl_means, denoise_wavelet, estimate_sigma

from denoise import denoise_rgb
from loaders import downscale, load_jxl
from preview import save
from pyramid import rgb_to_ycc, ycc_to_rgb

CLEAN_FACTOR = 6     # 6×6 평균 → 원래 노이즈 1/6
CROP = (slice(150, 790), slice(300, 1324))  # 하늘·산·물 다 들어가는 640×1024
PREVIEW = (slice(180, 436), slice(560, 816))


def make_clean(path):
    return downscale(load_jxl(path), CLEAN_FACTOR)[CROP].astype(np.float32)


def noise_independent(clean, rng, a=0.0006, b=0.00002):
    """채널마다 따로, 밝을수록 큰 노이즈 (RAW에서 잰 모양)."""
    sigma = np.sqrt(a * np.clip(clean, 0, 1) + b)
    return clean + sigma * rng.standard_normal(clean.shape).astype(np.float32)


def noise_like_jxl(clean, rng, y_sigma=0.02, c_sigma=0.004):
    """밝기 노이즈 크고 색 노이즈 작음 + 살짝 뭉친 알갱이 (JXL에서 잰 모양)."""
    n = rng.standard_normal(clean.shape).astype(np.float32)
    n = np.stack([ndimage.gaussian_filter(n[..., c], 0.6) for c in range(3)], axis=-1)
    n /= n.reshape(-1, 3).std(axis=0)
    ycc = rgb_to_ycc(clean)
    scale = np.array([y_sigma, c_sigma, c_sigma], dtype=np.float32)
    return ycc_to_rgb(ycc + n * scale)


def score(clean, img):
    return {"psnr": round(float(peak_signal_noise_ratio(clean, img, data_range=1.0)), 2),
            "ssim": round(float(structural_similarity(clean, img, channel_axis=2, data_range=1.0)), 4)}


def best_gaussian(clean, noisy):
    """비교용 흐리기: 정답 보고 가장 좋은 세기 고름(유리한 조건)."""
    tries = {s: np.stack([ndimage.gaussian_filter(noisy[..., c], s) for c in range(3)], -1)
             for s in (0.6, 0.9, 1.3, 1.8)}
    return max(tries.values(), key=lambda im: peak_signal_noise_ratio(clean, im, data_range=1.0))


def nl_means(noisy):
    """비교용 NL-means (YCbCr에서, σ는 skimage 추정)."""
    ycc = rgb_to_ycc(noisy)
    sig = estimate_sigma(ycc, channel_axis=2)
    out = np.stack([denoise_nl_means(ycc[..., c], h=0.8 * sig[c], sigma=sig[c], patch_size=5,
                                     patch_distance=6, fast_mode=True) for c in range(3)], -1)
    return ycc_to_rgb(out.astype(np.float32))


def run_methods(clean, noisy):
    methods = {
        "noisy": lambda: noisy,
        "gaussian_best": lambda: best_gaussian(clean, noisy),
        "wavelet_bayes": lambda: denoise_wavelet(noisy, channel_axis=2, convert2ycbcr=True,
                                                 method="BayesShrink", mode="soft", rescale_sigma=True),
        "nlmeans": lambda: nl_means(noisy),
        "ours_1pass": lambda: denoise_rgb(noisy, two_pass=False)[0],
        "ours_0.8": lambda: denoise_rgb(noisy, luma_amount=0.8, chroma_amount=0.8)[0],
        "ours_1.0": lambda: denoise_rgb(noisy)[0],
        "ours_1.2": lambda: denoise_rgb(noisy, luma_amount=1.2, chroma_amount=1.2)[0],
    }
    results, images = {}, {}
    for name, fn in methods.items():
        t = time.time()
        img = fn().astype(np.float32)
        results[name] = {**score(clean, img), "sec": round(time.time() - t, 2)}
        images[name] = img
    return results, images


def main(jxl_path, out_dir):
    os.makedirs(out_dir, exist_ok=True)
    rng = np.random.default_rng(7)
    clean = make_clean(jxl_path)
    save(f"{out_dir}/clean.png", clean[PREVIEW])
    report = {}
    for case, make in (("independent", noise_independent), ("like_jxl", noise_like_jxl)):
        noisy = make(clean, rng)
        report[case], images = run_methods(clean, noisy)
        for name in ("noisy", "gaussian_best", "wavelet_bayes", "ours_1.0"):
            save(f"{out_dir}/{case}_{name}.png", images[name][PREVIEW])
    with open(f"{out_dir}/bench_synthetic.json", "w") as f:
        json.dump(report, f, indent=1)
    print(json.dumps(report, indent=1))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
