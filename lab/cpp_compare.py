"""C++ 코어(vncore) ↔ 파이썬 정답 직접 비교. 실행: ../.venv/bin/python cpp_compare.py [모듈…]
입력 = 4차 평가대 캐시(맞춘 31장 1024², 세 장면). 결과 = 최대 차·PSNR·시간."""
import os
import sys
import time

import numpy as np

from cpp_bridge import vncore  # vncore 빌드 폴더(VN_BUILD)는 cpp_bridge 가 찾음

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out", "round4")
SCENES = ("stars", "cars", "clouds")
FAILS = []


def frames(scene, idx=15):
    return np.asarray(np.load(f"{OUT}/cache_{scene}.npy", mmap_mode="r")[idx])


def timed(fn, *a, **k):
    t = time.perf_counter()
    r = fn(*a, **k)
    return r, time.perf_counter() - t


def psnr(a, b, peak=1.0):
    mse = float(np.mean((np.asarray(a, np.float64) - b) ** 2))
    return float("inf") if mse == 0 else 10 * np.log10(peak * peak / mse)


def report(name, py, cc, tol, tp=None, tc=None, rel=False):
    """rel=True: |차| / max(|파이썬|, 1) — 크기 제한 없는 z 값용."""
    py, cc = np.asarray(py, np.float64), np.asarray(cc, np.float64)
    if py.shape != cc.shape:
        FAILS.append(name)
        print(f"  ✗ {name}: 모양 다름 {py.shape} vs {cc.shape}")
        return
    diff = np.abs(py - cc) / (np.maximum(np.abs(py), 1.0) if rel else 1.0)
    err = float(np.nanmax(diff)) if py.size else 0.0
    ok = err <= tol and np.array_equal(np.isnan(py), np.isnan(cc))
    if not ok:
        FAILS.append(name)
    t = f" | 파이썬 {tp:.3f}s C++ {tc:.3f}s" if tp is not None else ""
    print(f"  {'✓' if ok else '✗'} {name}: 최대차 {err:.2e} (허용 {tol:.0e}) PSNR {psnr(py, cc):.1f}dB{t}")


def cmp_pyramid():
    import pyramid
    y = frames("stars")[..., 0]
    report("blur", pyramid.blur(y), vncore.blur(y), 1e-6)
    from scipy import ndimage
    for s in (1.0, 1.5, 3.0, 8.0):
        report(f"gaussian {s}", ndimage.gaussian_filter(y, s), vncore.gaussian_filter(y, s), 1e-6)
    for n in (3, 5, 15, 32):
        report(f"uniform {n}", ndimage.uniform_filter(y, n), vncore.uniform_filter(y, n), 1e-6)
    report("maximum 3", ndimage.maximum_filter(y, 3), vncore.maximum_filter3(y), 0)
    bp, bc = pyramid.build(y, 5), vncore.build(y, 5)
    for i, (a, b) in enumerate(zip(bp, bc)):
        report(f"build[{i}]", a, b, 1e-6)
    report("collapse", pyramid.collapse(bp), vncore.collapse(bc), 1e-6)
    for i, (a, b) in enumerate(zip(pyramid.gaussian_levels(y, 5), vncore.gaussian_levels(y, 5))):
        report(f"gaussian_levels[{i}]", a, b, 1e-6)


def cmp_noise_profile():
    import noise_profile as npf
    for sc in SCENES:
        f = frames(sc)
        for c in range(3):
            p, tp = timed(npf.measure, f[..., c], f[..., 0], 5)
            q, tc = timed(vncore.measure, f[..., c], f[..., 0], 5)
            report(f"{sc} measure c{c} edges", p["edges"], q["edges"], 1e-9)
            rel = np.abs(p["sigma"] - q["sigma"]) / np.maximum(np.abs(p["sigma"]), 1e-12)
            ok = rel.max() <= 1e-5
            if not ok:
                FAILS.append(f"{sc} measure c{c}")
            print(f"  {'✓' if ok else '✗'} {sc} measure c{c} sigma: 상대차 최대 {rel.max():.2e} | 파이썬 {tp:.3f}s C++ {tc:.3f}s")
        g = npf.gaussian_levels(f[..., 0], 5)[1] if hasattr(npf, "gaussian_levels") else None
        prof = npf.measure(f[..., 0], f[..., 0], 5)
        import pyramid
        guide = pyramid.gaussian_levels(f[..., 0], 5)[1]
        report(f"{sc} sigma_map", npf.sigma_map(prof, 1, guide), vncore.sigma_map(prof, 1, guide), 1e-7)


