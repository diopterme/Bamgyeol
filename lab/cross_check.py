"""컴퓨터·장치끼리 엔진 결과 비교(저장 인코더 차이 빼고): 같은 분석(analysis.npz)·같은 입력 장으로 C++ Renderer 를 돌려
양자화 코드값(10비트, 디더 없음)을 npz 로 저장 → 다른 컴퓨터 결과와 비교.
실행: python cross_check.py run <analysis.npz> <결과.npz> [cpu|gpu]   /   python cross_check.py cmp <a.npz> <b.npz>"""
import json
import os
import sys
import time

import numpy as np

START, COUNT, LO, HI = 200, 6, 198, 210   # 결과 장 200~205, 앞뒤 2장씩 더 읽음


def run(analysis, out, device):
    os.environ["VN_GPU"] = "1" if device == "gpu" else "0"
    import cpp_bridge
    from jobs import DEFAULTS, validate
    from media_in import code_scale, probe_video, read_video_codes
    from samples import video_path
    vn = cpp_bridge.vncore
    vn.set_gpu(device == "gpu")
    path = video_path("cheong")
    info = probe_video(path)
    s = validate(dict(DEFAULTS, align="sky", device=device))
    with np.load(analysis) as z:
        g, cells, sky = z["g"], z["cells"], z["sky"].astype(np.float32)
    # analysis.npz 는 장 200 부터 잰 분석(0번 = 200장)
    r = vn.Renderer(s, {"transfer": info["transfer"], "matrix": info["matrix"]}, 200, g, cells, sky, None, 0, None)
    scale = code_scale(info["bits"], info["full_range"])
    frames = {}
    t0 = time.time()
    reader = read_video_codes(path, LO, HI - LO, info=info)
    for k, codes in enumerate(reader, LO):
        if k < 200:   # 분석 범위 밖 장은 넣을 수 없음 → 200 부터
            continue
        r.add_codes(k, codes, scale, info["matrix"], 2)
    for t in range(START + 2, START + 2 + COUNT):
        got = r.submit(t, 200, HI, True)
        if got:
            frames[got[0]] = vn.quantize_planes(got[1], 10, 0.0, 0)
    got = r.flush(True)
    if got:
        frames[got[0]] = vn.quantize_planes(got[1], 10, 0.0, 0)
    np.savez_compressed(out, **{str(k): v for k, v in frames.items()})
    print(json.dumps({"장": sorted(frames), "초": round(time.time() - t0, 1), "장치": device}, ensure_ascii=False))


def cmp(a, b):
    za, zb = np.load(a), np.load(b)
    for k in sorted(za.files, key=int):
        x, y = za[k].astype(np.int32), zb[k].astype(np.int32)
        d = np.abs(x - y)
        mse = np.mean((x - y) ** 2.0)
        psnr = 10 * np.log10(1023 ** 2 / mse) if mse else float("inf")
        print(f"장 {k}: PSNR {psnr:.1f}dB, 최대 코드 차 {d.max()}, 다른 점 {100 * np.mean(d > 0):.3f}%, 2코드 넘게 {100 * np.mean(d > 2):.4f}%")


if __name__ == "__main__":
    if sys.argv[1] == "run":
        run(sys.argv[2], sys.argv[3], sys.argv[4] if len(sys.argv) > 4 else "cpu")
    else:
        cmp(sys.argv[2], sys.argv[3])
