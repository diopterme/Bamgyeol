"""3 섞기·미리보기 ⓘ 카드의 진짜 사진을 만든다 → app/public/help/*.jpg

손잡이마다 vn-render 로 진짜 렌더 → 같은 장·같은 자리·같은 밝기 변환으로 잘라 저장.
    .venv/bin/python lab/make_help_pics.py <임시 폴더>
렌더 값은 임시 폴더에 <이름>.npy 로 남겨 다시 돌리면 건너뜀. 안동호 원본은 읽기만, 출력은 임시 폴더.
"""
import glob
import json
import os
import shutil
import subprocess
import sys

import numpy as np
import tifffile
from PIL import Image, ImageDraw
from scipy.ndimage import gaussian_filter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "app/public/help")
BIN = os.path.join(ROOT, "build/rust/release/vn-render")
MOV = os.path.join(ROOT, "sample/2022.07.01 Cheongnyang Mountain Chukyung Peak Milky Way Timelapse Bonghwa-gun South Korea/output.mov")
ANDONG = os.environ.get("ANDONG", "/Volumes/Timelapse/HDR_Image/2025.06.29 AnDongHo Day to Night Milkyway Andong-si South Korea")
CARS = os.path.join(ROOT, "notes/stack_align/cars_{}.jpg")
RAW_OFF = {"spatial": "none", "flicker": False, "flicker_local": False, "light_match": 0, "even_denoise": 0}

# 이름: (원본, 시작, 장 수, 가운데 번호, 설정). 겹칠 장 수는 앞뒤 장이 모자라지 않게 15장 렌더
RENDERS = {
    **{n: (MOV, 270, 5, 2, s) for n, s in {
        "base": {}, "orig": {"window": 1, **RAW_OFF},
        "str05": {"strength": .5}, "str6": {"strength": 6},
        "l0": {"luma_amount": 0}, "l3": {"luma_amount": 3}, "sp0": {"spatial": "none"},
        "c0": {"chroma_amount": 0}, "c3": {"chroma_amount": 3},
        "a50": {"amount": .5}, "e1": {"edges": 1}, "s1": {"sharpen": 1}, "g1": {"grain": 1},
        "bs1": {"by_size": [3, 0, 0]}, "bs2": {"by_size": [0, 3, 0]}, "bs3": {"by_size": [0, 0, 3]},
        "sb15": {"star_boost": 1.5}, "sb3": {"star_boost": 3},
        "dust": {"dust": True}, "df25": {"dark_fill": 2.5},
    }.items()},
    **{n: (MOV, 265, 15, 7, s) for n, s in {
        "w3": {"window": 3}, "w5": {"window": 5}, "w7": {}, "w15": {"window": 15}, "cw15": {"chroma_window": 15},
    }.items()},
    # 앞 숫자 = light_match, 뒤 숫자 = even_denoise. 구름 경계 카드 = 00↔80, 더 다듬기 카드 = 80↔83(기본)
    **{n: (ANDONG, 508, 9, 4, s) for n, s in {
        "lm_00": {"light_match": 0, "even_denoise": 0}, "lm_80": {"even_denoise": 0}, "lm_83": {},
    }.items()},
    # 별 밝게: 4K 영상은 별이 2~3화소라 키우면 흐림 → 은하수 뜬 안동호 9K 560번
    **{n: (ANDONG, 556, 9, 4, s) for n, s in {
        "an_sb1": {}, "an_sb15": {"star_boost": 1.5}, "an_sb3": {"star_boost": 3},
    }.items()},
}
LAND = (450, 2000)                 # 숲: 손잡이 차이가 가장 잘 보이는 자리
LAND_LO, LAND_HI = .03, .22


def render(tmp):
    for name, (src, start, count, mid, settings) in RENDERS.items():
        out_npy = f"{tmp}/{name}.npy"
        if os.path.exists(out_npy):
            continue
        out = f"{tmp}/r_{name}"
        subprocess.run([BIN, "all", src, out, "--start", str(start), "--count", str(count), "--format", "tiff",
                        "--settings", json.dumps(settings)], check=True, capture_output=True)
        frames = sorted(glob.glob(out + "/frames/*.tif"))
        if len(frames) < count:
            raise SystemExit(f"{name}: {len(frames)}/{count}장만 나옴")
        np.save(out_npy, tifffile.imread(frames[mid]))
        shutil.rmtree(out)


