"""전체 흐름: 밝기 맞추기 → 맞추기 → 잡티 지우기 → 겹치기 → 한 장 다듬기.

frames = Y·Cb·Cr 장 목록(같은 크기). color = {"transfer", "matrix"} (실제 빛 양으로 바꿀 때 씀).
settings = 설정(jobs.DEFAULTS 모양).
"""
import numpy as np
from scipy import ndimage

import align
import flicker
import skymap
import stack
import starlight
import steady as steady_mod
from stars import star_cands
from colorio import from_nits, to_nits
from denoise import denoise_ycc
from dust import fill_dark, remove_dust
from media_in import rgb_to_ycc_m, ycc_to_rgb_m

MASK_REACH = 7          # 하늘·땅 나누기: 가운데 장과 앞뒤 이만큼 떨어진 장들로 증거를 모음
SKY_PX_PER_FRAME = 8    # 장 사이 하늘이 움직일 수 있는 최대(픽셀) — 별 짝 찾는 범위
DOWN = 4                # 밝기 재기는 1/4로 줄여서(빠르게)
SHAPE_WIDTH = 512       # 부분 깜빡임 모양 비교 크기
EDGE_BOX = 2            # 하늘·땅 경계(지도 0~1): 고를 때 둘레 ± 이만큼(4K 폭 기준, 폭에 비례) 화소의 지금 장과 차이를 모음
EDGE_Z0, EDGE_Z1 = 3.0, 5.0   # 이웃마다 두 쪽(하늘 옮김·안 옮김) 차이가 노이즈로 생길 만한 폭의 Z0 배 아래 = 지도 값 그대로, Z1 배 넘음 = 한쪽만
EDGE_NULL = 1.2         # 노이즈만 있을 때 화소 하나의 |a|/σ − |b|/σ 퍼짐(a, b ~ N(0, 2σ²))
EDGE_NOISE_SIDE = 256   # 제자리 물체 둘레 네모는 노이즈를 이만큼(가로·세로)은 되는 둘레에서 잼(작은 네모는 밝기 구간마다 화소가 모자람)
DUP_FRAC = 0.002        # 이웃과 줄인 밝기 평균 차이가 밝기의 이만큼 이하면 같은 장(보통 이웃: 4K 밤 영상 약 2% = 10배 여유)


def to_linear(ycc, color):
    return to_nits(ycc_to_rgb_m(ycc, color["matrix"]), color["transfer"])


def from_linear(nits, color):
    return rgb_to_ycc_m(from_nits(np.clip(nits, 0, None), color["transfer"]), color["matrix"]).astype(np.float32)


def lin_luma(ycc, color):
    lin = to_linear(ycc[::DOWN, ::DOWN], color)
    return 0.2627 * lin[..., 0] + 0.6780 * lin[..., 1] + 0.0593 * lin[..., 2]


def deflicker(frames, color, s):
    """돌려줌: (고친 장들, 기록{전체 곱, 칸 곱}).
    화면 전체 = 칸마다 고칠 양의 가운데 값(헤드라이트에 안 휘둘림). 부분 = 칸마다, 모양이 바뀐 칸(구름)은 덜."""
    lumas = np.stack([lin_luma(f, color) for f in frames])
    cell_lv = np.array([flicker.level(l, flicker.GRID) for l in lumas])
    g_global = np.exp(flicker.global_from_cells(cell_lv, s["flicker_window"]))
    out, cells = [], None
    if s["flicker_local"]:
        cells = local_flicker(lumas, g_global, s)
    for i, f in enumerate(frames):
        log_gain = np.log(g_global[i])
        if cells is not None:
            log_gain = log_gain + flicker.gain_map(cells[i], f.shape[:2])
        out.append(from_linear(flicker.apply_gain(to_linear(f, color), log_gain), color))
    return out, {"global": g_global, "cells": cells}


