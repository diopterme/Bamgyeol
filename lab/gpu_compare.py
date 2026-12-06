"""C++ CPU 판 ↔ GPU 판 직접 비교(같은 vncore, set_gpu 로 바꿈). 실행: ../.venv/bin/python gpu_compare.py [묶음 …]
묶음: similar denoise align measure motion dark boost reject echo gain encode strips (빼면 전부). 하나라도 허용치를 넘으면 끝 코드 1.
GPU 는 float 계산이라 같은 값이 아님 → 최대차·평균차를 허용치(TOL)와 비교하고 PSNR·시간도 보임.
입력 = 평가대 캐시(1024² 세 장면) + 4K 크기(2×2 이어 붙임) + 맞추기·잡티 캐시(cpp_compare 와 같은 파일)."""
import os
import sys
import time

import numpy as np

from cpp_bridge import vncore  # vncore 빌드 폴더(VN_BUILD)는 cpp_bridge 가 찾음

from cpp_compare import OUT, SCENES, psnr, window

# 허용치 = (최대차, 평균차): 맥 Metal 에서 잰 지금 차이(2026-12-06, 바꾸기 전 판)의 2~5배. 0 = 같은 값이어야 함.
# 문턱을 넘나드는 화소(잔상 끊기·겹치기 무게·고르게 다듬기 배율)는 최대차가 커서 평균차로 봄.
# encode 는 Metal 이 CPU 판으로 해 0 — CUDA 허용치는 아직 안 잰 어림(코드값 1).
TOL = {
    "denoise": (1e-6, 5e-8),          # 잰 값 4.2e-7·1.0e-8
    "similar": (5e-3, 1e-7),          # 2.1e-3(잔상 끊기 문턱)·2.7e-8
    "similar_den": (5e-3, 1e-4),      # 2.2e-3·2.4e-5
    "similar_scale": (2, 3e-4),       # 1.23(포화 구름)·7.4e-5
    "align": (5e-6, 2e-8),            # 1.6e-6·4.5e-9
    "filter": (1e-6, 1e-7),           # 1.2e-7·1.7e-8
    "pyramid": (1e-6, 1e-7),          # 1.8e-7·2.1e-8
    "spatial_cap": (1e-6, 2e-7),      # 1.9e-7·4.5e-8
    "motion_warp": (2e-4, 5e-7),      # 7.0e-5·8.9e-8
    "dark": (0, 0),
    "boost": (1e-4, 5e-6),            # 2.1e-5·1.3e-6
    "reject": (1e-6, 2e-8),           # 1.8e-7·5.5e-9
    "echo": (0, 0),
    "gain": (5e-5, 5e-6),             # 1.1e-5·1.5e-6(PQ)
    "encode": (1, 1e-2),
    "strips": (1 / 65535, 1e-7),      # 0·0
}
MEASURE_REL = 5e-5   # measure_ycc σ표 차 최대(표 최대 대비), 잰 값 5.8e-6
STARS_SAME = 0.99    # star_points 같은 점 비율, 잰 값 99.6%
FLOW_FAR = 0.0       # 움직임 정렬: 밀림이 0.01 화소 넘게 다른 조각 비율(같은 값)

FAILS = []


def both(fn, *a, reps=2, **k):
    """(CPU 결과, GPU 결과, CPU 초, GPU 초) — 시간은 reps 번 중 가장 빠른 것(GPU 첫 회 컴파일 빼려고)."""
    out = []
    for on in (False, True):
        vncore.set_gpu(on)
        best, r = 1e9, None
        for _ in range(reps):
            t = time.perf_counter()
            r = fn(*a, **k)
            best = min(best, time.perf_counter() - t)
        out.append((r, best))
    vncore.set_gpu(False)
    return out[0][0], out[1][0], out[0][1], out[1][1]


def verdict(name, ok, text):
    if not ok:
        FAILS.append(name)
    print(f"  {'✓' if ok else '✗'} {name}: {text}")


def show(kind, name, c, g, tc=None, tg=None):
    """CPU 결과 c ↔ GPU 결과 g 를 TOL[kind] 로 판정."""
    c, g = np.asarray(c, np.float64), np.asarray(g, np.float64)
    if c.shape != g.shape:
        verdict(name, False, f"모양 다름 {c.shape} vs {g.shape}")
        return
    nan = np.isnan(c)
    if not np.array_equal(nan, np.isnan(g)):
        verdict(name, False, f"NaN 자리 다름 CPU {int(nan.sum())} GPU {int(np.isnan(g).sum())}")
        return
    d = np.abs(c - g)[~nan]   # 둘 다 NaN 인 자리(색 변환 밖 값)는 뺌
    mx, mn = (float(d.max()), float(d.mean())) if d.size else (0.0, 0.0)
    tmax, tmean = TOL[kind]
    t = f" | CPU {tc:.3f}s GPU {tg:.3f}s ({tc / tg:.1f}배)" if tc is not None else ""
    verdict(name, mx <= tmax and mn <= tmean,
            f"최대차 {mx:.2e} 평균차 {mn:.2e} (허용 {tmax:.0e}·{tmean:.0e}) PSNR {psnr(c, g):.1f}dB{t}")