def car_strips():
    """차 불빛 비교 탭: 지안재 31장 캐시를 섞기 방식마다 엔진(파이썬 정답)으로 겹쳐 12장씩 가로로(장 580×290)"""
    import pipeline
    from jobs import DEFAULTS
    from preview import to_srgb8
    from pyramid import ycc_to_rgb
    a = np.load(os.path.join(ROOT, "lab/out/round4/cache_cars.npy"), mmap_mode="r")
    ways = {"similar": {}, "reject": {"stack": "reject"}, "mean": {"stack": "mean"}, "echo": {"stack": "echo"}}
    for m, extra in ways.items():
        s = dict(DEFAULTS, align="none", **extra)
        offs = list(range(-pipeline.reach(s), pipeline.ahead(s) + 1))
        offs.remove(0)
        strip = Image.new("RGB", (580 * 12, 290))
        for i, k in enumerate(range(10, 22)):
            out, _ = pipeline.merge(a[k], [a[k + d] for d in offs], s, offsets=offs)
            out = pipeline.spatial(out, s) if s["spatial"] != "none" else out
            # 예전 비교 그림과 같은 자리(y 500~980, x 160~1024 를 720×400 으로 키운 뒤 위 50·좌우 10 잘라냄)
            im = Image.fromarray(to_srgb8(ycc_to_rgb(np.asarray(out[500:980, 160:1024])), 1.0)).resize((720, 400), Image.LANCZOS)
            strip.paste(im.crop((10, 50, 710, 400)).resize((580, 290), Image.LANCZOS), (i * 580, 0))
        strip.save(f"{OUT}/car_{m}.jpg", quality=80)
        print("car", m, flush=True)


_CACHE = {}


def load(tmp, n):
    if n not in _CACHE:
        _CACHE[n] = np.load(f"{tmp}/{n}.npy").astype(np.float32) / 65535
    return _CACHE[n]


def tone(a, lo, hi, sat=1.0):
    if sat != 1:
        m = a.mean(2, keepdims=True)
        a = np.clip(m + (a - m) * sat, 0, 1)
    return (np.clip((a - lo) / (hi - lo), 0, 1) ** .85 * 255).astype(np.uint8)


def save(tmp, file, n, x, y, w, h, z=2, lo=LAND_LO, hi=LAND_HI, sat=1.0, ring=None, q=84):
    a = n if isinstance(n, np.ndarray) else load(tmp, n)
    im = Image.fromarray(tone(a[y:y + h, x:x + w], lo, hi, sat)).resize((w * z, h * z), Image.LANCZOS)
    if ring:
        cx, cy, r = ring
        ImageDraw.Draw(im).ellipse((cx * z - r, cy * z - r, cx * z + r, cy * z + r), outline=(243, 198, 79), width=3)
    im.save(f"{OUT}/{file}.jpg", quality=q)


def land(tmp, file, n, w, h, **k):
    save(tmp, file, n, *LAND, w, h, **k)


def knob_pics(tmp):
    """숲 자리 손잡이 비교. 그림 2개 = 230×190, 3개 = 170×170 (그림 칸 폭이 달라 확대율을 맞춤)"""
    for f, n in [("win_3", "w3"), ("win_7", "w7"), ("win_15", "w15"), ("l_0", "l0"), ("l_1", "base"), ("l_3", "l3"),
                 ("a_0", "sp0"), ("a_50", "a50"), ("a_100", "base"), ("bs_1", "bs1"), ("bs_2", "bs2"), ("bs_3", "bs3")]:
        land(tmp, f, n, 170, 170)
    for f, n in [("c_0", "c0"), ("c_1", "base"), ("c_3", "c3")]:
        land(tmp, f, n, 170, 170, sat=2.5)
    for f, n in [("str_05", "str05"), ("str_6", "str6"), ("sp_off", "sp0"), ("sp_on", "base"), ("e_0", "base"), ("e_1", "e1"),
                 ("s_0", "base"), ("s_1", "s1"), ("g_0", "base"), ("g_1", "g1")]:
        land(tmp, f, n, 230, 190)
    for f, n in [("chroma_off", "w5"), ("chroma_on", "cw15")]:
        land(tmp, f, n, 230, 190, sat=2.5)