def local_flicker(lumas, g_global, s):
    """부분 깜빡임 칸 곱(T, gy, gx), 칸 수 = flicker_cells. 모양 비교는 폭 ~512 밝기에서(SHAPE_T 를 그 크기에서 맞춤).
    잔 칸(> GRID 가로)이면 두 단계: 굵은 칸(GRID 가로)으로 먼저 고친 뒤 잔 칸 나머지를 재고, 노이즈·움직임 몫을 뺌
    (flicker.fine_residual). 잔 칸 한 번에 고치면 흐르는 구름·파도를 칸 깜빡임으로 고쳐 구름이 멈췄다 튐.
    굵은 칸만 쓰면 가만있는 바위·하늘의 잔 깜빡임을 덜 잡음."""
    lumas = flicker.without_passing(lumas)
    shape = lumas.shape[1:]
    cg = flicker.grid_for(shape, min(s["flicker_cells"], flicker.GRID[1]))
    c = flicker.shrink(_partial_cells(lumas, g_global, s, cg), flicker.cell_noise(lumas, cg))
    if s["flicker_cells"] <= flicker.GRID[1]:
        return c
    cmap = np.stack([flicker.gain_map(x, shape) for x in c]).astype(np.float64)
    lumas = lumas * np.exp(cmap)
    grid = flicker.grid_for(shape, s["flicker_cells"])
    k = max(1, round(shape[1] / SHAPE_WIDTH))
    sd = flicker.pair_shape_diff(lumas[:, ::k, ::k] * g_global[:, None, None], flicker.MATCH_REACH, grid)
    d = flicker.fine_residual(np.log(_partial_cells(lumas, g_global, s, grid)), flicker.cell_noise(lumas, grid), sd)
    ys, xs = flicker.cell_centers(shape, grid)
    return np.exp(d + cmap[:, ys][:, :, xs])


def _partial_cells(lumas, g_global, s, grid):
    """맞춘 칸 곱(수축 전). lumas = 지나가는 것 메운 밝기."""
    cell_lv = np.array([flicker.level(l, grid) for l in lumas])
    k = max(1, round(lumas.shape[2] / SHAPE_WIDTH))
    small = lumas[:, ::k, ::k] * g_global[:, None, None]
    return flicker.matched_gains(cell_lv * g_global[:, None, None], small, real_change=s["real_change"],
                                 limit=s["flicker_limit"] or None, grid=grid)


def boost_stars(img, s, color, sky=None):
    """별 밝게(별 지도 안에서만). star_boost 1 = 끔."""
    if s["star_boost"] <= 1.0:
        return img
    lin = starlight.enhance(to_linear(img, color), img[..., 0], s["star_boost"], True, sky)
    return from_linear(lin, color)


def reach_for(gap):
    return max(align.VOTE_RADIUS, SKY_PX_PER_FRAME * abs(gap))


def find_sky(frames, mid):
    """가운데 장 기준 하늘 지도(1 = 하늘). 방법은 skymap.py(앞뒤 MASK_REACH 장과 비교)."""
    near = {int(np.clip(j, 0, len(frames) - 1)) for j in (mid - MASK_REACH, mid + MASK_REACH)} - {mid}
    return skymap.sky_map(frames[mid][..., 0], [frames[j][..., 0] for j in sorted(near)], reach_for(MASK_REACH))


def search_reach(s):
    """움직임 정렬 찾는 거리(화면 knobdefs.ts reachAuto 와 같게 — 대조 표 rust/tests/ui_rules.json)."""
    return align.local_reach(s["local_reach"], span(s))


def span(s):
    """겹치는 창 — 밝기 창과 색 창 중 큰 쪽. 색 창은 섬세하게에서만 씀(merge 도 similar 일 때만 넓힘).
    잔상은 지나간 쪽 window − 1 장만 → 가장 먼 장 거리가 같은 대칭 창(2·window − 1)으로 봄(움직임 정렬 찾는 거리)."""
    if s["stack"] == "echo":
        return 2 * s["window"] - 1
    return max(s["window"], s["chroma_window"] if s["stack"] == "similar" else 0)


def reach(s):
    """겹치기에 쓰는 앞쪽(지나간) 장 수."""
    return span(s) // 2


def ahead(s):
    """겹치기에 쓰는 뒤쪽(앞으로 올) 장 수. 잔상은 앞으로 올 장을 안 씀."""
    return 0 if s["stack"] == "echo" else reach(s)


