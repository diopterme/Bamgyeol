"""불러오기: 영상(어떤 형식이든) → Y·Cb·Cr 4:4:4 실수. 색 정보(밝기 방식·색 상자·비트)도 같이 읽는다.
사진 묶음 읽기는 제품(rust/src/photo.rs)에만 있음.
"""
import json
import os
import re
import subprocess

import numpy as np

from colorio import LUMA_WEIGHTS

FF_PRIMARIES = {"bt709": "bt709", "bt2020": "bt2020", "smpte432": "p3"}
FF_TRANSFER = {"smpte2084": "pq", "arib-std-b67": "hlg", "bt709": "sdr", "iec61966-2-1": "sdr",
               "bt2020-10": "sdr", "bt2020-12": "sdr"}
FF_MATRIX = {"bt2020nc": "bt2020", "bt709": "bt709", "smpte170m": "bt709"}


def run(cmd):
    res = subprocess.run(cmd, capture_output=True)
    if res.returncode != 0:
        raise RuntimeError(f"{cmd[0]} 실패: {res.stderr.decode(errors='replace')[-400:]}")
    return res.stdout


# ---------- 영상 ----------

def probe_video(path):
    if not os.path.isfile(path):
        raise FileNotFoundError(path)
    out = run(["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_streams", "-count_packets",
               "-of", "json", path])
    s = json.loads(out)["streams"][0]
    pix = s["pix_fmt"]
    bits = int(re.search(r"p(\d+)", pix).group(1)) if re.search(r"p(\d+)(le|be)$", pix) else 8
    chroma = "444" if "444" in pix else "422" if "422" in pix else "420"
    num, den = (int(v) for v in s["r_frame_rate"].split("/"))
    return {
        "codec": s["codec_name"], "width": int(s["width"]), "height": int(s["height"]),
        "fps": num / den, "fps_str": s["r_frame_rate"], "frames": int(s.get("nb_read_packets", 0)),
        "pix_fmt": pix, "bits": bits, "chroma": chroma,
        "primaries": FF_PRIMARIES.get(s.get("color_primaries"), "bt709"),
        "transfer": FF_TRANSFER.get(s.get("color_transfer"), "sdr"),
        "matrix": FF_MATRIX.get(s.get("color_space"), "bt709"),
        "full_range": s.get("color_range") == "pc",
    }


def code_scale(bits, full_range):
    """코드값 → (Y 검은점, Y 폭, C 가운데, C 폭)."""
    if full_range:
        top = 2 ** bits - 1
        return 0.0, float(top), 2.0 ** (bits - 1), float(top)
    k = 2 ** (bits - 8)
    return 16.0 * k, 219.0 * k, 128.0 * k, 224.0 * k


BIG_READ_PIXELS = 12_000_000   # 이보다 큰 장(8K 등)을 그대로 읽을 땐 ffmpeg 풀기 스레드 1개
READ_AHEAD_BYTES = 256 << 20     # ffmpeg 하나가 미리 풀어 둘 수 있는 장 크기 합(장 수 = 이것 ÷ 장 크기, 최소 2장)


