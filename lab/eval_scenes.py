"""평가대(옛 4차): 진짜 영상 샘플 조각 3곳에서 방법들을 같은 잣대로 잼.

- stars : 매방 맑은 은하수(620장, 하늘 맞추기) — 남은 노이즈, 별 밝기 유지
- cars  : 지안재 차 불빛 밤(452장, 맞추기 없음) — 남은 노이즈, 이 장 불빛 유지, 앞뒤 불빛 잔상
- clouds: 매방 구름(775장, 하늘 맞추기) — 구름 잔상
정답 대신 '독립 기준' = 가운데 장 앞뒤 ±15장 중 겹치기에 안 쓰는 장들(가운데 ±4장 제외)을 맞춘 뒤
튀는 값 눌러 평균한 것. 기준의 노이즈(σ/√N)는 계산으로 뺀다.
"""
import os
import time

import numpy as np
from scipy import ndimage

import pipeline
import stack
from denoise import LEVELS
from jobs import DEFAULTS
from media_in import read_video
from noise_profile import measure
from samples import video_path
from stars import star_mask, star_points

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out", "round4")
SCENES = {
    # 이름: (샘플, 가운데 장, 조각 (x, y, w, h) — 4096×2304 영상 기준, 맞추기)
    "stars": ("maebang", 620, (1280, 600, 1024, 1024), "sky"),
    "cars": ("jian", 452, (1200, 1280, 1024, 1024), "none"),
    "clouds": ("maebang", 775, (1536, 400, 1024, 1024), "sky"),
}


def noise_level(ycc):
    """사진 안에서 잰 밝기 노이즈(가장 고운 대역, 밝기 중간값 자리) — 정답 없이 비교용."""
    prof = measure(ycc[..., 0], ycc[..., 0], LEVELS)
    centers = 0.5 * (prof["edges"][:-1] + prof["edges"][1:])
    return float(np.interp(np.median(ycc[..., 0]), centers, prof["sigma"][0]))


# 5차(청량산): 이름: (샘플, 가운데 장, 조각, 맞추기, 채점 종류) — 종류 ground = 노이즈 + 잔상
SCENES5 = {
    "c_stars": ("cheong", 250, (1536, 300, 1024, 1024), "sky", "stars"),
    "c_city": ("cheong", 250, (1536, 1280, 1024, 1024), "sky", "ground"),
    "m_stars": ("cheong_motion", 450, (1536, 300, 1024, 1024), "sky", "stars"),
    "m_ground": ("cheong_motion", 450, (1536, 1280, 1024, 1024), "sky", "ground"),
}
REACH = 15          # 기준 만들 때 앞뒤 장 수
INNER = 4           # 겹치기(최대 9장)에 쓰는 장은 기준에서 뺌
TRAIL = 0.05        # 차 불빛: 이 장이 앞뒤 가운데보다 이만큼(PQ) 밝으면
STILL_K = 6.0       # 31장 중 한 번이라도 노이즈의 이 배수 넘게 바뀐 픽셀은 노이즈 재기에서 뺌
FULL_PIXELS = 4096 * 2304
SLOW = 8.0          # 이보다 넓은 성분은 노이즈 재기에서 뺌(색 얼룩 크기는 남김)


class Scene:
    def __init__(self, name, tag=""):
        """tag = 맞추기 방식을 바꿔 다시 만들 때 캐시 이름에 붙임."""
        sample, center, crop, align, *kind = {**SCENES, **SCENES5}[name]
        self.name, self.align, self.kind = name, align, kind[0] if kind else name
        path = f"{OUT}/cache_{name}{tag}.npy"
        if os.path.isfile(path):
            self.aligned = np.load(path, mmap_mode="r")
        else:
            frames = list(read_video(video_path(sample), start=center - REACH, count=2 * REACH + 1, crop=crop))
            s = dict(DEFAULTS, align=align, window=2 * REACH + 1)
            self.sky = pipeline.find_sky(frames, REACH) if align == "sky" else None
            nb = pipeline.aligned_neighbors(frames, REACH, s, self.sky)
            self.aligned = np.stack(nb[:REACH] + [frames[REACH]] + nb[REACH:]).astype(np.float32)
            os.makedirs(OUT, exist_ok=True)
            np.save(path, self.aligned)
        self.ref_frame = np.asarray(self.aligned[REACH])
        far = [k for k in range(len(self.aligned)) if abs(k - REACH) > INNER]
        far_frames = [np.asarray(self.aligned[k]) for k in far]
        sig = stack.pixel_noise(far_frames[0], far_frames[1:5])
        self.ref, _ = stack.reject(far_frames, sig)
        self.n_ref = len(far)
        # 노이즈 재는 곳 = 31장 내내 기준과 노이즈 STILL_K배 안쪽인 픽셀(차 불빛이 한 번이라도 비춘 곳·비행기 빼기)
        # − 별 둘레(기준은 먼 장까지 맞춰 별이 살짝 퍼져 있어 별 자리 차이는 노이즈가 아님).
        sig_y = sig[..., 0]
        moved = np.max([np.abs(np.asarray(self.aligned[k])[..., 0] - self.ref[..., 0])
                        for k in range(len(self.aligned))], axis=0) > STILL_K * sig_y
        starry = star_mask(self.ref[..., 0]) > 0.05
        self.still = ~ndimage.binary_dilation(moved | starry, iterations=3)

    def window(self, half):
        """(기준 장, 맞춘 이웃들) — 가운데 ±half."""
        nb = [np.asarray(self.aligned[k]) for k in range(REACH - half, REACH + half + 1) if k != REACH]
        return self.ref_frame, nb


