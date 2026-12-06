#!/usr/bin/env python3
"""앱에 같이 넣는 프로그램(직접 빌드한 ffmpeg, Homebrew 부품, Rust crate, 화면 npm 부품)의 조건 글과 원본 코드.

    python3 app/package/licenses.py      # 원본 코드 모으기 → GitHub Releases 에 앱과 같이 올릴 tar
    python3 app/package/licenses.py npm  # 화면 npm 부품 조건 글 → build/npm-licenses (윈도우 windows.py 가 씀)

ffmpeg(GPL)·LibRaw(LGPL) 등을 나눠 주면 그 원본 코드도 같은 곳에 둬야 함.
mac.py 는 write() 로 앱 안 Contents/Resources/licenses 에 조건 글을 넣음.
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import ffmpeg as ffmpeg_build
import mac

LICENSE_FILE = re.compile(r"^(COPYING|LICEN[CS]E|COPYRIGHT|NOTICE|UNLICENSE|.*GPL.*\.txt$)", re.I)
CELLAR = re.compile(r"/opt/homebrew/Cellar/([^/]+)/([^/]+)/")
REPO = "https://github.com/diopterme/bamgyeol"
EXTRA = ["exiftool"]  # dylib 가 아니라 파일을 그대로 옮기는 brew 패키지(mac.fill)


def bundled(bins):
    """{formula: Cellar 의 버전 폴더}: bins 가 부르는 dylib(앱에 같이 넣는 것)와 EXTRA 가 나온 brew 패키지"""
    found = {}
    for p in [*mac.closure(bins), *(Path(os.path.realpath(mac.BREW / "bin" / t)) for t in mac.TOOLS)]:
        m = CELLAR.match(str(p))
        if not m:
            sys.exit(f"brew 패키지가 아님: {p}")
        found[m.group(1)] = m.group(2)
    for name in EXTRA:
        found[name] = Path(os.path.realpath(mac.BREW / "opt" / name)).name
    return dict(sorted(found.items()))


def info(names):
    data = json.loads(mac.out("brew", "info", "--json=v2", "--formula", *names))["formulae"]
    return {f["name"]: f for f in data}


def check_current(found, formulae):
    """원본은 지금 brew 공식 버전 것을 받음: 설치된 게 옛 버전이면 짝이 안 맞음"""
    old = []
    for name, version in found.items():
        f = formulae[name]
        current = f["versions"]["stable"] + (f"_{f['revision']}" if f["revision"] else "")
        if current != version:
            old.append(f"{name} {version} (지금 {current})")
    if old:
        sys.exit("옛 버전이 있음 → brew upgrade 하고 다시 빌드:\n  " + "\n  ".join(old))


def notice(ffmpeg, found, formulae):
    conf = mac.out(ffmpeg, "-hide_banner", "-buildconf")
    rows = [f"{n:<16} {v:<12} {formulae[n].get('license') or '?':<40} {formulae[n]['homepage']}" for n, v in found.items()]
    return f"""Bamgyeol is free software under the GNU GPL v3 or later (Bamgyeol-LICENSE.txt). It comes with no warranty.
Source code: {REPO}

Bamgyeol bundles FFmpeg, built from the official source by app/package/ffmpeg.py,
and the libraries and tools below, as built by Homebrew for macOS (arm64).
Each part keeps its own license; license texts are in the folders next to this file
(rust-crates/ and npm/ hold the parts compiled into the app itself).
The source code of every bundled part, with our FFmpeg build script and the Homebrew build recipes (.rb) and patches,
is published next to the app on {REPO}/releases (sources-macos).