def distinct(ref_y, ys):
    """같은 장(복제 장·밝기만 조금 다른 장)을 뺀 이웃 번호(ys 안). 같은 장은 노이즈도 같아 섞어도 안 줄고,
    노이즈 재기(앞 4장 차이)에 끼면 σ = 0 → 섬세하게가 조용히 무너짐(복제 장 영상, 같은 파일 두 번).
    줄인 밝기 평균 차이가 밝기의 DUP_FRAC 이하면 같은 장. 같은 장이 없으면 전부 그대로(결과 같음)."""
    k = max(1, int(ref_y.shape[1] / align.CHECK_W + 0.5))
    r = align._shrink(ref_y, k)
    lim = DUP_FRAC * float(np.mean(np.abs(r)))
    return [i for i, y in enumerate(ys) if float(np.mean(np.abs(r - align._shrink(y, k)))) > lim]


def neighbor_index(frames, t, s):
    """겹칠 이웃 장 번호 — 시간 순, 같은 장은 뺌(distinct)."""
    idx = [j for j in range(t - reach(s), t + ahead(s) + 1) if 0 <= j < len(frames) and j != t]
    return [idx[i] for i in distinct(frames[t][..., 0], [frames[j][..., 0] for j in idx])]


def fixed_skies(ref_c, nb_c, offsets, sky, fixed, sg):
    """고정값 길: 이웃마다 fixed(모델, 간격) × 간격에서 출발해 다듬고, 그 장 짝이 우연의 LUCK_TIMES 배를 넘으면 씀.
    절반 넘게 맞아야 이 길로 끝(나머지 장은 안 옮김), 아니면 None — 별이 두 겹 찍힌 장도 디딤돌 내다보기에 안 속음."""
    if any(g is not None for _, g in sg):
        return None
    m, off = fixed
    pr = align.sky_grid_points(ref_c, sky)
    got = []
    for c, o in zip(nb_c, offsets):
        pi = align.sky_grid_points(c, sky)
        g = align.chain_sky(m, o / off, pr, pi, sky.shape)
        got.append(g if g is not None and align.trusted(g, 1, pr, pi) else None)
    if 2 * sum(g is not None for g in got) <= len(got):
        return None
    return [(g if g is not None else align._still(None), None) for g in got]


def step_skies(ref_y, ref_c, nb_c, offsets, sky, follow, sg, fixed=None):
    """fixed(목록 [모델, 간격] 또는 빈 목록, 가만있는 카메라만): 있으면 먼저 고정값 길(fixed_skies), 안 되면 아래 디딤돌 길.
    디딤돌 길이 하늘을 옮겼으면 가장 먼 옮긴 이웃 모델을 fixed 에 새로 적음 — 밤하늘은 장마다 같은 만큼 돌아 한 번 재고 계속 씀(C++ stepSkies)."""
    can_fix = fixed is not None and not follow and len(offsets) > 0
    if can_fix and fixed:
        out = fixed_skies(ref_c, nb_c, offsets, sky, fixed, sg)
        if out is not None:
            _remember(out, offsets, fixed)
            return out
    out, moved = _step_skies_chain(ref_y, ref_c, nb_c, offsets, sky, follow, sg)
    if can_fix and moved:
        fixed.clear()   # 디딤돌 길로 왔으면(고정값이 안 맞음) 새로 잼
        _remember(out, offsets, fixed)
    return out


def _remember(out, offsets, fixed):
    """맞은 이웃 중 가장 먼 것(같은 거리면 앞 차례)이 지금 고정값보다 멀거나 같으면 그것으로: 먼 간격으로 잰 값일수록 정확
    (처음 장은 ±1 하나로 재서 6장 앞에 늘려 대면 빗나갔음). C++ remember 와 같음."""
    ok = [i for i, (tf, g) in enumerate(out) if tf is not None and g is None]
    if not ok:
        return
    far = max(ok, key=lambda i: abs(offsets[i]))
    if not fixed or abs(offsets[far]) >= abs(fixed[1]):
        fixed[:] = [out[far][0], offsets[far]]


