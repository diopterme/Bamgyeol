"""맞추기: 하늘(별 따라 통째로) · 땅(가만히) · 조각마다(움직이는 물체).

모든 사진은 Y·Cb·Cr (H, W, 3) 실수. 좌표는 (x, y).
"""
import numpy as np
from scipy import ndimage
from skimage.measure import ransac
from skimage.transform import AffineTransform

from stars import star_cands, star_points

VOTE_RADIUS = 40        # 두 장 사이 하늘이 이보다 많이 돌면 못 찾음(15초 간격 14mm면 장당 약 5픽셀)
PAIR_RADIUS = 3.0
RANSAC_PX = 1.0
MIN_PAIRS = 12
CURVE_DEGREE = 3
VOTE_ROUNDS = 3         # 하늘·땅 후보: 투표 → 맞추기 → 맞은 짝 빼고 다시, 이만큼
GROUND_MIN_PX = 0.5     # 땅 밀림이 이보다 작으면 가만있는 것으로(삼각대 영상 결과 그대로)
CURVE_MIN_PAIRS = 60    # 곡면(계수 10개 × 2)을 믿고 맞추려면 이 정도 별 짝이 필요
MASK_BLOCK = 32
MASK_FEATHER = 8.0
SURE = 0.3              # 증거(로그 비율)가 이보다 크면 확실한 칸
DETAIL_SCALE = 3.0      # 이보다 작은 무늬만 보고 하늘·땅을 가름
BLOCK = 16
SEARCH = 4              # 단계마다 찾는 칸(최대)
MAX_LEVELS = 6
REACH = 28              # 기본 찾는 거리(화소) = 4 + 8 + 16 = 3단계
WARP_ORDER = 1
AGG = 1                 # 이웃 조각 반지름: 둘레 3×3 조각 차이 합을 더해 고름(별 없는 조각이 혼자 엉뚱한 곳을 고르지 않게)
PEAK_FROM = 2           # 이 단계(4배 줄임)부터 평균 그림 + 별 남긴 그림(2×2 최대 − 평균) 차이 합을 같이 봄(줄이면 별이 뭉개져 하늘 밝기만 남음)
STILL = 3.0             # 가만히 두는 정도(%): 안 움직임(0)이 최선보다 이만큼 안쪽으로 나쁘면 0을 고름(0벡터 우선)
MAX_STRETCH = 0.02      # 하늘은 장 사이에 돌기만 함: 아핀이 이보다 늘이거나 줄이면 별을 잘못 짝지은 것(별 없는 새벽에 능선 무늬를 짝지음)
CHECK_W = 1024          # 옮겨 본 결과 확인은 이 폭 근처로 줄여서(더 크면 확인 시간만 늘어남)
CHECK_WORSE = 2.0       # 하늘 칸에서 옮긴 쪽 차이(RMS)가 안 옮긴 쪽의 이 배를 넘으면 안 옮김(잘못 짝지은 새벽은 훨씬 넘고 밤은 거의 1배)
GRID_X, GRID_Y = 24, 16  # 하늘 안 고르게 뽑은 별(칸마다 밝은 순 같은 수): 밝은 400 개만이면 가장자리 별이 모자라 끝이 10px 넘게 어긋남
GRID_COUNT = 2000
CHAIN_ROUNDS = 3        # 곡면 짝 → 맞추기 되풀이 수
MIRROR_GAP = PAIR_RADIUS  # ±1 두 움직임은 서로 거울(하늘은 장마다 같은 만큼 돎) — 합이 짝 반지름보다 크면 한쪽이 엉터리
                         # (별 하늘은 몇 화소 안쪽, 낮 구름 결끼리 맞추면 훨씬 넘음)
LUCK_SHIFT = 8.0         # 우연 짝 재기: 내다본 자리를 이만큼(짝 반지름 2배 넘게) 비켜 놓고도 생기는 짝
LUCK_TIMES = 3.0         # 내다본 짝이 우연 짝의 이 배를 넘어야 믿음(별 하늘은 훨씬 넘고 낮 구름은 우연 수준)
VIEW_SHARE = 0.25        # 하늘이 돌면 화면에선 원근 변환: 그걸로 못 맞춘 나머지(90%)가 max(짝 반지름, 이 몫 × 움직임)를 넘으면 엉터리
                         # (별 하늘은 어안이라도 이 몫 안쪽, 낮 구름 결끼리 맞춘 곡면은 넘음)
