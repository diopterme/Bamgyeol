#!/usr/bin/env python3
"""앱 아이콘: icons/icon.svg(네모 원본) → icon.png·icon.ico(둥근 네모) + icon.icns(맥 둥근 판, 여백).

    .venv/bin/python app/package/icons.py

맥에서만 돎: SVG 그리기 = 크롬 headless, icns = iconutil. 맥 판은 애플 격자대로 1024 안 824 판·여백 100,
모양은 매끈한 둥근 네모(초타원) — 모양이 다르면 맥 26 이후 독이 회색 판 안에 줄여 넣음.
"""
import shutil
import subprocess
import tempfile
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
ICONS = ROOT / "app/src-tauri/icons"
CHROME = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"
S = 1024
MAC_PLATE = 824
WIN_RADIUS = 0.223          # 둥근 네모 모서리 = 한 변의 22.3%
SQUIRCLE_N = 5.0            # 애플 앱 판에 가까운 초타원 지수
CHROME_PAD = 300            # 크롬 headless 는 창 높이보다 보이는 높이가 작아 넉넉히 잡고 자름
SUPER = 4                   # 가장자리 매끈하게 그릴 배수
ICO_SIZES = [16, 24, 32, 48, 64, 128, 256]
ICNS = [(16, 1), (16, 2), (32, 1), (32, 2), (128, 1), (128, 2), (256, 1), (256, 2), (512, 1), (512, 2)]


def render_svg(svg, tmp):
    png = tmp / "art.png"
    subprocess.run([CHROME, "--headless", "--disable-gpu", "--hide-scrollbars", "--default-background-color=00000000",
                    f"--window-size={S},{S + CHROME_PAD}", f"--screenshot={png}", svg.as_uri()],
                   check=True, capture_output=True)
    img = Image.open(png).convert("RGBA").crop((0, 0, S, S))
    # 못 그린 줄은 검정(0,0,0)으로 남음 — 원본 맨 아래는 남색이라 검정이면 잘린 것
    if img.getpixel((S // 2, S - 1))[:3] == (0, 0, 0):
        raise SystemExit("크롬이 원본을 끝까지 못 그림 — CHROME_PAD 를 늘릴 것")
    return img


def mask(size, inside):
    """inside(x, y) — 가운데 0·가장자리 ±1 좌표에서 판 안이면 True. SUPER 배로 그려 줄여 가장자리 매끈."""
    n = size * SUPER
    c = (np.arange(n) + 0.5) / n * 2 - 1
    x, y = np.meshgrid(c, c)
    m = Image.fromarray((inside(np.abs(x), np.abs(y)) * 255).astype(np.uint8))
    return m.resize((size, size), Image.LANCZOS)


def rounded(x, y):
    r = WIN_RADIUS * 2
    cx, cy = np.maximum(x - (1 - r), 0), np.maximum(y - (1 - r), 0)
    return cx * cx + cy * cy <= r * r


def squircle(x, y):
    return x ** SQUIRCLE_N + y ** SQUIRCLE_N <= 1


def with_mask(img, m):
    out = img.copy()
    out.putalpha(m)
    return out


def main():
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        art = render_svg(ICONS / "icon.svg", tmp)

        win = with_mask(art, mask(S, rounded))
        win.resize((512, 512), Image.LANCZOS).save(ICONS / "icon.png")
        win.save(ICONS / "icon.ico", sizes=[(n, n) for n in ICO_SIZES])

        plate = with_mask(art.resize((MAC_PLATE, MAC_PLATE), Image.LANCZOS), mask(MAC_PLATE, squircle))
        mac = Image.new("RGBA", (S, S), (0, 0, 0, 0))
        off = (S - MAC_PLATE) // 2
        mac.paste(plate, (off, off), plate)
        iconset = tmp / "icon.iconset"
        iconset.mkdir()
        for n, k in ICNS:
            name = f"icon_{n}x{n}{'@2x' if k == 2 else ''}.png"
            mac.resize((n * k, n * k), Image.LANCZOS).save(iconset / name)
        subprocess.run(["iconutil", "-c", "icns", iconset, "-o", ICONS / "icon.icns"], check=True)
    for f in ("icon.png", "icon.ico", "icon.icns"):
        print(f, (ICONS / f).stat().st_size)


if __name__ == "__main__":
    if not shutil.which("iconutil") or not Path(CHROME).exists():
        raise SystemExit("맥 + 크롬 필요 (iconutil, Google Chrome)")
    main()