def _step_skies_chain(ref_y, ref_c, nb_c, offsets, sky, follow, sg):
    """하늘 모델 고치기(땅 밀림은 sg 그대로): 하늘 지도 안 고르게 뽑은 별로 ±1 이웃을 맞추고, 먼 이웃은 ±1 움직임 × 간격에서 출발(디딤돌).
    밝은 별 400 개만 쓰면 가장자리 별이 모자라 끝이 어긋나 강하게가 별을 지웠음. sg = [(하늘 변환, 땅)] 이웃 차례, 새 목록을 돌려줌.
    한쪽 ±1 이 비면 반대쪽을 거울로(음수 배), 둘 다 비면 가장 가까운 이웃 하나를 혼자 맞춰 디딤돌로.
    ±1 움직임 믿기(낮 구름 결끼리 맞추면 장마다 하늘이 흔들림): 하늘은 장마다 같은 만큼 돌아 ±1 은 서로 거울 —
    어긋나면(align.mirror_gap) 다른 장을 내다봐 우연보다 잘 맞는(align.trusted) 쪽만 거울로 쓰고, 둘 다 못 믿으면 하늘 안 옮김.
    ±1 이 한쪽만 있거나 둘 다 없어 다른 이웃으로 대신 맞출 때도 그 움직임을 내다봐 못 믿으면 안 옮김. 별 수·렌즈·파일 형식 문턱 없음(별 수 문턱은 JXL 압축 결에 속았음)."""
    shape = ref_y.shape
    pr = align.sky_grid_points(ref_c, sky)
    pi = [align.sky_grid_points(c, sky, g if (follow and g is not None) else (0.0, 0.0)) for c, (_, g) in zip(nb_c, sg)]
    got = [None] * len(offsets)

    def full(i):
        got[i] = align.sky_and_ground(ref_y, ref_y, reach_for(offsets[i]), pr, pi[i], align.CHAIN_ROUNDS)[0]
    ip = offsets.index(1) if 1 in offsets else -1
    im = offsets.index(-1) if -1 in offsets else -1
    for i in (im, ip):
        if i >= 0:
            full(i)
    ok = lambda i: i >= 0 and got[i] is not None
    still = [(align._still(ground), ground) for _, ground in sg]
    trust = lambda i: _chain_trust(got, offsets, i, pr, pi)
    lone = _chain_mirror(got, offsets, ip, im, sky, pr, pi, shape)   # 한쪽 움직임만으로 옮기면 그 이웃(-1 = 아님)
    if lone is None:
        return still, False
    anyi = -1
    if not ok(ip) and not ok(im):
        for i in sorted((i for i in range(len(offsets)) if i not in (ip, im)), key=lambda i: abs(offsets[i])):
            full(i)
            if ok(i):
                anyi = i
                break
        if anyi < 0 or trust(anyi) is False:   # 아무 이웃도 못 맞췄거나 대신 맞춘 이웃도 내다봐 못 믿으면 안 옮김
            return still, False
        lone = anyi
    # 디딤돌 움직임이 하늘이 돈 것일 수 없으면 안 옮김: 흘러가는 구름은 ±1 이 거울이라 위 검사를 건너뛰고, 짝 많은 구름 결에
    # 맞춘 곡면이 몇몇 장만 하늘을 옮겨 구름이 앞뒤로 왔다갔다 했음
    if any(ok(i) and not align.plausible(got[i], sky) for i in (ip, im, anyi)):
        return still, False
    # 한쪽 움직임만으로 옮기면 창 전체를 내다봐 확인: 8K 낮 구름은 ±1 한쪽만 아핀으로 맞고 내다본 장 하나는 우연을 넘어 몇몇 장만 옮겨졌음
    if lone >= 0 and align.window_trusted(got[lone], offsets[lone], offsets, pr, pi) is False:
        return still, False
    _chain_rest(got, offsets, (ip, im, anyi), pr, pi, shape)
    return [(got[i] if got[i] is not None else tf, ground) for i, (tf, ground) in enumerate(sg)], True


