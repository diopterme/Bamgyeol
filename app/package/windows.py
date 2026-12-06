#!/usr/bin/env python3
"""윈도우 설치 파일 준비: ffmpeg 직접 빌드(ffmpeg.py) + MSYS2 부품(ffmpeg 이 부르는 DLL·libheif) → build/app/winparts/tools,
앱에 같이 넣는 모든 부품의 조건 글 → build/app/winparts/licenses, 원본 코드 → release/bamgyeol-<판>-sources-windows.tar.

    (맥) python3 app/package/licenses.py npm     # 화면 npm 부품 조건 글 → build/npm-licenses, build/dist 와 같이 윈도우로
    (윈도우 MSYS2 UCRT64 셸) python app/package/windows.py
    (윈도우 cmd) app\\package\\win.bat            # winparts 를 설치 파일에 넣음

맥(mac.py + licenses.py)과 같은 방식: ffmpeg(GPL) 등을 나눠 주니 부품 원본 코드를 Releases 에 같이 둠.
MSYS2 부품 원본은 repo.msys2.org/mingw/sources 것(빌드 방법 PKGBUILD·패치 포함), MSYS2 서명 확인.
MSYS2 패키지: mingw-w64-ucrt-x86_64-{gcc,pkgconf,nasm,x264,x265,aom,svt-av1,zlib,ffnvcodec-headers,libheif,ntldd,python} make diffutils git

이미 쓰던 바이너리는 결과가 바뀌지 않게 그대로 두고 조건 글·원본만 챙김:
cjxl·djxl·jxlinfo = libjxl 공식 v0.12.0 윈도우 판(JXL_DIR), vn-render 에 링크하는 libjxl = 같은 판을 MSVC /MD 로 빌드한 것(LIBJXL_SRC),
LibRaw(LIBRAW_DIR), ExifTool 윈도우 판(EXIFTOOL_DIR, Strawberry Perl 포함), vn-render 의 CUDA 런타임(CUDA_PATH).
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path

import ffmpeg as ffmpeg_build
import licenses
import mac

ROOT = mac.ROOT
PARTS = mac.BUILD / "app/winparts"
WORK = mac.BUILD / "sources-windows"
NPM_LICENSES = mac.BUILD / "npm-licenses"
REPO = licenses.REPO
PREFIX = "mingw-w64-ucrt-x86_64-"
HEIF_TOOLS = ["heif-enc", "heif-dec", "heif-info"]
# NVIDIA 헤더: DLL 이 아니라 ffmpeg 안에 들어가서 dlls() 로는 안 잡힘 → 따로 챙김
NVENC_HEADER = "/ucrt64/include/ffnvcodec/nvEncodeAPI.h"
MIRROR = "https://repo.msys2.org/mingw/sources/"
LICENSE_FILE = licenses.LICENSE_FILE
ARCHIVE = re.compile(r"\.(tar(\.\w+)?|tgz|zip)$")
GIT_SOURCE = re.compile(r"^\s*source = (?:([^:\s]+)::)?git\+(\S+?)#(?:commit|tag)=([^?\s]+)", re.M)


def env_dir(name, default):
    return Path(os.environ.get(name, default))


JXL_DIR = env_dir("JXL_DIR", "C:/vn/jxl/x64-windows-static/bin")
LIBJXL_SRC = env_dir("LIBJXL_SRC", "C:/vn/jxl/src")
LIBRAW_DIR = env_dir("LIBRAW_DIR", "C:/vn/libraw")
EXIFTOOL_DIR = env_dir("EXIFTOOL_DIR", "C:/vn/exiftool")
CUDA_PATH = env_dir("CUDA_PATH", "C:/vn/cuda")


def out(*args):
    return subprocess.run([str(a) for a in args], check=True, capture_output=True, text=True).stdout


def msys(path):
    """/ucrt64/bin/x → 파이썬이 여는 C:/.../msys64/ucrt64/bin/x"""
    return Path(out("cygpath", "-m", path).strip())


def dlls(exes):
    """exes 가 (줄줄이) 부르는 MSYS2 DLL 전부. 윈도우 것(System32)은 뺌"""
    ucrt = msys("/ucrt64/bin").as_posix().lower()
    found = set()
    for exe in exes:
        for line in out("ntldd", "-R", exe).splitlines():
            m = re.search(r"=> (\S+) \(0x", line)
            if m and Path(m.group(1).replace("\\", "/")).parent.as_posix().lower() == ucrt:
                found.add(Path(m.group(1).replace("\\", "/")))
    if not found:
        sys.exit("DLL 을 못 찾음: ntldd 출력 확인")
    return sorted(found)


def packages(files):
    """{패키지 이름: (버전, base)}: files 가 나온 MSYS2 패키지"""
    found = {}
    for name in sorted(set(out("pacman", "-Qqo", *files).split())):
        version = out("pacman", "-Q", name).split()[1]
        desc = (msys("/var/lib/pacman/local") / f"{name}-{version}" / "desc").read_text()
        found[name] = (version, re.search(r"%BASE%\n(.+)", desc).group(1))
    return found


def download(url, dest):
    """받은 것은 남김(다시 돌리면 건너뜀)"""
    if not dest.exists():
        dest.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(["curl", "-fsSL", "--retry", "3", "-o", f"{dest}.part", url], check=True)
        os.replace(f"{dest}.part", dest)
    return dest


def fetch(base, version):
    """MSYS2 원본 묶음 받고 서명 확인"""
    src = WORK / "cache" / f"{base}-{version}.src.tar.zst"
    for f in (src, Path(f"{src}.sig")):
        download(MIRROR + f.name, f)
    # pacman-key --verify 는 관리자 권한을 요구 → 같은 MSYS2 키 모음으로 gpgv (키 모음은 /etc/... 로: "C:/..." 는 URL 로 읽음)
    if subprocess.run(["gpgv", "--keyring", "/etc/pacman.d/gnupg/pubring.gpg", f"{src}.sig", src], capture_output=True).returncode:
        sys.exit(f"서명이 안 맞음: {src}")
    return src


def copy_tools(tree):
    """ffmpeg·ffprobe 와 그 DLL 은 tools/ 에(윈도우는 exe 옆 DLL 을 먼저 찾음), libheif 도구와 그 DLL 은 tools/libheif/"""
    tools = PARTS / "tools"
    shutil.rmtree(tools, ignore_errors=True)
    (tools / "libheif").mkdir(parents=True)
    ff = [tree / "ffmpeg.exe", tree / "ffprobe.exe"]
    heif = [msys(f"/ucrt64/bin/{t}.exe") for t in HEIF_TOOLS]
    ff_dlls, heif_dlls = dlls(ff), dlls(heif)
    for f in ff + ff_dlls:
        shutil.copy2(f, tools / f.name)
    for f in heif + heif_dlls:
        shutil.copy2(f, tools / "libheif" / f.name)
    print(f"  ffmpeg DLL {len(ff_dlls)}개, libheif DLL {len(heif_dlls)}개")
    return [*ff_dlls, *heif_dlls, *heif]


def unpack(src, tmp):
    """원본 묶음(.src.tar.zst) 풀기 → 그 안 파일들(PKGBUILD, 패치, 원본 tar·zip, git 폴더)"""
    shutil.rmtree(tmp, ignore_errors=True)
    tmp.mkdir(parents=True)
    with tarfile.open(src, "r:zst") as t:
        t.extractall(tmp, filter="data")
    return sorted(tmp.glob("*/*"))


def extract_top(archive, dest):
    """원본 tar·zip 맨 위 폴더의 조건 글"""
    if archive.suffix == ".zip":
        with zipfile.ZipFile(archive) as z:
            for n in z.namelist():
                if n.count("/") <= 1 and LICENSE_FILE.match(Path(n).name):
                    (dest / Path(n).name).write_bytes(z.read(n))
        return
    with tarfile.open(archive) as t:
        for m in t.getmembers():
            if m.isfile() and m.name.strip("./").count("/") <= 1 and LICENSE_FILE.match(Path(m.name).name):
                (dest / Path(m.name).name).write_bytes(t.extractfile(m).read())


def licenses_from_source(src, dest):
    """패키지에 조건 글이 없을 때: 원본 묶음 안 원본(tar·zip·git)의 맨 위 폴더에서 꺼냄"""
    for f in unpack(src, WORK / "tmp" / dest.name):
        if f.is_dir() and (f / "HEAD").exists():
            for n in filter(LICENSE_FILE.match, out("git", "--git-dir", f, "ls-tree", "--name-only", "HEAD").split()):
                (dest / n).write_bytes(subprocess.run(["git", "--git-dir", f, "show", f"HEAD:{n}"], check=True, capture_output=True).stdout)
        elif ARCHIVE.search(f.name):
            extract_top(f, dest)
    if not any(dest.iterdir()):
        sys.exit(f"조건 글을 못 찾음: {src}")


def versions():
    """그대로 쓰는 바이너리의 판(원본 받기·NOTICE 용)"""
    exiftool = out(EXIFTOOL_DIR / "exiftool.exe", "-ver").strip()
    perl = out(EXIFTOOL_DIR / "exiftool_files/perl.exe", "-e", "print substr($^V, 1)").strip()
    jxl = out(JXL_DIR / "cjxl.exe", "--version").split()[1].lstrip("v")
    h = (LIBRAW_DIR / "libraw/libraw_version.h").read_text()
    libraw = ".".join(re.search(rf"define LIBRAW_{k}_VERSION (\d+)", h).group(1) for k in ("MAJOR", "MINOR", "PATCH"))
    return {"exiftool": exiftool, "perl": perl, "libjxl": jxl, "libraw": libraw}


def notice(tree, found, v):
    conf = out(tree / "ffmpeg.exe", "-hide_banner", "-buildconf")
    rows = [f"{n.removeprefix(PREFIX):<24} {ver:<28} {b}-{ver}.src.tar.zst" for n, (ver, b) in found.items()]
    return f"""Bamgyeol is free software under the GNU GPL v3 or later (Bamgyeol-LICENSE.txt). It comes with no warranty.