def big(im):
    """1024² 캐시 장 → 4K 크기(이어 붙임)"""
    return np.ascontiguousarray(np.tile(im, (3, 4, 1))[:2304, :4096])


def sky_ramp(h, w):
    """위 = 하늘(1) → 아래 = 땅(0) 지도"""
    return np.clip(np.linspace(1.5, -0.5, h, dtype=np.float32), 0, 1)[:, None] * np.ones((1, w), np.float32)


def cmp_denoise():
    variants = [{}, {"amount": 0.5}, {"sharpen": 0.3, "grain": 0.3}, {"luma_amount": 0.5, "by_size": (1.2, 1.0, 0.8)}]
    for sc in SCENES:
        f = window(sc)[0]
        prof = vncore.measure_ycc(f)
        for v in variants:
            (c, _), (g, _), tc, tg = both(vncore.denoise_ycc, f, prof, star_keep=0, **v)
            show("denoise", f"{sc} denoise {v or '기본'}", c, g, tc, tg)
        scale = np.clip(np.linspace(0.8, 3.0, f.shape[1], dtype=np.float32)[None, :] * np.ones(f.shape[:2], np.float32), 0.8, 3)
        (c, _), (g, _), tc, tg = both(vncore.denoise_ycc, f, prof, star_keep=0, sigma_scale=scale)
        show("denoise", f"{sc} denoise σ 배율 지도", c, g, tc, tg)
    f = big(window("clouds")[0])
    prof = vncore.measure_ycc(f)
    (c, _), (g, _), tc, tg = both(vncore.denoise_ycc, f, prof, star_keep=0)
    show("denoise", "denoise 4K", c, g, tc, tg)
    odd = np.ascontiguousarray(f[:1001, :1533])   # 홀수 크기(피라미드 반올림)
    (c, _), (g, _), tc, tg = both(vncore.denoise_ycc, odd, vncore.measure_ycc(odd), star_keep=0)
    show("denoise", "denoise 홀수 크기", c, g, tc, tg)


def cmp_align():
    """이웃 옮기기: 같은 모델·지도로 CPU ↔ GPU (매방 은하수 = 3차 곡면, 청량산 Motion = 땅 밀림)."""
    fr = np.load(f"{OUT}/cpp_align_frames.npy", mmap_mode="r")
    ref, far = np.asarray(fr[1]), np.asarray(fr[0])
    t = vncore.sky_transform(ref[..., 0], far[..., 0], 64)
    ev = vncore.sky_evidence(ref[..., 0], vncore.warp(far, t)[..., 0], far[..., 0])
    mask = vncore.sky_mask(ev, ref.shape[:2])
    print("  모델", t[0])
    c, g, tc, tg = both(vncore.align_sky_ground, far, t, mask)
    show("align", "align_sky_ground 곡면", c, g, tc, tg)
    aff = ("affine", [1.0002, -0.0003, -12.37, 0.0004, 0.9998, 3.81])   # 회전·이동 조금, 가장자리 밖도 읽음
    c, g, tc, tg = both(vncore.align_sky_ground, far, aff, mask)
    show("align", "align_sky_ground 아핀", c, g, tc, tg)
    fr = np.load(f"{OUT}/cpp_motion_frames.npy", mmap_mode="r")
    ref, img = np.asarray(fr[1]), np.asarray(fr[3])
    t, gr = vncore.sky_and_ground(ref[..., 0], img[..., 0], 64)
    mask = sky_ramp(*ref.shape[:2])
    print("  모델", t[0], "땅", gr)
    c, g, tc, tg = both(vncore.align_sky_ground, img, t, mask, gr)
    show("align", "align_sky_ground 땅 밀림", c, g, tc, tg)


def cmp_motion():
    """움직임 정렬(조각마다 맞추기): 청량산 Motion 4K, 밀림은 같은 값·옮긴 장은 float 차만."""
    fr = np.load(f"{OUT}/cpp_motion_frames.npy", mmap_mode="r")
    ref = np.asarray(fr[1])
    for j in (0, 3):
        (wc, vc), (wg, vg), tc, tg = both(vncore.align_local, ref, np.asarray(fr[j]))
        far = float(np.mean(np.abs(vc - vg).max(-1) > 0.01)) if vc.shape == vg.shape else 1.0
        verdict(f"align_local {j - 1:+d}장 밀림", far <= FLOW_FAR, f"0.01 화소 넘게 다른 조각 {far * 100:.3f}% (허용 {FLOW_FAR * 100:.3f}%)")
        show("motion_warp", f"align_local {j - 1:+d}장 옮긴 장", wc, wg, tc, tg)


