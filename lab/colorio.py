"""밝기 방식(PQ·HLG·SDR)과 색 상자(Rec.709·P3·Rec.2020) 변환.

값은 모두 R'G'B'(인코딩된 값, 0~1). 'linear'는 화면 빛 양(nits)이다.
"""
import numpy as np

from preview import C1, C2, C3, M1, M2, SDR_WHITE_NITS, pq_to_nits

HLG_A, HLG_B, HLG_C = 0.17883277, 0.28466892, 0.55991073
HLG_PEAK_NITS = 1000.0
HLG_GAMMA = 1.2
SDR_GAMMA = 2.4  # BT.1886 화면

# 색 상자 꼭짓점(x, y)과 흰점 D65
PRIMARIES = {
    "bt709": ((0.640, 0.330), (0.300, 0.600), (0.150, 0.060)),
    "p3": ((0.680, 0.320), (0.265, 0.690), (0.150, 0.060)),
    "bt2020": ((0.708, 0.292), (0.170, 0.797), (0.131, 0.046)),
}
D65 = (0.3127, 0.3290)
LUMA_WEIGHTS = {"bt709": (0.2126, 0.0722), "bt2020": (0.2627, 0.0593)}  # (Kr, Kb)


def nits_to_pq(nits):
    y = np.power(np.clip(nits, 0, None) / 10000.0, M1)
    return np.power((C1 + C2 * y) / (1 + C3 * y), M2)


def hlg_to_scene(v):
    v = np.clip(v, 0, 1)
    return np.where(v <= 0.5, v * v / 3.0, (np.exp((v - HLG_C) / HLG_A) + HLG_B) / 12.0)


def scene_to_hlg(e):
    e = np.clip(e, 0, 1)
    return np.where(e <= 1 / 12, np.sqrt(3 * e), HLG_A * np.log(np.maximum(12 * e - HLG_B, 1e-12)) + HLG_C)


def to_nits(rgb, transfer, luma="bt2020"):
    """인코딩 값 → 화면 빛 양. HLG는 1000nit 화면 기준(밝기에 1.2 감마)."""
    if transfer == "pq":
        return pq_to_nits(rgb)
    if transfer == "hlg":
        scene = hlg_to_scene(rgb)
        kr, kb = LUMA_WEIGHTS[luma]
        ys = kr * scene[..., 0] + (1 - kr - kb) * scene[..., 1] + kb * scene[..., 2]
        return HLG_PEAK_NITS * scene * np.power(np.maximum(ys, 1e-9), HLG_GAMMA - 1)[..., None]
    if transfer == "sdr":
        return SDR_WHITE_NITS * np.power(np.clip(rgb, 0, 1), SDR_GAMMA)
    raise ValueError(f"모르는 밝기 방식: {transfer}")


def from_nits(nits, transfer, luma="bt2020"):
    if transfer == "pq":
        return nits_to_pq(nits)
    if transfer == "hlg":
        kr, kb = LUMA_WEIGHTS[luma]
        rel = np.clip(nits / HLG_PEAK_NITS, 0, None)
        yd = kr * rel[..., 0] + (1 - kr - kb) * rel[..., 1] + kb * rel[..., 2]
        ys = np.power(np.maximum(yd, 1e-9), 1 / HLG_GAMMA)
        return scene_to_hlg(rel * (ys / np.maximum(yd, 1e-9))[..., None])
    if transfer == "sdr":
        return np.power(np.clip(nits / SDR_WHITE_NITS, 0, 1), 1 / SDR_GAMMA)
    raise ValueError(f"모르는 밝기 방식: {transfer}")


def _rgb_to_xyz(name):
    prim = PRIMARIES[name]
    xyz = np.array([[x / y, 1.0, (1 - x - y) / y] for x, y in prim]).T
    wx, wy = D65
    white = np.array([wx / wy, 1.0, (1 - wx - wy) / wy])
    return xyz * np.linalg.solve(xyz, white)


def gamut_matrix(src, dst):
    return np.linalg.solve(_rgb_to_xyz(dst), _rgb_to_xyz(src))


def convert_gamut(linear_rgb, src, dst):
    if src == dst:
        return linear_rgb
    return linear_rgb @ gamut_matrix(src, dst).T.astype(np.float32)


def tonemap_to_sdr(nits, peak_nits):
    """HDR → SDR 간단 변환(확장 라인하르트): 가장 밝은 빛이 SDR 끝에 닿도록 부드럽게 눌러 넣음."""
    x = nits / SDR_WHITE_NITS
    peak = max(peak_nits / SDR_WHITE_NITS, 1.0 + 1e-6)
    return SDR_WHITE_NITS * x * (1 + x / (peak * peak)) / (1 + x)


def convert(rgb, src, dst, peak_nits=1000.0):
    """src/dst = (밝기 방식, 색 상자). HDR→SDR이면 톤매핑 포함."""
    nits = to_nits(rgb, src[0])
    nits = convert_gamut(nits, src[1], dst[1])
    if src[0] != "sdr" and dst[0] == "sdr":
        nits = tonemap_to_sdr(np.clip(nits, 0, None), peak_nits)
    return from_nits(np.clip(nits, 0, None), dst[0]).astype(np.float32)