def _chain_mirror(got, offsets, ip, im, sky, pr, pi, shape):
    """±1 두 움직임이 거울이 아니면 믿는 쪽을 거울로 다른 쪽을 고침. 돌려줌: 한쪽 움직임만으로 옮기면 그 이웃, 아니면 -1,
    못 믿으면 None(하늘 안 옮김)."""
    ok = lambda i: i >= 0 and got[i] is not None
    if ok(ip) and ok(im) and align.mirror_gap(got[ip], got[im], sky) > align.MIRROR_GAP:
        tp, tm = _chain_trust(got, offsets, ip, pr, pi), _chain_trust(got, offsets, im, pr, pi)
        if tp and not tm:
            got[im] = align.chain_sky(got[ip], -1, pr, pi[im], shape)
            return ip
        if tm and not tp:
            got[ip] = align.chain_sky(got[im], -1, pr, pi[ip], shape)
            return im
        return None
    if ok(ip) != ok(im):
        lone = ip if ok(ip) else im
        return None if _chain_trust(got, offsets, lone, pr, pi) is False else lone
    return -1


def _chain_trust(got, offsets, i, pr, pi):
    """i 의 움직임으로 같은 쪽 2배 장(없으면 반대쪽 같은 간격 장을 거울로)을 내다봐 믿나. 내다볼 장이 없으면 None."""
    if 2 * offsets[i] in offsets:
        return align.trusted(got[i], 2, pr, pi[offsets.index(2 * offsets[i])])
    if -offsets[i] in offsets:
        return align.trusted(got[i], -1, pr, pi[offsets.index(-offsets[i])])
    return None


def _chain_rest(got, offsets, start, pr, pi, shape):
    """남은 이웃을 디딤돌(start = (ip, im, anyi), 이미 맞춘 ±1·대신 맞춘 이웃)에서 맞춰 got 에 채움."""
    ip, im, anyi = start
    ok = lambda i: i >= 0 and got[i] is not None
    far = []
    for i, g in enumerate(offsets):
        if i in start:
            continue
        same, other = (ip, im) if g > 0 else (im, ip)
        frm = same if ok(same) else other if ok(other) else anyi
        if frm >= 0 and abs(g / offsets[frm]) > align.WINDOW_LOOK and ok(same):
            far.append(i)
        elif frm >= 0:
            got[i] = align.chain_sky(got[frm], g / offsets[frm], pr, pi[i], shape)
    # 3배 넘게 먼 장(잔상 지나간 6장)은 맞춘 장 중 가장 가까운 같은 쪽 장에서 한 칸씩: 1장 움직임을 6배로 늘리면 출발이 짝 반지름을
    # 넘어 엉뚱한 별에 붙었음
    for i in sorted(far, key=lambda i: abs(offsets[i])):
        frm = min((k for k in range(len(offsets)) if ok(k) and offsets[k] * offsets[i] > 0),
                  key=lambda k: abs(offsets[i] - offsets[k]))
        got[i] = align.chain_sky(got[frm], offsets[i] / offsets[frm], pr, pi[i], shape)


def edge_bands(sky, zone=None):
    """고를 화소 네모 목록 [(y0, y1, x0, x1, mid, box)] (네모는 고를 때 둘레 몫까지): 하늘 지도 0~1 사이 화소 = 줄 띠 하나(장 폭 전체)
    + zone(제자리 물체 둘레, steady.zone) — 띠 줄 안은 띠에, 밖은 둘레 r 이 닿는 덩어리마다 네모 하나(작은 물체 몇 개 때문에
    장 전체를 훑지 않게)."""
    h, w = sky.shape
    r = edge_box(w)
    out = []
    edge = (sky > 0.001) & (sky < 0.999)
    rows = np.nonzero(edge.any(axis=1))[0]
    y0 = y1 = 0
    if len(rows):
        y0, y1 = max(0, int(rows[0]) - r), min(h, int(rows[-1]) + 1 + r)
        mid = edge[y0:y1] | (zone[y0:y1] if zone is not None else False)
        out.append((y0, y1, 0, w, mid, False))
    if zone is None:
        return out
    z = zone.copy()
    z[y0:y1] = False
    lab, _ = ndimage.label(ndimage.maximum_filter(z, 2 * r + 1, mode="constant"), structure=np.ones((3, 3)))
    for i, sl in enumerate(ndimage.find_objects(lab), 1):
        out.append((sl[0].start, sl[0].stop, sl[1].start, sl[1].stop, z[sl] & (lab[sl] == i), True))
    return out


