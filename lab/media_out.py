"""저장 규칙·코드값: '원본 따라 자동 + 내가 바꿈'(decide_output), 영상 코드값(quantize_ycc),
사진 한 장 저장(TIFF·PNG·JPG·HEIC·AVIF·JXL — 색 표시·HDR 표시 정보·촬영 정보 같이, 시험 입력 만들기용).
영상 저장은 제품(rust/)에만 있음.
"""
import os
import struct
import subprocess
import tempfile
import zlib

import numpy as np
import tifffile

from colorio import convert
from media_in import code_scale, run

HERE = os.path.dirname(os.path.abspath(__file__))
SYS_ICC = "/System/Library/ColorSync/Profiles"
ICC_FILES = {
    ("bt709", "sdr"): f"{SYS_ICC}/sRGB Profile.icc",
    ("p3", "sdr"): f"{SYS_ICC}/Display P3.icc",
    ("bt2020", "sdr"): f"{SYS_ICC}/ITU-2020.icc",
    ("bt2020", "pq"): f"{HERE}/icc/bt2020_pq.icc",
    ("bt2020", "hlg"): f"{HERE}/icc/bt2020_hlg.icc",
    ("p3", "pq"): f"{HERE}/icc/p3_pq.icc",
    ("p3", "hlg"): f"{HERE}/icc/p3_hlg.icc",
}
CICP_P = {"bt709": 1, "bt2020": 9, "p3": 12}
CICP_T = {"sdr": 1, "pq": 16, "hlg": 18}
FF_P = {"bt709": "bt709", "bt2020": "bt2020", "p3": "smpte432"}
FF_T = {"sdr": "bt709", "pq": "smpte2084", "hlg": "arib-std-b67"}
FF_M = {"bt709": "bt709", "bt2020": "bt2020nc"}
JXL_SPACE = {("bt709", "sdr"): "RGB_D65_SRG_Rel_SRG", ("p3", "sdr"): "RGB_D65_DCI_Rel_SRG",
             ("bt2020", "sdr"): "RGB_D65_202_Rel_709", ("bt2020", "pq"): "RGB_D65_202_Rel_PeQ",
             ("bt2020", "hlg"): "RGB_D65_202_Rel_HLG", ("p3", "pq"): "RGB_D65_DCI_Rel_PeQ",
             ("p3", "hlg"): "RGB_D65_DCI_Rel_HLG"}
MAX_8K = (8192, 4320)

VIDEO_DEFAULT = {"prores": (10, "422"), "hevc": (10, "420"), "h264": (8, "420")}
PHOTO_BITS = {"tiff": 16, "png": 16, "jxl": 16, "avif": 10, "heic": 10, "jpg": 8}
SDR_ONLY = {"h264", "jpg"}
SHOW = {"h264": "H.264", "jpg": "JPG"}


# ---------- 원본 따라 자동 + 내가 바꿈 ----------

def decide_output(src, target, user=None, size=None):
    """src = 읽을 때 얻은 info(primaries, transfer, bits). user = 사용자가 바꾼 값.
    돌려줌: (설정, 알림 목록)."""
    user = user or {}
    notes = []
    out = {"target": target, "primaries": src["primaries"], "transfer": src["transfer"]}
    out.update({k: v for k, v in user.items() if k in ("primaries", "transfer", "bits")})
    if target in SDR_ONLY and out["transfer"] != "sdr":
        if "transfer" in user:
            raise ValueError(f"{SHOW[target]}는 HDR을 담을 수 없습니다. H.265·ProRes·JXL·AVIF를 고르세요.")
        notes.append("HDR이 사라집니다: 이 형식은 일반 밝기만 담아서 일반 밝기로 바꿔 저장합니다.")
        out["transfer"] = "sdr"
    if target == "jpg" and out["primaries"] == "bt2020" and "primaries" not in user:
        notes.append("JPG에서 아주 넓은 색(Rec.2020)을 제대로 보여 주는 곳이 드물어 넓은 색(P3)으로 저장합니다.")
        out["primaries"] = "p3"
    if target == "h264" and out["primaries"] != "bt709" and "primaries" not in user:
        notes.append("H.264는 공유용이라 일반 색으로 저장합니다.")
        out["primaries"] = "bt709"
    if target in VIDEO_DEFAULT:
        default_bits, chroma = VIDEO_DEFAULT[target]
        out["chroma"] = chroma
        if size and (size[0] > MAX_8K[0] or size[1] > MAX_8K[1]) and target != "prores":
            notes.append("이 형식은 8K(8192×4320)까지만 됩니다: ProRes나 낱장 저장을 쓰세요.")
    else:
        default_bits = PHOTO_BITS[target]
    out.setdefault("bits", default_bits)
    if target == "h264" and out["bits"] != 8:
        notes.append("H.264는 8비트로 저장합니다(10비트 H.264는 재생되는 곳이 드뭅니다).")
        out["bits"] = 8
    if out["transfer"] != "sdr" and out["bits"] < 10:
        notes.append("HDR은 10비트 이상이 필요해서 10비트로 올렸습니다.")
        out["bits"] = 10
    if src.get("bits", 16) < out["bits"] and target not in ("tiff", "png", "jxl"):
        notes.append(f"원본은 {src['bits']}비트지만 {out['bits']}비트로 저장합니다(손해 없음).")
    return out, notes


