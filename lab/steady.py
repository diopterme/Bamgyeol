"""제자리 물체(칠한 하늘 안 전깃줄·전봇대) 찾기와 하늘에서 빼기.

안 옮긴 7장을 겹쳐 보면 별은 장마다 자리가 달라 사라지고, 제자리 물체의 잔무늬만 장마다 같은 자리에 남는다.
그것을 하늘 지도에서 빼면(0) 하늘 움직임 재기가 물체 가장자리를 별로 세지 않고(근처 별 꼬리의 원인),
겹칠 때 물체 둘레는 하늘·땅 경계처럼 이웃마다 하늘 옮긴 것·안 옮긴 것 중 지금 장과 맞는 쪽을 고른다(pipeline.edge_pick).
"""
import numpy as np
from scipy import ndimage

from stars import STAR_SCALE, STAR_Z

STEADY_FRAMES = 7             # 이만큼 이어진 장으로 찾음
STEADY_MED_NOISE = 0.5        # 7장 가운데 값의 노이즈 ≈ 한 장 노이즈 × 이 값(√(π/2)/√7 ≈ 0.47)
STEADY_NOISE_BOX = 9          # 자리마다 잰 노이즈를 이 크기 상자로 고르게
STEADY_SEED = STAR_Z * 1.5    # 덩어리 안 가장 뚜렷한 곳이 별 후보 문턱만큼은 넘어야 물체
STEADY_GROW = STAR_Z * 0.75   # 덩어리 = 노이즈의 이 배 넘는 이어진 화소(8-연결)
STEADY_AREA = 12              # 이보다 작은 덩어리(노이즈 우연)는 안 뺌
STEADY_PAD = 2                # 찾은 물체 둘레 ± 이만큼 더 뺌(가장자리 흐림), 경계 고르기 구역도 하늘 움직임 + 이만큼
STEADY_SAMPLE = 64            # 하늘 움직임 폭은 뺀 화소 이만큼마다 하나에서 잼


def steady_z(ys):
    """잔무늬(밝기 − 살짝 흐린 것)의 장끼리 가운데 값 ÷ 그 자리 노이즈. 노이즈는 장끼리 흔들린 폭(MAD)으로 자리마다 잼
    — 밝기별 표로 재면 편집으로 노이즈가 커진 하늘 한쪽을 물체로 잘못 봄."""
    d = np.stack([y - ndimage.gaussian_filter(y, STAR_SCALE) for y in ys])
    med = np.median(d, axis=0)
    sig = ndimage.uniform_filter(np.float32(1.4826) * np.median(np.abs(d - med), axis=0), STEADY_NOISE_BOX)
    return med / np.maximum(np.float32(STEADY_MED_NOISE) * sig, np.float32(1e-9))


def steady_objects(ys):
    """안 옮긴 STEADY_FRAMES 장 밝기 → 제자리 물체(bool, 둘레 STEADY_PAD 까지)."""
    if len(ys) != STEADY_FRAMES:
        raise ValueError(f"제자리 물체는 {STEADY_FRAMES}장으로 찾습니다({len(ys)}장)")
    z = np.abs(steady_z(ys))
    lab, n = ndimage.label(z > STEADY_GROW, structure=np.ones((3, 3)))
    if n == 0:
        return np.zeros(z.shape, bool)
    idx = np.arange(1, n + 1)
    size = ndimage.sum_labels(np.ones(z.shape, np.float32), lab, idx)
    peak = ndimage.maximum(z, lab, idx)
    ok = np.zeros(n + 1, bool)
    ok[1:] = (peak > STEADY_SEED) & (size >= STEADY_AREA)
    return ndimage.maximum_filter(ok[lab], 2 * STEADY_PAD + 1, mode="constant")


def carve(sky, steady):
    """하늘 지도에서 제자리 물체를 뺌 → (새 지도, 뺀 화소 = 물체 중 원래 하늘 쪽(0.5 이상))."""
    cut = steady & (sky >= 0.5)
    return np.where(steady, np.float32(0), sky).astype(np.float32), cut


def reach(models, cut):
    """경계 고르기 구역 폭: 이웃마다 하늘 변환이 뺀 화소를 옮기는 거리 중 가장 큰 것(올림) + STEADY_PAD.
    models = 이웃마다 하늘 변환(None = 안 옮김)."""
    ys, xs = np.nonzero(cut)
    if not len(ys):
        return 0
    p = np.stack([xs[::STEADY_SAMPLE], ys[::STEADY_SAMPLE]], -1).astype(np.float64)
    far = max((float(np.max(np.hypot(*(tf(p) - p).T))) for tf in models if tf is not None), default=0.0)
    return int(np.ceil(far)) + STEADY_PAD


def zone(cut, sky, r):
    """경계 고르기 구역: 뺀 화소에서 r 안쪽의 하늘(새 지도 0.5 이상)과 뺀 화소."""
    if r <= 0 or not cut.any():
        return np.zeros(cut.shape, bool)
    return ndimage.maximum_filter(cut, 2 * r + 1, mode="constant") & ((sky >= 0.5) | cut)