def before_after(tmp, where, y0, off, on, f_off, f_on, x, y, sat):
    """하늘·물 전체에서 어디인지(네모) + 끔/켬 확대. 색이 튀면 자글거림이 안 보여 색을 줄임"""
    w, h = 230, 190
    lum = load(tmp, on)[y:y + h, x:x + w].mean(2)
    lo, hi = np.percentile(lum, [.5, 99.5])
    pad = (hi - lo) * .3
    for f, n in [(f_off, off), (f_on, on)]:
        save(tmp, f, n, x, y, w, h, lo=lo - pad, hi=hi + pad, sat=sat)
    part = gaussian_filter(load(tmp, on)[y0:y0 + 2000], (6, 6, 0))[::8, ::8]
    im = Image.fromarray(tone(part, *np.percentile(part, [1, 99.5])))
    ImageDraw.Draw(im).rectangle((x // 8 - 6, (y - y0) // 8 - 6, (x + w) // 8 + 6, (y + h - y0) // 8 + 6), outline=(243, 198, 79), width=3)
    im.save(f"{OUT}/{where}.jpg", quality=84)


def effect_pics(tmp):
    before_after(tmp, "cloud_where", 0, "lm_00", "lm_80", "cloud_off", "cloud_on", 2400, 620, .15)
    before_after(tmp, "ed_where", 2959, "lm_80", "lm_83", "ed_off", "ed_on", 1185, 4101, .3)
    # 별 밝게: 확대 없이(키우면 흐림), 위 끝은 3배 별에 맞춤(끔 별에 맞추면 3배가 하얗게 잘려 같아 보임)
    for f, n in [("sb_1", "an_sb1"), ("sb_15", "an_sb15"), ("sb_3", "an_sb3")]:
        save(tmp, f, n, 1250, 100, 360, 360, z=1, lo=.30, hi=.72, sat=.4)
    # 비행기 줄 · 까만 점(자리는 렌더 차이가 가장 큰 곳)
    for f, n in [("dust_off", "base"), ("dust_on", "dust")]:
        save(tmp, f, n, 1560, 385, 230, 190, lo=.1, hi=.5, ring=(55, 49, 56))
    d = (load(tmp, "df25") - load(tmp, "base")).mean(2)
    y, x = np.unravel_index(d.argmax(), d.shape)
    x0, y0 = max(0, x - 40), max(0, y - 33)
    for f, n in [("df_off", "base"), ("df_on", "df25")]:
        save(tmp, f, n, x0, y0, 80, 66, z=6, lo=.15, hi=.5, ring=(x - x0, y - y0, 56))


def tool_pics(tmp):
    """도구: 보는 법·A/B·확대·풍경 한 장, HDR 느낌, 원래 크기 / 줄여 계산"""
    for f, n in [("view_orig", "orig"), ("view_after", "base"), ("ab_a", "base"), ("ab_b", "s1")]:
        land(tmp, f, n, 360, 170)
    diff = np.clip(.5 + (load(tmp, "base") - load(tmp, "orig")) * 4, 0, 1)
    land(tmp, "view_diff", diff, 360, 170, lo=0, hi=1)
    base = load(tmp, "base")
    lo, hi = np.percentile(base, [.5, 99.8])
    save(tmp, "zoom", "base", 1500, 300, 1440, 680, z=1, lo=lo, hi=hi, q=80)
    sm = gaussian_filter(base, (1, 1, 0))[::2, ::2][::2, ::2]   # 4096 → 1024
    Image.fromarray(tone(sm, lo, hi)).save(f"{OUT}/frame.jpg", quality=84)
    # HDR 느낌: 불빛을 가두지 않은 쪽 / 하얗게 날아간 쪽(같은 값, 밝기 변환만 다름)
    for f, h in [("hdr_off", .42), ("hdr_on", .62)]:
        save(tmp, f, "base", 2560, 1830, 230, 190, lo=.05, hi=h)
    # 원래 크기 / 줄여 계산: 같은 렌더를 절반으로 줄였다 키움
    save(tmp, "res_on", "base", 3000, 300, 230, 190, lo=.1, hi=.45)
    crop = Image.fromarray(tone(base[300:490, 3000:3230], .1, .45))
    crop.resize((115, 95), Image.BILINEAR).resize((460, 380), Image.BILINEAR).save(f"{OUT}/res_off.jpg", quality=84)


def main(tmp):
    render(tmp)
    os.makedirs(OUT, exist_ok=True)
    knob_pics(tmp)
    effect_pics(tmp)
    tool_pics(tmp)
    # 섞기 방식: 지안재 차 불빛(글자 없는 자리만). 진짜 렌더 그림 notes/stack_align
    for m in ("similar", "reject", "mean"):
        Image.open(CARS.format(m)).crop((130, 380, 720, 660)).save(f"{OUT}/stack_{m}.jpg", quality=86)
    car_strips()

    total = sum(os.path.getsize(f) for f in glob.glob(OUT + "/*.jpg"))
    print(f"{len(glob.glob(OUT + '/*.jpg'))}장 {total / 1e6:.1f}MB → {OUT}")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    main(sys.argv[1])
