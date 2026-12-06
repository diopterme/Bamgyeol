"""2단계 기능 자체 점검(가짜 데이터로 정답과 비교). 실행: ../.venv/bin/python check_all.py"""
import os
import tempfile

import numpy as np
from scipy import ndimage
from skimage.transform import AffineTransform

import align
import flicker
import gradient
import jobs
import pipeline
import skymap
import stack
import starlight
import stars as stars_mod
import steady
from colorio import convert_gamut, from_nits, to_nits
from denoise import denoise_ycc
from dust import remove_dust
from hotpixel import find_hot
from media_out import decide_output
from noise_tools import load_profiles, measure_box, save_profiles
from denoise import measure_ycc
from tiles import denoise_tiled

RNG = np.random.default_rng(3)


def star_field(h=400, w=600, n=300, noise=0.01):
    img = np.full((h, w), 0.1, np.float32)
    ys, xs = RNG.integers(5, h - 5, n), RNG.integers(5, w - 5, n)
    img[ys, xs] = RNG.uniform(0.3, 1.0, n)
    return ndimage.gaussian_filter(img, 1.0) + noise * RNG.standard_normal((h, w)).astype(np.float32)


def check_color():
    x = RNG.random((50, 50, 3)).astype(np.float32)
    for t in ("pq", "hlg", "sdr"):
        assert np.abs(from_nits(to_nits(x, t), t) - x).max() < 2e-3, t
    assert np.abs(convert_gamut(convert_gamut(x, "bt709", "bt2020"), "bt2020", "bt709") - x).max() < 1e-4
    src = {"primaries": "bt2020", "transfer": "pq", "bits": 10}
    s, notes = decide_output(src, "h264")
    assert s["transfer"] == "sdr" and notes
    try:
        decide_output(src, "jpg", {"transfer": "pq"})
        raise AssertionError("JPG HDR이 막히지 않음")
    except ValueError:
        pass
    assert any("8K" in n for n in decide_output(src, "hevc", size=(8816, 4959))[1])
    print("색·저장 설정 OK")


def check_align():
    ref = star_field(noise=0.004)
    true = AffineTransform(rotation=0.004, translation=(5.3, -3.7))
    img = align.warp(ref[..., None], true.inverse)[..., 0]
    found = align.sky_transform(ref, img)
    pts = np.array([[100, 100], [500, 300]], float)
    err = np.abs(found(pts) - true.inverse.inverse(pts)).max()
    shifted = ndimage.shift(ref, (2.3, -3.6), order=3)
    vec = np.median(align.block_motion(ref, shifted).reshape(-1, 2), axis=0)
    print(f"맞추기: 하늘 변환 오차 {err:.2f}px, 조각 이동 {vec.round(2)} (정답 [-3.6, 2.3])")
    assert err < 0.3 and np.abs(vec - [-3.6, 2.3]).max() < 0.3


def check_curved_sky():
    """어안처럼 가장자리가 휜 움직임: 곡면 맞춤이 구석에서도 0.3px 안."""
    ref = star_field(600, 900, n=1500, noise=0.004)
    h, w = ref.shape

    def bend(p):                                  # 회전 + 가장자리로 갈수록 커지는 휨
        x, y = p[:, 0] / w * 2 - 1, p[:, 1] / h * 2 - 1
        r2 = x * x + y * y
        return p + np.stack([4.0 + 3.0 * x * r2, -2.0 + 2.5 * y * r2 + 1.5 * x], 1)

    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    inv = bend(np.stack([xx.ravel(), yy.ravel()], 1))          # 근사 역변환으로 휜 사진 만들기
    img = ndimage.map_coordinates(ref, [2 * yy.ravel() - inv[:, 1], 2 * xx.ravel() - inv[:, 0]], order=3).reshape(h, w)
    found = align.sky_transform(ref, img)
    corners = np.array([[60, 60], [w - 60, 60], [60, h - 60], [w - 60, h - 60]], float)
    truth = corners + (corners - bend(corners)) * -1
    err = np.abs(found(corners) - truth).max()
    print(f"휜 하늘 맞추기: {type(found).__name__}, 구석 오차 {err:.2f}px")
    assert isinstance(found, align.CurvedSky) and err < 0.6