def cmp_stars():
    import stars
    for sc in SCENES:
        y = frames(sc)[..., 0]
        (zp, dp), (zc, dc) = stars.star_z(y), vncore.star_z(y)
        report(f"{sc} star detail", dp, dc, 1e-6)
        report(f"{sc} star z", zp, zc, 1e-3)
        mp, tp = timed(stars.star_mask, y)
        mc, tc = timed(vncore.star_mask, y)
        report(f"{sc} star_mask", mp, mc, 1e-4, tp, tc)
        pp, pc = stars.star_points(y), vncore.star_points(y)
        same = len(pp) == len(pc) and np.abs(pp - pc).max() < 1e-6
        if not same:
            sp = {tuple(np.round(p, 4)) for p in pp}
            sc_ = {tuple(np.round(p, 4)) for p in pc}
            print(f"  {'△'} {sc} star_points: {len(pp)} vs {len(pc)}, 공통 {len(sp & sc_)}")
        else:
            print(f"  ✓ {sc} star_points {len(pp)}개 같음")


def cmp_denoise():
    import denoise
    from tiles import denoise_tiled
    variants = [{}, {"amount": 0.5}, {"edges": 0.5}, {"sharpen": 0.3, "grain": 0.3, "star_keep": 0}]
    for sc in SCENES:
        f = frames(sc)
        prof = denoise.measure_ycc(f)
        for v in variants:
            (p, _), tp = timed(denoise.denoise_ycc, f, prof, **v)
            (c, _), tc = timed(vncore.denoise_ycc, f, prof, **v)
            report(f"{sc} denoise {v or '기본'}", p, c, 2e-5, tp, tc)
    f = frames("stars")[:700, :900]
    prof = denoise.measure_ycc(f)
    report("denoise_tiled", denoise_tiled(f, tile=384, overlap=64, profiles=prof),
           vncore.denoise_tiled(f, tile=384, overlap=64, profiles=prof), 2e-5)


def window(scene, half=2):
    a = np.load(f"{OUT}/cache_{scene}.npy", mmap_mode="r")
    return np.asarray(a[15]), [np.asarray(a[k]) for k in range(15 - half, 16 + half) if k != 15]


def cmp_stack():
    import stack
    for sc in SCENES:
        ref, nb = window(sc)
        report(f"{sc} background_guide", stack.background_guide(ref, nb), vncore.background_guide(ref, nb), 1e-7)
        report(f"{sc} spatial_cap", stack.spatial_cap(ref), vncore.spatial_cap(ref), 1e-7)
        p, tp = timed(stack.pixel_noise, ref, nb)
        c, tc = timed(vncore.pixel_noise, ref, nb)
        report(f"{sc} pixel_noise", p, c, 1e-7, tp, tc)
        psig_p, tp = timed(stack.patch_noise, ref, nb)
        psig_c, tc = timed(vncore.patch_noise, ref, nb)
        report(f"{sc} patch_noise", psig_p, psig_c, 1e-7, tp, tc)
        guide = stack.background_guide(ref, nb)
        report(f"{sc} detail_mismatch", stack.detail_mismatch(ref, nb[0], guide),
               vncore.detail_mismatch(ref, nb[0], guide), 1e-6, rel=True)
        report(f"{sc} coarse_mismatch", stack.coarse_mismatch(ref, nb[0], psig_p),
               vncore.coarse_mismatch(ref, nb[0], psig_p), 1e-6, rel=True)
        for kw in ({}, {"ghost": True}, {"ghost": 2.0}, {"flicker_allow": 0.02}):
            report(f"{sc} similar_weights {kw or '기본'}", stack.similar_weights(ref, nb[0], psig_p, guide=guide, **kw),
                   vncore.similar_weights(ref, nb[0], psig_p, guide=guide, **kw), 5e-5)
        for half in (2, 4):
            ref, nb = window(sc, half)
            (p, dp), tp = timed(stack.similar, ref, nb)
            (c, dc), tc = timed(vncore.similar, ref, nb)
            report(f"{sc} similar {2 * half + 1}장", p, c, 5e-5, tp, tc)
            report(f"{sc} similar den", dp, dc, 1e-4)
        sig = stack.pixel_noise(ref, nb)
        (p, kp), tp = timed(stack.reject, [ref] + nb, sig)
        (c, kc), tc = timed(vncore.reject, [ref] + nb, sig)
        report(f"{sc} reject", p, c, 1e-6, tp, tc)
        report(f"{sc} reject kept", kp, kc, 1e-6)
        report(f"{sc} mean", stack.mean([ref] + nb), vncore.mean([ref] + nb), 1e-6)
        report(f"{sc} trails", stack.trails([ref] + nb), vncore.trails([ref] + nb), 0)
    ref, nb = window("clouds")
    big = lambda im: np.ascontiguousarray(np.tile(im, (2, 2, 1)))    # 2048² — 2차원 행 솎기 경로까지
    ref, nb = big(ref), [big(o) for o in nb]
    (p, _), tp = timed(stack.similar, ref, nb)
    (c, _), tc = timed(vncore.similar, ref, nb)
    report("similar 2048² 5장", p, c, 5e-5, tp, tc)


