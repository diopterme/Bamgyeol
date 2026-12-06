"""진짜 샘플 노이즈 재기.
1) RAW: 센서 채널별 σ-밝기 관계(σ² = a·밝기 + b), 채널끼리 노이즈가 같이 움직이나(상관)
2) JXL: R·G·B 노이즈 상관, RGB와 Y/Cb/Cr에서 σ 비교
3) 영상: 한 장 안에서 잰 σ vs 앞뒤 장 차이로 잰 σ (측정법 검증)
실행: ../.venv/bin/python measure_real.py <sample 폴더> <출력 json>
"""
import json
import sys

import numpy as np

from loaders import load_jxl, load_raw_planes, load_video_frame
from noise_profile import block_view, brightness_edges, measure
from pyramid import blur, build, rgb_to_ycc

LEVELS = 5
FLAT_BLOCK = 8
FLAT_KEEP = 25  # 평평한 칸 = Y 노이즈가 하위 25%인 칸


def finest(x):
    return build(x, 2)[0]


def flat_mask(luma_band, luma):
    """밝기 구간마다 σ 하위 FLAT_KEEP% 칸만 True."""
    coef = block_view(luma_band, FLAT_BLOCK).reshape(-1, FLAT_BLOCK ** 2)
    sig = np.median(np.abs(coef), axis=1)
    bright = block_view(luma, FLAT_BLOCK).reshape(-1, FLAT_BLOCK ** 2).mean(axis=1)
    edges = brightness_edges(bright)
    which = np.digitize(bright, edges) - 1
    keep = np.zeros(sig.size, dtype=bool)
    for i in range(len(edges) - 1):
        sel = which == i
        if sel.sum() > 10:
            keep |= sel & (sig <= np.percentile(sig[sel], FLAT_KEEP))
    return keep


def flat_coefs(planes, luma):
    bands = [finest(p) for p in planes]
    keep = flat_mask(bands[0] if len(planes) == 1 else finest(luma), luma)
    return np.stack([block_view(b, FLAT_BLOCK).reshape(-1, FLAT_BLOCK ** 2)[keep].ravel()
                     for b in bands])


def corr(coefs):
    return np.round(np.corrcoef(coefs), 3).tolist()


def raw_report(path):
    planes = load_raw_planes(path)
    names = sorted(planes)
    guide = blur(blur(planes["G"]))
    out = {"channels": names, "fit": {}}
    for name in names:
        p = measure(planes[name], blur(blur(planes[name])), 2)
        c = 0.5 * (p["edges"][:-1] + p["edges"][1:])
        s = p["sigma"][0] / band0_unit()
        a, b = np.polyfit(c[2:-2], (s ** 2)[2:-2], 1)
        out["fit"][name] = {"a": float(a), "b": float(b),
                            "bright": c.round(4).tolist(), "sigma": s.round(5).tolist()}
    out["corr"] = corr(flat_coefs([planes[n] for n in names], guide))
    return out


_UNIT = {}


def band0_unit():
    """흰 노이즈 σ=1이 가장 고운 대역에서 갖는 σ."""
    if "v" not in _UNIT:
        n = np.random.default_rng(0).standard_normal((1024, 1024)).astype(np.float32)
        _UNIT["v"] = float(finest(n).std())
    return _UNIT["v"]


def jxl_report(path, x0, width):
    rgb = load_jxl(path)[:, x0:x0 + width]
    ycc = rgb_to_ycc(rgb)
    luma = ycc[..., 0]
    edges = brightness_edges(luma)
    rgb_coefs = flat_coefs([rgb[..., c] for c in range(3)], luma)
    ycc_coefs = flat_coefs([ycc[..., c] for c in range(3)], luma)
    prof = {k: measure(src[..., c], luma, LEVELS, edges)["sigma"].round(5).tolist()
            for k, src, c in [("R", rgb, 0), ("G", rgb, 1), ("B", rgb, 2),
                              ("Y", ycc, 0), ("Cb", ycc, 1), ("Cr", ycc, 2)]}
    return {"shape": list(rgb.shape), "edges": edges.round(4).tolist(),
            "corr_rgb": corr(rgb_coefs), "corr_ycc": corr(ycc_coefs),
            "flat_std_rgb": rgb_coefs.std(axis=1).round(5).tolist(),
            "flat_std_ycc": ycc_coefs.std(axis=1).round(5).tolist(),
            "profile": prof}


def video_report(path, n):
    y0, cb0, cr0 = load_video_frame(path, n)
    y1, _, _ = load_video_frame(path, n + 1)
    edges = brightness_edges(y0)
    spatial = measure(y0, y0, LEVELS, edges)["sigma"]
    temporal = measure((y1 - y0) / np.sqrt(2), blur(y0), LEVELS, edges)["sigma"]
    return {"edges": edges.round(4).tolist(),
            "spatial_Y": spatial.round(5).tolist(),
            "temporal_Y": temporal.round(5).tolist(),
            "ratio_band0": (spatial[0] / np.maximum(temporal[0], 1e-9)).round(3).tolist()}


if __name__ == "__main__":
    sample, out_path = sys.argv[1], sys.argv[2]
    report = {
        "raw": raw_report(f"{sample}/raw/IMG_0350.ARW"),
        "jxl": jxl_report(f"{sample}/jxl/IMG_0350.jxl", 3000, 2816),
        "video": video_report(f"{sample}/video/noise_video.mov", 50),
    }
    with open(out_path, "w") as f:
        json.dump(report, f, ensure_ascii=False, indent=1)
    print(json.dumps({"raw_fit": {k: (round(v["a"], 6), round(v["b"], 8)) for k, v in report["raw"]["fit"].items()},
                      "raw_corr": report["raw"]["corr"],
                      "jxl_corr_rgb": report["jxl"]["corr_rgb"], "jxl_corr_ycc": report["jxl"]["corr_ycc"],
                      "jxl_std_rgb": report["jxl"]["flat_std_rgb"], "jxl_std_ycc": report["jxl"]["flat_std_ycc"],
                      "video_ratio_band0": report["video"]["ratio_band0"]}, ensure_ascii=False, indent=1))