WINDOW_LUCK = 5.5        # ±1 한쪽 움직임만으로 하늘을 옮길 때: 그걸로 창 안 다른 장을 다 내다본 짝 ÷ 우연 짝의 기하평균 하한
                         # (별 하늘은 훨씬 넘고 낮 구름은 못 미침)
# 내다보는 장은 움직임의 이 배 거리까지(기본 창 앞뒤 3장). 잔상(지나간 6장)에서 1장 움직임을 5·6배로 늘리면 별 하늘도
# 출발이 짝 반지름을 넘어 우연 수준이라 늘 못 믿음 → 하늘 안 맞춰 별이 줄로 늘어졌음
WINDOW_LOOK = 3


# ---------- 하늘: 별로 통째로 ----------

def _vote_shift(p_ref, p_img, reach):
    """별 쌍 차이의 최빈값 = 대략 밀린 양. 땅의 밝은 점(0)보다 하늘 별이 훨씬 많아 하늘 쪽이 이김."""
    d = (p_img[None, :, :] - p_ref[:, None, :]).reshape(-1, 2)
    d = d[np.abs(d).max(axis=1) < reach]
    hist, xe, ye = np.histogram2d(d[:, 0], d[:, 1], bins=2 * reach, range=[[-reach, reach]] * 2)
    hist[reach - 1:reach + 1, reach - 1:reach + 1] = 0  # 가만있는 점 제외
    i, j = np.unravel_index(np.argmax(hist), hist.shape)
    return np.array([0.5 * (xe[i] + xe[i + 1]), 0.5 * (ye[j] + ye[j + 1])])


def _pairs(p_ref, p_img, predict, radius):
    dist = np.linalg.norm(predict(p_ref)[:, None, :] - p_img[None, :, :], axis=-1)
    j = dist.argmin(axis=1)
    ok = dist[np.arange(len(p_ref)), j] < radius
    return p_ref[ok], p_img[j[ok]]


def _fit_affine(p_ref, p_img, guess, reach):
    """대충 짝(멀리 떨어진 장일수록 하늘이 돌아 넓게) → 맞춘 변환으로 다시 좁게 짝. 짝이 모자라면 앞 단계 것(없으면 None)."""
    model = None
    predict = lambda p: p + guess
    for radius, thr in ((PAIR_RADIUS + 2 + 0.05 * reach, 2 * RANSAC_PX), (PAIR_RADIUS, RANSAC_PX)):
        src, dst = _pairs(p_ref, p_img, predict, radius)
        if len(src) < MIN_PAIRS:
            return model
        found, inliers = ransac((src, dst), AffineTransform, min_samples=3,
                                residual_threshold=thr, max_trials=500, rng=0)
        if found is None or inliers.sum() < MIN_PAIRS:
            return model
        model, predict = found, found
    return model