def cmp_color():
    import colorio
    import media_in
    import pipeline
    rng = np.random.default_rng(0)
    x32 = (rng.random((64, 64, 3)) * 1.2 - 0.1).astype(np.float32)
    for x in (x32, x32.astype(np.float64)):
        tag = str(x.dtype)
        for t in ("pq", "hlg", "sdr"):
            report(f"to_nits {t} {tag}", colorio.to_nits(x, t), vncore.to_nits(x, t), 1e-9, rel=True)
            n = colorio.to_nits(np.clip(x, 0, 1), t) * 1.3
            report(f"from_nits {t} {tag}", colorio.from_nits(n, t), vncore.from_nits(n, t), 1e-6)
        for mtx in ("bt2020", "bt709"):
            report(f"ycc_to_rgb {mtx} {tag}", media_in.ycc_to_rgb_m(x, mtx), vncore.ycc_to_rgb_m(x, mtx), 1e-7)
            report(f"rgb_to_ycc {mtx} {tag}", media_in.rgb_to_ycc_m(x, mtx), vncore.rgb_to_ycc_m(x, mtx), 1e-7)
    f = frames("stars")
    for color in ({"transfer": "pq", "matrix": "bt2020"}, {"transfer": "hlg", "matrix": "bt709"}):
        lin = pipeline.to_linear(f, color)
        report(f"to_linear {color['transfer']}", lin, vncore.to_linear(f, color), 1e-6, rel=True)
        g = lin * np.float64(1.07)
        report(f"from_linear {color['transfer']} f64", pipeline.from_linear(g, color), vncore.from_linear(g, color), 1e-6)
        report(f"lin_luma {color['transfer']}", pipeline.lin_luma(f, color), vncore.lin_luma(f, color), 1e-6, rel=True)


