"""노이즈 재기 도구: 저장·불러오기(카메라별), 내가 고친 네모로 재기."""
import json

import numpy as np

from denoise import LEVELS
from noise_profile import MAD_TO_SIGMA, measure
from pyramid import build

VERSION = 1
NB_MIN_BOX = 64  # 손으로 재는 네모 최소 크기(C++ preview.h·화면 knobdefs.ts 와 같게)


def save_profiles(path, profiles, meta=None):
    data = {"version": VERSION, "meta": meta or {},
            "channels": [{"edges": p["edges"].tolist(), "sigma": p["sigma"].tolist()} for p in profiles]}
    with open(path, "w") as f:
        json.dump(data, f, indent=1, ensure_ascii=False)


def load_profiles(path):
    with open(path) as f:
        data = json.load(f)
    if data.get("version") != VERSION:
        raise ValueError(f"노이즈 기록 형식이 다릅니다: {data.get('version')}")
    profiles = [{"edges": np.array(c["edges"]), "sigma": np.array(c["sigma"])} for c in data["channels"]]
    if len(profiles) != 3 or any(p["sigma"].shape[1] != len(p["edges"]) - 1 for p in profiles):
        raise ValueError("노이즈 기록이 망가졌습니다")
    return profiles, data["meta"]


def measure_box(ycc, box):
    """사용자가 옮긴 네모(x, y, w, h) 안만으로 대역별 σ(채널마다). 평평한 곳이라고 믿고 그대로 잼."""
    x, y, w, h = box
    if w < NB_MIN_BOX or h < NB_MIN_BOX:
        raise ValueError(f"네모가 너무 작습니다({NB_MIN_BOX}×{NB_MIN_BOX} 이상)")
    crop = ycc[y:y + h, x:x + w]
    out = []
    for c in range(3):
        bands = build(crop[..., c], LEVELS)[:-1]
        out.append([float(MAD_TO_SIGMA * np.median(np.abs(b[4:-4, 4:-4] - np.median(b)))) for b in bands])
    return np.array(out), float(crop[..., 0].mean())


def profile_at(profiles, channel, band, brightness):
    p = profiles[channel]
    centers = 0.5 * (p["edges"][:-1] + p["edges"][1:])
    return float(np.interp(brightness, centers, p["sigma"][band]))


def noise_level(ycc):
    """장 하나의 대표 노이즈(밝기 채널 가장 고운 대역, 밝기 중간값 위치)."""
    prof = measure(ycc[..., 0], ycc[..., 0], LEVELS)
    return profile_at([prof], 0, 0, float(np.median(ycc[..., 0])))