def noise_left(out, sc, channel=0):
    """남은 노이즈(입력 대비 %). 기준의 노이즈 몫(σ²/N)을 뺌. 아주 넓게 퍼진 밝기 변화(먼 차 불빛이 땅을 비춤,
    지안재에서 앞뒤 장끼리 상관 0.3)는 노이즈가 아니므로 SLOW 픽셀보다 넓은 성분은 빼고 잼."""
    m = sc.still
    hp = lambda d: d - ndimage.gaussian_filter(d, SLOW)
    e_in = np.mean(hp(sc.ref_frame[..., channel] - sc.ref[..., channel])[m] ** 2)
    e_out = np.mean(hp(out[..., channel] - sc.ref[..., channel])[m] ** 2)
    sig2 = e_in * sc.n_ref / (sc.n_ref + 1)
    return float(100 * np.sqrt(max(e_out - sig2 / sc.n_ref, 0) / sig2))


def star_keep(out, sc, count=300):
    """기준에서 찾은 별의 밝기(둘레 바탕 뺀 3×3 최댓값)가 이 장 대비 결과에서 얼마나 남았나 — 밝은 절반 / 희미한 절반(%)."""
    pts = np.round(star_points(sc.ref[..., 0], count)).astype(int)
    def peaks(img):
        y = img[..., 0]
        top = ndimage.maximum_filter(y, 3)
        bg = ndimage.median_filter(y, 9)
        return (top - bg)[pts[:, 1], pts[:, 0]]
    r = peaks(out) / np.maximum(peaks(sc.ref_frame), 1e-6)     # 이 장 대비(기준은 먼 장까지 맞춰 별이 퍼져 있음)
    half = len(r) // 2
    return float(100 * np.median(r[:half])), float(100 * np.median(r[half:]))


def car_light(out, sc):
    """이 장 차 불빛이 남은 비율(%)과 앞뒤 장 불빛이 끼어든 잔상(PQ)."""
    ref, nb = sc.window(2)
    med = np.median(nb, axis=0)
    mine = (ref[..., 0] - med[..., 0]) > TRAIL
    others = (np.max([f[..., 0] for f in nb], axis=0) - ref[..., 0]) > TRAIL
    kept = np.sum((out[..., 0] - med[..., 0])[mine]) / np.sum((ref[..., 0] - med[..., 0])[mine])
    return float(100 * kept), float(np.mean(np.abs(out[..., 0] - ref[..., 0])[others]))


def ghost(out, sc, half=2):
    """흐리게 본 (결과 − 이 장)의 크기 ÷ 그냥 평균일 때(%). 노이즈는 흐리면 사라지고 구름 번짐만 남음."""
    ref, nb = sc.window(half)
    low = lambda d: ndimage.gaussian_filter(d[..., 0], 3)
    base = np.sqrt(np.mean(low(np.mean([ref] + nb, axis=0) - ref) ** 2))
    return float(100 * np.sqrt(np.mean(low(out - ref) ** 2)) / base)


def score(out, sc):
    r = {}
    if sc.kind in ("stars", "cars", "ground"):
        r["noise_luma"] = noise_left(out, sc, 0)
        r["noise_color"] = 0.5 * (noise_left(out, sc, 1) + noise_left(out, sc, 2))
    if sc.kind in ("stars", "ground"):           # ground: 땅 불빛·능선 점이 안 번지고 남았나
        r["star_bright"], r["star_faint"] = star_keep(out, sc)
    if sc.kind == "cars":
        r["car_kept"], r["car_ghost"] = car_light(out, sc)
    if sc.kind == "ground":
        r["ghost"] = ghost(out, sc)
    if sc.kind == "clouds":
        r["ghost"] = ghost(out, sc)
        r["noise_est"] = 100 * noise_level(out) / noise_level(sc.ref_frame)   # 한 장 안 고운 대역(다듬기 전 비교용)
    return {k: round(v, 4) for k, v in r.items()}


def timed(fn, *a, **k):
    t0 = time.time()
    out = fn(*a, **k)
    sec = time.time() - t0
    return out, sec, sec * FULL_PIXELS / (1024 * 1024)