def cmp_flicker():
    import flicker
    d = np.load(os.path.join(os.path.dirname(OUT), "step3", "maebang_stats.npz"))
    lumas = d["luma"][600:700].astype(np.float32)
    lv = np.array([flicker.level(l, flicker.GRID) for l in lumas])
    lc = np.array([vncore.level(l, flicker.GRID) for l in lumas])
    report("level", lv, lc, 1e-6, rel=True)
    report("level 전체", flicker.level(lumas[0]), vncore.level(lumas[0]), 1e-6, rel=True)
    p, tp = timed(flicker.without_passing, lumas)
    c, tc = timed(vncore.without_passing, lumas)
    report("without_passing", p, c, 0, tp, tc)
    lg = np.log(lv)
    for w in (9, 15):
        report(f"smooth_curve w{w}", flicker.smooth_curve(lg, w), vncore.smooth_curve(lg, w), 1e-12)
        report(f"global_from_cells w{w}", flicker.global_from_cells(lv, w), vncore.global_from_cells(lv, w), 1e-12)
        for kw in ({}, {"real_change": 0.1}, {"real_change": 0.1, "limit": 0.1}):
            report(f"gains w{w} {kw}", flicker.gains(lv, w, **kw), vncore.gains(lv, w, **kw), 1e-12)
    g = np.exp(flicker.global_from_cells(lv, 15))
    small = lumas.astype(np.float64) * g[:, None, None]
    report("pair_shape_diff", flicker.pair_shape_diff(small), vncore.pair_shape_diff(small), 1e-12)
    for kw in ({}, {"limit": 0.1}, {"cloud_even": 5.0}, {"real_change": 0.25, "limit": 0.1}):
        p, tp = timed(flicker.matched_gains, lv * g[:, None, None], small, **kw)
        c, tc = timed(vncore.matched_gains, lv * g[:, None, None], small, **kw)
        report(f"matched_gains {kw}", p, c, 1e-12, tp, tc)
    cells = flicker.matched_gains(lv * g[:, None, None], small)[50]
    report("gain_map", flicker.gain_map(cells, (1024, 768)), vncore.gain_map(cells, (1024, 768)), 1e-7)


def model_tuple(t):
    """파이썬 하늘 변환 → vncore 튜플."""
    import align
    if t is None:
        return ("none",)
    if isinstance(t, align.CurvedSky):
        return ("curved", list(t.cx), list(t.cy), t.h, t.w)
    return ("affine", list(t.params[:2].ravel()))


def cmp_align():
    import align
    import pipeline
    from media_in import read_video
    from samples import video_path
    cache = f"{OUT}/cpp_align_frames.npy"       # 매방 은하수 612·620·627 장 전체(4096×2304) — 처음 한 번만 읽음
    if not os.path.isfile(cache):
        fr = [next(read_video(video_path("maebang"), start=k, count=1)) for k in (612, 620, 627)]
        np.save(cache, np.stack(fr))
    fr = np.load(cache, mmap_mode="r")
    ref, far, near = (np.asarray(fr[k]) for k in (1, 0, 2))
    for name, img, gap in (("8장 떨어짐", far, -8), ("7장 떨어짐", near, 7)):
        reach = pipeline.reach_for(gap)
        tp, t1 = timed(align.sky_transform, ref[..., 0], img[..., 0], reach)
        tc, t2 = timed(vncore.sky_transform, ref[..., 0], img[..., 0], reach)
        kind_p = type(tp).__name__
        from stars import star_points
        pr, pi = star_points(ref[..., 0]), star_points(img[..., 0])
        stat = {}
        for who, mdl in (("py", tp), ("cc", lambda q: vncore.apply_model(tc, q))):
            src, dst = align._pairs(pr, pi, mdl, 3.0)
            e = np.linalg.norm(mdl(src) - dst, axis=1)
            stat[who] = (len(src), np.median(e), np.percentile(e, 90))
        # RANSAC 난수가 달라 모델은 다름 → 기준은 별 짝 잔차(중앙값 ≤ 파이썬 + 0.05px, 짝 수 ≥ 95%)
        ok = ((kind_p == "CurvedSky") == (tc[0] == "curved") and stat["cc"][1] <= stat["py"][1] + 0.05
              and stat["cc"][0] >= 0.95 * stat["py"][0])
        if not ok:
            FAILS.append(f"sky_transform {name}")
        print(f"  {'✓' if ok else '✗'} sky_transform {name}: {kind_p}/{tc[0]}, 별 짝 수·잔차 중앙값·90% "
              f"파이썬 {stat['py'][0]}·{stat['py'][1]:.3f}·{stat['py'][2]:.3f} / C++ {stat['cc'][0]}·{stat['cc'][1]:.3f}·"
              f"{stat['cc'][2]:.3f}px | 파이썬 {t1:.2f}s C++ {t2:.2f}s")
        mt = model_tuple(tp)
        wp, t1 = timed(align.warp, img, tp)
        wc, t2 = timed(vncore.warp, img, mt)
        report(f"warp {name} (같은 모델)", wp, wc, 1e-5, t1, t2)
        ev_p = align.sky_evidence(ref[..., 0], wp[..., 0], img[..., 0])
        ev_c = vncore.sky_evidence(ref[..., 0], wp[..., 0], img[..., 0])
        report(f"sky_evidence {name}", ev_p, ev_c, 1e-4, rel=True)
    ev = align.sky_evidence(ref[..., 0], align.warp(far, align.sky_transform(ref[..., 0], far[..., 0], 64))[..., 0], far[..., 0])
    mp, mc = align.sky_mask(ev, ref.shape[:2]), vncore.sky_mask(ev, ref.shape[:2])
    report("sky_mask", mp, mc, 1e-6)
    t = align.sky_transform(ref[..., 0], far[..., 0], 64)
    report("align_sky_ground", align.align_sky_ground(ref, far, t, mp), vncore.align_sky_ground(far, model_tuple(t), mp), 1e-5)
    # 맞추기 결과(각자 모델) 비교: 별 자리에서 ref 와 차이
    wp = align.warp(far, t)
    wc = vncore.warp(far, vncore.sky_transform(ref[..., 0], far[..., 0], 64))
    print(f"  · 각자 모델로 옮긴 결과 차이: 중앙값 {np.median(np.abs(wp - wc)):.2e}, 99% {np.percentile(np.abs(wp - wc), 99):.2e}")
    cmp_ground()


