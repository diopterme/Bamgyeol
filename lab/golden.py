"""골든 결과 비교: 고정 입력으로 설정 조합마다 vn-render 를 돌려 화소 해시를 남기고(make), 나중에 같은지 본다(check).

정리·재구성이 결과를 안 바꿨는지 확인하는 안전망. cpp_accept(±0.5 허용)와 달리 비트 같음을 본다.
입력: sample/video/noise_video.mov 앞 20장, lab/out/golden/{still,motion} (photo_tests/make_crop*.py 로 만든 1536×864 TIFF 20장),
sample/raw 앞 6장.
사용: golden.py make [이름…] / golden.py check [이름…] / golden.py list
"""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import time

LAB = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(LAB)
EXE = os.environ.get("VN_RENDER", f"{ROOT}/build/rust/release/vn-render" + (".exe" if os.name == "nt" else ""))
OUT = os.environ.get("VN_GOLDEN_OUT", f"{LAB}/out/golden/runs")
REF = os.environ.get("VN_GOLDEN_REF", f"{LAB}/out/golden/golden.json")
VIDEO = f"{ROOT}/sample/video/noise_video.mov"
STILL = f"{LAB}/out/golden/still"
MOTION = f"{LAB}/out/golden/motion"
RAW = f"{ROOT}/sample/raw"


def case(src, settings=None, *args, count=20):
    return {"src": src, "settings": settings or {}, "args": list(args), "count": count}


CASES = {
    # 영상(4K) — 기본 길, CPU, 띠 강제, 섞기 방식
    "v_default": case(VIDEO),
    "v_cpu": case(VIDEO, {"device": "cpu"}),
    # 맥은 큰 장도 통째라 띠는 메모리 한도로 강제: 5GB = 띠(맞춘 이웃 들고), 3GB = 띠 + 16비트 보관
    "v_strip": case(VIDEO, {}, "--strip-from", "1", "--mem-gb", "5"),
    "v_compact": case(VIDEO, {}, "--strip-from", "1", "--mem-gb", "3"),
    "v_compact_strong": case(VIDEO, {"stack": "reject"}, "--strip-from", "1", "--mem-gb", "3", count=10),
    "v_compact_echo": case(VIDEO, {"stack": "echo"}, "--strip-from", "1", "--mem-gb", "3", count=10),
    "v_strong": case(VIDEO, {"stack": "reject"}),
    "v_echo": case(VIDEO, {"stack": "echo"}),
    "v_hevc": case(VIDEO, {}, "--video", "hevc", count=8),
    # 가만있는 카메라 사진 조각
    "s_fine": case(STILL),
    "s_strong": case(STILL, {"stack": "reject"}),
    "s_mean": case(STILL, {"stack": "mean"}),
    "s_none": case(STILL, {"stack": "none", "align": "none"}),
    "s_echo": case(STILL, {"stack": "echo"}),
    "s_echo_lights": case(STILL, {"stack": "echo", "echo_lights": True}),
    "s_echo_clean": case(STILL, {"stack": "echo", "echo_clean": True}),
    "s_hold_off": case(STILL, {"sky_hold": False}),
    "s_hold_off_strong": case(STILL, {"sky_hold": False, "stack": "reject"}),
    "s_extras": case(STILL, {"dust": True, "dark_fill": 1.0, "star_boost": 2.0, "light_match": 8}),
    "s_dust_fast": case(STILL, {"dust": True, "dust_mode": "fast", "ghost_cut": 2.0}),
    "s_finish": case(STILL, {"sharpen": 0.5, "grain": 0.3, "edges": 0.5,
                             "star_keep": 0.5, "chroma_window": 3, "by_size": [1.2, 0.8, 1.0]}),
    "s_flicker": case(STILL, {"flicker_local": False, "real_change": 0.5, "flicker_limit": 0.1}),
    "s_flicker_off": case(STILL, {"flicker": False}),
    "s_again": case(STILL, {"flicker_again": True}),
    "s_cpu": case(STILL, {"device": "cpu"}),
    "s_cpu_strong": case(STILL, {"device": "cpu", "stack": "reject"}),
    "s_cpu_echo": case(STILL, {"device": "cpu", "stack": "echo"}),
    "s_strip": case(STILL, {}, "--strip-from", "0.3", "--mem-gb", "0.6"),
    "s_strip_strong": case(STILL, {"stack": "reject"}, "--strip-from", "0.3", "--mem-gb", "0.6"),
    "s_strip_echo": case(STILL, {"stack": "echo"}, "--strip-from", "0.3", "--mem-gb", "0.6"),
    "s_win5": case(STILL, {"window": 5, "strength": 3.0}),
    "s_jxl": case(STILL, {}, "--format", "jxl", count=6),
    "s_png8": case(STILL, {}, "--format", "png", "--photo-bits", "8", "--photo-tone", "sdr",
                   "--photo-color", "bt709", count=6),
    "s_jpg": case(STILL, {}, "--format", "jpg", count=6),
    # 움직이는 카메라 사진 조각
    "m_local": case(MOTION, {"align": "local"}),
    "m_local_strong": case(MOTION, {"align": "local", "stack": "reject"}),
    "m_local_mean": case(MOTION, {"align": "local", "stack": "mean"}),
    "m_local_echo": case(MOTION, {"align": "local", "stack": "echo"}),
    "m_local_cpu": case(MOTION, {"align": "local", "device": "cpu"}),
    "m_local_strip": case(MOTION, {"align": "local"}, "--strip-from", "0.3", "--mem-gb", "0.6"),
    "m_sky": case(MOTION),
    # RAW
    "r_default": case(RAW, {}, count=4),
}

