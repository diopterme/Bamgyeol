"""진짜 샘플(눈 감고: 노이즈를 그 장에서 직접 잼)에 한 장 다듬기 적용 → 비교 그림.
실행: ../.venv/bin/python run_real.py <sample 폴더> <출력 폴더>
"""
import os
import sys
import time

import numpy as np

from denoise import denoise_plane, denoise_rgb, measure, protect_stars
from loaders import load_jxl, load_video_frame
from preview import save
from pyramid import ycc_to_rgb

JXL_CROP = (slice(1200, 3200), slice(3000, 5816))
JXL_VIEW = (slice(700, 1212), slice(1100, 1612))
VIDEO_VIEW = (slice(700, 1212), slice(1500, 2012))
LEVELS = 5
Y_BLACK, Y_RANGE, C_MID, C_RANGE = 64, 876, 512, 896  # 10bit 좁은 범위


def video_planes_to_ycc(y, cb, cr):
    up = lambda c: np.repeat(c, 2, axis=1)
    return np.stack([(y * 1023 - Y_BLACK) / Y_RANGE,
                     (up(cb) * 1023 - C_MID) / C_RANGE,
                     (up(cr) * 1023 - C_MID) / C_RANGE], axis=-1).astype(np.float32)


def half_width(x):
    return 0.5 * (x[:, 0::2] + x[:, 1::2])


def denoise_video_planes(y, cb, cr):
    """4:2:2 그대로: 색 평면은 가로 절반 크기라 밝기 안내도 가로 절반으로."""
    y_half = half_width(y)
    out_y = protect_stars(denoise_plane(y, y, measure(y, y, LEVELS)), y)
    out_c = [denoise_plane(c, y_half, measure(c, y_half, LEVELS)) for c in (cb, cr)]
    return out_y, out_c[0], out_c[1]


def run_jxl(path, out_dir):
    rgb = load_jxl(path)[JXL_CROP]
    t = time.time()
    clean, _ = denoise_rgb(rgb)
    print(f"JXL {rgb.shape[1]}x{rgb.shape[0]} {time.time() - t:.1f}s")
    save(f"{out_dir}/jxl_before.png", rgb[JXL_VIEW])
    save(f"{out_dir}/jxl_after.png", clean[JXL_VIEW])
    save(f"{out_dir}/jxl_grain.png", denoise_rgb(rgb[JXL_VIEW], grain=0.25)[0])


def run_video(path, out_dir, index=50):
    y, cb, cr = load_video_frame(path, index)
    t = time.time()
    ny, ncb, ncr = denoise_video_planes(y, cb, cr)
    print(f"영상 {y.shape[1]}x{y.shape[0]} {time.time() - t:.1f}s")
    save(f"{out_dir}/video_before.png", ycc_to_rgb(video_planes_to_ycc(y, cb, cr))[VIDEO_VIEW])
    save(f"{out_dir}/video_after.png", ycc_to_rgb(video_planes_to_ycc(ny, ncb, ncr))[VIDEO_VIEW])


if __name__ == "__main__":
    sample, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    run_jxl(f"{sample}/jxl/IMG_0350.jxl", out)
    run_video(f"{sample}/video/noise_video.mov", out)