def cmp_local():
    """조각마다 맞추기: 청량산 움직이는 카메라 450 ↔ 448·452. 조각 차이 합(float) 더하는 순서가 numpy 와 달라
    비긴 후보·소수점이 아주 조금 갈림 → 밀림이 0.01 화소 넘게 다른 조각 1% 미만, 옮긴 장 평균 차 1e-4 미만."""
    import align
    from media_in import read_video
    from samples import video_path
    fr = list(read_video(video_path("cheong_motion"), start=448, count=5))
    for j in (0, 4):
        (wp, vp), tp = timed(align.align_local, fr[2], fr[j])
        (wc, vc), tc = timed(vncore.align_local, fr[2], fr[j])
        far = float(np.mean(np.abs(vp - vc).max(-1) > 0.01)) if vp.shape == vc.shape else 1.0
        dm = float(np.abs(wp - wc).mean()) if wp.shape == wc.shape else 1.0
        ok = far < 0.01 and dm < 1e-4
        if not ok:
            FAILS.append(f"align_local {j}")
        print(f"  {'✓' if ok else '✗'} align_local {j - 2:+d}장: 밀림 다른 조각 {far * 100:.3f}%, 옮긴 장 평균 차 {dm:.1e}"
              f" | 파이썬 {tp:.2f}s C++ {tc:.3f}s")


def cmp_ground():
    """카메라가 움직이는 영상(청량산 Motion 443·450·452·457): 땅 밀림 파이썬 ↔ C++ (0.1px 안), 땅까지 옮긴 결과."""
    import align
    import pipeline
    from media_in import read_video
    from samples import video_path
    cache = f"{OUT}/cpp_motion_frames.npy"
    if not os.path.isfile(cache):
        np.save(cache, np.stack([next(read_video(video_path("cheong_motion"), start=k, count=1)) for k in (443, 450, 452, 457)]))
    fr = np.load(cache, mmap_mode="r")
    ref = np.asarray(fr[1])
    for k, gap in ((2, 2), (0, -7), (3, 7)):
        img = np.asarray(fr[k])
        reach = pipeline.reach_for(gap)
        (tp, gp), t1 = timed(align.sky_and_ground, ref[..., 0], img[..., 0], reach)
        (tc, gc), t2 = timed(vncore.sky_and_ground, ref[..., 0], img[..., 0], reach)
        ok = gp is not None and gc is not None and np.abs(np.array(gc) - gp).max() <= 0.1
        if not ok:
            FAILS.append(f"sky_and_ground {gap}")
        print(f"  {'✓' if ok else '✗'} sky_and_ground {gap:+d}장: 땅 파이썬 {gp} / C++ {gc} | 파이썬 {t1:.2f}s C++ {t2:.2f}s")
    mask = np.clip(np.linspace(1.5, -0.5, ref.shape[0], dtype=np.float32), 0, 1)[:, None] * np.ones((1, ref.shape[1]), np.float32)
    report("align_sky_ground 땅 밀림", align.align_sky_ground(ref, img, tp, mask, gp),
           vncore.align_sky_ground(img, model_tuple(tp), mask, tuple(map(float, gp))), 1e-5)


