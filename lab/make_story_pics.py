"""정렬·섞기 ⓘ 애니메이션(app/src/helpmatch.ts·helpstack.ts)의 진짜 사진을 만든다
→ app/public/help/story/*.webp + 잰 값 app/src/storydata.ts

    .venv/bin/python lab/make_story_pics.py <임시 폴더>
연속 7장(원본)과 vn-render 로 만든 결과를 같은 자리·같은 밝기 변환으로 자름. 렌더는 임시 폴더에 남겨 다시 돌리면 건너뜀.
"""
import glob
import json
import os
import subprocess
import sys

import numpy as np
import tifffile
from PIL import Image, ImageDraw, ImageFont
from scipy import ndimage

from noise_profile import MAD_TO_SIGMA

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "app/public/help/story")
README = os.path.join(ROOT, ".github/readme")
BIN = os.path.join(ROOT, "build/rust/release/vn-render")
LAKE = os.path.join(ROOT, "sample/video/noise_video.mov")
MOTION = os.path.join(ROOT, "sample/2022.07.01 Cheongnyang Mountain Chukyung Peak Milky Way Motion Timelapse Bonghwa-gun South Korea")
RAW = {"window": 1, "spatial": "none", "flicker": False, "flicker_local": False, "light_match": 0, "even_denoise": 0}

LAKE_AT, MOTION_AT = 20, 200          # 렌더 첫 장
ECHO_DECAY = .9                       # 잔상 길이(기본 0.6 은 밝은 하늘에 꼬리가 묻힘)
RENDERS = {
    **{n: (LAKE, LAKE_AT, 25, s) for n, s in {
        "n_orig": RAW, "n_fine": {}, "n_strong": {"stack": "reject"}, "n_mean": {"stack": "mean"},
        "n_w3": {"window": 3}, "n_w15": {"window": 15}, "n_dust": {"dust": True}, "n_sb3": {"star_boost": 3},
        "n_echo": {"stack": "echo", "echo_decay": ECHO_DECAY},
    }.items()},
    **{n: (MOTION, MOTION_AT, 15, s) for n, s in {"m_orig": RAW, "m_mean_local": {"stack": "mean", "align": "local"}}.items()},
}
SIDE = 3                              # 앞뒤 3장 = 겹칠 장 수 7
BIG = (960, 540)                      # 큰 그림 크기(화면 720×405)
LENS_PX = 240                         # 확대경 그림 저장 크기
# 장면: 가운데 장(렌더 번호), 자를 자리 x, y, 폭(높이 = 폭·9/16)
STAR = dict(at=75, gap=7, x=500, y=900, w=1200)   # 별 정렬: 능선 + 별. 움직임이 보이게 gap 장마다 하나(at = 영상 장 번호)
PLANE = dict(at=12, x=1240, y=0, w=1600)     # 섞기: 비행기가 7장 내내 지나감
WIDE = dict(at=7, x=0, y=0, w=5264)          # 움직임 정렬: 전체 화면
STAR_PICK = (377, 199)                       # 눈으로 따라갈 밝은 별(자른 그림 px 어림)
STAR_ZOOM = {"s": (220, 100), "g": (20, 490)}     # 마지막 비교 확대(왼쪽 위, 320×180): 별 · 산과 불빛
ECHO_AT = 13                                 # 잔상: PLANE 과 같은 자리·같은 비행기, 지금 장(앞 6장을 씀)


def render(tmp):
    for name, (src, start, count, settings) in RENDERS.items():
        out = f"{tmp}/{name}"
        if os.path.isdir(out + "/frames"):
            continue
        subprocess.run([BIN, "all", src, out, "--start", str(start), "--count", str(count), "--format", "tiff", "--photo-bits", "16",
                        "--compare", "0", "--settings", json.dumps(settings)], check=True, capture_output=True)


