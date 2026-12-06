"""보고용 그림: 한 장 / 한 장 다듬기 / 여러 장 겹치기를 같은 자리에서 비교.
하늘이 조금씩 돌아가므로 작은 조각 안에서는 평행이동으로 맞춘 뒤 평균.
실행: ../.venv/bin/python demo_stack.py <jxl 폴더> <출력 폴더>
"""
import os
import sys

import numpy as np
from scipy import ndimage
from skimage.registration import phase_cross_correlation

from denoise import denoise_rgb
from loaders import load_jxl
from preview import save
from pyramid import rgb_to_ycc

REF = 350
FRAMES = range(346, 354)            # 8장
VIEW = (slice(1900, 2412), slice(4100, 4612))
MARGIN = 48                          # 맞추느라 밀리는 만큼 여유


def load_crop(folder, index):
    rgb = load_jxl(f"{folder}/IMG_{index:04d}.jxl")
    rows = slice(VIEW[0].start - MARGIN, VIEW[0].stop + MARGIN)
    cols = slice(VIEW[1].start - MARGIN, VIEW[1].stop + MARGIN)
    return np.ascontiguousarray(rgb[rows, cols])


def align_to(ref, img):
    shift, _, _ = phase_cross_correlation(rgb_to_ycc(ref)[..., 0], rgb_to_ycc(img)[..., 0],
                                          upsample_factor=10)
    return np.stack([ndimage.shift(img[..., c], shift, order=1, mode="nearest")
                     for c in range(3)], axis=-1), shift


def main(folder, out_dir):
    os.makedirs(out_dir, exist_ok=True)
    ref = load_crop(folder, REF)
    stack = []
    for i in FRAMES:
        img, shift = (ref, (0, 0)) if i == REF else align_to(ref, load_crop(folder, i))
        print(i, "밀림", np.round(shift, 2))
        stack.append(img)
    inner = (slice(MARGIN, -MARGIN), slice(MARGIN, -MARGIN))
    np.save(f"{out_dir}/stack_frames.npy", np.stack(stack)[:, inner[0], inner[1]])
    save(f"{out_dir}/one_raw.png", ref[inner])
    save(f"{out_dir}/one_denoised.png", denoise_rgb(ref)[0][inner])
    save(f"{out_dir}/one_denoised_nostar.png", denoise_rgb(ref, star_keep=0.0)[0][inner])
    save(f"{out_dir}/stack8.png", np.mean(stack, axis=0)[inner])


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
