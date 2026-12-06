"""밝기 맞추기·깜빡임 잡기(한 부품).

- 화면 전체: 장마다 밝기를 재서, 시간으로 다듬은 곡선에 맞춤. 낮→밤처럼 천천히 바뀌는 건 곡선이 따라가서 그대로 둠.
- 부분: 화면을 칸으로 나눠 칸마다 같은 일. 다듬은 곡선과 real_change 넘게 다른 칸은
  '진짜 변화'(구름 그림자·가로등 켜짐)로 보고 건드리지 않음 → 사용자 손잡이.
밝기는 실제 빛 양(선형)에서 재고 곱해서 고친다.
"""
import numpy as np
from scipy import ndimage

from noise_profile import MAD_TO_SIGMA

WINDOW = 9              # 몇 장에 걸쳐 다듬나
GRID = (6, 10)          # 화면 전체 깜빡임 칸 수(세로, 가로). 부분 깜빡임은 grid_for 로 손잡이 칸 수
REAL_CHANGE = 0.10      # 기본값: 10% 넘게 다른 칸은 진짜 변화로 봄
LO_PCT, HI_PCT = 5, 95  # 별·불빛·검은 곳을 빼고 잼
OUTLIER_K = 3.0
EVENT_MIN = np.log(1.03)    # 이보다 작은 고침은 사건으로 안 봄(조용한 묶음에서 작은 깜빡임까지 놓치지 않게)
EVENT_MAX = np.log(1.25)    # 장 하나가 25% 넘게 튀면 무조건 사건
CELL_SPREAD_FLOOR = 1e-4  # 칸 무게 1/출렁임² 이 0 출렁임에서 무한대 되지 않게
STRUCT_T = 0.04         # 칸 안 밝기 '모양'이 이만큼(로그 퍼짐) 바뀌면 움직임(구름)으로 보고 덜 고침
STRUCT_BLUR = 1.5


