"""하늘·땅 나누기(어떤 촬영 방식이든 같은 규칙): 줄인 크기에서 칸마다 '몇 장 뒤 어디로 갔나'를 재고, 이웃끼리 같이 움직이는
칸을 한 무리로 묶음 → 위쪽 무리 = 하늘, 아래쪽 무리 = 땅. 그다음 작은 칸마다 하늘 무리처럼 옮긴 장과 땅 무리처럼 옮긴 장 중
어느 쪽이 가운데 장과 더 맞는지 같은 조건(둘 다 옮김·같은 잔무늬)으로 비교해 경계를 정함.
옛 방식(별 점 → 하늘 곡면, 땅은 가만)은 지평선 도시 불빛이 별 점에 섞이면 하늘 곡면이 틀어지고, 옮긴 장만 잡음이 줄어
무늬 없는 곳이 하늘로 읽혀 절반 넘게 잘못 나눴음."""
import numpy as np
from scipy import ndimage

import align

SMALL_WIDTH = 2048   # 이 폭 근처로 줄여서 잼(9K 사진도 2초 안팎, 별 움직임은 줄여도 칸 무늬로 충분히 보임)
TILE = 128           # 움직임 재는 칸(줄인 크기 화소)
STEP = 64
PEAK_MIN = 0.06      # 칸 움직임 봉우리가 이보다 약하면(무늬 없는 칸) 안 씀
LINK = 1.5           # 이웃 칸 움직임 차이가 이 화소 안이면 같은 무리
MIN_TILES = 8        # 이보다 작은 무리는 버림(구름·차 불빛 조각)
DIFF = 3.0           # 두 무리 움직임 차이가 이보다 커야 하늘·땅 두 무리로 봄
STILL = 1.0          # 무리가 하나뿐이고 이보다 덜 움직이면 하늘·땅 구분 못 함
QUAD = [0, 1, 2, 4, 5, 7]   # CurvedSky 3차 항 중 2차 이하(1, v, v², u, uv, u²) — 칸 움직임은 2차 곡면으로 맞춤


def shrink(y):
    """k×k 평균으로 줄임(k = 폭 / SMALL_WIDTH 반올림). 돌려줌: (줄인 평면, k)"""
    k = max(1, round(y.shape[1] / SMALL_WIDTH))
    h, w = y.shape[0] // k, y.shape[1] // k
    return y[:h * k, :w * k].astype(np.float64).reshape(h, k, w, k).mean((1, 3)).astype(np.float32), k


def grow(m, k, shape):
    """줄인 지도 → 원래 크기(쌍선형, 화소 가운데 맞춤)"""
    def axis(n, small):
        s = np.clip((np.arange(n) + 0.5) / k - 0.5, 0, small - 1)
        i0 = np.floor(s).astype(int)
        return i0, np.minimum(i0 + 1, small - 1), s - i0
    y0, y1, fy = axis(shape[0], m.shape[0])
    x0, x1, fx = axis(shape[1], m.shape[1])
    m = m.astype(np.float64)
    top = m[y0][:, x0] * (1 - fx) + m[y0][:, x1] * fx
    bot = m[y1][:, x0] * (1 - fx) + m[y1][:, x1] * fx
    return (top * (1 - fy)[:, None] + bot * fy[:, None]).astype(np.float32)


def phase_shift(a, b):
    """두 칸 사이 밀림(위상 상관). 돌려줌: ((dx, dy) = a 의 점이 b 에서 간 거리, 봉우리 세기)"""
    a = a.astype(np.float64)
    b = b.astype(np.float64)
    a = a - ndimage.gaussian_filter(a, 8)
    b = b - ndimage.gaussian_filter(b, 8)
    win = np.outer(np.hanning(a.shape[0]), np.hanning(a.shape[1]))
    f = np.fft.fft2(a * win) * np.conj(np.fft.fft2(b * win))
    c = np.fft.ifft2(f / np.maximum(np.abs(f), 1e-12)).real
    dy, dx = np.unravel_index(c.argmax(), c.shape)
    dy = dy - c.shape[0] if dy > c.shape[0] // 2 else dy
    dx = dx - c.shape[1] if dx > c.shape[1] // 2 else dx
    return np.array([-dx, -dy], float), float(c.max())


