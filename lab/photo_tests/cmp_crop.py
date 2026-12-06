"""사진 묶음 길 확인: C++ 판 vs 파이썬 판 결과(16비트 TIFF) 비교 + 원본 대비 남은 노이즈."""
import os, sys, json
import numpy as np, tifffile
from scipy.ndimage import gaussian_filter
T = sys.argv[1]
names = sorted(os.listdir(f"{T}/out_crop_cpp/frames"))
diffs, psnr, noise = [], [], {"in": [], "out": []}
def hp(a):
    y = a[..., 1].astype(np.float64) / 65535
    return (y - gaussian_filter(y, 2))[20:300, 20:-20]     # 위쪽 = 하늘
for n in names:
    a = tifffile.imread(f"{T}/out_crop_cpp/frames/{n}").astype(np.int32)
    b = tifffile.imread(f"{T}/out_crop_py/frames/{n}").astype(np.int32)
    d = np.abs(a - b)
    diffs.append(int(d.max()))
    mse = (d.astype(np.float64) ** 2).mean()
    psnr.append(99.0 if mse == 0 else 10 * np.log10(65535 ** 2 / mse))
    noise["in"].append(hp(tifffile.imread(f"{T}/crop/{n}")).std())
    noise["out"].append(hp(a).std())
print(json.dumps({"frames": len(names), "max_code_diff_max": max(diffs), "psnr_min_db": round(min(psnr), 1),
                  "psnr_median_db": round(float(np.median(psnr)), 1),
                  "sky_noise_in": float(np.mean(noise["in"])), "sky_noise_out": float(np.mean(noise["out"])),
                  "noise_ratio": float(np.mean(noise["in"]) / np.mean(noise["out"]))}))