# ---------- 영상 ----------

def setparams(primaries, transfer, matrix, rng):
    """장 자체에 색 표시를 붙임(출력 옵션만으로는 AVIF 등에서 빠짐)."""
    return (f"setparams=color_primaries={FF_P[primaries]}:color_trc={FF_T[transfer]}"
            f":colorspace={matrix}:range={rng}")


def quantize_ycc(ycc, bits, dither=0.0, rng=None):
    """실수 Y·Cb·Cr → 좁은 범위 코드값. dither = 1코드 크기 기준 섞을 고운 결(띠 막기)."""
    y0, ys, c0, cs = code_scale(bits, False)
    codes = np.stack([ycc[..., 0] * ys + y0, ycc[..., 1] * cs + c0, ycc[..., 2] * cs + c0], 0)
    if dither:
        rng = rng or np.random.default_rng(0)
        codes = codes + dither * (rng.random(codes.shape) - rng.random(codes.shape))
    top = 2 ** bits - 1
    return np.clip(np.round(codes), 0, top).astype(np.uint8 if bits == 8 else "<u2")


# ---------- 사진 ----------

def _png_chunk(kind, payload):
    body = kind + payload
    return struct.pack(">I", len(payload)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


def write_png(path, arr, chunks=()):
    """8·16비트 RGB PNG를 직접 씀(Pillow는 16비트 RGB를 못 씀). chunks = IDAT 앞에 넣을 조각."""
    h, w, _ = arr.shape
    depth = 16 if arr.dtype == np.uint16 else 8
    rows = arr.astype(">u2" if depth == 16 else np.uint8).reshape(h, -1).view(np.uint8)
    raw = np.concatenate([np.zeros((h, 1), np.uint8), rows], axis=1).tobytes()  # 줄마다 필터 0
    ihdr = struct.pack(">IIBBBBB", w, h, depth, 2, 0, 0, 0)
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + _png_chunk(b"IHDR", ihdr) + b"".join(chunks)
                + _png_chunk(b"IDAT", zlib.compress(raw, 6)) + _png_chunk(b"IEND", b""))


def to_ints(rgb, bits, dither=0.0, rng=None):
    top = 2 ** bits - 1
    x = np.clip(rgb, 0, 1) * top
    if dither:
        rng = rng or np.random.default_rng(0)
        x = x + dither * (rng.random(x.shape) - rng.random(x.shape))
    return np.clip(np.round(x), 0, top).astype(np.uint8 if bits == 8 else np.uint16)


def icc_bytes(primaries, transfer):
    path = ICC_FILES.get((primaries, transfer))
    if not path or not os.path.isfile(path):
        raise FileNotFoundError(f"ICC 없음: {primaries}/{transfer}")
    with open(path, "rb") as f:
        return f.read()


def match_source(rgb, src, settings, peak_nits=1000.0):
    """원본 색·밝기 방식과 저장 설정이 다르면 바꿔 줌(예: HDR → JPG용 일반 밝기)."""
    if (src["transfer"], src["primaries"]) == (settings["transfer"], settings["primaries"]):
        return rgb
    return convert(rgb, (src["transfer"], src["primaries"]), (settings["transfer"], settings["primaries"]),
                   peak_nits)