def read_video(path, start=0, count=None, crop=None, info=None, size=None):
    """장마다 (H, W, 3) float32 Y·Cb·Cr를 차례로 내줌. Y 0~1, Cb·Cr −0.5~0.5.
    crop = (x, y, w, h). size = (w, h)면 칸 평균으로 줄여 읽음(전체 훑기용, 노이즈 재기엔 쓰지 말 것).
    색 반쪽 저장(4:2:2·4:2:0)은 ffmpeg가 4:4:4로 늘려 줌.
    ffmpeg 는 받는 쪽이 느려도 장을 20여 장씩 미리 풀어 쌓아 둠(4K 1.4GB, 8K 3GB) → READ_AHEAD_BYTES 만큼씩 나눠 따로 읽음."""
    info = info or probe_video(path)
    w, h = (crop[2], crop[3]) if crop else (info["width"], info["height"])
    if size:
        w, h = size
    per = max(2, READ_AHEAD_BYTES // (w * h * 3 * (1 if info["bits"] == 8 else 2)))
    k, end = start, None if count is None else start + count
    while end is None or k < end:
        n = per if end is None else min(per, end - k)
        got = 0
        for f in _read_batch(path, k, n, crop, info, size):
            got += 1
            yield f
        k += got
        if got < n:
            return


def read_video_codes(path, start=0, count=None, info=None):
    """read_video 와 같은 장을 코드값 그대로 (3, H, W) 정수 평면으로(실수 변환은 받는 쪽 — C++ Renderer.add_codes).
    실수로는 (코드 − off) / scale, (off, scale) = code_scale 의 (Y 검은점, Y 폭) · (C 가운데, C 폭)."""
    info = info or probe_video(path)
    w, h = info["width"], info["height"]
    per = max(2, READ_AHEAD_BYTES // (w * h * 3 * (1 if info["bits"] == 8 else 2)))
    k, end = start, None if count is None else start + count
    while end is None or k < end:
        n = per if end is None else min(per, end - k)
        got = 0
        for f in _read_batch(path, k, n, None, info, None, codes=True):
            got += 1
            yield f
        k += got
        if got < n:
            return


def _read_batch(path, start, count, crop, info, size, codes=False):
    bits = info["bits"]
    pix = "yuv444p" if bits == 8 else f"yuv444p{bits}le"
    w, h = (crop[2], crop[3]) if crop else (info["width"], info["height"])
    filters = ["crop={2}:{3}:{0}:{1}".format(*crop)] if crop else []
    if size:
        filters.append(f"scale={size[0]}:{size[1]}:flags=area")
        w, h = size
    # 반 장 앞에서 찾기: start/fps 를 소수 6자리로 자르면 29.97 같은 속도에서 그 장을 지나칠 수 있음(30fps 는 같은 장)
    cmd = ["ffmpeg", "-v", "error", "-ss", f"{max(0.0, (start - 0.5) / info['fps']):.6f}"]
    if not size and w * h > BIG_READ_PIXELS:
        # 큰 장 그대로 읽기: ffmpeg 가 스레드마다 장을 미리 풀어 쌓아 둠(8K 기본 5.0GB → 1스레드 1.4GB, 장당 0.42초라 처리보다 빠름)
        cmd += ["-threads", "1"]
    cmd += ["-i", path]
    if filters:
        cmd += ["-vf", ",".join(filters)]
    cmd += ["-frames:v", str(count), "-f", "rawvideo", "-pix_fmt", pix, "-"]
    dtype = np.uint8 if bits == 8 else np.dtype("<u2")
    nbytes = w * h * 3 * np.dtype(dtype).itemsize
    y0, ys, c0, cs = code_scale(bits, info["full_range"])
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        while True:
            buf = proc.stdout.read(nbytes)
            if len(buf) < nbytes:
                break
            planes = np.frombuffer(buf, dtype=dtype).reshape(3, h, w)
            if codes:
                yield planes
                continue
            out, tmp = np.empty((h, w, 3), np.float32), np.empty((h, w), np.float32)
            for c, (off, scale) in enumerate(((y0, ys), (c0, cs), (c0, cs))):   # 평면마다 float32 로(8K 임시 사본 1.9→0.8GB)
                np.subtract(planes[c], off, out=tmp, dtype=np.float32)
                tmp /= np.float32(scale)
                out[..., c] = tmp
            yield out
    finally:
        proc.stdout.close()
        err = proc.stderr.read().decode(errors="replace")
        if proc.poll() is None:   # 다 안 읽고 그만둔 경우
            proc.kill()
        if proc.wait() not in (0, -9):
            raise RuntimeError(f"ffmpeg 읽기 실패: {err[-400:]}")


def ycc_to_rgb_m(ycc, matrix):
    kr, kb = LUMA_WEIGHTS[matrix]
    y, cb, cr = ycc[..., 0], ycc[..., 1], ycc[..., 2]
    r = y + 2 * (1 - kr) * cr
    b = y + 2 * (1 - kb) * cb
    return np.stack([r, (y - kr * r - kb * b) / (1 - kr - kb), b], -1)


def rgb_to_ycc_m(rgb, matrix):
    kr, kb = LUMA_WEIGHTS[matrix]
    y = kr * rgb[..., 0] + (1 - kr - kb) * rgb[..., 1] + kb * rgb[..., 2]
    return np.stack([y, (rgb[..., 2] - y) / (2 * (1 - kb)), (rgb[..., 0] - y) / (2 * (1 - kr))], -1)