def _grow(a, b, n, side=EDGE_NOISE_SIDE):
    """[a, b) 를 가운데 두고 side 까지 넓힘(장 [0, n) 안으로 밀어 넣음)."""
    size = min(n, max(side, b - a))
    a = min(max(0, a - (size - (b - a)) // 2), n - size)
    return a, a + size


def noise_rect(band, h, w):
    """네모의 노이즈를 재는 곳 (y0, y1, x0, x1): 하늘 띠는 그대로, 제자리 물체 네모는 EDGE_NOISE_SIDE 까지 넓힘."""
    y0, y1, x0, x1, _, box = band
    if not box:
        return y0, y1, x0, x1
    return (*_grow(y0, y1, h), *_grow(x0, x1, w))


def edge_box(w):
    return max(1, int(round(EDGE_BOX * w / 4096)))


def _sky_at(img, tf, ys, xs, sharp):
    """img 를 하늘 변환 tf 로 옮긴 값(쌍선형 + 별 둘레 3차, align_sky_ground 하늘 쪽과 같음) — (ys, xs) 화소만."""
    p = tf(np.stack([xs, ys], -1).astype(np.float64))
    v = np.stack([ndimage.map_coordinates(img[..., c], [p[:, 1], p[:, 0]], order=align.WARP_ORDER, mode="nearest")
                  for c in range(img.shape[2])], -1).astype(np.float32)
    if sharp is not None:
        k = sharp[ys, xs]
        sel = np.nonzero(k > align.SHARP_MIN)[0]
        v[sel] += k[sel, None] * (align._cubic_at(img, tf, ys[sel] * img.shape[1] + xs[sel], img.shape[1]) - v[sel])
    return v


def _ground_at(img, ground, ys, xs):
    if ground is None:
        return img[ys, xs]
    return _sky_at(img, lambda p: p + np.asarray(ground), ys, xs, None)


def edge_pick(ref, frames, models, sky, sharp, nb, zone=None):
    """하늘·땅 경계(지도 0~1 사이)에서 이웃마다 하늘 옮긴 것(S)·안 옮긴 것(G)을 지도 값으로 섞으면 옛 자리 별이 남아, 평균·강하게·잔상이
    쌓으면 별이 짧은 줄로 늘어짐. 그 화소만 이웃마다 지금 장과 맞는 쪽으로 고름: 둘레 (2r+1)² 화소의 |S − 지금 장|·|G − 지금 장|(노이즈 σ 로
    나눔) 합의 차가 노이즈로 생길 만한 폭보다 뚜렷이 크면 작은 쪽(하늘 1·땅 0), 아니면(무늬 없는 하늘) 지도 값 그대로.
    지금 장 값은 안 넣음(지나가는 불빛 지우기·잔상 꼬리 그대로). frames·models = 이웃 원본·(하늘 변환, 땅 밀림), nb = 지도 값으로 섞은 이웃
    (같은 차례). zone = 제자리 물체 둘레(steady.zone, 같은 방식으로 고름). 돌려줌: 경계 화소만 바꾼 새 이웃 목록."""
    out = list(nb)
    if not nb:
        return out
    for band in edge_bands(sky, zone):
        _pick_band(ref, frames, models, sky, sharp, nb, band, out)
    return out


def _pick_band(ref, frames, models, sky, sharp, nb, band, out):
    """edge_pick 의 네모 하나: out(이웃 목록)의 그 네모 고를 화소를 고른 값으로. 노이즈는 바꾸기 전 nb 로 잼."""
    y0, y1, x0, x1, mid, _ = band
    r = edge_box(sky.shape[1])
    k = 2 * r + 1
    near = ndimage.maximum_filter(mid, k, mode="constant")
    ys, xs = np.nonzero(near)
    on_mid = mid[ys, xs]
    ys, xs = ys + y0, xs + x0
    my, mx = ys[on_mid], xs[on_mid]
    ref_y = ref[ys, xs, 0]
    ny0, ny1, nx0, nx1 = noise_rect(band, *sky.shape)
    inv = 1 / stack.pixel_noise(ref[ny0:ny1, nx0:nx1], [o[ny0:ny1, nx0:nx1] for o in nb])[..., 0][ys - ny0, xs - nx0]
    m = sky[my, mx]
    for i, (img, (tf, ground)) in enumerate(zip(frames, models)):
        if tf is None:
            continue
        g = _ground_at(img, ground, ys, xs)
        s = _sky_at(img, tf, ys, xs, sharp)
        d = np.zeros(near.shape, np.float32)
        d[ys - y0, xs - x0] = (np.abs(g[:, 0] - ref_y) - np.abs(s[:, 0] - ref_y)) * inv
        z = ndimage.uniform_filter(d, k, mode="constant")[mid] * (k / EDGE_NULL)
        a = np.clip((np.abs(z) - EDGE_Z0) / (EDGE_Z1 - EDGE_Z0), 0, 1)
        w = (m + ((z > 0) - m) * a)[:, None].astype(np.float32)
        o = out[i].copy()
        o[my, mx] = w * s[on_mid] + (1 - w) * g[on_mid]
        out[i] = o


def guards_edge(s, sky):
    """경계 고르기(edge_pick)를 쓰나: 별 정렬 + 평균·강하게·잔상(섬세하게는 지금 장과 다른 화소를 빼서 줄이 안 생김)."""
    return sky is not None and s["align"] == "sky" and s["stack"] in ("mean", "reject", "echo")


def still_neighbor(img, ground, sky):
    """하늘 안 옮긴 이웃: 카메라가 움직였으면 장 전체를 땅 밀림만큼, 아니면 그대로(강하게 움직이는 곳 시간 평균에 씀)."""
    if ground is None:
        return img
    return align.align_sky_ground(None, img, lambda p: p + np.asarray(ground), sky, ground)


def aligned_neighbors(frames, t, s, sky=None, idx=None, still=None, steady=None):
    """idx = 이웃 장 번호(없으면 시간 순). still(목록)이 있으면 하늘 맞추기 때 하늘 안 옮긴 이웃을 같은 차례로 채움.
    steady = 제자리 물체(steady.steady_objects, 가만있는 카메라): 하늘 지도에서 빼고 그 둘레는 경계처럼 고름."""
    if idx is None:
        idx = [j for j in range(t - reach(s), t + ahead(s) + 1) if 0 <= j < len(frames) and j != t]
    ref = frames[t]
    if s["align"] == "sky":
        cut = None
        if steady is not None:
            sky, cut = steady_mod.carve(sky, steady)
        sg = [align.sky_and_ground(ref[..., 0], frames[j][..., 0], reach_for(j - t), ground=False) for j in idx]
        rc = star_cands(ref[..., 0])
        sg = step_skies(ref[..., 0], rc, [star_cands(frames[j][..., 0]) for j in idx], [j - t for j in idx], sky, False, sg)
        sharp = align.sharp_map(rc if steady is None else _off_steady(rc, steady), ref.shape[:2])
        if still is not None:
            still.extend(still_neighbor(frames[j], ground, sky) for j, (_, ground) in zip(idx, sg))
        models = [(align.keep_sky(ref[..., 0], frames[j][..., 0], tf, sky, ground), ground) for j, (tf, ground) in zip(idx, sg)]
        nb = [align.align_sky_ground(ref, frames[j], tf, sky, ground, sharp) for j, (tf, ground) in zip(idx, models)]
        if not guards_edge(s, sky):
            return nb
        zone = None if cut is None else steady_mod.zone(cut, sky, steady_mod.reach([tf for tf, _ in models], cut))
        return edge_pick(ref, [frames[j] for j in idx], models, sky, sharp, nb, zone)
    out = []
    for j in idx:
        if s["align"] == "local":
            far = search_reach(s)
            out.append(align.align_local(ref, frames[j], far, s["local_still"])[0])
        else:
            out.append(frames[j])
    return out


def _off_steady(cands, steady):
    """별 후보 중 제자리 물체 위 것(물체 가장자리) 뺌 — 별 둘레 지도가 물체를 3차로 옮기지 않게."""
    keep = ~steady[cands[1][:, 1], cands[1][:, 0]]
    return tuple(c[keep] for c in cands)


def merge(ref, others, s, frame_w=None, offsets=None, still=None, stars=None):
    """돌려줌: (겹친 결과, 기록). others 는 장 번호 순(가운데 장 빼고). offsets = 장마다 (j − t), 없으면 대칭으로 봄.
    chroma_window 가 window 보다 크면 밝기는 안쪽 장만, 색은 넓은 창 전부로 겹친 뒤 별 자리 색만 안쪽 것으로."""
    if not others or s["stack"] == "none":
        return ref, {}
    if s["chroma_window"] > s["window"] and len(others) > s["window"] - 1 and s["stack"] == "similar":
        keep = inner_mask(len(others), s["window"] // 2, offsets)
        narrow = dict(s, chroma_window=0)
        out, info = merge(ref, [o for o, k in zip(others, keep) if k], narrow,
                          None if frame_w is None else [w for w, k in zip(frame_w, keep) if k])
        wide, _ = merge(ref, others, narrow, frame_w)
        return stack.chroma_from(out, wide), info
    if s["stack"] == "echo":
        base, info = merge(ref, others, dict(s, stack="similar"), frame_w, offsets, still, stars) if s["echo_clean"] else (ref, {})
        if offsets is None:   # 잔상 이웃 = 지나간 장
            offsets = list(range(-len(others), 0))
        if not s["echo_lights"]:
            return stack.echo_whole(base, others, offsets, s["echo_decay"]), info
        return stack.echo(base, [ref] + others, [0] + list(offsets), s["echo_decay"], stack.pixel_noise(ref, others)), info
    if s["stack"] == "similar" and s["light_match"]:
        others = [stack.match_light(ref, o, s["light_match"]) for o in others]
    if s["dust"] or s["dark_fill"]:
        sigma = stack.pixel_noise(ref, others)
    if s["dust"]:
        ref, mask = remove_dust(ref, others, sigma, s["dust_mode"] == "careful")
    if s["dark_fill"]:
        ref, _ = fill_dark(ref, others, sigma, s["dark_fill"])
    if s["stack"] == "mean":
        return stack.mean([ref] + others), {}
    if s["stack"] == "reject":
        ref_at = None if offsets is None else sum(o < 0 for o in offsets)
        out, kept = stack.reject([ref] + others, stack.pixel_noise(ref, others), s["reject_k"], ref_at=ref_at,
                                 still=None if still is None else [ref] + list(still), stars=stars)
        return out, {"kept": kept}
    res = stack.similar(ref, others, s["strength"], s["ghost_cut"], frame_weights=frame_w, even=s["even_denoise"])
    return res[0], {"blend": res[1], **({"scale": res[2]} if s["even_denoise"] else {})}


def inner_mask(n, half, offsets=None):
    """others 중 밝기 창(±half) 안에 드는 것. offsets 없으면 가운데 2·half 장."""
    if offsets is not None:
        return [abs(d) <= half for d in offsets]
    start = (n - 2 * half) // 2
    return [start <= i < start + 2 * half for i in range(n)]


def spatial(img, s, scale=None):
    """scale = 겹치기가 준 다듬기 σ 배율 지도(고르게 다듬기, 없으면 장 전체 같은 σ)."""
    out, _ = denoise_ycc(img, method=s["spatial"], luma_amount=s["luma_amount"],
                         chroma_amount=s["chroma_amount"], by_size=tuple(s["by_size"]), sharpen=s["sharpen"],
                         grain=s["grain"], edges=s["edges"], amount=s["amount"], star_keep=s["star_keep"],
                         sigma_scale=scale)
    return out


def process_frame(frames, t, s, sky=None, frame_w=None):
    idx = neighbor_index(frames, t, s)
    still = [] if s["stack"] == "reject" and s["align"] == "sky" else None
    others = aligned_neighbors(frames, t, s, sky, idx, still)
    stars = None if still is None else align.sharp_map(star_cands(frames[t][..., 0]), frames[t].shape[:2])
    merged, info = merge(frames[t], others, s, frame_w, [j - t for j in idx], still, stars)
    return spatial(merged, s, info.get("scale")), merged, info