def write_image(path, rgb, settings, src=None, hdr=None, exif_from=None, dither=0.0):
    """settings = decide_output 결과. src = 원본 info(주면 색·밝기 방식 맞춰 바꿈). hdr = (MaxCLL, MaxFALL)."""
    if src:
        rgb = match_source(rgb, src, settings, hdr[0] if hdr else 1000.0)
    target = settings["target"]
    prim, transfer, bits = settings["primaries"], settings["transfer"], settings["bits"]
    if target == "tiff":
        tifffile.imwrite(path, to_ints(rgb, bits, dither), photometric="rgb",
                         iccprofile=icc_bytes(prim, transfer), compression="zlib")
    elif target == "png":
        chunks = [_png_chunk(b"cICP", bytes([CICP_P[prim], CICP_T[transfer], 0, 1]))]
        if hdr:
            chunks.append(_png_chunk(b"cLLi", struct.pack(">II", hdr[0] * 10000, hdr[1] * 10000)))
        write_png(path, to_ints(rgb, bits, dither), chunks)
    elif target == "jpg":
        from PIL import Image
        Image.fromarray(to_ints(rgb, 8, dither)).save(path, quality=settings.get("jpg_quality", 95), icc_profile=icc_bytes(prim, transfer))
    elif target in ("jxl", "avif", "heic"):
        _write_via_tool(path, rgb, settings, hdr, dither)
    else:
        raise ValueError(f"지원 안 하는 사진 형식: {target}")
    if exif_from:
        copy_exif(exif_from, path)


def pfm_bytes(rgb):
    h, w, _ = rgb.shape
    rows = np.ascontiguousarray(rgb[::-1], dtype="<f4")          # PFM 은 아래 줄부터, -1 = 작은 쪽 먼저
    return f"PF\n{w} {h}\n-1.0\n".encode() + rows.tobytes()


def _write_jxl(path, rgb, s, hdr):
    """실수 그대로 cjxl 에 넘김(16비트 PNG 거치기보다 빠르고, 색역 밖 값도 잘리지 않음)."""
    cmd = ["cjxl", "-", path, "-d", str(s.get("jxl_distance", 1.0)), "--quiet", "--override_bitdepth=16", "-e", str(s.get("effort", 7)),
           "-x", f"color_space={JXL_SPACE[(s['primaries'], s['transfer'])]}"]
    if s["transfer"] == "pq" and hdr:
        cmd.insert(3, f"--intensity_target={max(hdr[0], 203)}")
    res = subprocess.run(cmd, input=pfm_bytes(rgb), capture_output=True)
    if res.returncode != 0:
        raise RuntimeError(f"cjxl 실패: {res.stderr.decode(errors='replace')[-400:]}")


def _write_via_tool(path, rgb, s, hdr, dither):
    if s["target"] == "jxl":
        _write_jxl(path, rgb, s, hdr)
        return
    with tempfile.TemporaryDirectory() as tmp:
        if s["target"] == "heic":
            src = os.path.join(tmp, "in.tiff")
            tifffile.imwrite(src, to_ints(rgb, 16, dither), photometric="rgb",
                             iccprofile=icc_bytes(s["primaries"], s["transfer"]))
            run(["sips", "-s", "format", "heic", "-s", "formatOptions", str(s.get("heic_quality", 90)), src, "--out", path])
            return
        src = os.path.join(tmp, "in.png")
        write_png(src, to_ints(rgb, 16, dither))
        pix = "yuv444p10le" if s["bits"] >= 10 else "yuv444p"
        matrix = FF_M["bt2020" if s["primaries"] == "bt2020" else "bt709"]
        # 행렬을 직접 지정하지 않으면 ffmpeg가 옛 방식(BT.601)으로 바꿔 색이 틀어짐
        run(["ffmpeg", "-v", "error", "-y", "-i", src,
             "-vf", f"scale=out_color_matrix={matrix}:out_range=pc,"
                    + setparams(s["primaries"], s["transfer"], matrix, "pc"),
             "-c:v", "libaom-av1", "-still-picture", "1", "-crf", str(s.get("avif_crf", 8)),
             "-cpu-used", str(s.get("avif_speed", 6)), "-pix_fmt", pix,
             "-color_primaries", FF_P[s["primaries"]], "-color_trc", FF_T[s["transfer"]],
             "-colorspace", matrix, "-color_range", "pc", "-frames:v", "1", path])


def copy_exif(src, dst):
    # -m: JXL은 상자 형식으로 감싼다는 가벼운 알림을 오류로 보지 않게
    run(["exiftool", "-q", "-m", "-overwrite_original", "-TagsFromFile", src, "-EXIF:all", dst])
