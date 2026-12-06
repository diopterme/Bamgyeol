"""여러 장 겹치기: 그냥 평균 · 강하게(튀는 값 빼고 평균) · 섬세하게(비슷한 것만 섞기) · 별 궤적.

모든 장은 이미 기준 장에 맞춰져 있다고 본다. 사진은 Y·Cb·Cr (H, W, 3).
"""
import numpy as np
from scipy import ndimage

from noise_profile import MAD_TO_SIGMA, measure, sigma_map
from pyramid import blur

N_BINS = 24
MIN_PIX = 200
REJECT_K = 3.0
REJECT_ITERS = 3
SIMILAR_T = 2.0         # 차이가 노이즈의 이 배수 안이면 '같은 것'으로 보고 다 섞음
SIMILAR_PATCH = 5
# 움직인 구름이 섞여 경계가 딱딱한 얼룩이 됨 → 넓게 보고 비교 + 무게를 부드럽게.
COARSE_SIZE = 15
COARSE_CAP = 0.7
WEIGHT_BLUR = 2.0
LOW_Q = 20
LOW_Q_SCALE = 0.2533    # 고른 노이즈 |N(0,1)|의 아래 20% 지점
CAP_SPATIAL = 2.5       # 장끼리 잰 픽셀 σ 가 한 장 안 가장 고운 대역 σ 의 이 배를 넘으면 눌러 씀(보통은 PIXEL_FROM_FINEST 배)
LEVELS = 5
DETAIL_PATCH = 3
PIXEL_FROM_FINEST = 1.7  # 장끼리 잰 픽셀 σ ≈ 한 장 안 가장 고운 대역 σ × 이 값
DETAIL_TOP = 1.5         # 결 어긋남 표 상한 = 노이즈만 있을 때 값의 이 배
STAT_SAMPLES = 2_000_000
SIGMA_FLOOR = 1e-5     # 완전히 고른 곳(검게 눌린 곳·포화)에서 σ=0 → 0/0 막음
LIGHT_SMOOTH = 8        # 밝기 칸 맞추기: 칸 평균을 가우스 8칸으로 이음
LIGHT_CLIP = (0.66, 1.5)
EVEN_BLOCK = 32         # 고르게 다듬기: 한 장 노이즈를 재는 구역(픽셀)
EVEN_MIN = 0.8
# 강하게: 넓게 흐린 밝기가 장마다 고루 달라지는 곳(흘러가는 구름·물결·바람 탄 나무). 장끼리 퍼짐(가운데 절대 편차)이
# 픽셀 σ 의 MOVE_LO 배부터 MOVE_LO+MOVE_SPAN 배까지 차츰 '움직임'으로 봄(가만있는 하늘은 거의 다 MOVE_LO 아래,
# 흐르는 구름은 그 위). 비행기처럼 한 장에만 있는 것은 퍼짐(가운데 값)에 안 걸려 그대로 지워짐.
MOVE_LO = 0.3
MOVE_SPAN = 0.3
MOVE_BOX = 7            # 절반 크기에서 넓게 흐리는 칸(원래 크기 14화소)
# 움직이는 곳 시간 평균은 하늘 안 옮긴 이웃으로 하되, 하늘에 맞춰 옮겨야 점이 또렷해지는 곳(별)은 옮긴 쪽 그대로: 시간 삼각 평균의
# 점 또렷함(화소 − 3×3 평균)이 옮긴 쪽에서 σ/√7 의 STAR_LO 배부터 STAR_LO+STAR_SPAN 배 더 크면 차츰 별로 보고 둘레 1칸(절반 크기)까지.
# (별은 대부분 이 범위 위, 별 없는 하늘·해 질 녘 구름은 거의 다 아래)
STAR_LO = 1.5
STAR_SPAN = 1.5


