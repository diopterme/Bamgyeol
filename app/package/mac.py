#!/usr/bin/env python3
"""맥 설치 파일(.dmg): 앱 빌드 → vn-render·도구(ffmpeg·JXL·exiftool·LibRaw)를 앱 안에 → Developer ID 서명 → dmg → 애플 공증.

ffmpeg·ffprobe 는 공식 원본에서 쓰는 부품만 켜 직접 빌드(ffmpeg.py), 조건 글은 Contents/Resources/licenses(licenses.py).
원본 코드 묶음(Releases 에 앱과 같이)은 `python3 app/package/licenses.py`.

    python3 app/package/mac.py [--no-build] [--no-notarize]

공증 암호는 키체인의 `notary`(xcrun notarytool store-credentials 로 넣은 것, lapsewright 와 같이 씀).
--no-notarize = 서명까지만(내 맥 시험용).

도구는 이 맥의 Homebrew 것을 그대로 옮기고, 딸린 dylib 를 Contents/Frameworks 로 모아 경로를 앱 안으로 바꿈.
그래서 dmg 는 brew 병(bottle)이 요구하는 macOS 판 이상에서만 돎(끝에 출력).
"""
import json
import os
import platform
import re
import shutil
import subprocess
import sys
from pathlib import Path

import ffmpeg as ffmpeg_build

ROOT = Path(__file__).resolve().parents[2]
TAURI = ROOT / "app/src-tauri"
BUILD = ROOT / "build"      # 빌드 찌꺼기 한곳(시놀로지 동기화에서 빼는 폴더)
RELEASE = ROOT / "release"  # 다 만든 앱·dmg
APP = BUILD / "app/release/bundle/macos/Bamgyeol.app"
BREW = Path(os.environ.get("HOMEBREW_PREFIX", "/opt/homebrew"))
TOOLS = ["cjxl", "djxl", "jxlinfo"]  # Homebrew 것 그대로(ffmpeg·ffprobe 는 ffmpeg.py)
FFMPEG_WORK = BUILD / "ffmpeg"
SYSTEM = ("/usr/lib/", "/System/")
IDENTITY = "Developer ID Application: yeongsu son (H355569U4M)"
NOTARY_PROFILE = "notary"


def sh(*args, cwd=None):
    subprocess.run([str(a) for a in args], check=True, cwd=cwd)


def out(*args):
    return subprocess.run([str(a) for a in args], check=True, capture_output=True, text=True).stdout


def deps(p):
    return [l.strip().split(" (")[0] for l in out("otool", "-L", p).splitlines()[1:]]


def resolve(p, d):
    """p 가 부르는 d 의 실제 파일(@rpath·@loader_path 풀기), 시스템 것은 None"""
    if d.startswith(SYSTEM):
        return None
    if d.startswith("@loader_path/"):
        return Path(os.path.realpath(Path(p).parent / d[len("@loader_path/"):]))
    if d.startswith("@rpath/"):
        for rp in re.findall(r"cmd LC_RPATH\n.*\n\s+path (\S+)", out("otool", "-l", p)):
            c = Path(rp.replace("@loader_path", str(Path(p).parent)).replace("@executable_path", str(Path(p).parent))) / d[7:]
            if c.exists():
                return Path(os.path.realpath(c))
        sys.exit(f"못 찾음: {p} 가 부르는 {d}")
    if not Path(d).exists():
        sys.exit(f"못 찾음: {p} 가 부르는 {d}")
    return Path(os.path.realpath(d))


def closure(bins):
    """bins 가 (줄줄이) 부르는 brew dylib 전부"""
    seen, todo = {}, list(bins)
    while todo:
        p = todo.pop()
        for d in deps(p):
            r = resolve(p, d)
            if r and r != Path(os.path.realpath(p)) and r not in seen:
                seen[r] = 1
                todo.append(r)
    return list(seen)


