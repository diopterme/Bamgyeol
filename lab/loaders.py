"""샘플 읽기: JXL(djxl→npy), 소니 ARW(rawpy), 영상 한 장(ffmpeg 원본 YCbCr 평면)."""
import json
import os
import subprocess

import numpy as np
import rawpy

FFMPEG = "ffmpeg"
FFPROBE = "ffprobe"
DJXL = "djxl"


def load_jxl(path):
    """PQ로 인코딩된 R'G'B' float32 (H, W, 3). 값은 대략 0~1, 색역 밖은 음수도 있음.
    djxl 이 PFM(실수)을 바로 내보내게 받음(npy 임시 파일보다 2.5배 빠르고 값 같음, 9126×5133 0.5초)."""
    if not os.path.isfile(path):
        raise FileNotFoundError(path)
    res = subprocess.run([DJXL, path, "-", "--output_format", "pfm", "--quiet"], capture_output=True)
    if res.returncode != 0:
        raise RuntimeError(f"djxl 실패({os.path.basename(path)}): {res.stderr.decode(errors='replace')[-300:]}")
    return parse_pfm(res.stdout)


def parse_pfm(buf):
    kind, size, scale, data = buf.split(b"\n", 3)
    if kind != b"PF":
        raise ValueError("PFM 이 아니거나 색 3개가 아님")
    w, h = (int(v) for v in size.split())
    order = "<f4" if float(scale) < 0 else ">f4"          # 음수 = 작은 쪽 먼저
    arr = np.frombuffer(data, order, count=h * w * 3).reshape(h, w, 3)[::-1]   # PFM 은 아래 줄부터
    return np.ascontiguousarray(arr, dtype=np.float32)


def load_raw_planes(path):
    """베이어 4평면(R, G1, G2, B)을 검은 점 뺀 0~1 값으로. 보간(디모자이크) 전 원래 센서 값."""
    with rawpy.imread(path) as raw:
        mosaic = raw.raw_image_visible.astype(np.float32)
        pattern = raw.raw_pattern
        desc = raw.color_desc.decode()
        black = np.array(raw.black_level_per_channel, dtype=np.float32)
        white = float(raw.white_level)
    planes = {}
    for dy in (0, 1):
        for dx in (0, 1):
            idx = int(pattern[dy, dx])
            name = desc[idx]
            key = name if name not in planes else name + "2"
            plane = mosaic[dy::2, dx::2]
            planes[key] = (plane - black[idx]) / (white - black[idx])
    return planes


def probe_video(path):
    cmd = [FFPROBE, "-v", "error", "-select_streams", "v:0", "-show_entries",
           "stream=width,height,pix_fmt,nb_frames", "-of", "json", path]
    info = json.loads(subprocess.run(cmd, check=True, capture_output=True).stdout)["streams"][0]
    return info


def load_video_frame(path, index):
    """yuv422p10le 영상 한 장을 변환 없이 (Y, Cb, Cr) 평면으로. 값은 10bit 코드값/1023."""
    info = probe_video(path)
    if info["pix_fmt"] != "yuv422p10le":
        raise ValueError(f"지원 안 하는 pix_fmt: {info['pix_fmt']}")
    w, h = int(info["width"]), int(info["height"])
    cmd = [FFMPEG, "-v", "error", "-i", path, "-vf", f"select=eq(n\\,{index})",
           "-frames:v", "1", "-f", "rawvideo", "-pix_fmt", "yuv422p10le", "-"]
    buf = subprocess.run(cmd, check=True, capture_output=True).stdout
    data = np.frombuffer(buf, dtype="<u2").astype(np.float32) / 1023.0
    y_size, c_size = w * h, (w // 2) * h
    if data.size != y_size + 2 * c_size:
        raise ValueError(f"프레임 {index} 크기 불일치: {data.size}")
    y = data[:y_size].reshape(h, w)
    cb = data[y_size:y_size + c_size].reshape(h, w // 2)
    cr = data[y_size + c_size:].reshape(h, w // 2)
    return y, cb, cr


def downscale(img, factor):
    """factor×factor 칸 평균으로 줄이기 (노이즈가 factor배 줄어듦)."""
    h = img.shape[0] // factor * factor
    w = img.shape[1] // factor * factor
    shape = (h // factor, factor, w // factor, factor) + img.shape[2:]
    return img[:h, :w].reshape(shape).mean(axis=(1, 3))