def _binned(values, guide, stat, out_guide=None, top=None):
    """밝기 구간마다 stat(그 구간 값들) → 픽셀마다 지도(구간 사이는 이어서). out_guide 를 주면 그 밝기로 지도를 만듦.
    top(구간 가운데 밝기들) 을 주면 표를 그 값 아래로 누름.
    구간 통계는 고르게 솎은 STAT_SAMPLES 개로만 잼(4K 4장이면 3700만 개 → 속도 10배, 구간마다 수만 개라 값은 같음)."""
    step = max(1, values.size // STAT_SAMPLES)
    values, out_guide, guide = values[::step], guide if out_guide is None else out_guide, guide[::step]
    edges = np.percentile(guide, np.linspace(0.5, 99.5, N_BINS + 1))
    which = np.clip(np.digitize(guide, edges) - 1, 0, N_BINS - 1)
    out = np.full(N_BINS, np.nan)
    for i in range(N_BINS):
        v = values[which == i]
        if v.size >= MIN_PIX:
            out[i] = stat(v)
    ok = np.isfinite(out)
    if not ok.any():
        raise ValueError("노이즈를 잴 픽셀이 모자랍니다")
    centers = 0.5 * (edges[:-1] + edges[1:])
    table = np.interp(np.arange(N_BINS), np.nonzero(ok)[0], out[ok])
    if top is not None:
        table = np.minimum(table, top(centers))
    return np.interp(out_guide, centers, table).astype(np.float32)


def binned_stats(values, guide, med_top=None, sig_top=None):
    """밝기 구간마다 values의 가운데 값과 퍼짐(MAD로 잰 σ) → 픽셀마다 지도 둘. 튀는 값엔 휘둘리지 않음."""
    med = _binned(values, guide, np.median, top=med_top)
    sig = _binned(values, guide, lambda v: MAD_TO_SIGMA * np.median(np.abs(v - np.median(v))), top=sig_top)
    return med, sig


def binned_low_sigma(diff, guide, out_guide=None):
    """밝기 구간마다 |차이|의 아래 20% 지점으로 σ. 가운데 값(50%)보다 훨씬 많이(80%까지) 바뀐 장면에서도 버팀
    (헤드라이트가 화면 대부분을 장마다 다르게 비추면 가운데 값 방식은 노이즈를 몇 배 크게 잼)."""
    return _binned(diff, guide, lambda v: np.percentile(np.abs(v), LOW_Q) / LOW_Q_SCALE, out_guide)


def spatial_cap(ref):
    """한 장 안에서 잰 밝기 노이즈(움직임과 무관) × CAP_SPATIAL — 장끼리 잰 값이 이보다 크면 움직임에 속은 것."""
    luma = ref[..., 0]
    return sigma_map(measure(luma, luma, LEVELS), 0, blur(luma)) * CAP_SPATIAL


def background_guide(ref, others):
    """노이즈를 밝기별로 잴 때 쓰는 밝기 기준 = 여러 장의 가운데 값(배경).
    이 장 밝기로 재면 밝은 구간이 지나가는 차 불빛으로만 채워져 노이즈를 몇 배 크게 잘못 잼
    → 불빛 차이를 노이즈로 보고 섞어 버림(이 장 불빛이 절반 넘게 사라짐)."""
    return blur(np.median([ref[..., 0]] + [o[..., 0] for o in others[:4]], axis=0))


def _noise_maps(ref, others, prep):
    """장끼리 차이(prep 거친 것)로 σ 지도(채널마다).
    밝기 = 밝기 구간마다 |차이| 아래 20% 지점(움직임 80%까지 버팀) → 한 장 안 노이즈 상한으로 누름.
    색 = 밝기 지도 × (색/밝기 비). 비는 밝기가 안 움직인 픽셀에서 색 차이의 표준편차로 잼.
    색을 밝기처럼 재면 안 됨: 영상 색은 값이 0 근처에 뭉쳐 있어(4:2:2·ProRes)
    아래 20% 지점이 거의 0 → Cr σ 를 몇십 배 작게 잼 → 거의 안 섞임. 한 장 안에서 재도 가장 고운 대역이 비어 0."""
    guide = background_guide(ref, others)
    nb = others[:4]
    dy = [prep(o[..., 0] - ref[..., 0]) for o in nb]
    sy = binned_low_sigma(np.concatenate([d.ravel() for d in dy]), np.tile(guide.ravel(), len(nb)), guide)
    still = np.abs(dy[0]) < 2.5 * sy
    if not still.any():   # 이웃이 전부 같은 장(σ 0): 비가 없음 → 색도 바닥으로(NaN 막기)
        return np.stack([sy] + [np.zeros_like(sy)] * (ref.shape[2] - 1), -1)
    base = max(float(np.median(sy[still])), SIGMA_FLOOR)
    maps = [sy]
    for c in range(1, ref.shape[2]):
        dc = prep(nb[0][..., c] - ref[..., c])[still]
        maps.append(sy * float(np.std(dc)) / base)
    return np.stack(maps, -1)


def pixel_noise(ref, others):
    """장끼리 차이로 픽셀 노이즈 σ 지도(채널마다). 차이 = 노이즈 2배 분산 → /√2."""
    sig = _noise_maps(ref, others, lambda d: d) / np.sqrt(2)
    return _capped(sig, ref)


def _capped(sig, ref):
    """한 장 안 밝기 노이즈 상한으로 누름(색도 같은 비율로) — 차 불빛에 속아 크게 잰 것 막기."""
    scale = np.minimum(1.0, spatial_cap(ref) / np.maximum(sig[..., 0], SIGMA_FLOOR))
    return np.maximum(sig * scale[..., None], SIGMA_FLOOR)


def mean(frames):
    return np.mean(frames, axis=0)


ECHO_GATE = 3.0     # 잔상: 바탕보다 노이즈 σ 의 이 배 넘게 밝아야 불빛(아래는 노이즈로 봄)
ECHO_SOFT = 2.0     # 문턱부터 σ 의 이만큼에 걸쳐 차츰 켬


def echo(base, frames, offsets, decay, sigma):
    """잔상: 지금 장은 base(섬세하게 겹친 결과) 그대로 = 100%. 지나간 장(offset < 0)에서 바탕(창 가운데 값)보다
    밝은 불빛만 떼어 한 장 앞설수록 decay 배로 얹고, 더 밝은 쪽을 씀. 앞으로 올 장은 안 씀.
    frames·offsets = 이 장(0) 포함 창 전부(바탕 = 창 전체 가운데 값).
    불빛은 base 위에 얹음(밝기는 바탕·base 중 밝은 쪽을 넘는 만큼만): 바탕 위에 얹으면 걷히는 안개처럼 지금 장이 바탕보다
    어두운 곳에서 문턱을 넘은 화소만 바탕 밝기로 툭 뛰어 화소마다 갈림(자글자글)."""
    bg = np.median(np.stack(frames), axis=0)
    sy = np.maximum(sigma[..., 0], SIGMA_FLOOR)
    out, best = base.copy(), base[..., 0].copy()
    under = bg.copy()
    under[..., 0] = np.maximum(bg[..., 0], base[..., 0])
    for f, d in zip(frames, offsets):
        if d >= 0:
            continue
        g = np.clip((f[..., 0] - bg[..., 0] - ECHO_GATE * sy) / (ECHO_SOFT * sy), 0, 1) * decay ** -d
        cand = base + g[..., None] * (f - under)
        take = (g > 0) & (cand[..., 0] > best)
        out[take] = cand[take]
        best = np.where(take, cand[..., 0], best)
    return out.astype(base.dtype)


def echo_whole(base, frames, offsets, decay):
    """잔상 밝은 것만 남기기(기본): base(지금 장) 그대로 + 지나간 장(offset < 0)을 decay^k 배로 옅게 한 것 중
    밝기가 가장 큰 화소 하나를 통째로(색 포함) 씀. 같으면 앞 것(지금 장 먼저). 고르는 차례 = C++ echoWhole."""
    out, best = base.copy(), base[..., 0].copy()
    for f, d in zip(frames, offsets):
        if d < 0:
            cand = np.float32(decay ** -d) * f
            take = cand[..., 0] > best
            out[take] = cand[take]
            best = np.where(take, cand[..., 0], best)
    return out.astype(base.dtype)


def _half(y):
    """2×2 평균(홀수 끝은 마지막 줄·칸을 한 번 더). 더하는 순서 = C++ halfMean."""
    h, w = y.shape
    y = np.pad(y, ((0, h % 2), (0, w % 2)), mode="edge")
    return ((y[0::2, 0::2] + y[1::2, 0::2]) + y[0::2, 1::2] + y[1::2, 1::2]) * np.float32(0.25)


def _spread(frames, sigma):
    """절반 크기(2×2 평균 + MOVE_BOX) 밝기의 장끼리 퍼짐(가운데 절대 편차) ÷ 픽셀 σ."""
    c = np.stack([ndimage.uniform_filter(_half(f[..., 0]), MOVE_BOX) for f in frames])
    s = np.maximum(_half(sigma[..., 0]), np.float32(SIGMA_FLOOR))
    return np.median(np.abs(c - np.median(c, axis=0)), axis=0) / s


def _full(a, h, w):
    return np.repeat(np.repeat(a, 2, 0), 2, 1)[:h, :w]


def move_share(frames, sigma):
    """움직임 몫(0~1, 원래 크기). 판단은 절반 크기(2×2 평균 + MOVE_BOX)에서 해 2×2 칸에 같은 값 — 원래 크기면 8K 장당 +0.5초."""
    h, w = frames[0].shape[:2]
    return _full(np.clip((_spread(frames, sigma) - np.float32(MOVE_LO)) / np.float32(MOVE_SPAN), 0, 1), h, w)


def star_free(ya, ys, sigma):
    """움직이는 곳 시간 평균을 하늘 안 옮긴 쪽으로 할 몫(원래 크기, 0 = 별). ya·ys = 옮긴·안 옮긴 시간 삼각 평균 밝기."""
    h, w = ya.shape
    pk = lambda y: _half(y - ndimage.uniform_filter(y, 3))
    gain = (pk(ya.astype(np.float32)) - pk(ys.astype(np.float32))) / np.maximum(
        _half(sigma[..., 0]) / np.float32(np.sqrt(7.0)), np.float32(SIGMA_FLOOR))
    star = ndimage.maximum_filter(np.clip((gain - np.float32(STAR_LO)) / np.float32(STAR_SPAN), 0, 1), 3)
    return _full(1 - star, h, w)


def time_weights(n, ref_at=None):
    """frames([0] = 기준 장, [1:] 시간 순, 기준 장 앞이 ref_at 장)마다 삼각 무게: 가장 먼 장 1, 한 장 가까울수록 +1."""
    if ref_at is None:
        ref_at = (n - 1) // 2
    d = [0] + [i - 1 - ref_at if i <= ref_at else i - ref_at for i in range(1, n)]
    far = max(abs(x) for x in d)
    return np.array([far + 1 - abs(x) for x in d], np.float64)


def reject(frames, sigma, k=REJECT_K, iters=REJECT_ITERS, ref_at=None, still=None, stars=None):
    """강하게: 가운데 값에서 k·σ 넘게 튀는 값(비행기·별똥별·고장 점)은 경계값으로 눌러 놓고 평균(윈저화).
    아예 빼면 구름이 지나간 곳처럼 남는 장이 적은 자리에 작은 점이 생겨서 누르는 쪽을 씀. frames[0] = 기준 장, [1:] 시간 순.
    움직이는 곳(move_share)은 가운데 값 대신 시간 삼각 무게 평균 쪽으로: 가운데 값은 흘러가는 구름에서 장마다 다른 장을
    골라 구름·물결이 계단처럼 툭툭 움직였음.
    움직이는 곳 시간 평균은 still(frames 와 같은 차례, 하늘 안 옮긴 이웃)로: 별에 맞춰 옮긴 이웃은 구름이 장마다 다른 만큼 어긋나
    섞은 구름이 앞뒤로 흔들렸음(해 질 녘). 옮겨야 점이 또렷해지는 곳(별, star_free)과 별 둘레 지도(stars, 0~1 —
    장마다 조금만 도는 해 질 녘 흐린 별은 또렷함 차가 작아 못 잡음)는 옮긴 장 그대로."""
    stack = np.asarray(frames)
    center = np.median(stack, axis=0)
    for _ in range(iters):
        center = np.clip(stack, center - k * sigma, center + k * sigma).mean(axis=0)
    kept = (np.abs(stack - center) <= k * sigma).mean(axis=0)
    a = move_share(frames, sigma)[..., None]
    wt = time_weights(len(frames), ref_at)
    tri = np.tensordot(wt / wt.sum(), stack.astype(np.float64), 1)
    if still is not None:
        ts = np.tensordot(wt / wt.sum(), np.asarray(still).astype(np.float64), 1)
        b = star_free(tri[..., 0], ts[..., 0], sigma)
        if stars is not None:
            b = b * (1 - stars)
        tri += b[..., None] * (ts - tri)
    out = np.where(a > 0, center + a * (tri - center), center)
    return out.astype(np.float32), kept


def detail_mismatch(ref, other, guide):
    """밝기 차이의 '세기'(제곱)를 3×3으로 모아 노이즈만 있을 때와 비교한 z.
    조각 평균 차이만 보면 1~2픽셀 어긋난 별은 +와 −가 상쇄돼 '같다'로 나와 별이 번짐 → 이걸로 잡음."""
    e = ndimage.uniform_filter((other[..., 0] - ref[..., 0]) ** 2, DETAIL_PATCH)
    pred = detail_pred(ref)
    med, sig = binned_stats(e, guide, lambda c: DETAIL_TOP * pred(c),
                            lambda c: DETAIL_TOP * pred(c) * np.sqrt(2) / DETAIL_PATCH)
    return np.maximum(e - med, 0) / np.maximum(sig, 1e-12)


def detail_pred(ref):
    """노이즈만 있을 때 결 어긋남 재료(3×3 차이 제곱 평균)의 값 = 2σ², σ = 한 장 안 가장 고운 대역 × PIXEL_FROM_FINEST.
    표(가운데 값·퍼짐)를 이 값의 DETAIL_TOP 배로 누름 — 구간 대부분이 움직이면(화면 채운 구름·넓은 수면) 움직임이
    기준이 돼 무뎌지던 것(구름 잔상) 막음. → 밝기(구간 가운데) 마다 값."""
    luma = ref[..., 0]
    prof = measure(luma, luma, LEVELS)
    edges = prof["edges"]
    finest = prof["sigma"][0]
    return lambda c: 2 * np.maximum(np.interp(c, 0.5 * (edges[:-1] + edges[1:]), finest) * PIXEL_FROM_FINEST, SIGMA_FLOOR) ** 2


def similar_weights(ref, other, patch_sigma, strength=SIMILAR_T, ghost=0.0, guide=None, flicker_allow=0.0):
    """작은 조각 평균 차이(밝기·색이 다름)와 잔무늬 어긋남(별·윤곽이 어긋남) 중 큰 쪽을 z로.
    z ≤ T 이면 1(다 섞음), 넘으면 (T/z)²로 줄어듦. ghost(불빛 잔상 끊기, 설정 ghost_cut) > 0 이면 ghost·T 넘는 곳은 0
    (True = 1 = 옛 잔상 막기). 켜면 차 불빛·구름 잔상은 줄지만 한 장에만 비친 불빛의 옅은
    가장자리에서 화소마다 섞음/끊음이 갈려 색 얼룩 → 기본 끔, 고급 손잡이.
    flicker_allow는 '이만큼의 밝기 차이는 깜빡임으로 보고 그대로 섞는다'."""
    d = ndimage.uniform_filter(other - ref, size=(SIMILAR_PATCH, SIMILAR_PATCH, 1))
    sig = np.sqrt(patch_sigma ** 2 + flicker_allow ** 2) if flicker_allow else patch_sigma
    z = np.sqrt(np.mean((d / sig) ** 2, axis=-1))
    if guide is not None:
        z = np.maximum(z, detail_mismatch(ref, other, guide))
    if COARSE_SIZE:
        z = np.maximum(z, coarse_mismatch(ref, other, patch_sigma, flicker_allow))
    w = np.minimum(1.0, (strength / np.maximum(z, 1e-6)) ** 2)
    if ghost:
        w = np.where(z > ghost * strength, 0.0, w)
    if WEIGHT_BLUR:   # 무게가 0인 경계를 부드럽게: 흐린 값과 작은 쪽(올리지는 않음 — 올리면 별이 3~4% 옅어짐)
        w = np.minimum(w, ndimage.gaussian_filter(w, WEIGHT_BLUR))
    return w.astype(np.float32)


def coarse_mismatch(ref, other, patch_sigma, flicker_allow=0.0):
    """넓게(COARSE_SIZE) 흐린 밝기 차이의 z. 작은 조각에선 노이즈에 묻히는 '구름이 옮겨 감'이 넓게 보면 드러남
    (노이즈는 흐리면 줄고 구름 이동은 남음). 기준 σ = 조각 σ × COARSE_CAP — 넓게 흐린 차이로 직접 재면
    구름 이동을 노이즈로 착각해 몇 배 크게 잼."""
    d = ndimage.uniform_filter(other[..., 0] - ref[..., 0], COARSE_SIZE)
    sig = np.sqrt((patch_sigma[..., 0] * COARSE_CAP) ** 2 + flicker_allow ** 2)
    return np.abs(d) / np.maximum(sig, SIGMA_FLOOR)


def patch_noise(ref, others):
    """조각 평균 차이의 노이즈 크기(채널마다) — 노이즈가 뭉쳐 있어도 실제로 재서 씀."""
    sig = _noise_maps(ref, others, lambda d: ndimage.uniform_filter(d, SIMILAR_PATCH))
    return _capped(sig, ref)   # 조각 평균은 픽셀보다 노이즈가 작으니 같은 상한


def similar(ref, others, strength=SIMILAR_T, ghost=0.0, frame_weights=None, flicker_allow=0.0, even=0.0):
    """섬세하게: 기준 장 + (비슷한 만큼만) 다른 장들. 돌려줌: (결과, 섞인 장 수 지도).
    even > 0 이면 (결과, 섞인 장 수, 다듬기 σ 배율 지도) — even_scale."""
    psig = patch_noise(ref, others)
    guide = background_guide(ref, others)
    num = ref.astype(np.float64).copy()
    den = np.ones(ref.shape[:2], np.float64)
    den2 = np.ones(ref.shape[:2], np.float64)
    for i, o in enumerate(others):
        w = similar_weights(ref, o, psig, strength, ghost, guide, flicker_allow)
        if frame_weights is not None:
            w = w * frame_weights[i]
        num += w[..., None] * o
        den += w
        den2 += w * w
    out = (num / den[..., None]).astype(np.float32)
    if not even:
        return out, den
    return out, den, even_scale(ref, others, den, den2, guide, even)


def _cells(y, cell):
    """cell 픽셀 칸 평균 격자(남는 끝줄·끝칸은 버림)."""
    h, w = y.shape[0] // cell * cell, y.shape[1] // cell * cell
    return y[:h, :w].astype(np.float64).reshape(h // cell, cell, w // cell, cell).mean((1, 3))


def _zoom(g, shape):
    """칸 격자를 장 크기로 선형으로 늘림(양 끝 칸 = 장 양 끝: 자리 i → i·(칸 수−1)/(장 크기−1))."""
    def axis(n, m):
        t = np.linspace(0, n - 1, m)
        i = np.minimum(t.astype(int), n - 1)
        return i, t - i
    (iy, fy), (ix, fx) = axis(g.shape[0], shape[0]), axis(g.shape[1], shape[1])
    g2 = np.pad(g, ((0, 1), (0, 1)), mode="edge")
    rows = g2[iy] * (1 - fy)[:, None] + g2[iy + 1] * fy[:, None]
    return (rows[:, ix] * (1 - fx) + rows[:, ix + 1] * fx).astype(np.float32)


def light_gain(ref_y, other_y, cell):
    """이웃 밝기를 이 장에 맞출 곱(장 크기): cell 칸 평균의 비(가우스로 이음, LIGHT_CLIP 안)."""
    if ref_y.shape[0] < cell or ref_y.shape[1] < cell:
        return np.ones(ref_y.shape, np.float32)
    s = lambda y: ndimage.gaussian_filter(_cells(y, cell), LIGHT_SMOOTH, mode="nearest")
    return _zoom(np.clip(s(ref_y) / np.maximum(s(other_y), 1e-4), *LIGHT_CLIP), ref_y.shape)


def match_light(ref, other, cell):
    """섞기 전 이웃 장 밝기를 칸마다 이 장에 맞춤(세 채널에 같은 곱). 블록마다 a·x+b 로 맞춘 뒤 누적하는
    생각 — 구름처럼 밝기가 살짝 바뀐 곳도 '같다'로 섞여 점마다 섞음/안 섞음이 갈리지 않음(구름 경계 자글이 줄어듦)."""
    return (other * light_gain(ref[..., 0], other[..., 0], cell)[..., None]).astype(np.float32)


def local_noise_cells(ref, others, block=EVEN_BLOCK):
    """구역(block 칸)마다 한 장 밝기 노이즈: 이웃과 차이 |d| 아래 20% 지점(움직임 버팀) ÷ √2. 격자로 돌려줌."""
    h, w = ref.shape[0] // block * block, ref.shape[1] // block * block
    d = np.abs(np.stack([o[:h, :w, 0] - ref[:h, :w, 0] for o in others]))
    d = d.reshape(len(others), h // block, block, w // block, block).transpose(1, 3, 0, 2, 4).reshape(h // block, w // block, -1)
    k = int(d.shape[-1] * LOW_Q / 100)
    return np.partition(d, k, axis=-1)[..., k].astype(np.float64) / LOW_Q_SCALE / np.sqrt(2)


def even_scale(ref, others, den, den2, guide, top):
    """한 장 다듬기 σ 배율 지도: 점마다 남은 노이즈 예상(구역 노이즈 × √Σw²/Σw) ÷ 같은 밝기의 가운데 값.
    다듬기 σ 는 합친 사진 전체에서 밝기별로 하나라, 노이즈가 더 남은 곳(호수·덜 섞인 구름 경계)을 덜 지움
    → 그곳만 더 지움. EVEN_MIN~top 안."""
    if ref.shape[0] < EVEN_BLOCK or ref.shape[1] < EVEN_BLOCK or not others:
        return np.ones(den.shape, np.float32)
    q = ndimage.gaussian_filter(local_noise_cells(ref, others), 1, mode="nearest")
    pred = _zoom(q, den.shape) * np.sqrt(den2) / den
    base = _binned(pred, guide, np.median)
    return np.clip(pred / np.maximum(base, SIGMA_FLOOR), EVEN_MIN, top).astype(np.float32)


def chroma_from(base, wide):
    """밝기는 base, 색은 wide(더 많은 장 겹친 것)에서. 별 자리는 base 의 색으로 되돌림 — 멀리 떨어진 장은 별이 살짝
    어긋나 색이 묽어짐."""
    from stars import star_mask
    sm = star_mask(base[..., 0])[..., None]
    return np.concatenate([base[..., :1], wide[..., 1:] + sm * (base[..., 1:] - wide[..., 1:])], -1).astype(np.float32)


def trails(frames):
    """별 궤적: 장마다 가장 밝은 값을 남김(밝기 기준으로 그 장의 색까지 같이)."""
    stack = np.asarray(frames)
    idx = np.argmax(stack[..., 0], axis=0)
    return np.take_along_axis(stack, idx[None, ..., None], axis=0)[0]