def relink(f, orig, prefix):
    """복사본 f 가 부르는 비시스템 dylib 를 prefix/이름 으로(@rpath 등은 원래 자리 orig 기준으로 풂)"""
    os.chmod(f, 0o755)
    args = []
    for d in deps(f):
        r = resolve(orig, d)
        if r and r != Path(os.path.realpath(orig)):
            args += ["-change", d, f"{prefix}/{r.name}"]
    if args:
        subprocess.run(["install_name_tool", *args, str(f)], check=True, stderr=subprocess.DEVNULL)  # 서명 깨짐 경고 = 뒤에서 다시 서명


def build():
    sh("cargo", "build", "--release", cwd=ROOT / "rust")
    sh("cargo", "tauri", "build", cwd=ROOT / "app")


def bundle_bins(tree):
    """앱에 넣는 실행 파일 중 brew dylib 를 부를 수 있는 것(딸린 부품 찾기용)"""
    return [BUILD / "app/release/Bamgyeol", BUILD / "rust/release/vn-render", tree / "ffmpeg", tree / "ffprobe",
            *(Path(os.path.realpath(BREW / "bin" / t)) for t in TOOLS)]


def fill(app):
    c = app / "Contents"
    fw, helpers, exif = c / "Frameworks", c / "Helpers", c / "Resources/exiftool"
    for d in (fw, helpers, exif):
        shutil.rmtree(d, ignore_errors=True)
        d.mkdir(parents=True)
    # 둘 다 빌드 결과에서 새로 복사 — 앞서 담은 앱(이미 경로를 바꾼 것)에 다시 돌려도 되게
    shutil.copy2(BUILD / "app/release/Bamgyeol", c / "MacOS/Bamgyeol")
    shutil.copy2(BUILD / "rust/release/vn-render", c / "MacOS/vn-render")
    tree, _ = ffmpeg_build.build(FFMPEG_WORK)
    tools = [Path(os.path.realpath(BREW / "bin" / t)) for t in TOOLS] + [tree / "ffmpeg", tree / "ffprobe"]
    for t in tools:
        shutil.copy2(t, helpers / t.name)
    mains = [c / "MacOS/Bamgyeol", c / "MacOS/vn-render"]
    for lib in closure(mains + tools):
        shutil.copy2(lib, fw / lib.name)
        relink(fw / lib.name, lib, "@loader_path")
        subprocess.run(["install_name_tool", "-id", f"@loader_path/{lib.name}", str(fw / lib.name)], check=True, stderr=subprocess.DEVNULL)
    for f in mains:
        relink(f, f, "@loader_path/../Frameworks")  # 앱 안 실행 파일의 libraw 는 절대 경로라 그대로 풀림
    for t in tools:
        relink(helpers / t.name, t, "@loader_path/../Frameworks")
    exif_src = Path(os.path.realpath(BREW / "bin/exiftool")).parents[1]
    lib = exif_src / "libexec/lib/perl5"
    for part in ("Image", "File"):  # exiftool 배포본 그대로(나머지는 brew 가 붙인 브로틀리 등)
        shutil.copytree(lib / part, exif / "lib" / part)
    # 새 brew 판은 bin/exiftool 이 PERL5LIB 를 붙여 libexec 판을 부르는 bash 감싸개
    script = exif_src / "libexec/bin/exiftool"
    text = (script if script.exists() else exif_src / "bin/exiftool").read_text()
    text = re.sub(r"^#!.*", "#!/usr/bin/perl", text, count=1)
    text = re.sub(r'unshift @INC, "/opt/homebrew[^\n]*\n', "", text)
    if "unshift @INC, $incDir;" not in text:
        text = text.replace("    # load or disable config file", "    unshift @INC, $incDir;\n\n    # load or disable config file", 1)
    (exif / "exiftool").write_text(text)
    import licenses  # licenses 도 mac 을 부르니 여기서

    licenses.write(c / "Resources/licenses", tree, bundle_bins(tree))
    os.chmod(exif / "exiftool", 0o755)
    # 안쪽부터: 앱 서명은 안에 든 것들의 서명을 묶음
    for f in list(fw.iterdir()) + list(helpers.iterdir()) + [c / "MacOS/vn-render"]:
        sign(f)
    sign(app)


