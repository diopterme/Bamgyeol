"""앱에 넣을 ffmpeg·ffprobe 를 공식 원본에서 직접 빌드 (mac.py 가 부름).

Homebrew ffmpeg-full 은 기능을 거의 다 켜서 안 쓰는 부품이 100개 넘게 딸려 옴(그 원본까지 같이 나눠 줘야 함).
여기선 ffmpeg 기본 기능은 다 두고, 바깥 부품은 밤결이 쓰는 것만 켬:
x264·x265(H.264·HEVC 저장), libaom(AVIF 저장·AV1 읽기), SVT-AV1(원격 HDR 미리보기 AVIF, avif.rs), zlib(PNG).
부품 자체는 Homebrew·MSYS2 것.
"""
import hashlib
import os
import shutil
import subprocess
import sys
import tarfile
from pathlib import Path

VERSION = "9.1"
URL = f"https://ffmpeg.org/releases/ffmpeg-{VERSION}.tar.xz"
SHA256 = "1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433"
# --disable-autodetect: 컴퓨터에 있으면 저절로 켜지는 부품(글꼴·암호화 등)을 다 끔 → 켤 것만 적음
CONFIGURE = [
    "--enable-gpl", "--enable-version3", "--disable-autodetect",
    "--enable-libx264", "--enable-libx265", "--enable-libaom", "--enable-libsvtav1", "--enable-zlib",
    "--disable-ffplay", "--disable-doc",
]
# 스레드도 autodetect 라 따로 켬(안 켜면 한 줄로만 돎). 맥 VideoToolbox = 비교 영상 하드웨어 H.264(시스템에 들어 있음)
PLATFORM = {"darwin": ["--enable-pthreads", "--enable-videotoolbox"], "win32": ["--enable-w32threads", "--enable-ffnvcodec", "--enable-nvenc"]}


def fetch(cache):
    """원본 tar.xz(받은 것은 cache 에 남김). 공식 sha256 과 다르면 멈춤"""
    cache.mkdir(parents=True, exist_ok=True)
    src = cache / Path(URL).name
    if not src.exists():
        subprocess.run(["curl", "-fsSL", "--retry", "3", "-o", f"{src}.part", URL], check=True)
        os.replace(f"{src}.part", src)
    if hashlib.sha256(src.read_bytes()).hexdigest() != SHA256:
        src.unlink()
        sys.exit(f"ffmpeg 원본 sha256 이 다름: {URL}")
    return src


def licenses(tree):
    """ffmpeg 원본 맨 위의 조건 글"""
    return [tree / "LICENSE.md", *sorted(tree.glob("COPYING.*"))]


def sources(src):
    """원본 묶음에 넣을 것: 원본 tar.xz + 이 빌드 설정 파일"""
    return [src, Path(__file__).resolve()]


def configure_args():
    return [*CONFIGURE, *PLATFORM[sys.platform]]


def build(work):
    """work 에 풀고 빌드 → (ffmpeg·ffprobe 가 있는 폴더, 원본 tar.xz). 같은 설정으로 이미 빌드했으면 건너뜀"""
    src = fetch(work / "cache")
    tree = work / f"ffmpeg-{VERSION}"
    exe = ".exe" if sys.platform == "win32" else ""
    stamp = tree / "bamgyeol-configure.txt"
    args = configure_args()
    if all((tree / f"{t}{exe}").exists() for t in ("ffmpeg", "ffprobe")) and stamp.exists() and stamp.read_text() == " ".join(args):
        return tree, src
    shutil.rmtree(tree, ignore_errors=True)
    with tarfile.open(src) as t:
        t.extractall(work, filter="data")
    subprocess.run(["sh", "./configure", *args], check=True, cwd=tree)
    subprocess.run(["make", f"-j{os.cpu_count() or 4}"], check=True, cwd=tree)
    stamp.write_text(" ".join(args))
    return tree, src


if __name__ == "__main__":
    tree, _ = build(Path(__file__).resolve().parents[2] / "build/ffmpeg")
    print(tree)