def level(lin_y, grid=None):
    """선형 밝기 평균(위아래 5% 뺌). grid면 칸마다."""
    if grid is None:
        lo, hi = np.percentile(lin_y, [LO_PCT, HI_PCT])
        sel = lin_y[(lin_y >= lo) & (lin_y <= hi)]
        return np.array([[sel.mean()]])
    gy, gx = grid
    h, w = lin_y.shape
    out = np.zeros(grid)
    for i in range(gy):
        for j in range(gx):
            cell = lin_y[i * h // gy:(i + 1) * h // gy, j * w // gx:(j + 1) * w // gx]
            out[i, j] = level(cell)[0, 0]
    return out


def smooth_curve(log_levels, window=WINDOW):
    """시간 방향(첫 축)으로 창 평균. 창 가운데에 직선을 맞춘 값과 같아서 천천히 바뀌는 밝기(저녁→밤)는
    그대로 따라가고, 장마다 튀는 깜빡임만 걸러짐. 끝은 직선으로 늘려 붙여 끝에서도 기울기 유지.
    한 장만 크게 튀는 값(차 헤드라이트·번개)은 이웃의 기준을 끌어올리지 않게 빼고 다시 평균(OUTLIER_K).
    계단 같은 진짜 변화는 번지므로, 부분(칸) 보정에서는 real_change로 걸러 안 건드림."""
    first = _window_mean(log_levels, np.ones_like(log_levels), window)
    r = log_levels - first
    spread = MAD_TO_SIGMA * np.median(np.abs(r - np.median(r, axis=0)), axis=0) + 1e-6
    inlier = (np.abs(r) <= OUTLIER_K * spread).astype(log_levels.dtype)
    return _window_mean(log_levels, inlier, window, first)


def _window_mean(x, weight, window, fallback=None):
    half = window // 2
    n = len(x)
    px = _pad_linear(x, half)
    pw = np.concatenate([np.ones_like(weight[:1].repeat(half, 0)), weight, np.ones_like(weight[:1].repeat(half, 0))])
    num = sum(px[k:k + n] * pw[k:k + n] for k in range(window))
    den = sum(pw[k:k + n] for k in range(window))
    out = num / np.maximum(den, 1e-9)
    return out if fallback is None else np.where(den > 0, out, fallback)


def _clipped_window_mean(x, window, d):
    """창 안 장마다 (이웃 − 자기) 차이를 ±d 로 잘라 평균한 값 = 자기 + 잘린 차이 평균. 한 장이 크게 튀어도
    기준을 d 넘게 끌지 못함(윈저화). 끝은 직선으로 늘려 붙임."""
    half = window // 2
    n = len(x)
    px = _pad_linear(x, half)
    diff = sum(np.clip(px[k:k + n] - x, -d, d) for k in range(window))
    return x + diff / window


def _pad_linear(a, half):
    reach = min(half, len(a) - 1)
    shape = (-1,) + (1,) * (a.ndim - 1)
    head = a[:1] - (a[reach] - a[0]) / max(reach, 1) * np.arange(half, 0, -1).reshape(shape)
    tail = a[-1:] + (a[-1] - a[-1 - reach]) / max(reach, 1) * np.arange(1, half + 1).reshape(shape)
    return np.concatenate([head, a, tail])


def gains(levels, window=WINDOW, real_change=None, confidence=None, limit=None):
    """levels (T, gy, gx) → 곱할 값 (T, gy, gx). real_change 넘는 차이는 1(안 건드림).
    confidence(같은 모양, 0~1)를 주면 그만큼만 고침(구름처럼 모양이 바뀐 칸은 덜).
    limit('한 장 제한')을 주면 기준을 창 안 이웃 장마다 차이를 ±limit 로
    자른 뒤 평균한 값으로 — 한 장이 기준을 limit 넘게 끌지 못함. 진짜 변화 판정은 자르기 전 값으로 한다
    (자른 값은 limit 를 넘을 수 없어 계단을 못 알아봄)."""
    lg = np.log(np.maximum(levels, 1e-9))
    corr = smooth_curve(lg, window) - lg
    use = corr if limit is None else _clipped_window_mean(lg, window, np.log1p(limit)) - lg
    if real_change is not None:
        use = np.where(np.abs(corr) > np.log1p(real_change), 0.0, use)
    corr = use
    if confidence is not None:
        corr = corr * confidence
    return np.exp(corr)


def gain_map(cell_gains, shape):
    """칸 값 → 픽셀마다 부드러운 곱 지도."""
    gy, gx = cell_gains.shape
    yy = np.clip((np.arange(shape[0]) + 0.5) * gy / shape[0] - 0.5, 0, gy - 1)
    xx = np.clip((np.arange(shape[1]) + 0.5) * gx / shape[1] - 0.5, 0, gx - 1)
    gy_, gx_ = np.meshgrid(yy, xx, indexing="ij")
    return ndimage.map_coordinates(np.log(cell_gains), [gy_, gx_], order=1, mode="nearest").astype(np.float32)


def apply_gain(lin_rgb, log_gain):
    """log_gain = 0이면 그대로. 스칼라 또는 (H, W) 지도."""
    g = np.exp(log_gain)
    return lin_rgb * (g[..., None] if np.ndim(g) == 2 else g)


def global_from_cells(cell_levels, window=WINDOW):
    """화면 전체 깜빡임 = 칸마다 고칠 양의 '무게 준' 가운데 값(로그). 가운데 값이라 차 헤드라이트처럼 일부 칸만
    밝아진 장에 하늘까지 어두워지지 않음(전체 평균이면 차 지나갈 때마다 화면이 튐).
    칸 무게 = 1/칸의 시간 출렁임² — 아주 어두워 노이즈로 늘 출렁이는 칸은 덜 믿음. 어두운 가장자리가 반대로 움직이는
    장면에서 한 칸 한 표면 원본보다 출렁임이 커졌음(무게를 주면 원본보다 줄어듦)."""
    lg = np.log(np.maximum(cell_levels, 1e-9))
    corr = (smooth_curve(lg, window) - lg).reshape(len(lg), -1)
    spread = MAD_TO_SIGMA * np.median(np.abs(corr - np.median(corr, axis=0)), axis=0) + CELL_SPREAD_FLOOR
    g = _weighted_median_rows(corr, 1.0 / spread ** 2)
    return np.where(is_event(g), 0.0, g)


def _weighted_median_rows(x, w):
    """줄마다 무게 준 가운데 값: 작은 값부터 무게를 쌓아 절반에 처음 닿는 값."""
    order = np.argsort(x, axis=1)
    cum = np.cumsum(w[order], axis=1)
    k = (cum < 0.5 * cum[:, -1:]).sum(axis=1)
    return np.take_along_axis(x, order, axis=1)[np.arange(len(x)), k]


def is_event(log_corr):
    """평소 깜빡임보다 훨씬 크게 튄 장 = 사건(차가 화면 대부분을 비춤·번개) → 고치지 않음.
    차가 도로를 지나가면 칸 대부분이 크게 밝아져 칸 가운데 값으로도 못 버팀(장 전체를 어둡게 고쳤음)."""
    spread = MAD_TO_SIGMA * np.median(np.abs(log_corr - np.median(log_corr))) + 1e-6
    big = np.abs(log_corr)
    return ((big > OUTLIER_K * spread) & (big > EVENT_MIN)) | (big > EVENT_MAX)


def structure_confidence(lumas, grid=GRID, window=WINDOW):
    """칸마다 '고르게 밝아졌다/어두워졌다(깜빡임)'일수록 1, '모양이 바뀌었다(구름 움직임·물체)'일수록 0.
    lumas (T, H, W) = 화면 전체 보정 뒤 작은 선형 밝기. 앞뒤 평균과의 로그 비율이 칸 안에서 얼마나 고르지 않은지 봄."""
    lg = np.log(np.maximum(ndimage.gaussian_filter(lumas, (0, STRUCT_BLUR, STRUCT_BLUR)), 1e-6))
    ref = ndimage.uniform_filter1d(lg, window, axis=0, mode="nearest")
    d = lg - ref
    t, h, w = d.shape
    gy, gx = grid
    conf = np.zeros((t, gy, gx))
    for i in range(gy):
        for j in range(gx):
            cell = d[:, i * h // gy:(i + 1) * h // gy, j * w // gx:(j + 1) * w // gx].reshape(t, -1)
            conf[:, i, j] = 1.0 / (1.0 + (cell.std(axis=1) / STRUCT_T) ** 2)
    return conf

def even_out(confidence, cloud_even):
    """'구름도 고르게' 손잡이(0~10). 0이면 모양 바뀐 칸은 거의 안 고침(기본),
    10이면 구름 속에서도 칸마다 고르게 고침. 큰 변화 칸을 빼는 real_change는 그대로 둠."""
    if cloud_even <= 0:
        return confidence
    return confidence + (1.0 - confidence) * min(cloud_even, 10.0) / 10.0


MATCH_REACH = 12        # 닮은 장 찾는 범위(앞뒤 장 수)
SHAPE_T = 0.03          # 칸 안 로그 비율 퍼짐이 이만큼이면 무게 e⁻¹ (512×288 밝기, 흐림 1.5 기준)
EVENT_FACTOR = 3        # 이웃 칸이 real_change 의 이 배수 넘게 다르면 기준에서 뺌(사건)
# 아주 어두운 땅 칸은 노이즈·더하기 성분 때문에 d=±1 모양 차이가 늘 SHAPE_T 쯤 → 무게 합이 작아 거의 안 고쳐짐
# (땅 출렁임 그대로). 칸의 평소 모양 차이(d=±1 중앙값)×SHAPE_ADAPT 를 문턱에 더하고, 칸이 늘 튀는 양(장 사이 차이의
# MAD)×SPREAD_K 까지는 real_change·한 장 제한을 느슨하게 → 땅·하늘 출렁임이 줄어듦. 드문 사건(차 불빛)은 MAD 에 안 잡혀
# 문턱 그대로.
# 단, 느슨하게 하는 건 '고르게 늘 깜빡이는' 칸(장 사이 튐의 표준편차/MAD ≈ 1)만. 드문 튐(차 지나가는 도로·구름은 몇 배)은
# TAIL_LO~TAIL_HI 사이에서 0 으로 줄어 지금 그대로.
SHAPE_ADAPT = 2.0
SPREAD_K = 3.0
TAIL_LO, TAIL_HI = 1.3, 2.0


# 지나가는 것(비행기·위성·유성·차 불빛) 빼고 재기: 한 장에만 있는 가는 밝은 선이 칸 밝기를 올려 그 칸 둘레를
# 어둡게 고치던 것 → 앞뒤 장 가운데 값으로 메운 밝기로 칸을 잼.
# 넓게 같이 밝아진 건(깜빡임) 칸 안 가운데 값으로 빠져 안 건드림. 곱은 원래대로 화면 전체에.
PASS_REACH = 2          # 앞뒤 몇 장 가운데 값과 비교
PASS_TILE = 16          # 이 크기 칸 안에서 평소 흔들림(MAD)·깜빡임(가운데 값)을 잼
PASS_Z = 5.0            # 평소 흔들림의 이 배 넘게 밝으면 지나가는 것
PASS_MIN = np.log(1.03)  # 그리고 3% 넘게
PASS_GROW = 2           # 찾은 자리 둘레 이만큼(화소) 넓혀 번진 가장자리까지


def without_passing(lumas):
    """(T, H, W) 선형 밝기 → 지나가는 것을 앞뒤 장 가운데 값(× 그 칸 깜빡임)으로 메운 새 배열. 3장 미만이면 그대로."""
    t, h, w = lumas.shape
    if t < 3:
        return lumas
    lg = np.log(np.maximum(lumas.astype(np.float64), 1e-7))
    out = lumas.copy()
    grow = np.ones((2 * PASS_GROW + 1, 2 * PASS_GROW + 1), bool)
    for f in range(t):
        ks = [k for k in range(f - PASS_REACH, f + PASS_REACH + 1) if k != f and 0 <= k < t]
        med = np.median(lg[ks], axis=0)
        spread = MAD_TO_SIGMA * np.median(np.abs(lg[ks] - med), axis=0)   # 그 화소의 앞뒤 장 흔들림(반짝이는 별·어두운 땅)
        r = lg[f] - med
        hot = np.zeros((h, w), bool)
        base = np.zeros((h, w))
        for y in range(0, h, PASS_TILE):
            for x in range(0, w, PASS_TILE):
                c = r[y:y + PASS_TILE, x:x + PASS_TILE]
                m = np.median(c)
                s = MAD_TO_SIGMA * np.median(np.abs(c - m))
                sp = spread[y:y + PASS_TILE, x:x + PASS_TILE]
                hot[y:y + PASS_TILE, x:x + PASS_TILE] = c - m > np.maximum(PASS_Z * np.maximum(s, sp), PASS_MIN)
                base[y:y + PASS_TILE, x:x + PASS_TILE] = m
        if hot.any():
            hot = ndimage.binary_dilation(hot, grow)
            out[f] = np.where(hot, np.exp(med + base), lumas[f])
    return out


def grid_for(shape, cells_x):
    """가로 칸 수 → (세로, 가로). 세로는 화면 비율대로(16:9, 10 → 6×10 = GRID)."""
    h, w = shape
    return max(1, round(cells_x * h / w)), cells_x


def pair_shape_diff(lumas, reach=MATCH_REACH, grid=GRID):
    """(T, 2·reach+1, gy, gx): 장 f 와 f+d 의 칸 안 로그 비율 퍼짐(모양 차이). 범위 밖은 inf."""
    lg = np.log(np.maximum(ndimage.gaussian_filter(lumas, (0, STRUCT_BLUR, STRUCT_BLUR)), 1e-6))
    t, h, w = lg.shape
    gy, gx = grid
    out = np.full((t, 2 * reach + 1) + tuple(grid), np.inf)
    for di, d in enumerate(range(-reach, reach + 1)):
        lo, hi = max(0, -d), min(t, t - d)
        if hi <= lo:
            continue                                   # 영상이 reach 보다 짧음
        diff = lg[lo + d:hi + d] - lg[lo:hi]
        for i in range(gy):
            for j in range(gx):
                cell = diff[:, i * h // gy:(i + 1) * h // gy, j * w // gx:(j + 1) * w // gx].reshape(hi - lo, -1)
                out[lo:hi, di, i, j] = cell.std(axis=1)
    return out


def matched_gains(levels, lumas, reach=MATCH_REACH, real_change=REAL_CHANGE, limit=None, cloud_even=0.0, grid=GRID):
    """부분 깜빡임: 칸마다 앞뒤 reach 장 중 '모양이 닮은 장'(밝기 비율이 칸 안에서 고른 장)만 무겁게 써서
    기준을 가중 직선 맞춤으로 잡음 → 맑은 칸은 저절로 긴 창(깜빡임이 기준에 덜 섞임), 구름 칸은 짧은 창.
    levels (T, gy, gx) = 화면 전체 보정 뒤 칸 밝기, lumas (T, H, W) = 같은 보정 뒤 작은 선형 밝기.
    real_change 넘게 고칠 칸은 진짜 변화로 보고 안 건드림(0 = 끔), limit = 이웃 한 장이 끌 수 있는 최대(한 장 제한).
    cloud_even(0~10) 키우면 모양이 조금 바뀐 장도 섞음(구름 속까지 고르게, 대신 구름 망침 늘어남).
    칸마다 따로 고치면 구름·맑은 하늘 깜빡임과 차 불빛에 자동 노출이 흔들린 하늘 출렁임이 줄고, 깜빡임 없는 구름은 조금 망침."""
    lg = np.log(np.maximum(levels, 1e-9))
    sd = pair_shape_diff(lumas, reach, grid)
    spread, gate = cell_spread(lg)
    usual = np.median(np.minimum(sd[:, reach - 1], sd[:, reach + 1]), axis=0)   # 칸의 평소 모양 차이(이웃 장)
    usual = np.where(gate > 0, usual * gate, 0.0)   # 한 장뿐이면 이웃 차이가 무한대 → 0 곱이 NaN 이 됨
    shape_t = np.sqrt((SHAPE_T * (1 + cloud_even / 5)) ** 2 + (SHAPE_ADAPT * usual) ** 2)
    spread = SPREAD_K * spread * gate
    big = np.maximum(np.log1p(real_change), spread) if real_change else np.full_like(spread, np.inf)
    lim = np.maximum(np.log1p(limit), spread) if limit else None
    t = len(lg)
    corr = np.zeros_like(lg)
    for f in range(t):
        ks = np.arange(max(0, f - reach), min(t, f + reach + 1))
        dt = (ks - f).astype(float)[:, None, None]
        y = lg[ks] - lg[f]
        w = np.exp(-(sd[f, ks - f + reach] / shape_t) ** 2)
        w = np.where(np.abs(y) > EVENT_FACTOR * big, 0.0, w)
        if lim is not None:
            y = np.clip(y, -lim, lim)
        a, res, _ = _line_fit(w, dt, y)
        wl, wr = np.where(dt <= 0, w, 0.0), np.where(dt >= 0, w, 0.0)
        al, rl, nl = _line_fit(wl, dt, y)
        ar, rr, nr = _line_fit(wr, dt, y)
        rl, rr = np.where(nl > SIDE_MIN_W, rl, np.inf), np.where(nr > SIDE_MIN_W, rr, np.inf)
        q = res / np.maximum(np.minimum(rl, rr), 1e-12)
        s = np.clip((q - SIDE_LO) / (SIDE_HI - SIDE_LO), 0.0, 1.0)
        a = a + s * (np.where(rl <= rr, al, ar) - a)
        corr[f] = np.where(np.abs(a) > big, 0.0, a)
    return np.exp(corr)


# 한쪽 맞춤: 가로등 켜짐 같은 계단이 앞뒤 장을 휘게 하던 것 → 양쪽 직선이 크게 어긋나면
# 앞쪽만·뒤쪽만 맞춘 것 중 덜 어긋난 쪽을 씀. 문턱 하나(2배)로 갈아타면 노이즈로 장마다 갈려 칸이 튀어서
# SIDE_LO~SIDE_HI 배 사이에서 차츰 옮김.
SIDE_LO, SIDE_HI = 1.5, 2.5   # 양쪽 어긋남 / 덜 어긋난 한쪽 어긋남
SIDE_MIN_W = 3.0        # 한쪽 무게 합이 이만큼 넘어야 후보


# 수축: 칸이 작으면 칸 밝기 재기 노이즈까지 고쳐 가만있는 장면에 새 얼룩 → 칸마다 재기 노이즈 σ 를
# 바둑판 두 반의 차이로 재서, 고칠 양이 σ 에 비해 뚜렷한 만큼만 남김(진짜 깜빡임 잡기는 같거나 나음).
SHRINK_C = 1.0          # 무게 = m / (m + SHRINK_C·σ²)
SHRINK_HALF = 3         # m = 앞뒤 이만큼 장의 고칠 양² 평균


def cell_noise(lumas, grid):
    """(T, H, W) → 칸마다 칸 밝기 재기 노이즈(로그 σ, (gy, gx)). 칸을 바둑판 두 반으로 나눠 level 처럼 잰 밝기의 로그 차이가
    장마다 바뀌는 양: 깜빡임은 두 반에 같이 걸려 빠지고 노이즈만 남음. 반쪽 분산 2v, 두 반 차이 4v, 장 사이 8v → MAD/√8."""
    t, h, w = lumas.shape
    gy, gx = grid
    yy, xx = np.mgrid[0:h, 0:w]
    chk = (yy + xx) % 2 == 0
    out = np.zeros(grid)
    for i in range(gy):
        for j in range(gx):
            sl = (slice(i * h // gy, (i + 1) * h // gy), slice(j * w // gx, (j + 1) * w // gx))
            c = lumas[:, sl[0], sl[1]].reshape(t, -1).astype(np.float64)
            m = chk[sl].reshape(-1)
            lo, hi = np.percentile(c, [LO_PCT, HI_PCT], axis=1, keepdims=True)
            ok = (c >= lo) & (c <= hi)
            a = np.log(np.maximum((c * (ok & m)).sum(1) / np.maximum((ok & m).sum(1), 1), 1e-9))
            b = np.log(np.maximum((c * (ok & ~m)).sum(1) / np.maximum((ok & ~m).sum(1), 1), 1e-9))
            d = np.diff(a - b)
            out[i, j] = MAD_TO_SIGMA * np.median(np.abs(d - np.median(d))) / np.sqrt(8) if len(d) else 0.0
    return out


def shrink(cell_gains, sigma):
    """칸 곱 (T, gy, gx) → σ 에 비해 뚜렷한 만큼만 남긴 곱. σ = 0 이면 그대로."""
    d = np.log(cell_gains)
    m = ndimage.uniform_filter1d(d * d, 2 * SHRINK_HALF + 1, axis=0, mode="nearest")
    return np.exp(d * m / (m + SHRINK_C * sigma[None] ** 2 + 1e-18))


# 두 단계 부분 깜빡임의 잔 칸 나머지: 위너 수축(노이즈만이면 0) × (1 − 움직임 몫)^FINE_GATE_POWER.
# 움직임 몫 φ = 앞뒤 2장 모양 차이²가 1장보다 커지는 몫(노이즈는 간격과 무관, 흐르는 무늬는 간격 따라 커짐) ÷ 1장 몫.
# 지수가 클수록 흐르는 구름(φ 큼)은 덜 건드리고 맑은 하늘(φ 거의 0)은 그대로 고침.
FINE_GATE_POWER = 8


def fine_residual(d, sigma, sd):
    """d (T, gy, gx) 잔 칸 로그 고칠 양, sigma (gy, gx) 칸 재기 노이즈, sd = pair_shape_diff(…, MATCH_REACH) → 남길 로그 양."""
    m = ndimage.uniform_filter1d(d * d, 2 * SHRINK_HALF + 1, axis=0, mode="nearest")
    n2 = sigma[None] ** 2
    sig = np.maximum(m - n2, 0)
    d = d * sig / (sig + n2 + 1e-18)
    r = (sd.shape[1] - 1) // 2
    u1 = np.minimum(sd[:, r - 1], sd[:, r + 1]) ** 2
    u2 = np.minimum(sd[:, r - 2], sd[:, r + 2]) ** 2
    u1, u2 = (ndimage.median_filter(np.where(np.isfinite(u), u, 0.0), (2 * MATCH_REACH + 1, 1, 1), mode="nearest")
              for u in (u1, u2))
    phi = np.clip(np.maximum(u2 - u1, 0) / 3 / np.maximum(u1, 1e-18), 0, 1)
    return d * (1 - phi) ** FINE_GATE_POWER


def cell_centers(shape, grid):
    """칸마다 가운데 화소 (줄 번호들, 칸 번호들) — 굵은 칸 지도를 잔 칸 값으로 읽을 자리."""
    h, w = shape
    gy, gx = grid
    return (np.array([(i * h // gy + (i + 1) * h // gy) // 2 for i in range(gy)]),
            np.array([(j * w // gx + (j + 1) * w // gx) // 2 for j in range(gx)]))


def _line_fit(w, dt, y):
    """가중 직선 맞춤 → (dt=0 값, 무게 준 어긋남 RMS, 무게 합)."""
    s0, s1, s2 = w.sum(0), (w * dt).sum(0), (w * dt * dt).sum(0)
    t0, t1 = (w * y).sum(0), (w * dt * y).sum(0)
    det = s0 * s2 - s1 * s1
    ok = det > 1e-6 * s0 ** 2
    s0c = np.maximum(s0, 1e-12)
    a = np.where(ok, (s2 * t0 - s1 * t1) / np.maximum(det, 1e-12), t0 / s0c)
    b = np.where(ok, (s0 * t1 - s1 * t0) / np.maximum(det, 1e-12), 0.0)
    res = np.sqrt((w * (y - a - b * dt) ** 2).sum(0) / s0c)
    return a, res, s0


def cell_spread(lg):
    """(칸이 늘 튀는 양 = 장 사이 로그 차이의 MAD/√2, 고른 깜빡임 정도 0~1 = 표준편차/MAD 가 TAIL_LO 아래면 1, TAIL_HI 위면 0)."""
    d = np.diff(lg, axis=0) / np.sqrt(2)
    mad = MAD_TO_SIGMA * np.median(np.abs(d - np.median(d, axis=0)), axis=0)
    ratio = d.std(axis=0) / np.maximum(mad, 1e-9)
    return mad, np.clip((TAIL_HI - ratio) / (TAIL_HI - TAIL_LO), 0.0, 1.0)