def render_gap(tmp):
    """별 정렬: 영상에서 gap 장마다 하나씩 7장을 뽑아(gap_src) 별에 맞춘 평균(gap_mean)을 앱으로 만듦"""
    src, out = f"{tmp}/gap_src", f"{tmp}/gap_mean"
    if os.path.isdir(out + "/frames"):
        return
    os.makedirs(src, exist_ok=True)
    first = STAR["at"] - SIDE * STAR["gap"]
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", LAKE, "-vf", f"select='gte(n,{first})*not(mod(n-{first},{STAR['gap']}))'", "-fps_mode", "passthrough",
                    "-frames:v", str(2 * SIDE + 1), "-pix_fmt", "rgb48le", "-compression_algo", "deflate", src + "/f_%02d.tif"], check=True)
    subprocess.run([BIN, "all", src, out, "--format", "tiff", "--photo-bits", "16", "--compare", "0", "--settings",
                    json.dumps({"stack": "mean", "flicker": False, "flicker_local": False})], check=True, capture_output=True)


def load(tmp, name, k):
    return tifffile.imread(sorted(glob.glob(f"{tmp}/{name}/frames/*.tif"))[k]).astype(np.float32) / 65535


def cut(a, s):
    return a[s["y"]:s["y"] + s["w"] * 9 // 16, s["x"]:s["x"] + s["w"]]


def tone(a, lo=.08, hi=.66, sat=1.25):
    """PQ 값 → 보통 화면: 어두운 쪽을 펼치고 색을 조금 진하게(전후 모두 같은 변환)"""
    m = a.mean(2, keepdims=True)
    return (np.clip((m + (a - m) * sat - lo) / (hi - lo), 0, 1) ** .9 * 255 + .5).astype(np.uint8)


def save(img, name, size=None, q=90):
    im = Image.fromarray(img) if isinstance(img, np.ndarray) else img
    im = im.resize(size, Image.LANCZOS) if size else im
    im.save(f"{OUT}/{name}.webp", quality=q, method=6)


# ---------------- 별 짝으로 옆 장 맞추기(설명 그림용, 결과 그림은 엔진) ----------------
def stars(a, n=700):
    y = a.mean(2)
    d = ndimage.gaussian_filter(y, 1) - ndimage.gaussian_filter(y, 4)
    py, px = np.nonzero((d == ndimage.maximum_filter(d, 9)) & (d > .012))
    keep = np.argsort(-d[py, px])[:n]
    out = []
    for cy, cx in zip(py[keep], px[keep]):
        if 3 <= cy < d.shape[0] - 3 and 3 <= cx < d.shape[1] - 3:
            p = np.clip(d[cy - 2:cy + 3, cx - 2:cx + 3], 0, None)
            g = np.arange(-2, 3)
            out.append((cx + (p.sum(0) * g).sum() / p.sum(), cy + (p.sum(1) * g).sum() / p.sum()))
    return np.array(out)


def terms(p, deg):
    x, y = p[:, 0] / 1000, p[:, 1] / 1000
    cols = [np.ones_like(x), x, y] + ([x * x, x * y, y * y] if deg == 2 else [])
    return np.stack(cols, 1)


def fit(ref_pts, pts, guess, deg):
    """기준 장 자리 → 옆 장 자리(계수 (항, 2)). guess(p) = 처음 어림"""
    for tol in (4, 2, 1):
        g = guess(ref_pts)
        d = np.hypot(g[:, None, 0] - pts[None, :, 0], g[:, None, 1] - pts[None, :, 1])
        j = d.argmin(1)
        ok = d[np.arange(len(g)), j] < tol
        c = np.linalg.lstsq(terms(ref_pts[ok], deg), pts[j[ok]], rcond=None)[0]
        guess = lambda p, c=c: terms(p, deg) @ c
    if ok.sum() < 40:
        raise SystemExit(f"별 짝이 {ok.sum()}개뿐")
    return c, guess


def one_step(ref, pts, far):
    """한 장 사이 별이 가는 어림(px): 둘레 far 안 모든 짝의 차이가 가장 몰린 곳"""
    d = (pts[None] - ref[:, None]).reshape(-1, 2)
    d = d[np.abs(d).max(1) < far]
    h, ex, ey = np.histogram2d(d[:, 0], d[:, 1], bins=4 * far, range=[[-far, far]] * 2)
    i, j = np.unravel_index(ndimage.gaussian_filter(h, 1.5).argmax(), h.shape)
    return np.array([ex[i] + .25, ey[j] + .25])


def fit_all(frames, deg, me=SIDE, far=12):
    """me 번째 장 기준 다른 장 계수(가까운 장부터 먼 장으로 어림을 늘려 감). far = 한 장 사이 별이 갈 수 있는 거리(px)"""
    ref, out = stars(frames[me]), {}
    for sign, count in ((-1, me), (1, len(frames) - 1 - me)):
        last = None
        for k in range(1, count + 1):
            pts = stars(frames[me + sign * k])
            if last is None:
                step = one_step(ref, pts, far)
                near = lambda p, step=step: p + step
            else:
                near = lambda p, last=last, k=k: p + (last(p) - p) * k / (k - 1)
            out[sign * k], last = fit(ref, pts, near, deg)
            print("별 맞춤", sign * k, out[sign * k][0].round(2), flush=True)
    return out


def warp(a, c, deg):
    h, w = a.shape[:2]
    yy, xx = np.mgrid[:h, :w]
    q = terms(np.stack([xx.ravel(), yy.ravel()], 1).astype(np.float64), deg) @ c
    at = [q[:, 1].reshape(h, w), q[:, 0].reshape(h, w)]
    return np.stack([ndimage.map_coordinates(a[..., i], at, order=3, mode="nearest") for i in range(3)], -1)


def noise(a):
    """별·무늬를 뺀 자글거림 크기(밝기, 튀는 값에 안 휘둘림)"""
    y = a.mean(2)
    d = y - ndimage.median_filter(y, 7)
    return float(MAD_TO_SIGMA * np.median(np.abs(d - np.median(d))))


# ---------------- 장면마다 ----------------
def star_scene(tmp, data):
    """별 정렬: 원본 7장(아핀 = SVG 로 옮김) · 안 맞춘 평균 · 엔진 별 정렬 평균 · 둘의 별·산 확대"""
    s = STAR
    src = sorted(glob.glob(f"{tmp}/gap_src/*.tif"))
    f = [cut(tifffile.imread(p).astype(np.float32) / 65535, s) for p in src]
    c = fit_all(f, 1, far=60)
    done = cut(load(tmp, "gap_mean", SIDE), s)
    show = lambda a: tone(a, lo=.14, hi=.62)
    for i, a in enumerate(f):
        save(show(a), f"star_{i}", BIG)
    for name, a in (("star_plain", np.mean(f, 0)), ("star_done", done)):
        save(show(a), name, BIG)
        for k, (x, y) in STAR_ZOOM.items():
            p = a[y:y + 180, x:x + 320]
            save(tone(p, lo=.2, hi=.5, sat=.9) if k == "s" else show(p), f"{name}_{k}", (712, 400))
    z = 720 / s["w"]
    # 옆 장 자리 q = M p + b → 옆 장 그림을 기준 장 자리로: p = M⁻¹ (q − b). SVG matrix(a b c d e f)
    mats = []
    for d in range(-SIDE, SIDE + 1):
        if d == 0:
            mats.append([1, 0, 0, 1, 0, 0])
            continue
        m, b = c[d][1:].T / 1000, c[d][0]
        i = np.linalg.inv(m)
        e = -i @ b * z
        mats.append([round(float(v), 6) for v in (i[0, 0], i[1, 0], i[0, 1], i[1, 1], e[0], e[1])])
    # 능선: 하늘 → 산으로 가장 확 어두워지는 곳
    y = ndimage.gaussian_filter(done.mean(2), 3)
    top = 530
    drop = (y[:-10] - y[10:])[top:625]
    edge = ndimage.median_filter(drop.argmax(0) + top + 5, 25)
    ridge = [[round(x * z, 1), round(float(edge[x]) * z, 1)] for x in np.linspace(0, s["w"] - 1, 61).astype(int)]
    pts = stars(f[SIDE])
    star = pts[np.hypot(*(pts - STAR_PICK).T).argmin()]
    track = [star if d == 0 else (terms(star[None], 1) @ c[d])[0] for d in range(-SIDE, SIDE + 1)]   # 그 별의 장마다 자리
    data["STAR"] = {"mats": mats, "ridge": ridge, "track": [[round(float(v) * z, 1) for v in p] for p in track],
                    "zoom": [round(v * z, 1) for v in (*STAR_ZOOM["s"], 320, 180)]}


def plane_scene(tmp, data):
    """섞기: 별에 맞춘 원본 7장 + 방식마다 엔진 결과 + 비행기 자리(장마다 선 둘) + 노이즈 값"""
    s = PLANE
    raw = [cut(load(tmp, "n_orig", s["at"] + d), s) for d in range(-SIDE, SIDE + 1)]
    c = fit_all(raw, 2)
    f = [raw[SIDE + d] if d == 0 else warp(raw[SIDE + d], c[d], 2) for d in range(-SIDE, SIDE + 1)]
    res = {n: cut(load(tmp, "n_" + n, s["at"]), s) for n in ("fine", "strong", "mean", "dust", "sb3", "w3", "w15")}
    for i, a in enumerate(f):
        save(tone(a, lo=.16, hi=.62), f"mix_{i}", BIG)
    for n in ("fine", "strong", "mean"):
        save(tone(res[n], lo=.16, hi=.62), f"mix_{n}", BIG)
    # 확대 자리: 별 몇 개 있는 고른 하늘
    zx, zy, zw = 240, 560, 100
    spot = lambda a: a[zy:zy + zw, zx:zx + zw]
    big = lambda a, n: save(Image.fromarray(tone(spot(a), lo=.2, hi=.5)).resize((600, 600), Image.NEAREST), n, q=80)
    run = [np.mean(f[:k], 0) for k in range(1, 2 * SIDE + 2)]
    for i, a in enumerate(f):
        big(a, f"why_{i}")
    for k in range(2, len(run) + 1):
        big(run[k - 1], f"why_n{k}")
    big(res["fine"], "why_fine")
    # 비행기 자리 확대(이 장 비행기가 있던 곳)
    px, py, ph = 900, 478, 90
    for n, a in [*((str(i), a) for i, a in enumerate(f)), *((n, res[n]) for n in ("fine", "strong", "mean"))]:
        save(tone(a[py - ph:py + ph, px - ph:px + ph], lo=.24, hi=.46), f"fly_{n}", (LENS_PX, LENS_PX))
    area = (slice(480, 760), slice(150, 430))
    base = np.mean([noise(a[area]) for a in raw])
    pct = lambda a: round(100 * noise(a[area]) / base)
    data["NOISE"] = {"n": [100] + [pct(a) for a in run[1:]], **{k: pct(a) for k, a in res.items() if k != "sb3"}}
    z = 720 / s["w"]
    data["FLY"] = [round(px * z, 1), round(py * z, 1)]
    data["PLANES"] = [[[round(v * z, 1) for v in seg] for seg in plane_lines(a, f, i)] for i, a in enumerate(f)]


def plane_lines(a, f, i):
    """i 번째 장에만 있는 밝은 줄(비행기) → [x1, y1, x2, y2] 여럿"""
    others = np.max([ndimage.maximum_filter(b.mean(2), 5) for j, b in enumerate(f) if j != i], 0)
    m = ndimage.gaussian_filter(np.clip(a.mean(2) - others, 0, None), 1) > .012
    lab, n = ndimage.label(ndimage.binary_dilation(m, iterations=34))
    out = []
    for k in range(1, n + 1):
        y, x = np.nonzero(m & (lab == k))
        if len(x) < 25 or np.hypot(np.ptp(x), np.ptp(y)) < 36:
            continue
        p = np.stack([x, y], 1).astype(float)
        mid = p.mean(0)
        u = np.linalg.svd(p - mid, full_matrices=False)[2][0]
        t = (p - mid) @ u
        out.append([*(mid + u * t.min()), *(mid + u * t.max())])
    return out


def motion_scene(tmp, data):
    """움직임 정렬: 원본 7장(전체) · 엔진 결과 · 조각마다 실제로 잰 움직임(화살표)"""
    s = WIDE
    f = [cut(load(tmp, "m_orig", s["at"] + d), s) for d in range(-SIDE, SIDE + 1)]
    done = cut(load(tmp, "m_mean_local", s["at"]), s)
    pts = {"s": (4600, 420), "g": (4040, 2870)}
    half = {"s": 50, "g": 90}                    # 확대경이 보는 반폭(땅이 더 많이 움직임)
    for name, a in [*((f"move_{i}", x) for i, x in enumerate(f)), ("move_done", done)]:
        save(tone(a, lo=.05, hi=.68), name, BIG)
        for k, (x, y) in pts.items():
            h = half[k]
            save(tone(a[y - h:y + h, x - h:x + h], **({"lo": .14, "hi": .46} if k == "s" else {"lo": .05, "hi": .68})), f"{name}_{k}", (LENS_PX, LENS_PX))
    z = 720 / s["w"]
    data["MOVE"] = {"flow": flow(f[SIDE], f[-1], z), "span": {k: round(2 * h * z, 2) for k, h in half.items()}, "lens": {k: [round(v * z, 1) for v in p] for k, p in pts.items()}}


def flow(a, b, z, cols=12, rows=7):
    """조각(화면 1/12)마다 a → b 움직임을 위상 상관으로 잼. [x, y, dx, dy](화면 px, 움직임은 실제 크기)"""
    ya, yb = (ndimage.gaussian_filter(v.mean(2), 1) - ndimage.gaussian_filter(v.mean(2), 6) for v in (a, b))
    h, w = ya.shape
    ch, cw = h // rows, w // cols
    win = np.outer(np.hanning(ch), np.hanning(cw))
    out = []
    for r in range(rows):
        for c in range(cols):
            pa, pb = (v[r * ch:(r + 1) * ch, c * cw:(c + 1) * cw] * win for v in (ya, yb))
            F = np.conj(np.fft.rfft2(pa)) * np.fft.rfft2(pb)
            k = ndimage.gaussian_filter(np.fft.irfft2(F / (np.abs(F) + 1e-9), (ch, cw)), 1, mode="wrap")
            far = 90
            k = np.roll(k, (far, far), (0, 1))[:2 * far + 1, :2 * far + 1]
            dy, dx = np.unravel_index(k.argmax(), k.shape)
            out.append([(c + .5) * cw * z, (r + .5) * ch * z, (dx - far) * z, (dy - far) * z])
    v = np.array(out).reshape(rows, cols, 4)
    v[..., 2:] = ndimage.median_filter(v[..., 2:], (3, 3, 1), mode="nearest")   # 별 없는 조각이 헛짚은 것
    return [[round(float(x), 2) for x in p] for p in v.reshape(-1, 4)]


def echo_scene(tmp):
    """잔상: 섞기와 같은 비행기 7장(6장 전 ~ 지금, 지금 장 별에 맞춤)을 앞장부터 쌓아 가는 과정 + 앱 결과"""
    pad = 32                                     # 옮길 때 왼쪽 끝이 비지 않게 넓게 잘라 둠
    raw = [cut(load(tmp, "n_orig", ECHO_AT + d), dict(PLANE, x=PLANE["x"] - pad, w=PLANE["w"] + pad)) for d in range(-2 * SIDE, 1)]
    c = fit_all(raw, 2, me=2 * SIDE)
    f = [(warp(a, c[i - 2 * SIDE], 2) if i < 2 * SIDE else a)[:PLANE["w"] * 9 // 16, pad:] for i, a in enumerate(raw)]
    put = lambda a, n: save(tone(a, lo=.16, hi=.62), n, BIG)
    luma = lambda a: a @ np.array([.2627, .678, .0593], np.float32)
    acc = f[0]
    for i, v in enumerate(f):
        put(v, f"echo_{i}")
        if i:
            old = ECHO_DECAY * acc
            put(old, f"echo_d{i}")
            acc = np.where((luma(old) > luma(v))[..., None], old, v)
            put(acc, f"echo_a{i}")
    put(cut(load(tmp, "n_echo", ECHO_AT), PLANE), "echo_done")


# ---------------- README 사진 ----------------
def label(d, x, y, text, size=26):
    font = ImageFont.truetype("/System/Library/Fonts/AppleSDGothicNeo.ttc", size, index=6)
    w = d.textlength(text, font=font)
    d.rounded_rectangle((x, y, x + w + 22, y + size + 16), 8, fill=(0, 0, 0))
    d.text((x + 11, y + 6), text, font=font, fill=(255, 255, 255))


def readme_noise(tmp):
    """맨 위 그림: 전체 사진 + 네모 셋 → 같은 자리를 5배로 키운 원본·결과. 잰 노이즈도 적음"""
    k = PLANE["at"]
    o, r = load(tmp, "n_orig", k), load(tmp, "n_fine", k)
    boxes = [(1130, 300, .2, .56), (900, 1480, .0, .34), (560, 1880, .08, .36)]   # 은하수 · 산과 물가 · 호수(x, y, 어두운 끝, 밝은 끝)
    bw, bh, zoom, gap = 128, 80, 5, 8
    cw, ch = bw * zoom, bh * zoom
    W = 2 * cw + gap
    top = Image.fromarray(tone(r)).resize((W, W * 9 // 16), Image.LANCZOS)
    for lang, (a, b) in {"ko": ("원본", "밤결"), "en": ("Original", "Bamgyeol")}.items():
        im = Image.new("RGB", (W, top.height + 3 * (ch + gap)), (13, 17, 23))
        im.paste(top, (0, 0))
        d = ImageDraw.Draw(im)
        z = W / o.shape[1]
        for i, (x, y, lo, hi) in enumerate(boxes):
            d.rectangle((x * z - 3, y * z - 3, (x + bw) * z + 3, (y + bh) * z + 3), outline=(243, 198, 79), width=3)
            label(d, (x + bw) * z + 8, y * z - 6, str(i + 1), 20)
            yy = top.height + gap + i * (ch + gap)
            for j, (v, name) in enumerate(((o, a), (r, b))):
                p = tone(v[y:y + bh, x:x + bw], lo=lo, hi=hi)
                im.paste(Image.fromarray(p).resize((cw, ch), Image.NEAREST), (j * (cw + gap), yy))
                label(d, j * (cw + gap) + 12, yy + 12, f"{i + 1}  {name}")
        im.save(f"{README}/{lang}_noise.jpg", quality=88)
    for x, y, *_ in boxes:
        c = lambda v: v[y - 40:y + bh + 40, x - 40:x + bw + 40]
        print("노이즈(원본=100)", (x, y), round(100 * noise(c(r)) / noise(c(o))), flush=True)


def readme_pairs(tmp):
    """별 밝게·잡티 지우기: 왼쪽 끔 / 오른쪽 켬(같은 장·같은 자리)"""
    for name, res, k, (x, y, w, h), z, (lo, hi) in [("star_boost", "n_sb3", PLANE["at"], (1480, 560, 320, 200), 2, (.16, .72)),
                                                    ("dust", "n_dust", 10, (1345, 187, 320, 200), 2, (.16, .55))]:
        size = (round(w * z), round(h * z))
        im = Image.new("RGB", (2 * size[0] + 8, size[1]), (255, 255, 255))
        for i, n in enumerate(("n_fine", res)):
            p = tone(load(tmp, n, k)[y:y + h, x:x + w], lo=lo, hi=hi)
            im.paste(Image.fromarray(p).resize(size, Image.LANCZOS), (i * (size[0] + 8), 0))
        im.save(f"{README}/{name}.jpg", quality=88)


def main(tmp):
    render(tmp)
    render_gap(tmp)
    os.makedirs(OUT, exist_ok=True)
    data = {}
    star_scene(tmp, data)
    plane_scene(tmp, data)
    motion_scene(tmp, data)
    echo_scene(tmp)
    readme_noise(tmp)
    readme_pairs(tmp)
    with open(os.path.join(ROOT, "app/src/storydata.ts"), "w", encoding="utf-8") as fp:
        fp.write("// lab/make_story_pics.py 가 만듦(고치지 말 것): 진짜 사진에서 잰 움직임·능선·비행기 자리·노이즈(원본 = 100)\n")
        for k, v in data.items():
            fp.write(f"export const {k} = {json.dumps(v)};\n")
    files = glob.glob(OUT + "/*.webp")
    print(f"{len(files)}장 {sum(map(os.path.getsize, files)) / 1e6:.1f}MB, 노이즈 {data['NOISE']}")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    main(sys.argv[1])