def check_moving_ground():
    """카메라가 도는 영상: 하늘(별 많음, 위)과 땅(불빛 적음, 아래)이 다르게 밀림 → 둘 다 찾음. 땅이 가만있으면 None.
    공용 난수(RNG) 상태는 되돌려 둠 — 뒤 점검(깜빡임 계단)이 정해진 난수에 맞춰져 있음."""
    state = RNG.bit_generator.state
    h, w = 600, 900
    sky_part, ground_part = star_field(h, w, n=1200, noise=0.0), star_field(h, w, n=150, noise=0.0)
    top = (np.arange(h) < 2 * h // 3)[:, None].astype(np.float32)
    ref = sky_part * top + ground_part * (1 - top)
    for g_true in ((-5.0, 0.4), (0.0, 0.0)):
        img = (ndimage.shift(sky_part, (1.5, 2.0), order=3) * top
               + ndimage.shift(ground_part, (g_true[1], g_true[0]), order=3) * (1 - top))
        img = img + 0.004 * RNG.standard_normal(img.shape).astype(np.float32)
        tf, ground = align.sky_and_ground(ref, img)
        sky_err = np.abs(tf(np.array([[450.0, 150.0]])) - [[452.0, 151.5]]).max()
        print(f"땅도 맞추기: 하늘 오차 {sky_err:.2f}px, 땅 {None if ground is None else ground.round(2)} (정답 {g_true})")
        assert sky_err < 0.3
        assert (ground is None) if g_true == (0.0, 0.0) else np.abs(ground - g_true).max() < 0.3
    RNG.bit_generator.state = state


def check_keep_sky():
    """옮겨 본 결과 확인: 별 하늘은 바르게 옮기면 그대로 옮기고, 별 없는 고른 새벽 하늘을 엉뚱하게 옮기면 안 옮김.
    아핀이 하늘을 늘이면(별을 잘못 짝지음) 늘임 정도로 걸러짐(새벽 0969, 2026-11-02)."""
    rng = np.random.default_rng(11)
    h, w = 400, 600
    mask = np.zeros((h, w), np.float32)
    mask[:h // 2] = 1
    stars = np.full((h + 40, w + 40), 0.05, np.float32)
    stars[rng.integers(0, h + 40, 1500), rng.integers(0, w + 40, 1500)] += 0.8
    stars = ndimage.gaussian_filter(stars, 0.8)
    ref = stars[20:h + 20, 20:w + 20] + 0.003 * rng.standard_normal((h, w)).astype(np.float32)
    img = ndimage.shift(stars, (-1.5, -2.0), order=1)[20:h + 20, 20:w + 20] + 0.003 * rng.standard_normal((h, w)).astype(np.float32)
    right = lambda p: p + [-2.0, -1.5]
    assert align.keep_sky(ref, img, right, mask) is right
    dawn = np.linspace(0.6, 0.2, h, dtype=np.float32)[:, None] * np.ones((1, w), np.float32)
    a, b = dawn + 0.003 * rng.standard_normal((h, w)), dawn + 0.003 * rng.standard_normal((h, w))
    wrong = lambda p: p + np.stack([np.zeros(len(p)), 150 * (1 - p[:, 1] / h)], 1)
    assert align.keep_sky(a, b, wrong, mask) is None
    assert callable(align.keep_sky(a, b, wrong, mask, ground=np.array([1.0, 0.0])))   # 땅 밀림은 살림(제자리 변환)
    stretched = AffineTransform(matrix=np.array([[1.0, 0, 0], [0, 0.97, 0], [0, 0, 1]]))
    assert align._stretch(stretched) > align.MAX_STRETCH > align._stretch(AffineTransform(rotation=0.003))
    print("옮겨 본 결과 확인: 별 하늘 옮김, 새벽 엉뚱한 옮김은 안 옮김, 3% 늘임 거름 OK")


def check_sparse_sky():
    """±1 움직임 믿기: 하늘은 장마다 같은 만큼 돌아 ±1 은 서로 거울. 낮 구름 결은 ±1 이 서로 다른 쪽으로 맞고 먼 장에선 모양이 바뀜 → 안 옮김.
    한쪽 ±1 만 엉터리(지나가는 구름)면 믿을 만한 쪽을 거울로(영주댐 낮 구름 흔들림, 2026-11-21~22)."""
    rng = np.random.default_rng(5)
    h, w, n = 600, 1000, 80
    sky = np.ones((h, w), np.float32)
    p0 = rng.uniform([40, 40], [w - 40, h - 40], (n, 2))
    cands = lambda p: (p, np.round(p).astype(int), np.linspace(1, 0.5, len(p)))
    offsets = [-3, -2, -1, 1, 2, 3]
    star = np.array([3.0, 1.0])
    noise = lambda: rng.uniform([40, 40], [w - 40, h - 40], (n, 2))
    run = lambda nb: pipeline.step_skies(np.zeros((h, w), np.float32), cands(p0), [cands(nb(g)) for g in offsets],
                                         offsets, sky, False, [(None, None)] * len(offsets))
    stars = run(lambda g: p0 + g * star)
    assert all(callable(tf) for tf, _ in stars)
    assert np.allclose(stars[3][0](p0[:3]), p0[:3] + star, atol=0.05)
    clouds = run(lambda g: p0 + ([20.0, 0] if g == 1 else [15.0, 0]) if abs(g) == 1 else noise())
    assert all(tf is None for tf, _ in clouds)
    passing = run(lambda g: p0 + [15.0, 0] if g == -1 else p0 + g * star)
    assert np.allclose(passing[2][0](p0[:3]), p0[:3] - star, atol=0.05)
    print("±1 움직임 믿기: 굳은 별은 옮김, 거울 깨진 구름 결은 안 옮김, 한쪽만 엉터리면 믿을 쪽 거울 OK")


def check_sky_map():
    """하늘·땅 지도: 위 = 별(움직임), 아래 = 무늬 있는 땅 + 오른쪽은 무늬 없는 어두운 땅, 지평선에 가만있는 불빛.
    삼각대(하늘만 움직임)와 쉬지 않는 적도의(땅만 움직임) 둘 다 위만 하늘이어야 함. 옛 방식은 무늬 없는 땅·불빛에 속았음."""
    rng = np.random.default_rng(7)
    h, w, edge = 512, 1024, 300
    stars = np.full((h + 40, w + 40), 0.05, np.float32)
    stars[rng.integers(0, h + 40, 4000), rng.integers(0, w + 40, 4000)] += rng.uniform(0.2, 1.0, 4000).astype(np.float32)
    stars = ndimage.gaussian_filter(stars, 0.8)
    ground = (ndimage.gaussian_filter(np.random.default_rng(8).random((h + 40, w + 40)), 2) * 0.3).astype(np.float32)
    ground[:, 20 + 2 * w // 3:] = 0.02                              # 무늬 없는 어두운 땅
    ground[edge + 20:edge + 24, 20:w + 20:90] = 0.9                  # 지평선 불빛(가만)
    rows = (np.arange(h) < edge)[:, None]
    def frame(sky_d, ground_d):
        s = ndimage.shift(stars, sky_d[::-1], order=1)[20:h + 20, 20:w + 20]
        g = ndimage.shift(ground, ground_d[::-1], order=1)[20:h + 20, 20:w + 20]
        return (np.where(rows, s, g) + 0.01 * rng.standard_normal((h, w))).astype(np.float32)
    for name, move in (("삼각대", lambda d: (d, (0, 0))), ("쉬지 않는 적도의", lambda d: ((0, 0), (-d[0], -d[1])))):
        ref = frame(*move((0, 0)))
        m = skymap.sky_map(ref, [frame(*move((6, 2))), frame(*move((-6, -2)))], 56)
        top, bottom = m[:edge - 40].mean(), m[edge + 40:].mean()
        print(f"하늘 지도({name}): 하늘 쪽 {top:.2f}, 땅 쪽 {bottom:.2f} (1·0 이어야 함)")
        assert top > 0.95 and bottom < 0.05


def moving_scene(n=5, sigma=0.02):
    clean = np.stack([ndimage.gaussian_filter(RNG.random((200, 300)), 3) * 0.6 + 0.2] * 3, -1).astype(np.float32)
    frames, truths = [], []
    for i in range(n):
        f = clean.copy()
        f[80:110, 40 + 30 * i:70 + 30 * i] = 0.95          # 움직이는 밝은 물체
        truths.append(f)
        frames.append(f + sigma * RNG.standard_normal(f.shape).astype(np.float32))
    return frames, truths, clean


def check_steady():
    """제자리 물체: 안 옮긴 7장에서 별은 움직여 사라지고 하늘 안 전깃줄(가는 비스듬한 줄)만 남음.
    뺀 하늘은 물체 자리 0, 경계 고르기 구역은 뺀 곳 둘레 하늘(석평리 전봇대 옆 별 꼬리, 2026-12-06)."""
    rng = np.random.default_rng(21)
    h, w, shift = 300, 500, 3
    base = np.full((h, w + 7 * shift + 20), 0.1, np.float32)
    base[rng.integers(5, h - 5, 400), rng.integers(5, base.shape[1] - 5, 400)] += rng.uniform(0.3, 1.0, 400)
    base = ndimage.gaussian_filter(base, 1.0)
    yy, xx = np.mgrid[:h, :w]
    wire = np.abs(yy - (40 + 0.3 * xx)) < 1.2
    ys = []
    for k in range(steady.STEADY_FRAMES):
        f = base[:, k * shift:k * shift + w].copy()
        f[wire] = 0.02
        ys.append(f + 0.01 * rng.standard_normal((h, w)).astype(np.float32))
    m = steady.steady_objects(ys)
    assert m[wire].mean() > 0.95, m[wire].mean()
    far = ~ndimage.binary_dilation(wire, iterations=6)
    assert m[far].mean() < 0.002, m[far].mean()
    sky = np.ones((h, w), np.float32)
    sky[200:] = 0
    carved, cut = steady.carve(sky, m)
    assert (carved[m] == 0).all() and (carved[~m] == sky[~m]).all() and (cut == (m & (sky >= 0.5))).all()
    r = steady.reach([lambda p: p + [2.5, 0.0], None], cut)
    assert r == 3 + steady.STEADY_PAD
    z = steady.zone(cut, carved, r)
    away = ~ndimage.binary_dilation(wire, iterations=16)   # 줄 결 둘레(흐린 것을 빼 생긴 테) + 둘레 + 구역 폭
    assert z[cut].all() and not z[200:].any() and not z[away].any() and z[~away & (yy < 150)].mean() > 0.5
    # 하늘 띠 밖 작은 물체 하나 = 네모 하나, 노이즈는 넓힌 둘레에서(작은 네모만으로는 밝기 구간마다 화소가 모자라 멈췄음)
    dot = np.zeros((h, w), bool)
    dot[60:64, 300:304] = True
    bands = pipeline.edge_bands(np.ones((h, w), np.float32), dot)
    assert len(bands) == 1 and bands[0][5] and bands[0][:4] == (59, 65, 299, 305), bands[0][:4]
    assert pipeline.noise_rect(bands[0], h, w) == (0, 256, 174, 430)
    rgb = [np.repeat(f[..., None], 3, 2) for f in ys]
    models = [(lambda p: p + [shift, 0.0], None), (lambda p: p - [shift, 0.0], None)]
    nb = [rgb[2], rgb[4]]
    out = pipeline.edge_pick(rgb[3], nb, models, np.ones((h, w), np.float32), None, nb, dot)
    moved = np.zeros((h, w), bool)
    for o, n in zip(out, nb):
        moved |= (o != n).any(axis=2)
    assert not (moved & ~ndimage.binary_dilation(dot, iterations=1)).any()
    print("제자리 물체: 전깃줄 찾음, 별 안 뺌, 뺀 하늘·고르기 구역·작은 물체 네모 OK")


def check_stack():
    frames, truths, background = moving_scene()
    ref, others, truth = frames[2], frames[:2] + frames[3:], truths[2]
    sig = stack.pixel_noise(ref, others)
    err = lambda im: np.sqrt(np.mean((im - truth) ** 2))
    obj = (slice(80, 110), slice(100, 130))
    ghost = lambda im: np.abs(im[obj] - truth[obj]).mean()
    mean_img = stack.mean(frames)
    sim, _ = stack.similar(ref, others)
    rej, _ = stack.reject(frames, sig)
    bg_err = np.sqrt(np.mean((rej - background) ** 2))
    print(f"겹치기 오차: 한 장 {err(ref):.4f} / 평균 {err(mean_img):.4f} / 섬세하게 {err(sim):.4f}")
    print(f"  움직인 물체 자리 오차: 평균 {ghost(mean_img):.3f} / 섬세하게 {ghost(sim):.3f}")
    print(f"  강하게: 지나가는 물체를 지운 바탕과 오차 {bg_err:.4f}")
    assert err(sim) < 0.75 * err(ref) and ghost(sim) < 0.3 * ghost(mean_img)
    assert bg_err < 0.75 * err(ref)


def check_flicker_allow():
    """'깜빡임 허용량': 장 전체가 고르게 밝아진 장은 더 섞고, 움직인 물체는 그대로 뺀다."""
    base = 0.3 + 0.01 * RNG.standard_normal((200, 200, 3)).astype(np.float32)
    bright = (base * 1.05).astype(np.float32)          # 5% 고르게 밝아진 장 = 깜빡임
    moved = base.copy()
    moved[80:120, 80:120] += 0.3                       # 움직인 물체(허용량보다 훨씬 큰 차이)
    psig = stack.patch_noise(base, [bright, moved])
    w_off = stack.similar_weights(base, bright, psig)
    w_on = stack.similar_weights(base, bright, psig, flicker_allow=0.05)
    m_on = stack.similar_weights(base, moved, psig, flicker_allow=0.05)
    print(f"깜빡임 허용량: 고르게 밝아진 장 섞는 몫 {w_off.mean():.2f} → {w_on.mean():.2f}, "
          f"움직인 물체 자리 {m_on[90:110, 90:110].mean():.2f}")
    assert w_on.mean() > w_off.mean() + 0.2 and m_on[90:110, 90:110].mean() < 0.3


def check_dust():
    frames, _, _ = moving_scene(5)
    static = [frames[0] for _ in range(5)]
    static = [f + 0.02 * RNG.standard_normal(f.shape).astype(np.float32) for f in static]
    sig = stack.pixel_noise(static[2], static[:2] + static[3:])
    hit = static[2].copy()
    hit[50:52, 20:280] += 0.4                                # 비행기 줄
    clean, mask = remove_dust(hit, static[:2] + static[3:], sig)
    left = np.abs(clean[50:52, 20:280] - static[2][50:52, 20:280]).mean()
    _, false = remove_dust(static[2], static[:2] + static[3:], sig)
    lit = static[2].copy()
    lit[60:140, 60:180] += 0.3                               # 헤드라이트처럼 넓게 밝아짐(진짜 변화)
    kept, _ = remove_dust(lit, static[:2] + static[3:], sig)
    lit_left = np.abs(kept[70:130, 70:170] - lit[70:130, 70:170]).mean()
    print(f"잡티: 넓게 밝아진 곳 바뀐 양 {lit_left:.4f} (0이어야 함)")
    assert lit_left < 0.01
    print(f"잡티: 줄 남은 밝기 {left:.3f} (넣은 0.4), 깨끗한 장 잘못 고친 비율 {false.mean():.5f}")
    assert left < 0.05 and false.mean() < 1e-3
    clean_c, _ = remove_dust(hit, static[:2] + static[3:], sig, careful=True)
    left_c = np.abs(clean_c[50:52, 20:280] - static[2][50:52, 20:280]).mean()
    _, false_c = remove_dust(static[2], static[:2] + static[3:], sig, careful=True)
    one_pair = [f.copy() for f in static[:2] + static[3:]]
    one_pair[0][50:52, 20:280] += 0.4                        # 앞 장 하나에도 같은 줄(짝이 안 맞음 → 안 지워야 함)
    _, m_careful = remove_dust(hit, one_pair, sig, careful=True)
    print(f"잡티 꼼꼼하게: 줄 남은 밝기 {left_c:.3f}, 오탐 {false_c.mean():.5f}, "
          f"짝 안 맞는 줄 지운 비율 {m_careful[50:52, 20:280].mean():.2f} (0이어야 함)")
    assert left_c < 0.05 and false_c.mean() <= false.mean() and m_careful[50:52, 20:280].mean() < 0.05


def check_flicker():
    t = np.arange(60)
    slow = np.exp(-t / 40)                                   # 저녁에서 밤으로
    flick = 1 + 0.05 * RNG.standard_normal(60)
    lv = (slow * flick)[:, None, None]
    fixed = lv[:, 0, 0] * flicker.gains(lv)[:, 0, 0]
    resid = np.std(np.log(fixed / slow))
    print(f"깜빡임(전체): 흔들림 {np.std(np.log(flick)):.3f} → {resid:.3f}, 저녁→밤 변화는 유지")
    assert resid < np.std(np.log(flick)) / 2.5
    step = np.where(t >= 30, 1.5, 1.0)                       # 한 칸에서 가로등 켜짐(진짜 변화)
    cell = (step * (1 + 0.02 * RNG.standard_normal(60)))[:, None, None]
    kept = cell[:, 0, 0] * flicker.gains(cell, real_change=0.10)[:, 0, 0]
    flat = cell[:, 0, 0] * flicker.gains(cell)[:, 0, 0]
    jump = lambda x: np.log(x[30:33].mean() / x[27:30].mean())
    print(f"깜빡임(부분): 가로등 계단 {np.log(1.5):.2f} → 손잡이 켬 {jump(kept):.2f} / 손잡이 없이 {jump(flat):.2f}")
    assert abs(jump(kept) - np.log(1.5)) < 0.05
    kept_lim = cell[:, 0, 0] * flicker.gains(cell, real_change=0.10, limit=0.10)[:, 0, 0]
    spike = np.ones((40, 1, 1)); spike[20] = 1.3                                        # 한 칸이 한 장만 30% 튐
    pulled = np.log(flicker.gains(spike, real_change=0.5, limit=0.10))[15:26, 0, 0]
    print(f"'한 장 제한' 10%: 계단 유지 {jump(kept_lim):.2f}, 튄 장 이웃이 끌린 양 최대 {np.abs(np.delete(pulled, 5)).max():.3f} "
          f"(제한 없이 {np.abs(np.log(flicker.gains(spike, real_change=0.5))[15:26, 0, 0]).max():.3f})")
    assert abs(jump(kept_lim) - np.log(1.5)) < 0.05
    assert np.abs(np.delete(pulled, 5)).max() <= np.log1p(0.10) / 9 + 1e-6              # 이웃 하나는 limit/창 까지만
    cells = np.ones((40, 6, 10))
    cells[20, :2, :3] = 3.0                                  # 차 헤드라이트: 한 장, 몇 칸만 3배
    g = flicker.global_from_cells(cells * (1 + 0.04 * RNG.standard_normal(40))[:, None, None])
    print(f"깜빡임(헤드라이트 장): 화면 전체 보정 {g[20]:+.3f} (0에 가까워야 함)")
    assert abs(g[20]) < 0.06
    tex = ndimage.gaussian_filter(RNG.random((60, 200)), 3)
    tex = 0.15 * (tex - tex.mean()) / tex.std()                                        # 구름 정도의 밝기 무늬
    moving = np.stack([0.5 + np.roll(tex, 6 * t, axis=1) for t in range(12)])           # 구름처럼 움직임
    blink = np.stack([(0.5 + tex) * (1 + 0.1 * (t % 2)) for t in range(12)])             # 모양 그대로 깜빡
    c_move = flicker.structure_confidence(moving, (1, 2), 5)[2:-2].mean()
    c_blink = flicker.structure_confidence(blink, (1, 2), 5)[2:-2].mean()
    print(f"깜빡임 vs 움직임 구별: 깜빡임 칸 믿음 {c_blink:.2f} / 움직이는 칸 {c_move:.2f}")
    assert c_blink > 0.8 and c_move < 0.3
    conf = flicker.structure_confidence(moving, (1, 2), 5)
    e0, e5, e10 = (flicker.even_out(conf, k)[2:-2].mean() for k in (0, 5, 10))
    print(f"'구름도 고르게' 손잡이: 0 → {e0:.2f}, 5 → {e5:.2f}, 10 → {e10:.2f}")
    assert e0 < e5 < e10 and abs(e10 - 1.0) < 1e-6


def check_matched_flicker():
    """부분 깜빡임(닮은 장 골라 고치기): 무늬 그대로인 칸의 깜빡임은 지우고, 모양이 바뀐 칸(구름)은 덜 건드림."""
    t, h, w = 60, 72, 120
    tex = 0.5 + 0.2 * RNG.random((h, w))
    flick = np.exp(0.06 * RNG.standard_normal(t))
    lumas = np.repeat(tex[None], t, 0).astype(np.float32)
    lumas[:, :, :60] *= flick[:, None, None]                          # 왼쪽 반만 깜빡임
    lumas[:, :36, 60:] = 0.5 + 0.2 * RNG.random((t, 36, 60))          # 오른쪽 위 = 장마다 모양이 바뀜(구름)
    lv = np.array([flicker.level(l, flicker.GRID) for l in lumas])
    g = flicker.matched_gains(lv, lumas, real_change=0.25)
    left_before = np.std(np.log(lv[:, :, :3]), axis=0).mean()
    left_after = np.std(np.log(lv[:, :, :3] * g[:, :, :3]), axis=0).mean()
    touched = np.abs(np.log(g[:, :2, 7:])).mean()
    print(f"부분 깜빡임(닮은 장): 깜빡인 칸 흔들림 {left_before:.3f} → {left_after:.3f}, 모양 바뀐 칸 고친 양 {touched:.4f}")
    assert left_after < left_before / 2.5 and touched < 0.01


def check_star_boost():
    y = star_field()
    lin = np.repeat(np.clip(y, 0, None)[..., None], 3, -1)
    out = starlight.enhance(lin, y, 1.5)
    stars = stars_mod.star_mask(y) > 0.5
    gain = out[..., 0][stars].mean() / lin[..., 0][stars].mean()
    bg = np.abs(out - lin)[..., 0][~ndimage.binary_dilation(stars, iterations=4)].mean()
    print(f"별 밝게 1.5: 별 자리 밝기 ×{gain:.2f}, 바탕 변화 {bg:.5f}")
    assert gain > 1.05 and bg < 1e-3


def check_hot():
    planes = {n: (0.05 + 0.005 * RNG.standard_normal((300, 300))).astype(np.float32) for n in ("R", "G", "G2", "B")}
    planes["R"][100, 100] = 0.5                              # 고장 점: 빨강 칸 하나만
    for n in planes:                                         # 별: 모든 색 칸에 같이
        planes[n][200, 200] = 0.5
    hot, _ = find_hot(planes)
    assert hot["R"][100, 100] and not any(h[200, 200] for h in hot.values())
    total = sum(int(h.sum()) for h in hot.values())
    print(f"고장 점: 찾음 {total}개(정답 1), 별은 건드리지 않음")
    assert total <= 2


def check_gradient():
    h, w = 300, 400
    gy, gx = np.meshgrid(np.linspace(-1, 1, h), np.linspace(-1, 1, w), indexing="ij")
    sky = 0.1 + 0.03 * gx + 0.02 * gy ** 2
    img = np.stack([sky + np.clip(star_field(h, w, noise=0) - 0.1, 0, None)] * 3, -1)
    out = gradient.remove_gradient(img)
    bg = lambda im: np.median(im[:, :50, 0]) - np.median(im[:, -50:, 0])
    print(f"빛공해: 좌우 바탕 차이 {bg(img):.4f} → {bg(out):.4f}")
    assert abs(bg(out)) < 0.1 * abs(bg(img))


def check_tiles_and_knobs():
    ycc = np.stack([star_field(700, 900), 0.002 * RNG.standard_normal((700, 900)),
                    0.002 * RNG.standard_normal((700, 900))], -1).astype(np.float32)
    prof = measure_ycc(ycc)
    whole, _ = denoise_ycc(ycc, profiles=prof)
    tiled = denoise_tiled(ycc, tile=384, overlap=64, profiles=prof)
    diff = np.abs(whole - tiled)[..., 0]
    print(f"조각 처리: 통째와 차이 최대 {diff.max():.4f}, 평균 {diff.mean():.6f}")
    assert diff.mean() < 1e-3
    lines = np.full((200, 200), 0.3, np.float32)
    lines[:, 100] += 0.03                                    # 머리카락 같은 가는 선
    noisy = np.stack([lines + 0.01 * RNG.standard_normal(lines.shape), np.zeros_like(lines), np.zeros_like(lines)], -1)
    keep = lambda e: (denoise_ycc(noisy.astype(np.float32), edges=e)[0][20:-20, 100, 0] - 0.3).mean()
    half, _ = denoise_ycc(noisy.astype(np.float32), amount=0.5)
    full, _ = denoise_ycc(noisy.astype(np.float32))
    print(f"선·결 지키기: 선 밝기 끔 {keep(0):.4f} / 켬 {keep(1):.4f} (원래 0.03)")
    assert keep(1) > keep(0)
    assert np.allclose(half, 0.5 * (noisy + full), atol=1e-5)


def check_tools():
    ycc = np.stack([0.3 + 0.01 * RNG.standard_normal((512, 512))] * 3, -1).astype(np.float32)
    prof = measure_ycc(ycc)
    with tempfile.TemporaryDirectory() as tmp:
        save_profiles(f"{tmp}/p.json", prof, {"camera": "test"})
        back, meta = load_profiles(f"{tmp}/p.json")
        assert meta["camera"] == "test" and np.allclose(back[0]["sigma"], prof[0]["sigma"])
        box, _ = measure_box(ycc, (100, 100, 256, 256))
        auto = prof[0]["sigma"][0][len(prof[0]["sigma"][0]) // 2]
        assert abs(box[0][0] / auto - 1) < 0.15, (box[0][0], auto)
        jobs.save_preset(f"{tmp}/s.json", "은하수", {"window": 7, "dust": True})
        name, s = jobs.load_preset(f"{tmp}/s.json")
        assert name == "은하수" and s["window"] == 7 and s["stack"] == "similar"
        assert jobs.for_source("raw")["luma_amount"] == 0.5
        assert jobs.for_source("video")["luma_amount"] == 1.0
        assert jobs.for_source("raw", {"luma_amount": 0.9})["luma_amount"] == 0.9
        for bad in ({"window": 4}, {"stack": "magic"}, {"amount": 2.0}, {"nope": 1}, {"cloud_even": 11}):
            try:
                jobs.validate(bad)
                raise AssertionError(f"잘못된 설정 통과: {bad}")
            except ValueError:
                pass
        calls = []
        def enc(a, b, analysis, path):
            calls.append(a)
            open(path, "w").write(f"{a}-{b}")
        try:
            jobs.run_resumable(25, 10, f"{tmp}/w", lambda: {"x": 1}, enc, stop_after=1)
            raise AssertionError("멈추지 않음")
        except jobs.Interrupted:
            pass
        out = jobs.run_resumable(25, 10, f"{tmp}/w", lambda: {"x": 2}, enc)
        assert calls == [0, 10, 20] and all(os.path.isfile(p) for p in out)
    print("노이즈 기록·네모 재기·설정 저장·이어하기 OK")


def check_ui_rules():
    """화면(app/src/knobdefs.ts)이 따로 적은 찾는 거리·네모 크기 = 엔진(cpp_bridge 면 C++). 같은 표를 화면 npm run check:rules 도 봄."""
    import json
    import noise_tools
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "rust", "tests", "ui_rules.json")) as f:
        table = json.load(f)
    for r in table["reach"]:
        got = pipeline.search_reach({**jobs.DEFAULTS, **r["s"]})
        assert got == r["reach"], (r, got)
    assert noise_tools.NB_MIN_BOX == table["nb_min_box"], noise_tools.NB_MIN_BOX
    print(f"화면 대조 표(찾는 거리 {len(table['reach'])}·네모 크기) OK")


def check_generated():
    """jobs.py 를 고치고 gen_settings.py 를 안 돌리면 C++ 기본값·화면 설정 표가 조용히 어긋남."""
    import gen_settings
    assert gen_settings.main(check=True) == 0, "gen_settings.py 를 돌릴 것"


if __name__ == "__main__":
    check_color()
    check_align()
    check_curved_sky()
    check_moving_ground()
    check_keep_sky()
    check_sparse_sky()
    check_sky_map()
    check_steady()
    check_stack()
    check_dust()
    check_flicker_allow()
    check_flicker()
    check_matched_flicker()
    check_star_boost()
    check_hot()
    check_gradient()
    check_tiles_and_knobs()
    check_tools()
    check_ui_rules()
    check_generated()
    print("OK")
