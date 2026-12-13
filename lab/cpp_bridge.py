"""lab 파이썬 함수를 C++ 코어(vncore)로 바꿔 끼움 → 기존 점검·실험 스크립트가 수정 없이 C++ 검증기가 됨.
실행: ../.venv/bin/python cpp_bridge.py check_all.py [인자…]   (C++에 없는 경로는 파이썬 그대로)"""
import os
import runpy
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.environ.get("VN_BUILD") or os.path.join(HERE, "..", "build", "cpp"))   # VN_BUILD = 다른 빌드 폴더(윈도우 CPU·CUDA 판)
import vncore  # noqa: E402

import align  # noqa: E402
import colorio  # noqa: E402
import denoise  # noqa: E402
import dust  # noqa: E402
import gradient  # noqa: E402
import hotpixel  # noqa: E402
import starlight  # noqa: E402
import steady  # noqa: E402
import flicker  # noqa: E402
import media_in  # noqa: E402
import media_out  # noqa: E402
import noise_profile  # noqa: E402
import noise_tools  # noqa: E402
import pipeline  # noqa: E402
import pyramid  # noqa: E402
import stack  # noqa: E402
import stars  # noqa: E402
import tiles  # noqa: E402

_py_denoise_ycc = denoise.denoise_ycc
_py_denoise_tiled = tiles.denoise_tiled


def denoise_ycc(ycc, profiles=None, method="pyramid", **knobs):
    if method != "pyramid":                       # none·patch(NL-means) 는 파이썬
        return _py_denoise_ycc(ycc, profiles, method=method, **knobs)
    if "by_size" in knobs:
        knobs["by_size"] = tuple(knobs["by_size"])
    return vncore.denoise_ycc(ycc, profiles, **knobs)


def denoise_tiled(ycc, tile=tiles.TILE, overlap=tiles.OVERLAP, profiles=None, method="pyramid", **knobs):
    if method != "pyramid":
        return _py_denoise_tiled(ycc, tile, overlap, profiles, method=method, **knobs)
    return vncore.denoise_tiled(ycc, tile, overlap, profiles, **knobs)


def _image3(fn_py, fn_cc):
    """(H, W, 3) float32/float64 만 C++, 다른 모양은 파이썬."""
    def f(x, arg, *rest):
        x = np.asarray(x)
        if rest or x.ndim != 3 or x.shape[2] != 3 or x.dtype not in (np.float32, np.float64):
            return fn_py(x, arg, *rest)
        return fn_cc(x, arg)
    return f


_py_gains = flicker.gains


def gains(levels, window=flicker.WINDOW, real_change=None, confidence=None, limit=None):
    if confidence is not None:                    # structure_confidence 경로는 C++ 에 없음(대체됨)
        return _py_gains(levels, window, real_change, confidence, limit)
    return vncore.gains(levels, window, real_change, limit or None)


def matched_gains(levels, lumas, reach=flicker.MATCH_REACH, real_change=flicker.REAL_CHANGE, limit=None,
                  cloud_even=0.0, grid=flicker.GRID):
    return vncore.matched_gains(levels, lumas, reach, real_change, limit or None, cloud_even, tuple(grid))


def _to_model(t):
    """파이썬 하늘 변환 → vncore 튜플. 모르는 변환이면 None(파이썬으로)."""
    if t is None:
        return ("none",)
    if isinstance(t, align.CurvedSky):
        return ("curved", list(map(float, t.cx)), list(map(float, t.cy)), int(t.h), int(t.w))
    p = getattr(t, "params", None)
    if p is not None and np.shape(p) == (3, 3) and np.array_equal(p[2], [0, 0, 1]):
        return ("affine", list(map(float, np.ravel(p[:2]))))
    return None


def _from_model(m):
    if m[0] == "none":
        return None
    if m[0] == "curved":
        return align.CurvedSky(np.array(m[1]), np.array(m[2]), (m[3], m[4]))
    return align.AffineTransform(matrix=np.vstack([np.reshape(m[1], (2, 3)), [0, 0, 1]]))


def sky_transform(ref_y, img_y, reach=align.VOTE_RADIUS, p_ref=None, p_img=None):
    return _from_model(vncore.sky_transform(ref_y, img_y, reach, p_ref, p_img))


def sky_and_ground(ref_y, img_y, reach=align.VOTE_RADIUS, p_ref=None, p_img=None, rounds=1, ground=True):
    m, ground = vncore.sky_and_ground(ref_y, img_y, reach, p_ref, p_img, rounds, ground)
    return _from_model(m), None if ground is None else np.array(ground)


_py_warp = align.warp
_py_align_sky_ground = align.align_sky_ground


def warp(img, tform):
    m = _to_model(tform)
    return _py_warp(img, tform) if m is None else vncore.warp(img, m)


def align_sky_ground(ref, img, tform, mask, ground=None, sharp=None):
    m = _to_model(tform)
    if m is None or np.ndim(img) != 3 or np.shape(img)[2] != 3:
        return _py_align_sky_ground(ref, img, tform, mask, ground, sharp)
    return vncore.align_sky_ground(img, m, mask, None if ground is None else tuple(map(float, ground)),
                                   None if sharp is None else np.asarray(sharp, np.float32))


def find_hot(planes):
    names = list(planes)
    hot, stars = vncore.find_hot([planes[n] for n in names])
    return dict(zip(names, hot)), dict(zip(names, stars))