def sky_and_ground(ref_y, img_y, reach=VOTE_RADIUS, p_ref=None, p_img=None, rounds=1, ground=True):
    """돌려줌: (하늘 변환 ref→img 또는 None, 땅 밀림 (dx, dy) 또는 None).
    투표 → 맞추기 → 맞은 짝을 빼고 다시 투표를 VOTE_ROUNDS 번: 카메라가 움직이면 땅 불빛이
    한 칸에 몰려 회전으로 퍼진 하늘보다 먼저 뽑히기도 함 → 첫 후보보다 짝이 많고 더 위쪽인 후보가 있으면 그것이 하늘.
    짝들이 하늘 짝들보다 확실히 아래(위 10% 지점 > 하늘 아래 10% 지점)이고 하늘 변환과 안 맞는 후보 = 카메라가 움직인 땅
    (밀림 = 짝 차이 가운데 값). 하늘 조각 후보(회전으로 퍼져 첫 맞춤에 안 든 하늘)는 하늘 짝들 사이에 있어 걸러짐.
    '통째로 한 방향' 검사는 안 씀: 7장 떨어지면 광각 렌즈 땅도 위치마다 몇 화소씩 달라짐. 땅이 가만있으면(삼각대) 투표에서
    0 칸을 빼므로 후보가 안 생겨 땅 = None(그대로). rounds = 곡면 짝 → 맞추기 되풀이 수.
    ground=False 면 땅 밀림을 안 찾음(별 정렬 = 가만있는 카메라: 해 질 녘 차 불빛 줄끼리 우연히 짝지어 가짜 땅 밀림으로
    이웃 땅을 옮겼음)."""
    p_ref = star_points(ref_y) if p_ref is None else p_ref
    p_img = star_points(img_y) if p_img is None else p_img
    if len(p_ref) < MIN_PAIRS or len(p_img) < MIN_PAIRS:
        return None, None
    cands, pr, pi = [], p_ref, p_img
    for _ in range(VOTE_ROUNDS):
        if len(pr) < MIN_PAIRS or len(pi) < MIN_PAIRS:
            break
        model = _fit_affine(pr, pi, _vote_shift(pr, pi, int(reach)), reach)
        if model is None:
            break
        src, dst = _pairs(pr, pi, model, PAIR_RADIUS)
        if len(src) < MIN_PAIRS:
            break
        cands.append((model, src, dst))
        pr = pr[~(pr[:, None, :] == src[None]).all(-1).any(1)]
        pi = pi[~(pi[:, None, :] == dst[None]).all(-1).any(1)]
    if not cands:
        return None, None
    sky = cands[0]
    for c in cands[1:]:          # 첫 후보가 땅 불빛이었으면: 짝이 더 많고 더 위쪽인 후보가 하늘
        if len(c[1]) > len(sky[1]) and c[1][:, 1].mean() < sky[1][:, 1].mean():
            sky = c
    final = _refine_curved(sky[0], p_ref, p_img, ref_y.shape, rounds)
    finds, ground = ground, None
    sky_low = np.percentile(sky[1][:, 1], 90)
    for c in (sorted(cands, key=lambda c: -len(c[1])) if finds else []):
        med = np.median(c[2] - c[1], axis=0)
        below = np.percentile(c[1][:, 1], 10) > sky_low
        off_sky = np.median(np.linalg.norm(final(c[1]) - c[2], axis=1)) > PAIR_RADIUS
        if c is not sky and below and off_sky:
            ground = med if np.abs(med).max() >= GROUND_MIN_PX else None   # 가만있는 땅 불빛(0 둘레)은 그대로
            break
    if _stretch(sky[0]) > MAX_STRETCH:
        final = _still(ground)
    return final, ground


def _stretch(affine):
    """아핀이 하늘을 늘이거나 줄이는 정도(1 에서 가장 먼 특이값 차)."""
    sv = np.linalg.svd(affine.params[:2, :2], compute_uv=False)
    return float(np.abs(sv - 1).max())


def _still(ground):
    """하늘을 안 옮김: 땅만 옮길 게 있으면 제자리 변환(땅 밀림은 살림), 없으면 None."""
    return None if ground is None else (lambda p: p)


def _shrink(y, k):
    h, w = y.shape[0] // k, y.shape[1] // k
    return y[:h * k, :w * k].reshape(h, k, w, k).mean((1, 3), dtype=np.float64)


def keep_sky(ref_y, img_y, tform, mask, ground=None):
    """옮겨 본 하늘이 안 옮긴 것보다 기준 장과 크게 어긋나면 안 옮김(_still). 별이 없어 엉뚱한 무늬로 맞춘 경우
    (새벽 0969: 능선 띠에만 짝 → 위쪽 하늘을 수만 화소 옮김) — 정해 둔 거리 대신 그 장 스스로 비교.
    CHECK_W 폭 근처로 줄인 Y 에서, 하늘 지도 ≥ 0.5 칸만."""
    if tform is None:
        return None
    k = max(1, int(ref_y.shape[1] / CHECK_W + 0.5))
    r, g, m = _shrink(ref_y, k), _shrink(img_y, k), _shrink(mask, k) >= 0.5
    if not m.any():
        return tform
    h, w = r.shape
    yy, xx = np.mgrid[0:h, 0:w]
    c = (k - 1) / 2
    q = tform(np.stack([xx.ravel() * k + c, yy.ravel() * k + c], 1).astype(np.float64))
    moved = ndimage.map_coordinates(g, [(q[:, 1] - c) / k, (q[:, 0] - c) / k], order=1, mode="nearest").reshape(h, w)
    e_moved = float(((r - moved)[m] ** 2).sum())
    e_still = float(((r - g)[m] ** 2).sum())
    return _still(ground) if e_moved > CHECK_WORSE ** 2 * e_still else tform


def sky_transform(ref_y, img_y, reach=VOTE_RADIUS, p_ref=None, p_img=None):
    """ref 좌표 → img 좌표 변환(아핀 → 별 많으면 3차 곡면). reach = 두 장 사이 최대 밀림(픽셀). 별이 모자라면 None.
    p_ref·p_img = 미리 찾은 별 자리(긴 영상에서 장마다 한 번만 찾게)."""
    return sky_and_ground(ref_y, img_y, reach, p_ref, p_img)[0]