def cmp_dark():
    """어두운 점 메우기: 매방 JXL 308~312(1024×1600), 메운 자리·메운 장 같은 값."""
    a = np.load(f"{OUT}/cpp_dust_frames.npy")
    ref, nb = a[0], list(a[1:])
    sig = vncore.pixel_noise(ref, nb)
    for k in (3.0, 2.5):
        (oc, mc), (og, mg), tc, tg = both(vncore.fill_dark, ref, nb, sig, k)
        show("dark", f"fill_dark k={k} 메운 자리 ({int(mc.sum())})", mc, mg)
        show("dark", f"fill_dark k={k} 메운 장", oc, og, tc, tg)


def cmp_boost():
    """별 밝게: 4K 장 하나, 하늘 지도 없음·있음."""
    from jobs import DEFAULTS
    f = np.asarray(np.load(f"{OUT}/cpp_motion_frames.npy", mmap_mode="r")[1])
    color = {"transfer": "pq", "matrix": "bt2020"}
    for boost in (1.8, 3.0):
        s = dict(DEFAULTS, star_boost=boost)
        c, g, tc, tg = both(vncore.boost_stars, f, s, color)
        show("boost", f"boost_stars {boost}", c, g, tc, tg)
    c, g, tc, tg = both(vncore.boost_stars, f, dict(DEFAULTS, star_boost=1.8), color, sky_ramp(*f.shape[:2]))
    show("boost", "boost_stars 1.8 하늘 지도", c, g, tc, tg)


def cmp_reject():
    """강하게 화소 단계: 7장(가운데 = 기준), 세 장면."""
    for sc in SCENES:
        ref, nb = window(sc, 3)
        frames = nb[:3] + [ref] + nb[3:]
        sig = vncore.patch_noise(ref, nb)
        (c, kc), (g, kg), tc, tg = both(vncore.reject, frames, sig, ref_at=3)
        show("reject", f"{sc} reject", c, g, tc, tg)


def cmp_echo():
    """잔상 밝은 것만(기본): 지나간 6장 + 지금 장, 세 장면."""
    from jobs import DEFAULTS
    s = dict(DEFAULTS, stack="echo")
    for sc in SCENES:
        a = np.load(f"{OUT}/cache_{sc}.npy", mmap_mode="r")
        ref, past = np.asarray(a[15]), [np.asarray(a[15 - k]) for k in range(1, 7)]
        (c, _), (g, _), tc, tg = both(vncore.merge, ref, past, s, offsets=list(range(-1, -7, -1)))
        show("echo", f"{sc} echo", c, g, tc, tg)


def cmp_gain():
    """깜빡임 곱 넣기: 장 전체 log 곱 + 칸 곱 지도(4×6, 곱 = 1 언저리)."""
    f = big(window("stars")[0])
    cells = list(np.linspace(0.95, 1.08, 24))
    for color in ({"transfer": "pq", "matrix": "bt2020"}, {"transfer": "hlg", "matrix": "bt2020"},
                  {"transfer": "sdr", "matrix": "bt709"}):
        c, g, tc, tg = both(vncore.apply_gain, f, color, 0.1, cells, 4, 6)
        show("gain", f"apply_gain {color['transfer']}", c, g, tc, tg)


def renderer_out(s, strip_rows, encode=None):
    """1024² 별 장면 12~18장을 Renderer 로: 15번 결과(encode 면 (저장 코드값, 미리보기))."""
    a = np.load(f"{OUT}/cache_stars.npy", mmap_mode="r")
    color = {"transfer": "pq", "matrix": "bt2020"}
    r = vncore.Renderer(s, color, 0, np.zeros(a.shape[0]), None, sky_ramp(*a.shape[1:3]), None, strip_rows, None)
    for k in range(12, 19):
        r.add(k, np.asarray(a[k]))
    if encode is None:
        return r.process(15, 12, 19)
    got = r.submit(15, 12, 19, False, encode) or r.flush(False)
    return got[1], got[2]


def cmp_strips():
    """띠 ↔ 통째(G16): 섞기 3 × 맞추기 2, CPU·GPU 각각. 같은 장치 안에서 띠 높이만 다름."""
    from jobs import DEFAULTS, validate
    for stack in ("similar", "reject", "mean"):
        for align in ("sky", "local"):
            s = validate(dict(DEFAULTS, stack=stack, align=align))
            for on in (False, True):
                vncore.set_gpu(on)
                whole, strips = renderer_out(s, 0), renderer_out(s, 256)
                show("strips", f"{stack}·{align} {'GPU' if on else 'CPU'} 띠 ↔ 통째", whole, strips)
    vncore.set_gpu(False)