def fix_hot(planes, hot):
    names = list(planes)
    return dict(zip(names, vncore.fix_hot([planes[n] for n in names], [hot[n] for n in names])))


def gain(lin_rgb, strength):
    return vncore.star_gain(lin_rgb, strength)


_py = {n: getattr(pipeline, n) for n in ("deflicker", "merge", "spatial", "process_frame", "aligned_neighbors")}


def _cpp_ok(s):
    """C++ 코어에 없는 경로(조각 맞추기, 닮은 조각 다듬기)면 파이썬."""
    return s.get("align") != "local" and s.get("spatial", "pyramid") != "patch"


def deflicker(frames, color, s):
    return vncore.deflicker(frames, color, s)


def merge(ref, others, s, frame_w=None, offsets=None):
    return vncore.merge(ref, others, s, frame_w, offsets)


def spatial(img, s):
    return vncore.spatial(img, s) if _cpp_ok(s) else _py["spatial"](img, s)


def aligned_neighbors(frames, t, s, sky=None):
    return vncore.aligned_neighbors(frames, t, s, sky) if _cpp_ok(s) else _py["aligned_neighbors"](frames, t, s, sky)


def process_frame(frames, t, s, sky=None, frame_w=None):
    if not _cpp_ok(s):
        return _py["process_frame"](frames, t, s, sky, frame_w)
    return vncore.process_frame(frames, t, s, sky, frame_w)


_quant_calls = [0]


def quantize_ycc(ycc, bits, dither=0.0, rng=None):
    """디더 결은 부를 때마다 다른 씨앗(파이썬 rng 와 결은 다르지만 같은 세기)."""
    if np.ndim(ycc) != 3 or np.shape(ycc)[2] != 3:
        raise ValueError("(H, W, 3) 배열이어야 합니다")
    _quant_calls[0] += 1
    return vncore.quantize_ycc(ycc, bits, dither, _quant_calls[0])


REPLACE = {
    pyramid: ["blur", "build", "gaussian_levels", "collapse"],
    noise_profile: ["brightness_edges", "profile_band", "measure", "sigma_map"],
    stars: ["star_z", "star_points", "star_mask"],
    denoise: ["measure_ycc", "denoise_plane", ("denoise_ycc", denoise_ycc)],
    tiles: [("denoise_tiled", denoise_tiled)],
    stack: ["background_guide", "spatial_cap", "binned_stats", "pixel_noise", "patch_noise", "detail_mismatch",
            "coarse_mismatch", "similar_weights", "similar", "reject", "mean", "trails"],
    colorio: [("to_nits", _image3(colorio.to_nits, vncore.to_nits)),
              ("from_nits", _image3(colorio.from_nits, vncore.from_nits))],
    media_in: [("ycc_to_rgb_m", _image3(media_in.ycc_to_rgb_m, vncore.ycc_to_rgb_m)),
               ("rgb_to_ycc_m", _image3(media_in.rgb_to_ycc_m, vncore.rgb_to_ycc_m))],
    media_out: [("quantize_ycc", quantize_ycc)],
    pipeline: ["to_linear", "from_linear", "lin_luma", "boost_stars", "reach_for", "find_sky", "search_reach",
               ("deflicker", deflicker), ("merge", merge), ("spatial", spatial),
               ("aligned_neighbors", aligned_neighbors), ("process_frame", process_frame)],
    align: [("sky_transform", sky_transform), ("sky_and_ground", sky_and_ground), ("warp", warp), ("align_sky_ground", align_sky_ground),
            "sky_evidence", "sky_mask"],
    dust: ["find_dust", "remove_dust", "fill_dark", "find_lines", "only_thin"],
    starlight: [("gain", gain), "enhance"],
    gradient: ["fit_background", "remove_gradient"],
    hotpixel: [("find_hot", find_hot), ("fix_hot", fix_hot)],
    steady: ["steady_objects"],
    flicker: ["level", "cell_noise", "shrink", "smooth_curve", "global_from_cells", "is_event", "pair_shape_diff", "gain_map",
              ("gains", gains), ("matched_gains", matched_gains)],
}


_KEEP = []


def install(threads=1):
    """바꿔 끼우기. 이미 `from X import f` 로 가져간 이름도 같은 함수면 모두 바꿈."""
    vncore.set_threads(threads)
    noise_tools.NB_MIN_BOX = vncore.NB_MIN_BOX    # 함수 아닌 값
    swaps, keep = {}, []                          # keep: 원래 함수가 살아 있어야 id 가 다른 것과 안 겹침
    for mod, names in REPLACE.items():
        for item in names:
            name, new = item if isinstance(item, tuple) else (item, getattr(vncore, item))
            keep.append(getattr(mod, name))
            swaps[id(keep[-1])] = new
            setattr(mod, name, new)
    for m in list(sys.modules.values()):
        if m is sys.modules[__name__]:            # 여기 _py_* 는 폴백용 원래 함수(바꾸면 자기 자신을 부름)
            continue
        for k, v in list(getattr(m, "__dict__", {}).items()):
            if callable(v) and any(v is o for o in keep):
                setattr(m, k, swaps[id(v)])
    _KEEP.extend(keep)
    return len(swaps)


if __name__ == "__main__":
    n = install(int(os.environ.get("VN_THREADS", "1")))
    print(f"[C++ 코어 {n}개 함수 바꿔 끼움]")
    script = sys.argv[1]
    sys.argv = sys.argv[1:]
    runpy.run_path(script, run_name="__main__")
