"""실험대 자체 점검. 실행: ../.venv/bin/python selfcheck.py"""
import numpy as np

from denoise import denoise_rgb
from noise_profile import measure
from pyramid import build, collapse, rgb_to_ycc, ycc_to_rgb

LEVELS = 5
STAR = 0.05  # 밝기 노이즈(≈0.01)의 5배: 위너만으로는 깎이는 희미한 별


def check_duplicates(rng):
    """같은 장이 창에 끼어도 섬세하게가 노이즈를 줄임(같은 장은 이웃에서 빠짐)."""
    import jobs
    import pipeline
    scene = np.tile(np.linspace(0.05, 0.3, 256, dtype=np.float32), (192, 1))
    frames = [np.stack([scene + 0.01 * rng.standard_normal(scene.shape).astype(np.float32),
                        0.003 * rng.standard_normal(scene.shape).astype(np.float32),
                        0.003 * rng.standard_normal(scene.shape).astype(np.float32)], -1) for _ in range(5)]
    frames[1] = frames[2].copy()
    s = dict(jobs.DEFAULTS, align="none")
    assert pipeline.neighbor_index(frames, 2, s) == [0, 3, 4]
    _, merged, _ = pipeline.process_frame(frames, 2, s)
    assert np.isfinite(merged).all()
    assert np.std(merged[..., 0] - scene) < 0.8 * np.std(frames[2][..., 0] - scene)


def check_roundtrips(rng):
    img = rng.random((301, 257, 3)).astype(np.float32)
    assert np.abs(ycc_to_rgb(rgb_to_ycc(img)) - img).max() < 1e-5
    plane = img[..., 0]
    assert np.abs(collapse(build(plane, LEVELS)) - plane).max() < 1e-5


def band_std_of_white_noise(rng, shape):
    noise = rng.standard_normal(shape).astype(np.float32)
    return np.array([b.std() for b in build(noise, LEVELS)[:-1]])


def check_measure(rng):
    h, w = 1024, 1024
    ramp = np.tile(np.linspace(0.05, 0.9, w, dtype=np.float32), (h, 1))
    sigma_true = np.sqrt(0.0004 * ramp + 0.00001)  # 밝을수록 노이즈 큼
    noisy = ramp + sigma_true * rng.standard_normal((h, w)).astype(np.float32)
    prof = measure(noisy, ramp, LEVELS)
    unit = band_std_of_white_noise(rng, (h, w))
    centers = 0.5 * (prof["edges"][:-1] + prof["edges"][1:])
    expect = np.sqrt(0.0004 * centers + 0.00001)
    for band in range(LEVELS - 1):
        ratio = prof["sigma"][band][2:-2] / (expect[2:-2] * unit[band])
        print(f"대역{band}: 측정/정답 비율 {ratio.min():.3f}~{ratio.max():.3f}")
        assert np.all(np.abs(ratio - 1) < 0.15), ratio


def check_knobs(rng):
    """세기 0이면 그대로, grain 1이면 밝기 그대로, 세기 클수록 더 매끈."""
    img = (0.3 + 0.02 * rng.standard_normal((256, 256, 3))).astype(np.float32)
    same, _ = denoise_rgb(img, luma_amount=0.0, chroma_amount=0.0)
    assert np.abs(same - img).max() < 1e-4
    keep_y, _ = denoise_rgb(img, grain=1.0)
    assert np.abs(rgb_to_ycc(keep_y)[..., 0] - rgb_to_ycc(img)[..., 0]).max() < 1e-4
    soft = denoise_rgb(img, luma_amount=0.5)[0].std()
    hard = denoise_rgb(img, luma_amount=1.5)[0].std()
    assert hard < soft < img.std()


def check_star_keep(rng):
    """노이즈 위 희미한 점 하나: 지킴 켜면 밝기 거의 그대로, 끄면 많이 깎임."""
    img = (0.3 + 0.01 * rng.standard_normal((256, 256, 3))).astype(np.float32)
    img[128, 128] += STAR
    def peak(out):
        y = rgb_to_ycc(out)[..., 0]
        return y[128, 128] - np.median(y)
    kept = peak(denoise_rgb(img)[0])
    lost = peak(denoise_rgb(img, star_keep=0.0)[0])
    print(f"별 밝기: 지킴 {kept:.3f} / 끔 {lost:.3f} / 원래 {STAR}")
    assert kept > 0.85 * STAR and lost < 0.8 * STAR


if __name__ == "__main__":
    rng = np.random.default_rng(1)
    check_roundtrips(rng)
    check_duplicates(rng)
    check_measure(rng)
    check_knobs(rng)
    check_star_keep(rng)
    print("OK")