def sign(f):
    """공증 조건: Developer ID + hardened runtime + 시간 도장"""
    sh("codesign", "--force", "--options", "runtime", "--timestamp", "-s", IDENTITY, f)


def check(app):
    """brew 경로가 남았는지 + 도구가 앱 안 것으로 도는지"""
    c = app / "Contents"
    left = [f"{f}: {d}" for f in [*c.joinpath("MacOS").iterdir(), *c.joinpath("Helpers").iterdir(), *c.joinpath("Frameworks").iterdir()]
            for d in deps(f) if d.startswith(str(BREW))]
    if left:
        sys.exit("brew 경로가 남음:\n" + "\n".join(left))
    env = {"PATH": f"{c / 'Helpers'}:{c / 'Resources/exiftool'}:/usr/bin:/bin"}
    for t, a in [("ffmpeg", "-version"), ("ffprobe", "-version"), ("cjxl", "--version"), ("djxl", "--version"), ("exiftool", "-ver")]:
        r = subprocess.run([t, a], env=env, capture_output=True, text=True)
        if r.returncode != 0:
            sys.exit(f"{t} 안 돎: {r.stderr[-300:]}")
        print(f"  {t}: {(r.stdout or r.stderr).splitlines()[0][:70]}")
    r = subprocess.run([c / "MacOS/vn-render", "schema"], env=env, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit(f"vn-render 안 돎: {r.stderr[-300:]}")
    sh("codesign", "--verify", "--deep", "--strict", app)
    minos = max(tuple(int(x) for x in m.split(".")) for f in c.joinpath("Frameworks").iterdir()
                for m in re.findall(r"minos (\S+)", out("otool", "-l", f)))  # 27.0.1 처럼 점이 둘일 수 있음
    print(f"  필요한 macOS: {'.'.join(map(str, minos))} 이상")


def dmg(app):
    version = json.loads((TAURI / "tauri.conf.json").read_text())["version"]
    RELEASE.mkdir(exist_ok=True)
    arch = {"arm64": "aarch64"}.get(platform.machine(), platform.machine())
    dest = RELEASE / f"Bamgyeol_{version}_{arch}.dmg"
    stage = BUILD / "app/dmg_stage"
    shutil.rmtree(stage, ignore_errors=True)
    stage.mkdir(parents=True)
    sh("ditto", app, stage / app.name)
    (stage / "Applications").symlink_to("/Applications")
    dest.unlink(missing_ok=True)
    sh("hdiutil", "create", "-volname", "밤결 Bamgyeol", "-srcfolder", stage, "-format", "UDZO", "-ov", dest)
    shutil.rmtree(stage)
    sh("codesign", "--force", "--timestamp", "-s", IDENTITY, dest)
    print(f"{dest} ({dest.stat().st_size / 1e6:.0f}MB)")
    return dest


def notarize(image):
    """애플에 올려 검사(몇 분) → 통과 표를 dmg 에 붙임: 인터넷 없이도 처음 열 때 경고 없음"""
    run = subprocess.run(["xcrun", "notarytool", "submit", str(image), "--keychain-profile", NOTARY_PROFILE, "--wait", "--output-format", "json"],
                         capture_output=True, text=True)
    try:
        r = json.loads(run.stdout)
    except json.JSONDecodeError:
        sys.exit(f"공증에 못 올림: {run.stderr.strip() or run.stdout.strip()}")
    if r.get("status") != "Accepted":
        print(out("xcrun", "notarytool", "log", r["id"], "--keychain-profile", NOTARY_PROFILE))
        sys.exit(f"공증 실패: {r.get('status')} ({r['id']})")
    sh("xcrun", "stapler", "staple", image)
    sh("spctl", "--assess", "--type", "open", "--context", "context:primary-signature", "-vv", image)


if __name__ == "__main__":
    if "--no-build" not in sys.argv:
        build()
    fill(APP)
    check(APP)
    image = dmg(APP)
    shutil.rmtree(RELEASE / APP.name, ignore_errors=True)
    sh("ditto", APP, RELEASE / APP.name)
    print(f"{RELEASE / APP.name}")
    if "--no-notarize" not in sys.argv:
        notarize(image)