def iou(a, b):
    u = np.logical_or(a, b).sum()
    return 1.0 if u == 0 else np.logical_and(a, b).sum() / u


def cmp_dust():
    import dust
    import stack
    cache = f"{OUT}/cpp_dust_frames.npy"        # 매방 JXL 308~312 (310 = 인공위성 줄) 1024×1600, 하늘 맞춘 이웃
    if not os.path.isfile(cache):   # 만들던 원본(매방 JXL)은 지워져 다시 못 만듦
        raise SystemExit(f"캐시 없음: {cache}")
    a = np.load(cache)
    ref, nb = a[0], list(a[1:])
    sig = stack.pixel_noise(ref, nb)
    for careful in (False, True):
        (mp, medp), tp = timed(dust.find_dust, ref, nb, sig, careful)
        (mc, medc), tc = timed(vncore.find_dust, ref, nb, sig, careful)
        v = iou(mp, mc)
        ok = v >= 0.99
        if not ok:
            FAILS.append(f"find_dust careful={careful}")
        print(f"  {'✓' if ok else '✗'} find_dust {'꼼꼼하게' if careful else '빠르게'}: 지운 자리 {mp.sum()} / {mc.sum()}, "
              f"IoU {v:.4f} | 파이썬 {tp:.2f}s C++ {tc:.2f}s")
        report("  med", medp, medc, 1e-7)
    for k in (3.0, 2.5):
        (op, mp), tp = timed(dust.fill_dark, ref, nb, sig, k)
        (oc, mc), tc = timed(vncore.fill_dark, ref, nb, sig, k)
        report(f"fill_dark k={k} (메운 자리 {mp.sum()})", mp, mc, 0)
        report(f"  메운 장", op, oc, 0, tp, tc)
    z = np.random.default_rng(1).standard_normal((300, 400))
    z[150, 50:350] += 3.0
    report("find_lines (가짜 줄)", dust.find_lines(z), vncore.find_lines(z), 0)
    m = np.zeros((200, 300), bool)
    m[50:70, 50:80] = True
    m[100, 10:200] = True
    m[60, 75:120] = True
    report("only_thin", dust.only_thin(m), vncore.only_thin(m), 0)


def cmp_extras():
    import gradient
    import hotpixel
    import pipeline
    import starlight
    color = {"transfer": "pq", "matrix": "bt2020"}
    f = frames("stars")
    lin = pipeline.to_linear(f, color)
    sky = np.clip(np.linspace(1.5, -0.5, f.shape[0], dtype=np.float32), 0, 1)[:, None] * np.ones(f.shape[1], np.float32)
    report("star gain", starlight.gain(lin, 2.0), vncore.star_gain(lin, 2.0), 1e-6)
    report("enhance", starlight.enhance(lin, f[..., 0], 2.0, True, sky), vncore.enhance(lin, f[..., 0], 2.0, True, sky), 1e-5, rel=True)
    yy, xx = np.mgrid[0:f.shape[0], 0:f.shape[1]] / 1024.0
    glow = (lin + (0.3 * xx + 0.2 * yy ** 2)[..., None]).astype(np.float32)
    report("fit_background", gradient.fit_background(glow[..., 1], sky), vncore.fit_background(glow[..., 1], sky), 1e-6, rel=True)
    report("remove_gradient", gradient.remove_gradient(glow, sky), vncore.remove_gradient(glow, sky), 1e-6, rel=True)
    # 하늘 없으면 파이썬 기준값 = bg.mean() float32(8192개 묶음 합) — C++ double 평균과 1e-5 수준 차이
    report("remove_gradient 하늘 없음", gradient.remove_gradient(glow), vncore.remove_gradient(glow), 5e-5, rel=True)
    import rawpy
    from rawpath import _split
    path = os.path.join(os.path.dirname(OUT), "..", "..", "sample", "daynight", "maebang", "raw", "DSC08138.ARW")
    with rawpy.imread(path) as raw:
        planes, _ = _split(raw.raw_image_visible, raw.raw_pattern, raw.color_desc.decode(),
                           np.array(raw.black_level_per_channel, np.float32), float(raw.white_level))
    planes = {k: np.ascontiguousarray(v[:1200, :1800]) for k, v in planes.items()}
    (hp, sp), tp = timed(hotpixel.find_hot, planes)
    (hc, sc), tc = timed(vncore.find_hot, list(planes.values()))
    for (name, a), b in zip(hp.items(), hc):
        v = iou(a, b)
        ok = v >= 0.99 and sp[name] == sc[list(hp).index(name)]
        if not ok:
            FAILS.append(f"find_hot {name}")
        print(f"  {'✓' if ok else '✗'} find_hot {name}: 고장 점 {a.sum()} / {b.sum()}, 별 {sp[name]} / {sc[list(hp).index(name)]}, IoU {v:.4f}")
    print(f"    시간 파이썬 {tp:.2f}s C++ {tc:.2f}s")
    fp = hotpixel.fix_hot(planes, hp)
    fc = vncore.fix_hot(list(planes.values()), list(hp.values()))
    for (name, a), b in zip(fp.items(), fc):
        report(f"fix_hot {name}", a, b, 0)