class CurvedSky:
    """하늘 움직임을 3차 곡면으로: 어안·초광각 렌즈는 가장자리가 휘어서 한 장짜리 아핀으론 안 맞음
    (어안이면 몇 장만 떨어져도 가장자리 별이 아핀으론 몇 화소 어긋나고 곡면으론 거의 맞음)."""

    def __init__(self, cx, cy, shape):
        self.cx, self.cy, self.h, self.w = cx, cy, shape[0], shape[1]

    def terms(self, p):
        x = p[:, 0] / self.w * 2 - 1
        y = p[:, 1] / self.h * 2 - 1
        return np.stack([x ** i * y ** j for i in range(CURVE_DEGREE + 1) for j in range(CURVE_DEGREE + 1 - i)], 1)

    def __call__(self, p):
        a = self.terms(p)
        return p + np.stack([a @ self.cx, a @ self.cy], 1)


def _refine_curved(start, p_ref, p_img, shape, rounds=1):
    """지금 모델로 짝 → 3차 곡면(튀는 짝은 몇 번 걸러 냄), rounds 번. 짝이 모자라면 그 앞 모델 그대로."""
    if start is None:
        return None
    model = start
    for _ in range(rounds):
        src, dst = _pairs(p_ref, p_img, model, PAIR_RADIUS)
        if len(src) < CURVE_MIN_PAIRS:
            return model
        m = CurvedSky(None, None, shape)
        a = m.terms(src)
        keep = np.ones(len(src), bool)
        for _ in range(4):
            m.cx = np.linalg.lstsq(a[keep], (dst - src)[keep, 0], rcond=None)[0]
            m.cy = np.linalg.lstsq(a[keep], (dst - src)[keep, 1], rcond=None)[0]
            err = np.linalg.norm(m(src) - dst, axis=1)
            keep = err < 3 * np.median(err) + 0.3
        model = m
    return model


def scaled(m, g):
    """p + g·(m(p) − p): 한 장 사이 하늘 움직임을 g 장 사이로 늘림(음수 = 반대쪽)."""
    return lambda p: p + g * (m(p) - p)