def tile_motions(ref, img):
    """돌려줌: 칸 가운데 P, 움직임 D, 격자 번호 G(행, 열) — 봉우리 약한 칸은 뺌"""
    h, w = ref.shape
    P, D, G = [], [], []
    for iy, y0 in enumerate(range(0, h - TILE + 1, STEP)):
        for ix, x0 in enumerate(range(0, w - TILE + 1, STEP)):
            d, pk = phase_shift(ref[y0:y0 + TILE, x0:x0 + TILE], img[y0:y0 + TILE, x0:x0 + TILE])
            if pk >= PEAK_MIN:
                P.append([x0 + TILE / 2, y0 + TILE / 2])
                D.append(d)
                G.append((iy, ix))
    return np.array(P, float).reshape(-1, 2), np.array(D, float).reshape(-1, 2), G


def groups(D, G):
    """오른쪽·아래 이웃과 움직임이 LINK 안이면 같은 무리. 돌려줌: 칸 번호 배열들(큰 무리부터, 같으면 앞 칸 먼저)"""
    parent = list(range(len(D)))
    where = {g: i for i, g in enumerate(G)}

    def root(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    for i, (iy, ix) in enumerate(G):
        for nb in ((iy + 1, ix), (iy, ix + 1)):
            j = where.get(nb)
            if j is not None and np.hypot(*(D[i] - D[j])) < LINK:
                parent[root(i)] = root(j)
    members = {}
    for i in range(len(D)):
        members.setdefault(root(i), []).append(i)
    out = sorted(members.values(), key=lambda m: (-len(m), m[0]))
    return [np.array(m) for m in out if len(m) >= MIN_TILES]


def fit_quad(P, D, shape):
    model = align.CurvedSky(None, None, shape)
    a = model.terms(P)
    model.cx, model.cy = np.zeros(a.shape[1]), np.zeros(a.shape[1])
    a = a[:, QUAD]
    if np.linalg.matrix_rank(a) < len(QUAD):   # 칸들이 한 줄로만 늘어선 무리: 곡면을 못 정함 → 통째 밀림
        model.cx[0], model.cy[0] = D.mean(0)
        return model
    model.cx[QUAD] = np.linalg.lstsq(a, D[:, 0], rcond=None)[0]
    model.cy[QUAD] = np.linalg.lstsq(a, D[:, 1], rcond=None)[0]
    return model


def two_motions(ref, img):
    """돌려줌: (하늘 움직임, 땅 움직임 또는 None = 가만) 또는 (None, None) = 칸 무늬로는 못 가름"""
    P, D, G = tile_motions(ref, img)
    gs = groups(D, G)
    if not gs:
        return None, None
    first = gs[0]
    med = lambda g: np.median(D[g], 0)
    other = next((g for g in gs[1:] if np.hypot(*(med(g) - med(first))) > DIFF), None)
    if other is None:
        if np.abs(med(first)).max() < STILL:
            return None, None
        return fit_quad(P[first], D[first], ref.shape), None   # 움직이는 무리 하나 = 하늘, 땅은 가만
    if P[other][:, 1].mean() < P[first][:, 1].mean():
        first, other = other, first
    return fit_quad(P[first], D[first], ref.shape), fit_quad(P[other], D[other], ref.shape)


def sky_map(ref_y, others, reach):
    """가운데 장 Y 와 비교할 장 Y 들 → 0~1 하늘 지도(원래 크기). reach = 별 점으로 찾을 때 최대 밀림(줄인 크기 화소)."""
    ref, k = shrink(ref_y)
    ev = None
    for img_y in others:
        img = shrink(img_y)[0]
        sky, ground = two_motions(ref, img)
        if sky is None:   # 별이 적어 칸 무늬로 하늘 무리가 안 잡힘 → 별 점으로 하늘 움직임
            sky, g = align.sky_and_ground(ref, img, reach)
            if sky is None:
                continue
            ground = None if g is None else (lambda p, g=g: p + g)
        still = img if ground is None else align.warp(img[..., None], ground)[..., 0]
        e = align.sky_evidence(ref, align.warp(img[..., None], sky)[..., 0], still)
        ev = e if ev is None else ev + e
    if ev is None:
        return np.zeros(ref_y.shape, np.float32)
    return grow(align.sky_mask(ev, ref.shape), k, ref_y.shape)