Source code: {REPO}

Bamgyeol bundles the parts below. Each part keeps its own license; license texts are in the folders next to this file
(rust-crates/ and npm/ hold the parts compiled into the app itself).
The source code of every bundled part, with our FFmpeg build script and the MSYS2 build recipes (PKGBUILD) and patches,
is published next to the app on {REPO}/releases (sources-windows).

FFmpeg {ffmpeg_build.VERSION} (tools/ffmpeg.exe, ffprobe.exe) - https://ffmpeg.org/ - GPL-3.0-or-later as configured below,
built from the official source by app/package/ffmpeg.py with MSYS2 (UCRT64).
{conf}
libjxl {v['libjxl']} (tools/cjxl.exe, djxl.exe, jxlinfo.exe: official release build; also linked into vn-render.exe,
built with MSVC from the same tag) - https://github.com/libjxl/libjxl - BSD-3-Clause, folder libjxl/
LibRaw {v['libraw']} (libraw.dll) - https://www.libraw.org/ - LGPL-2.1 or CDDL-1.0, folder libraw/
ExifTool {v['exiftool']} (tools/exiftool, Windows package with Strawberry Perl {v['perl']}) - https://exiftool.org/ - same terms as Perl, folder exiftool/
NVIDIA CUDA runtime (linked into vn-render.exe) - NVIDIA CUDA Toolkit EULA, folder cuda/