def cmp_encode():
    """저장 코드값·미리보기(Renderer 저장 길): CPU ↔ GPU. Metal 은 CPU 판으로 해 같은 값, CUDA 만 GPU 계산."""
    from jobs import DEFAULTS, validate
    s = validate(dict(DEFAULTS))
    for bits in (10, 8):
        (cc, pc), (cg, pg), tc, tg = both(renderer_out, s, 0, (bits, 0.0, 7, "bt2020", 2), reps=1)
        show("encode", f"저장 코드값 {bits}비트", cc, cg, tc, tg)
        show("encode", f"미리보기 {bits}비트", pc, pg)


def cmp_measure():
    """노이즈 재기·별 찾기 재료: 흐림·피라미드·8×8 칸 통계(큰 장만 GPU)."""
    f = big(window("stars")[0])
    y = np.ascontiguousarray(f[..., 0])
    for name, fn, a in (("gaussian 1.5", vncore.gaussian_filter, (y, 1.5)), ("gaussian 2", vncore.gaussian_filter, (y, 2.0)),
                        ("blur5", vncore.blur, (y,))):
        c, g, tc, tg = both(fn, *a)
        show("filter", name, c, g, tc, tg)
    for name, fn in (("build", vncore.build), ("gaussian_levels", vncore.gaussian_levels)):
        c, g, tc, tg = both(fn, y, 5)
        for i, (a, b) in enumerate(zip(c, g)):
            show("pyramid", f"{name} 단 {i}", a, b, tc, tg)
    c, g, tc, tg = both(vncore.measure_ycc, f)
    for ch, (pc, pg) in enumerate(zip(c, g)):
        sc, sg = np.array(pc["sigma"]), np.array(pg["sigma"])
        rel = np.max(np.abs(sg - sc)) / max(np.max(np.abs(sc)), 1e-12)
        verdict(f"measure_ycc 채널 {ch}", rel <= MEASURE_REL,
                f"σ표 차 최대(표 최대 대비) {rel:.2e} (허용 {MEASURE_REL:.0e}) | CPU {tc:.3f}s GPU {tg:.3f}s")
    c, g, tc, tg = both(vncore.spatial_cap, f)
    show("spatial_cap", "spatial_cap", c, g, tc, tg)
    c, g, tc, tg = both(vncore.star_points, y, 3000, 6.0)
    same = len({tuple(np.round(p, 3)) for p in c} & {tuple(np.round(p, 3)) for p in g})
    frac = same / max(len(c), 1)
    verdict("star_points", len(c) == len(g) and frac >= STARS_SAME,
            f"CPU {len(c)} GPU {len(g)} 같은 점 {same} (허용 {STARS_SAME:.0%}) | CPU {tc:.3f}s GPU {tg:.3f}s")


def cmp_similar():
    for sc in SCENES:
        for half in (2, 4):
            ref, nb = window(sc, half)
            (c, dc), (g, dg), tc, tg = both(vncore.similar, ref, nb)
            show("similar", f"{sc} similar {2 * half + 1}장", c, g, tc, tg)
            show("similar_den", f"{sc} similar den", dc, dg, tc, tg)
        ref, nb = window(sc, 2)
        (c, _), (g, _), tc, tg = both(vncore.similar, ref, nb, ghost=2.0)
        show("similar", f"{sc} similar 잔상 끊기 2", c, g, tc, tg)
        (c, _, cs), (g, _, gs), tc, tg = both(vncore.similar, ref, nb, even=3.0)
        show("similar", f"{sc} similar 고르게 다듬기 3", c, g, tc, tg)
        show("similar_scale", f"{sc} similar 고르게 다듬기 배율 지도", cs, gs, tc, tg)
    ref, nb = window("clouds")
    ref, nb = big(ref), [big(o) for o in nb]
    (c, _), (g, _), tc, tg = both(vncore.similar, ref, nb)
    show("similar", "similar 4K 5장", c, g, tc, tg)


ALL = ["similar", "denoise", "align", "measure", "motion", "dark", "boost", "reject", "echo", "gain", "encode", "strips"]


def main(names):
    vncore.set_threads(int(os.environ.get("VN_THREADS", "8")))
    print("GPU", vncore.gpu_available())
    for n in names or ALL:
        print(f"[{n}]", flush=True)
        globals()[f"cmp_{n}"]()
    print(f"실패 {len(FAILS)}개" + (f": {', '.join(FAILS)}" if FAILS else " — 통과"))
    return not FAILS


if __name__ == "__main__":
    sys.exit(0 if main(sys.argv[1:]) else 1)