SKIP = (".log", ".done", ".lock")


def framemd5(path):
    """디코딩한 화소의 해시(파일 안 촬영 정보·시각과 무관). 영상·TIFF 둘 다."""
    r = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-map", "0:v", "-f", "framemd5", "-"],
                       capture_output=True, text=True, encoding="utf-8", errors="replace", check=True)
    lines = [ln.rsplit(",", 1)[-1].strip() for ln in r.stdout.splitlines() if ln and not ln.startswith("#")]
    return hashlib.md5("\n".join(lines).encode()).hexdigest() + f" ({len(lines)}장)"


def file_md5(path):
    with open(path, "rb") as f:
        return hashlib.md5(f.read()).hexdigest()


def digest(path):
    ext = os.path.splitext(path)[1].lower()
    if ext in (".mov", ".mp4", ".mkv", ".tif", ".tiff"):
        return framemd5(path)
    return file_md5(path)


def run(name):
    c = CASES[name]
    out = f"{OUT}/{name}"
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    cmd = [EXE, "all", c["src"], out, "--count", str(c["count"]), "--compare", "0",
           "--settings", json.dumps(c["settings"]), *c["args"]]
    t = time.time()
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode != 0:   # 실패도 결과로 남김(고치기 전부터 실패하던 경우를 기준에 넣어 둠)
        print(f"{name}: vn-render 실패 {r.returncode}\n{r.stderr[-600:]}", flush=True)
        return {"실패": r.returncode}, time.time() - t
    res = {}
    for d, _, files in os.walk(out):
        if "chunks" in os.path.relpath(d, out).split(os.sep):
            continue
        for f in files:
            if f.endswith(SKIP) or f == "settings.json":
                continue
            p = os.path.join(d, f)
            res[os.path.relpath(p, out)] = digest(p)
    return dict(sorted(res.items())), time.time() - t


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "check"
    names = sys.argv[2:] or list(CASES)
    if mode == "list":
        print("\n".join(CASES))
        return
    ref = json.load(open(REF)) if os.path.exists(REF) else {}
    bad = []
    for n in names:
        res, sec = run(n)
        if mode == "make":
            ref[n] = res
            print(f"{n}: {len(res)}개 저장 ({sec:.1f}초)", flush=True)
            continue
        want = ref.get(n)
        if want is None:
            print(f"{n}: 기준 없음", flush=True)
            bad.append(n)
            continue
        diff = sorted(k for k in set(want) | set(res) if want.get(k) != res.get(k))
        print(f"{n}: {'같음' if not diff else '다름 ' + ', '.join(diff)} ({sec:.1f}초)", flush=True)
        if diff:
            bad.append(n)
    if mode == "make":
        os.makedirs(os.path.dirname(REF), exist_ok=True)
        with open(REF, "w") as f:
            json.dump(ref, f, indent=1, ensure_ascii=False)
    elif bad:
        raise SystemExit(f"다름: {' '.join(bad)}")


if __name__ == "__main__":
    main()