Libraries and tools below (tools/*.dll, tools/libheif/) are MSYS2 packages, also on {MIRROR}
{'name':<24} {'version':<28} source
""" + "\n".join(rows) + "\n"


def write_licenses(dest, tree, found, sources, v):
    shutil.rmtree(dest, ignore_errors=True)
    dest.mkdir(parents=True)
    shutil.copy2(ROOT / "LICENSE", dest / "Bamgyeol-LICENSE.txt")
    (dest / "NOTICE.txt").write_text(notice(tree, found, v), encoding="utf-8")
    shutil.copytree(JXL_DIR.parent / "licenses", dest / "libjxl")
    (dest / "libraw").mkdir()
    for f in LIBRAW_DIR.iterdir():
        if f.is_file() and LICENSE_FILE.match(f.name):
            shutil.copy2(f, dest / "libraw" / f.name)
    (dest / "exiftool").mkdir()
    shutil.copy2(EXIFTOOL_DIR / "exiftool_files/LICENSE", dest / "exiftool/LICENSE")
    with zipfile.ZipFile(EXIFTOOL_DIR / "exiftool_files/Licenses_Strawberry_Perl.zip") as z:
        z.extractall(dest / "exiftool/strawberry-perl")
    (dest / "cuda").mkdir()
    shutil.copy2(CUDA_PATH / "LICENSE", dest / "cuda/LICENSE.txt")
    (dest / "ffmpeg").mkdir()
    for f in ffmpeg_build.licenses(tree):
        shutil.copy2(f, dest / "ffmpeg" / f.name)
    for name in found:
        short = dest / name.removeprefix(PREFIX)
        short.mkdir()
        mine = [l for l in out("pacman", "-Qql", name).splitlines() if "/share/licenses/" in l and not l.endswith("/")]
        for l in mine:
            shutil.copy2(msys(l), short / Path(l).name)
        if not mine:
            licenses_from_source(sources[name], short)
    licenses.crate_licenses(dest / "rust-crates", "x86_64-pc-windows-msvc")
    if not (NPM_LICENSES / "NPM.txt").exists():
        sys.exit(f"{NPM_LICENSES} 없음: 맥에서 python3 app/package/licenses.py npm 하고 보낼 것")
    shutil.copytree(NPM_LICENSES, dest / "npm")


def trim_git(src, dest):
    """원본 묶음 안 git 폴더(개발 이력 전부) → 빌드에 쓴 시점의 코드 tar. git 폴더 없으면 None, 있으면 [(폴더, 시점)]"""
    files = unpack(src, WORK / "tmp" / f"trim-{src.name}")
    repos = [f for f in files if f.is_dir() and (f / "HEAD").exists()]
    if not repos:
        return None
    pkg = repos[0].parent
    refs = {name or Path(url).name.removesuffix(".git"): ref for name, url, ref in GIT_SOURCE.findall((pkg / ".SRCINFO").read_text())}
    done = []
    for repo in repos:
        if repo.name not in refs:
            sys.exit(f"빌드에 쓴 시점을 모름: {src.name} {repo.name}")
        ref = refs[repo.name]
        subprocess.run(["git", "--git-dir", repo, "archive", "--format=tar", f"--prefix={repo.name}/", "-o", f"{repo}-{ref}.tar", ref], check=True)
        shutil.rmtree(repo)
        done.append((repo.name, ref))
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tarfile.open(dest, "w:zst") as t:
        t.add(pkg, pkg.name)
    return done


def libjxl_source():
    """LIBJXL_SRC(git clone, 하위 모듈 포함)의 빌드 시점 코드 → tar. 시험 데이터·googletest 는 뺌"""
    dest = WORK / "tmp" / "libjxl.tar"
    dest.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(["git", "-C", LIBJXL_SRC, "archive", "--format=tar", "--prefix=libjxl/", "-o", dest, "HEAD"], check=True)
    # 줄 머리 "-" = 받지 않은 하위 모듈(빌드에 안 씀). 그 폴더에서 git 을 부르면 위 저장소가 잡혀 빼야 함
    subs = re.findall(r"^[ +](?:\w+) (\S+)", out("git", "-C", LIBJXL_SRC, "submodule", "status"), re.M)
    with tarfile.open(dest, "a") as t:
        for sub in subs:
            if sub in ("testdata", "third_party/googletest"):
                continue
            part = WORK / "tmp" / f"{sub.replace('/', '_')}.tar"
            subprocess.run(["git", "-C", LIBJXL_SRC / sub, "archive", "--format=tar", f"--prefix=libjxl/{sub}/", "-o", part, "HEAD"], check=True)
            with tarfile.open(part) as p:
                for m in p.getmembers():
                    t.addfile(m, p.extractfile(m) if m.isfile() else None)
    return dest


def other_sources(v):
    """그대로 쓰는 바이너리의 원본: (tar 안 자리, 파일)"""
    cache = WORK / "cache"
    exif = f"Image-ExifTool-{v['exiftool']}.tar.gz"
    perl = f"perl-{v['perl']}.tar.gz"
    return [
        ("libjxl", libjxl_source()),
        ("exiftool", download(f"https://downloads.sourceforge.net/project/exiftool/{exif}", cache / exif)),
        ("exiftool", download(f"https://www.cpan.org/src/5.0/{perl}", cache / perl)),
    ]


def write_tar(tar, top, tree_src, sources, v):
    trimmed = []
    with tarfile.open(tar, "w") as t:
        t.add(PARTS / "licenses", f"{top}/licenses")
        for f in [*ffmpeg_build.sources(tree_src), Path(__file__).resolve()]:
            t.add(f, f"{top}/ffmpeg/{f.name}")
        for src in sources:
            name = f"{top}/msys2/{src.name}"
            small = WORK / "tmp" / "trimmed" / src.name
            if repos := trim_git(src, small):
                t.add(small, name)
                trimmed += [f"{src.name}  {repo} @ {ref}" for repo, ref in repos]
            else:
                t.add(src, name)
                t.add(f"{src}.sig", f"{name}.sig")
        for where, f in other_sources(v):
            t.add(f, f"{top}/{where}/{f.name}")
        # LibRaw: 빌드한 폴더 그대로(만든 파일 빼고)
        t.add(LIBRAW_DIR, f"{top}/libraw/LibRaw-{v['libraw']}", filter=lambda m: None if re.search(r"/(bin|lib|object)(/|$)", m.name) else m)
        if trimmed:
            note = WORK / "tmp" / "TRIMMED.txt"
            note.write_text(f"""These MSYS2 source packages came with a git folder holding the project's whole history.
It was replaced by the code at the commit or tag the build used, as <folder>-<commit or tag>.tar next to PKGBUILD.
Nothing else was changed. The untouched originals and their MSYS2 signatures are on {MIRROR}

""" + "\n".join(trimmed) + "\n", encoding="utf-8")
            t.add(note, f"{top}/msys2/TRIMMED.txt")


def main():
    os.environ["PATH"] = f"{os.environ['PATH']}{os.pathsep}{Path.home() / '.cargo/bin'}"
    tree, tree_src = ffmpeg_build.build(mac.BUILD / "ffmpeg")
    parts = copy_tools(tree)
    found = packages([*parts, msys(NVENC_HEADER)])
    sources = {name: fetch(base, version) for name, (version, base) in found.items()}
    v = versions()
    write_licenses(PARTS / "licenses", tree, found, sources, v)

    version = json.loads((mac.TAURI / "tauri.conf.json").read_text())["version"]
    top = f"bamgyeol-{version}-sources-windows"
    mac.RELEASE.mkdir(exist_ok=True)
    tar = mac.RELEASE / f"{top}.tar"
    write_tar(tar, top, tree_src, sorted(set(sources.values())), v)
    shutil.rmtree(WORK / "tmp", ignore_errors=True)
    print(f"{PARTS}: tools + licenses (MSYS2 부품 {len(found)}개)")
    print(f"{tar} ({tar.stat().st_size / 1e6:.0f}MB) → Releases 에 앱과 같이 올림")


if __name__ == "__main__":
    # 한국어 윈도우 기본 글자판(cp949)으로는 cargo·원본 글을 못 읽음 → UTF-8 모드로 다시 띄움
    if not sys.flags.utf8_mode:
        sys.exit(subprocess.call([sys.executable, "-X", "utf8", *sys.argv]))
    main()
