"""잡티 지우기(별똥별·비행기·먼지): 앞뒤 장엔 없고 이 장에만 나온 점·줄을 앞뒤 값으로 메움.

조건: (1) 이 장이 앞뒤 장 가운데 값과 DUST_K·σ 넘게 다름
      (2) 앞뒤 장끼리는 서로 비슷함(= 앞뒤엔 진짜로 없음, 움직이는 물체·흔들림이 아님)
"""
import numpy as np
from scipy import ndimage

from noise_profile import MAD_TO_SIGMA

DUST_K = 5.0            # 순수 노이즈가 우연히 넘을 확률 ≈ 100만 분의 1
GROW_K = 2.5            # 찾은 자리 옆으로 이만큼 넘는 곳까지 넓힘(줄의 흐린 가장자리)
AGREE_K = 5.0           # 앞뒤 장끼리 퍼짐이 이 안이면 '서로 비슷'
MAX_GROW = 3
GAUSS_Q99 = 2.576       # 고른(가우스) 노이즈의 99% 지점. 실제 노이즈 꼬리가 더 길면 그만큼 기준을 올림
TAIL_PCT = 99           # 비행기 줄이 사진의 1%를 넘지 않는 한 줄에 휘둘리지 않음
LINE_LEN = 15           # 희미한 줄은 이 길이로 모아 봄(점 하나로는 노이즈와 구별 안 됨)
LINE_ANGLES = 16
LINE_CLIP = 4.0
LINE_K = 6.0            # 선 방향으로 모은 값이 (그 방향으로 모은 노이즈 퍼짐)의 이 배수를 넘으면 줄
THICK = 9               # 이 폭(픽셀) 이상 덩어리가 들어 있는 잡티 후보는 통째로 뺌
DARK_DIP = 5            # 어두운 점 메우기: 그 장 둘레 = 이 크기 네모의 가운데 값
DARK_NEAR = 9           # 이 네모 안에 밝은 점(별·불빛)이나 색 점(색 불빛)이 있으면 안 메움
DARK_NEAR_K = 8.0       # 둘레보다 노이즈의 이 배수 넘게 밝거나 색이 다르면(평범한 어두운 점은 색 차이 5σ 안쪽)
DARK_AGREE_K = 2.0      # 메울 값(앞뒤 가운데)이 이 장 둘레와 노이즈의 이 배수 안일 때만 — 앞뒤 장이 그 자리만 더 밝으면
                        # (불빛 번짐이 커짐 등) 이 장의 보통 노이즈가 '어두운 점'으로 잡혀 밝은 십자가 찍힘