FFmpeg {ffmpeg_build.VERSION} (ffmpeg, ffprobe) - https://ffmpeg.org/ - GPL-3.0-or-later as configured below.
{conf}
{'name':<16} {'version':<12} {'license':<40} homepage
""" + "\n".join(rows) + "\n"


def crate_licenses(dest, target="aarch64-apple-darwin"):
    """Rust 로 앱에 들어가는 crate(vn-render·Bamgyeol)의 조건 글: cargo 가 받아 둔 원본 폴더에서"""
    seen = {}
    for manifest in (mac.ROOT / "rust/Cargo.toml", mac.TAURI / "Cargo.toml"):
        meta = json.loads(mac.out("cargo", "metadata", "--format-version", "1", "--locked", "--manifest-path", manifest,
                                  "--filter-platform", target))
        local = set(meta["workspace_members"])
        for p in meta["packages"]:
            if p["id"] in local or p["source"] is None:
                continue
            seen[f"{p['name']}-{p['version']}"] = (Path(p["manifest_path"]).parent, p.get("license") or p.get("license_file") or "?")
    rows = []
    for key, (src, lic) in sorted(seen.items()):
        files = [f for f in src.iterdir() if f.is_file() and LICENSE_FILE.match(f.name)]
        if files:
            (dest / key).mkdir(parents=True)
            for f in files:
                shutil.copy2(f, dest / key / f.name)
        rows.append(f"{key:<48} {lic}{'' if files else '  (no license file in the crate; see the license name)'}")
    (dest / "CRATES.txt").write_text("\n".join(rows) + "\n")


def npm_licenses(dest):
    """화면(React 등) npm 부품 중 앱에 묶이는 것(dev 빼고)의 조건 글"""
    app = mac.ROOT / "app"
    r = subprocess.run([shutil.which("npm") or "npm", "ls", "--omit=dev", "--all", "--json", "--long"], cwd=app, capture_output=True, text=True, check=True)
    tree = json.loads(r.stdout)
    pkgs = {}

    def walk(deps):
        for name, d in (deps or {}).items():
            if d.get("path") and f"{name}@{d.get('version')}" not in pkgs:
                pkgs[f"{name}@{d.get('version')}"] = (Path(d["path"]), d.get("license") or "?")
                walk(d.get("dependencies"))

    walk(tree.get("dependencies"))
    rows = []
    for key, (src, lic) in sorted(pkgs.items()):
        files = [f for f in src.iterdir() if f.is_file() and LICENSE_FILE.match(f.name)]
        sub = dest / key.replace("/", "__")
        sub.mkdir(parents=True)
        for f in files:
            shutil.copy2(f, sub / f.name)
        rows.append(f"{key:<48} {lic}")
    (dest / "NPM.txt").write_text("\n".join(rows) + "\n")


def write(dest, ffmpeg_tree, bins):
    """dest 에 NOTICE.txt + 우리 LICENSE + ffmpeg·brew 패키지·crate·npm 조건 글. 넣은 brew 패키지를 돌려줌"""
    found = bundled(bins)
    formulae = info(found)
    check_current(found, formulae)
    shutil.rmtree(dest, ignore_errors=True)
    dest.mkdir(parents=True)
    shutil.copy2(mac.ROOT / "LICENSE", dest / "Bamgyeol-LICENSE.txt")
    (dest / "NOTICE.txt").write_text(notice(ffmpeg_tree / "ffmpeg", found, formulae))
    (dest / "ffmpeg").mkdir()
    for f in ffmpeg_build.licenses(ffmpeg_tree):
        shutil.copy2(f, dest / "ffmpeg" / f.name)
    for name, version in found.items():
        cellar = mac.BREW / "Cellar" / name / version
        files = [f for f in cellar.iterdir() if f.is_file() and LICENSE_FILE.match(f.name)]
        (dest / name).mkdir()
        for f in files:
            shutil.copy2(f, dest / name / f.name)
        if not files:
            from_source(name, dest / name)
    crate_licenses(dest / "rust-crates")
    npm_licenses(dest / "npm")
    return found


def from_source(name, dest):
    """brew 가 조건 글을 Cellar 에 안 넣은 패키지: 원본 tar 맨 위 폴더에서 꺼냄(없으면 조건이 적힌 README)"""
    subprocess.run(["brew", "fetch", "--build-from-source", "--formula", name], check=True, capture_output=True)
    tar = mac.out("brew", "--cache", "--build-from-source", "--formula", name).strip()
    top = [m for m in mac.out("tar", "-tf", tar).splitlines() if m.count("/") == 1]
    members = [m for m in top if re.search(r"licen[cs]e|copying", m, re.I)]
    # 조건을 README 에만 적은 것(ExifTool: "same terms as Perl itself")은 README
    members = members or [m for m in top if m.endswith("/README") and "LICENSE" in mac.out("tar", "-xOf", tar, m)]
    if not members:
        sys.exit(f"조건 글을 못 찾음: {name} ({tar})")
    mac.sh("tar", "-xf", tar, "-C", dest, "--strip-components=1", *members)


def sources():
    """brew 가 빌드할 때 받는 것(원본·패치·.rb)을 새 캐시에 받아 ffmpeg 원본과 같이 tar 로"""
    version = json.loads((mac.TAURI / "tauri.conf.json").read_text())["version"]
    work = mac.BUILD / "sources"
    top = work / f"bamgyeol-{version}-sources-macos"
    shutil.rmtree(top, ignore_errors=True)  # cache 는 남김: 받다 끊기면 다시 돌릴 때 받은 것은 건너뜀
    tree, src = ffmpeg_build.build(mac.FFMPEG_WORK)
    found = write(top / "licenses", tree, mac.bundle_bins(tree))
    # 부품 목록마다 다른 캐시: 캐시를 통째로 묶으니 예전에 받은 다른 부품 원본이 섞이면 안 됨
    key = hashlib.sha256(" ".join(f"{n}-{v}" for n, v in found.items()).encode()).hexdigest()[:12]
    cache = work / f"cache-{key}"
    env = {**os.environ, "HOMEBREW_CACHE": str(cache), "HOMEBREW_NO_AUTO_UPDATE": "1"}
    subprocess.run(["brew", "fetch", "--build-from-source", "--formula", *found], check=True, env=env)
    shutil.copytree(cache / "downloads", top / "downloads", copy_function=os.link, ignore=shutil.ignore_patterns("*.incomplete"))
    # git 으로 받는 부품(x264)은 downloads 가 아니라 cache/<이름>--git 에 받음 → 빌드한 시점의 코드만 tar 로
    for name, f in info(found).items():
        stable = f["urls"]["stable"]
        if stable["url"].endswith(".git"):
            ref = stable["revision"] or stable["tag"]
            mac.sh("git", "-C", cache / f"{name}--git", "archive", "--format=tar", f"--prefix={name}/", "-o", top / "downloads" / f"{name}-{ref}.tar", ref)
    (top / "ffmpeg").mkdir()
    for f in ffmpeg_build.sources(src):
        shutil.copy2(f, top / "ffmpeg" / f.name)
    mac.RELEASE.mkdir(exist_ok=True)
    tar = mac.RELEASE / f"{top.name}.tar"
    mac.sh("tar", "-cf", tar, "-C", work, top.name)
    print(f"{tar} ({tar.stat().st_size / 1e6:.0f}MB) → Releases 에 앱과 같이 올림")


if __name__ == "__main__":
    if sys.argv[1:] == ["npm"]:
        shutil.rmtree(mac.BUILD / "npm-licenses", ignore_errors=True)
        npm_licenses(mac.BUILD / "npm-licenses")
    else:
        sources()