def cmp_pipeline():
    color = {"transfer": "pq", "matrix": "bt2020"}
    _cmp_deflicker(color)
    _cmp_merge()
    _cmp_process_frame(color)


def _cmp_deflicker(color):
    import pipeline
    from jobs import DEFAULTS
    a = np.load(f"{OUT}/cache_clouds.npy", mmap_mode="r")
    fr = [np.asarray(a[k]) for k in range(8, 23)]
    for local in (False, True):
        s = dict(DEFAULTS, flicker_local=local)
        (op, rp), tp = timed(pipeline.deflicker, fr, color, s)
        (oc, rc), tc = timed(vncore.deflicker, fr, color, s)
        report(f"deflicker 부분={local}", np.stack(op), np.stack(oc), 1e-6, tp, tc)
        # 칸 밝기(level)가 파이썬은 float32 평균 → 상대 1e-7 수준 차이가 곱에 그대로
        report(f"  전체 곱", rp["global"], rc["global"], 1e-6)
        if local:   # 곱이 크게 바뀌는 장면 + 가중 직선 맞춤이라 float32 칸 밝기 차가 1e-6 을 넘고, 잔 칸 두 단계는
            # 굵은 칸 곱 차가 잔 칸 재기에 한 번 더 들어가 1e-5 (결과 장 허용 1e-6 은 그대로)
            report(f"  칸 곱", rp["cells"], rc["cells"], 1e-5)


def _cmp_merge():
    import pipeline
    from jobs import DEFAULTS
    for sc in SCENES:
        ref, nb = window(sc)
        for extra in ({}, {"stack": "reject"}, {"stack": "mean"}, {"dust": True}, {"dust": True, "dust_mode": "fast"},
                      {"dark_fill": 3.0}, {"dust": True, "dark_fill": 2.5},
                      {"stack": "none"}):
            s = dict(DEFAULTS, **extra)
            (op, ip), tp = timed(pipeline.merge, ref, nb, s)
            (oc, ic), tc = timed(vncore.merge, ref, nb, s)
            report(f"{sc} merge {extra or '기본'}", op, oc, 5e-5, tp, tc)