def sky_grid_points(cands, sky, shift=(0.0, 0.0), count=GRID_COUNT):
    """하늘 지도(≥ 0.5) 안 별 후보를 24×16 칸마다 밝은 순 count/(칸 수) 개씩(칸 차례). shift = 이 장 좌표 − 지도 좌표."""
    pts, px, v = cands
    h, w = sky.shape
    sy = np.clip(np.round(px[:, 1] - shift[1]).astype(int), 0, h - 1)
    sx = np.clip(np.round(px[:, 0] - shift[0]).astype(int), 0, w - 1)
    ok = sky[sy, sx] >= 0.5
    cell = (px[:, 1] * GRID_Y // h) * GRID_X + px[:, 0] * GRID_X // w
    per = max(1, count // (GRID_X * GRID_Y))
    idx = np.nonzero(ok)[0]
    o = idx[np.argsort(cell[idx], kind="stable")]       # 칸 차례, 칸 안은 밝은 순(후보가 이미 밝은 순)
    c = cell[o]
    rank = np.arange(len(o)) - np.searchsorted(c, c, "left")
    return pts[o[rank < per]]


def holds(near, ratio, p_ref, p_img, off=(0.0, 0.0)):
    """near 를 ratio 배 늘린 움직임(+ off 비킴)으로 p_img 별이 짝지어지는 비율(p_ref 기준)."""
    if len(p_ref) == 0 or len(p_img) == 0:
        return 0.0
    o = np.asarray(off, dtype=np.float64)
    return len(_pairs(p_ref, p_img, lambda p: scaled(near, ratio)(p) + o, PAIR_RADIUS)[0]) / len(p_ref)


def luck_times(near, ratio, p_ref, p_img):
    """near 를 ratio 배 늘려 다른 장을 내다본 짝 ÷ 우연(LUCK_SHIFT 비켜 본 짝, 적어도 1개)."""
    luck = max([1.0 / max(1, len(p_ref))] + [holds(near, ratio, p_ref, p_img, o) for o in
                                             ((LUCK_SHIFT, 0.0), (-LUCK_SHIFT, 0.0), (0.0, LUCK_SHIFT), (0.0, -LUCK_SHIFT))])
    return holds(near, ratio, p_ref, p_img) / luck


def trusted(near, ratio, p_ref, p_img):
    """near 를 ratio 배 늘려 다른 장을 내다본 짝이 우연의 LUCK_TIMES 배를 넘나."""
    return luck_times(near, ratio, p_ref, p_img) >= LUCK_TIMES


def window_trusted(near, off, offsets, p_ref, p_imgs):
    """off 장 움직임 near 로 창 안 다른 장(offsets)을 다 내다본 luck_times 의 기하평균이 WINDOW_LUCK 이상인가. 내다볼 장 없으면 None.
    흘러가는 구름도 한두 장은 우연보다 잘 맞아(2~5배) 한 장만 내다보면 장마다 판단이 갈림."""
    r = [luck_times(near, o / off, p_ref, p) for o, p in zip(offsets, p_imgs) if o != off and abs(o / off) <= WINDOW_LOOK]
    if not r:
        return None
    return float(np.exp(np.mean(np.log(np.maximum(r, 1e-3))))) >= WINDOW_LUCK


def plausible(m, sky):
    """하늘 변환이 '하늘이 돈 것' 일 수 있나: 하늘 지도 64 화소마다 움직임을 원근 변환(8개 값, 최소제곱)으로 맞춘 나머지(정렬 90% 자리)가
    max(짝 반지름, VIEW_SHARE × 움직임 가운데값) 이하. 짝이 많은 구름 결에 3차 곡면이 맞춰지면 하늘 한쪽은 12px·다른 쪽은 수백 px 를 옮김."""
    ys, xs = np.nonzero(sky[::64, ::64] >= 0.5)
    if len(ys) < 8:
        return True
    p = np.stack([xs * 64, ys * 64], 1).astype(np.float64)
    q = m(p)
    s = float(p.max())
    x, y, u, v = p[:, 0] / s, p[:, 1] / s, q[:, 0] / s, q[:, 1] / s
    o, z = np.ones_like(x), np.zeros_like(x)
    a = np.concatenate([np.stack([x, y, o, z, z, z, -u * x, -u * y], 1), np.stack([z, z, z, x, y, o, -v * x, -v * y], 1)])
    h = np.linalg.lstsq(a, np.concatenate([u, v]), rcond=None)[0]
    w = h[6] * x + h[7] * y + 1
    fu, fv = (h[0] * x + h[1] * y + h[2]) / w, (h[3] * x + h[4] * y + h[5]) / w
    rest = np.sort(np.hypot(fu - u, fv - v) * s)
    move = np.sort(np.linalg.norm(q - p, axis=1))
    return float(rest[int(0.9 * (len(rest) - 1))]) <= max(PAIR_RADIUS, VIEW_SHARE * float(move[len(move) // 2]))


def mirror_gap(plus, minus, sky):
    """±1 움직임 합 |plus(p) − p + minus(p) − p| 의 가운데값(하늘 지도 64 화소마다, 짝수 개면 위쪽 가운데 = C++ 와 같음)."""
    ys, xs = np.nonzero(sky[::64, ::64] >= 0.5)
    if len(ys) == 0:
        return 0.0
    p = np.stack([xs * 64, ys * 64], 1).astype(np.float64)
    d = np.sort(np.linalg.norm(plus(p) + minus(p) - 2 * p, axis=1))
    return float(d[len(d) // 2])


def chain_sky(near, ratio, p_ref, p_img, shape):
    """디딤돌: 가까운 이웃 모델을 ratio 배 늘린 것에서 출발해 짝 → 곡면 CHAIN_ROUNDS 번."""
    return _refine_curved(scaled(near, ratio), p_ref, p_img, shape, CHAIN_ROUNDS)


def warp(img, tform):
    """img를 ref 자리로: 결과(p) = img(tform(p)). 쌍선형 보간 — 3차 보간과 노이즈·별 밝기는 거의 같고 맞추기가 빠름."""
    h, w = img.shape[:2]
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    pts = tform(np.stack([xx.ravel(), yy.ravel()], -1))
    coords = [pts[:, 1].reshape(h, w), pts[:, 0].reshape(h, w)]
    return np.stack([ndimage.map_coordinates(img[..., c], coords, order=WARP_ORDER, mode="nearest")
                     for c in range(img.shape[2])], -1).astype(np.float32)


def flow_warp(img, flow):
    """flow (H, W, 2) = 픽셀마다 (dx, dy). 하늘 옮기기와 같은 쌍선형(엔진과 같음)."""
    h, w = img.shape[:2]
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    coords = [yy + flow[..., 1], xx + flow[..., 0]]
    return np.stack([ndimage.map_coordinates(img[..., c], coords, order=WARP_ORDER, mode="nearest")
                     for c in range(img.shape[2])], -1).astype(np.float32)


# ---------- 하늘과 땅 나누기 ----------

def _block_err(a, b):
    e = ndimage.uniform_filter((a - b) ** 2, MASK_BLOCK)
    return e[MASK_BLOCK // 2::MASK_BLOCK, MASK_BLOCK // 2::MASK_BLOCK]


def _detail(y):
    """잔무늬만(1~3화소 띠): 가장 고운 1화소 잡음은 뺌 — 옮긴 장은 쌍선형 보간으로 고운 잡음이 줄어
    무늬 없는 땅도 '옮긴 쪽이 더 맞다'(하늘)로 읽혔음."""
    return ndimage.gaussian_filter(y, 1.0) - ndimage.gaussian_filter(y, DETAIL_SCALE)


def sky_evidence(ref_y, sky_warped_y, still_y):
    """칸마다 '하늘처럼 움직였다' 증거. +면 하늘, −면 땅, 0 근처면 무늬가 없어 모름.
    잔무늬(별·능선)만 비교: 지평선 노을빛 같은 완만한 밝기는 땅에 붙어 있어 하늘을 땅으로 착각하게 만듦.
    still_y = 땅 움직임대로 옮긴 장(땅이 가만있으면 그대로)."""
    r, w, s = _detail(ref_y), _detail(sky_warped_y), _detail(still_y)
    return np.log(_block_err(r, s) + 1e-12) - np.log(_block_err(r, w) + 1e-12)


def sky_mask(evidence_sum, shape):
    """여러 장 증거 합 → 0~1 하늘 지도(경계는 부드럽게).
    풍경 별 사진 규칙: 세로줄마다 '위는 하늘, 아래는 땅'으로 가르는 한 줄을 고름 — 위쪽 칸들이 하늘 쪽,
    아래쪽 칸들이 땅 쪽에 가장 많이 들어맞는 자리. 칸 하나가 잘못 읽혀도 경계가 크게 안 흔들림.
    무늬가 없어 모르는 칸(능선 위 노을빛, 산 속 어두운 곳)은 점수 0이라 판단에 안 끼어듦."""
    vote = np.clip(ndimage.gaussian_filter(evidence_sum, 0.5) / SURE, -1, 1)
    vote = np.where(np.abs(vote) < 1, 0.0, vote)
    above = np.vstack([np.zeros((1, vote.shape[1])), np.cumsum(vote, axis=0)])
    below = above[-1:] - above
    score = above - below
    low = score.shape[0] - 1 - np.argmax(score[::-1], axis=0)   # 이 줄 위 = 하늘. 같은 점수면 가장 아래 줄(확실한 땅 바로 위)
    high = np.argmax(score, axis=0)                              # 같은 점수면 가장 위 줄(마지막 확실한 하늘 바로 아래)
    split = np.where((vote < 0).any(axis=0), low, high)          # 땅 증거가 하나도 없는 세로줄(무늬 없는 어두운 땅)만 위로
    #   — 아래 규칙만 쓰면 그 세로줄이 통째 하늘이 되어 땅이 별 따라 끌림
    split = ndimage.median_filter(split, 7, mode="mirror")   # nearest면 맨 끝 줄이 자기 값을 4번 세서 안 고쳐짐
    rows = np.arange(vote.shape[0])[:, None]
    hard = (rows < split[None, :]).astype(np.float32)
    full = np.kron(hard, np.ones((MASK_BLOCK, MASK_BLOCK), np.float32))
    pad = [(0, max(0, shape[i] - full.shape[i])) for i in range(2)]
    full = np.pad(full, pad, mode="edge")[:shape[0], :shape[1]]
    return np.clip(ndimage.gaussian_filter(full, MASK_FEATHER), 0, 1)


def shifted(img, ground):
    """땅을 카메라 움직임만큼 통째 옮김(None = 그대로)."""
    return img if ground is None else warp(img, lambda p: p + ground)


SHARP_MIN = 0.01        # 별 둘레 지도가 이보다 작은 곳은 쌍선형 그대로


def sharp_map(cands, shape):
    """별 둘레 지도: 별 후보(z > 6) 자리를 5×5 넓히고 1px 흐림(0~1). 쌍선형은 별 꼭대기를 깎아 강하게가 흐린 별을 지움."""
    m = np.zeros(shape, np.float32)
    m[cands[1][:, 1], cands[1][:, 0]] = 1
    return np.clip(ndimage.gaussian_filter(ndimage.maximum_filter(m, 5), 1.0), 0, 1)


def _cubic_at(img, tform, sel, w):
    """sel(평탄 번호) 화소만 Catmull-Rom 4×4 로(칸 번호는 장 안으로 자름)."""
    h = img.shape[0]
    gy, gx = np.divmod(sel, w)
    p = tform(np.stack([gx, gy], -1).astype(np.float64))
    ix, iy = np.floor(p[:, 0]).astype(int), np.floor(p[:, 1]).astype(int)
    tx, ty = (p[:, 0] - ix).astype(np.float32), (p[:, 1] - iy).astype(np.float32)
    k = lambda t: [((-t + 2) * t - 1) * t / 2, ((3 * t - 5) * t * t + 2) / 2, ((-3 * t + 4) * t + 1) * t / 2, (t - 1) * t * t / 2]
    kx, ky = k(tx), k(ty)
    out = np.zeros((len(sel), img.shape[2]), np.float32)
    for j in range(4):
        yy = np.clip(iy - 1 + j, 0, h - 1)
        row = sum(kx[i][:, None] * img[yy, np.clip(ix - 1 + i, 0, w - 1)] for i in range(4))
        out += ky[j][:, None] * row
    return out


def align_sky_ground(ref, img, tform, mask, ground=None, sharp=None):
    """하늘은 별 따라 옮기고, 땅은 그대로(카메라가 움직였으면 ground 만큼 옮김). mask = 1 하늘.
    sharp(별 둘레 지도) 가 있으면 거기만 하늘 쪽을 3차로 섞음."""
    if tform is None:
        return img
    m = mask[..., None]
    sky = warp(img, tform)
    if sharp is not None:
        sel = np.nonzero((sharp.ravel() > SHARP_MIN) & (mask.ravel() != 0))[0]
        flat = sky.reshape(-1, sky.shape[2])
        k = sharp.ravel()[sel, None]
        flat[sel] += k * (_cubic_at(img, tform, sel, img.shape[1]) - flat[sel])
    return m * sky + (1 - m) * shifted(img, ground)


# ---------- 조각마다(움직이는 물체) ----------

def _down2(x):
    h, w = x.shape[0] // 2 * 2, x.shape[1] // 2 * 2
    return x[:h, :w].reshape(h // 2, 2, w // 2, 2).mean(axis=(1, 3))


def _max2(x):
    h, w = x.shape[0] // 2 * 2, x.shape[1] // 2 * 2
    return x[:h, :w].reshape(h // 2, 2, w // 2, 2).max(axis=(1, 3))


def _agg(s):
    """조각마다 차이 합 + 둘레 조각(같은 후보 칸) 차이 합. 가장자리는 끝 조각을 늘림. 더하는 순서는 flow.cpp 와 같음."""
    ny, nx = s.shape
    p = np.pad(s, AGG, mode="edge")
    out = np.zeros_like(s)
    for dy in range(2 * AGG + 1):
        for dx in range(2 * AGG + 1):
            out = out + p[dy:dy + ny, dx:dx + nx]
    return out


def _block_sad(ref, img, vec, block):
    """블록마다 후보 이동 vec(블록별 (dx, dy) 정수)에서 차이 합."""
    nby, nbx = vec.shape[:2]
    by, bx = np.mgrid[0:nby, 0:nbx]
    oy, ox = np.mgrid[0:block, 0:block]
    ry = (by * block)[..., None, None] + oy
    rx = (bx * block)[..., None, None] + ox
    iy = np.clip(ry + vec[..., 1, None, None], 0, img.shape[0] - 1)
    ix = np.clip(rx + vec[..., 0, None, None], 0, img.shape[1] - 1)
    return np.abs(ref[ry, rx] - img[iy, ix]).sum(axis=(2, 3))


def search_plan(reach):
    """찾는 거리(화소) → 단계마다 찾는 칸 [고운 … 굵은]. 고운 단계들은 ±SEARCH, 맨 굵은 단계만 모자란 만큼(거리 = Σ 칸 × 2^단계)."""
    reach = max(int(reach), 1)
    levels = 1
    while levels < MAX_LEVELS and SEARCH * (2 ** levels - 1) < reach:
        levels += 1
    finer, step = SEARCH * (2 ** (levels - 1) - 1), 2 ** (levels - 1)
    return [SEARCH] * (levels - 1) + [min(max(-(-(reach - finer) // step), 1), SEARCH)]


def local_reach(knob, window):
    """설정 local_reach(0 = 자동) → 찾는 거리. 자동 = 가장 먼 이웃까지 장당 REACH / 2 화소."""
    return knob if knob > 0 else max(REACH, REACH // 2 * ((window - 1) // 2))


def block_motion(ref_y, img_y, block=BLOCK, reach=REACH, still=STILL):
    """굵게 → 곱게 블록 찾기. 돌려줌: 블록마다 (dx, dy) 실수 (nby, nbx, 2)."""
    plan = search_plan(reach)
    levels = len(plan)
    refs, imgs = [ref_y], [img_y]
    rmax, imax, peaks = ref_y, img_y, {}
    for lv in range(1, levels):
        refs.append(_down2(refs[-1]))
        imgs.append(_down2(imgs[-1]))
        rmax, imax = _max2(rmax), _max2(imax)
        if lv >= PEAK_FROM:
            peaks[lv] = (rmax - refs[-1], imax - imgs[-1])

    def cost(lv, cand):
        s = _block_sad(refs[lv], imgs[lv], cand, block)
        if lv in peaks:
            s = s + _block_sad(*peaks[lv], cand, block)
        return _agg(s)

    vec = None
    for lv in reversed(range(levels)):
        r, im = refs[lv], imgs[lv]
        nby, nbx = r.shape[0] // block, r.shape[1] // block
        if vec is None:
            base = np.zeros((nby, nbx, 2), np.int64)
        else:
            # 부모 조각(한 단계 = 절반). 예전 ndimage.zoom(order=0)은 끝 조각이 0으로 떨어지는 경우가 있었음
            py = np.minimum(np.arange(nby) // 2, vec.shape[0] - 1)
            px = np.minimum(np.arange(nbx) // 2, vec.shape[1] - 1)
            base = (vec[py][:, px] * 2).astype(np.int64)
        best_sad = np.full((nby, nbx), np.inf)
        best = base.copy()
        search = plan[lv]
        for dy in range(-search, search + 1):
            for dx in range(-search, search + 1):
                cand = base + np.array([dx, dy])
                sad = cost(lv, cand)
                better = sad < best_sad
                best_sad = np.where(better, sad, best_sad)
                best = np.where(better[..., None], cand, best)
        zero = cost(lv, np.zeros_like(base))
        best = np.where((zero <= best_sad * (1 + still / 100))[..., None], 0, best)
        vec = best.astype(np.float64)
    return vec + _subpixel(refs[0], imgs[0], best, block)


def _subpixel(ref, img, vec, block):
    """최선 주변 SAD로 포물선 맞춰 소수점 이동."""
    off = np.zeros(vec.shape, np.float64)
    for axis in (0, 1):
        step = np.zeros(2, np.int64)
        step[axis] = 1
        s0 = _block_sad(ref, img, vec, block)
        sm = _block_sad(ref, img, vec - step, block)
        sp = _block_sad(ref, img, vec + step, block)
        denom = sm - 2 * s0 + sp
        off[..., axis] = np.where(denom > 0, np.clip(0.5 * (sm - sp) / np.maximum(denom, 1e-12), -0.5, 0.5), 0)
    return off


def dense_flow(vec, shape, block=BLOCK):
    """블록 중심 이동을 픽셀마다로 부드럽게 늘림(블록 경계 계단 없음)."""
    h, w = shape
    yy = (np.arange(h) + 0.5) / block - 0.5
    xx = (np.arange(w) + 0.5) / block - 0.5
    gy, gx = np.meshgrid(np.clip(yy, 0, vec.shape[0] - 1), np.clip(xx, 0, vec.shape[1] - 1), indexing="ij")
    return np.stack([ndimage.map_coordinates(vec[..., c], [gy, gx], order=1, mode="nearest")
                     for c in range(2)], -1).astype(np.float32)


def align_local(ref, img, reach=REACH, still=STILL):
    vec = block_motion(ref[..., 0], img[..., 0], reach=reach, still=still)
    return flow_warp(img, dense_flow(vec, ref.shape[:2])), vec