def find_dust(frame, neighbors, sigma, careful=False):
    """돌려줌: (메울 자리 True 지도, 앞뒤 가운데 값).
    careful('꼼꼼하게') = 앞뒤 장을 둘씩 짝지어(앞1·뒤1, 앞2·뒤2 …) 모든 짝에서 튈 때만 잡티.
    한 짝에서만 우연히 튄 점은 살아남아 오탐이 줄고, 대신 짝 수만큼 비교가 늘어남. neighbors 는 시간 순."""
    stack = np.asarray(neighbors)
    med = np.median(stack, axis=0)
    y, s = frame[..., 0], sigma[..., 0]
    z = np.abs(y - med[..., 0]) / s
    tail = max(1.0, np.percentile(z, TAIL_PCT) / GAUSS_Q99)   # JXL 같은 압축 노이즈는 꼬리가 김(어두운 땅 1.3배)
    if careful and len(stack) >= 2:
        pairs = [(stack[i, ..., 0], stack[-1 - i, ..., 0]) for i in range(len(stack) // 2)]
        agree = np.all([np.abs(a - b) < AGREE_K * tail * s for a, b in pairs], axis=0)
        zp = np.min([np.abs(y - (a + b) / 2) / s for a, b in pairs], axis=0)   # 가장 덜 튄 짝 기준
    else:
        spread = stack[..., 0].max(axis=0) - stack[..., 0].min(axis=0)
        agree = spread < AGREE_K * tail * s
        zp = z
    seed = (zp > DUST_K * tail) & agree
    grow_ok = (zp > GROW_K * tail) & agree
    mask = seed | find_lines(np.where(agree, frame[..., 0] - med[..., 0], 0) / (tail * sigma[..., 0]))
    for _ in range(MAX_GROW):
        mask = ndimage.binary_dilation(mask) & grow_ok | mask
    return ndimage.binary_dilation(only_thin(mask)), med


def only_thin(mask):
    """가늘거나 작은 것(별똥별·비행기 줄·먼지)만 남김. THICK 픽셀보다 두꺼운 덩어리는 헤드라이트·구름처럼
    넓게 밝아진 진짜 변화라 빼냄(넓은 곳을 통째로 바꾸면 검은 구멍 같은 얼룩이 생김)."""
    thick = ndimage.binary_opening(mask, structure=np.ones((THICK, THICK), bool))
    if not thick.any():
        return mask
    labels, n = ndimage.label(mask)
    bad = np.unique(labels[thick])
    near = ndimage.binary_dilation(thick, iterations=2 * THICK)   # 덩어리 가장자리에서 떨어져 나온 조각도
    return mask & ~np.isin(labels, bad[bad > 0]) & ~near


def find_lines(z):
    """희미한 인공위성·비행기 줄: 여러 방향으로 LINE_LEN 픽셀씩 모아(평균×√길이) 가장 센 방향이 LINE_K를 넘는 곳.
    줄 한 점은 노이즈의 몇 배 안쪽이라 점 기준(5배)으로는 못 찾음. 밝은 줄·어두운 줄 둘 다."""
    z = np.clip(z, -LINE_CLIP, LINE_CLIP)    # 밝은 점 하나(별)가 선 하나만큼 세지 않게
    best = np.zeros_like(z)
    half = LINE_LEN // 2
    for a in np.linspace(0, np.pi, LINE_ANGLES, endpoint=False):
        acc = np.zeros_like(z)
        for k in range(-half, half + 1):
            acc += np.roll(z, (int(round(k * np.sin(a))), int(round(k * np.cos(a)))), axis=(0, 1))
        # 노이즈 알갱이가 뭉쳐 있으면(JXL) 선으로 모은 값이 √길이보다 크게 출렁임 → 사진에서 직접 잰 퍼짐으로 나눔
        spread = MAD_TO_SIGMA * np.median(np.abs(acc)) + 1e-9
        best = np.maximum(best, np.abs(acc) / spread)
    hit = best > LINE_K
    return ndimage.binary_dilation(hit, iterations=half // 2) & (np.abs(z) > 1.5)


def remove_dust(frame, neighbors, sigma, careful=False):
    mask, med = find_dust(frame, neighbors, sigma, careful)
    return np.where(mask[..., None], med, frame).astype(np.float32), mask


def fill_dark(frame, neighbors, sigma, k):
    """어두운 점 메우기: 이 장에만 있는 어두운 작은 점(앞뒤 가운데 값보다도, 이 장 둘레보다도 k·σ 넘게 어두움)을
    앞뒤 가운데 값으로. '섬세하게'는 이런 점을 진짜 변화로 보고 안 섞어 남김(k 가 작을수록 더 많이 메움).
    별·불빛 둘레는 뺌 — 깜빡이는 등 가운데가 이 장만 어두운 건 진짜 변화.
    돌려줌: (메운 장, 메운 자리)."""
    med = np.median(np.asarray(neighbors), axis=0)
    y, s = frame[..., 0], sigma[..., 0]
    around = ndimage.median_filter(y, DARK_DIP)
    local = (y - around) / s
    bright = local
    for c in (1, 2):   # 색이 둘레와 크게 다른 점 = 색 불빛(빨간 항공등은 밝기로는 둘레보다 어두움)
        p = frame[..., c]
        bright = np.maximum(bright, np.abs(p - ndimage.median_filter(p, DARK_DIP)) / sigma[..., c])
    dip = ((y - med[..., 0]) / s < -k) & (local < -k) & (ndimage.maximum_filter(bright, DARK_NEAR) < DARK_NEAR_K)
    dip &= np.abs(med[..., 0] - around) / s < DARK_AGREE_K
    mask = ndimage.binary_dilation(dip)
    return np.where(mask[..., None], med, frame).astype(np.float32), mask