def _cmp_process_frame(color):
    import pipeline
    from jobs import DEFAULTS
    s = dict(DEFAULTS, align="none")
    a = np.load(f"{OUT}/cache_cars.npy", mmap_mode="r")
    fr = [np.asarray(a[k]) for k in range(13, 18)]
    (op, mp, _), tp = timed(pipeline.process_frame, fr, 2, s)
    (oc, mc, _), tc = timed(vncore.process_frame, fr, 2, s)
    report("process_frame 맞추기 없음(차 불빛)", op, oc, 1e-4, tp, tc)
    print(f"    PSNR {psnr(op, oc):.1f}dB (기준 ≥ 60)")
    if psnr(op, oc) < 60:
        FAILS.append("process_frame none PSNR")
    s = dict(DEFAULTS, star_boost=1.8)
    report("boost_stars", pipeline.boost_stars(op, s, color), vncore.boost_stars(op, s, color), 1e-5)
    # 하늘 맞추기: 맞추기 전 진짜 장(매방 618~622, 별 장면 조각)
    cache = f"{OUT}/cpp_sky_frames.npy"
    if not os.path.isfile(cache):
        from media_in import read_video
        from samples import video_path
        np.save(cache, np.stack(list(read_video(video_path("maebang"), start=618, count=5, crop=(1280, 600, 1024, 1024)))))
    fr = list(np.load(cache))
    sky_p, sky_c = pipeline.find_sky(fr, 2), vncore.find_sky(fr, 2)
    same = float(np.mean(np.abs(sky_p - sky_c) < 1e-3))
    print(f"  {'✓' if same >= 0.995 else '✗'} find_sky: 픽셀 일치 {same * 100:.2f}% (하늘 비율 {sky_p.mean():.3f}/{sky_c.mean():.3f})")
    if same < 0.995:
        FAILS.append("find_sky")
    s = dict(DEFAULTS)
    (op, _, _), tp = timed(pipeline.process_frame, fr, 2, s, sky_p)
    (oc, _, _), tc = timed(vncore.process_frame, fr, 2, s, sky_p)
    v = psnr(op, oc)
    print(f"  {'✓' if v >= 50 else '✗'} process_frame 하늘 맞추기: PSNR {v:.1f}dB (기준 ≥ 50), 최대차 {np.abs(op - oc).max():.2e}"
          f" | 파이썬 {tp:.2f}s C++ {tc:.2f}s")
    if v < 50:
        FAILS.append("process_frame sky PSNR")


def sdr_small(ycc, matrix, down=2):
    """미리보기 SDR 작은 그림 파이썬 기준(옛 render_video.sdr_small): down×down 평균 → RGB → 8비트"""
    from media_in import ycc_to_rgb_m
    from preview import to_srgb8
    h, w = ycc.shape[0] // down * down, ycc.shape[1] // down * down
    small = ycc[:h, :w].reshape(h // down, down, w // down, down, 3).mean(axis=(1, 3))
    return to_srgb8(ycc_to_rgb_m(small, matrix), 1.0)


def cmp_frameout():
    import media_out
    f = frames("cars")
    for bits in (10, 8):
        report(f"quantize_ycc {bits}bit 디더 없음", media_out.quantize_ycc(f, bits), vncore.quantize_ycc(f, bits), 0)
    q = vncore.quantize_ycc(f, 10, 1.0, 7).astype(np.int32) - media_out.quantize_ycc(f, 10).astype(np.int32)
    print(f"  · 디더 1.0: 코드 차 범위 {q.min()}~{q.max()}, 평균 {q.mean():+.4f} (파이썬과 난수 다름, 평균 0 근처면 정상)")
    p, c = sdr_small(f, "bt2020"), vncore.sdr_preview(f, "bt2020", 2, 1.0)
    d = np.abs(p.astype(int) - c)
    ok = d.max() <= 1
    if not ok:
        FAILS.append("sdr_preview")
    print(f"  {'✓' if ok else '✗'} sdr_preview: 8비트 차 최대 {d.max()}, 다른 값 비율 {np.mean(d > 0) * 100:.3f}%")


MODULES = {"pyramid": cmp_pyramid, "noise_profile": cmp_noise_profile, "stars": cmp_stars, "denoise": cmp_denoise, "stack": cmp_stack, "color": cmp_color, "flicker": cmp_flicker, "align": cmp_align, "local": cmp_local, "dust": cmp_dust, "extras": cmp_extras, "pipeline": cmp_pipeline, "frameout": cmp_frameout}

if __name__ == "__main__":
    for name in sys.argv[1:] or MODULES:
        print(f"[{name}]")
        MODULES[name]()
    print("전부 통과" if not FAILS else f"실패 {len(FAILS)}: {FAILS}")
    sys.exit(1 if FAILS else 0)
