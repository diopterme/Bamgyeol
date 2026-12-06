"""GPU 수락 시험: 4차 평가대 세 장면에서 C++ CPU 판 ↔ GPU 판 점수 비교(±0.5점, cpp_accept 와 같은 잣대).
실행: ../.venv/bin/python gpu_accept.py [방법 …]   결과 out/round4/gpu_accept.json"""
import json
import sys

import cpp_bridge
from cpp_accept import DEFAULT_METHODS, TOL, run
from eval_scenes import OUT, SCENES, Scene


def main(names):
    scenes = [Scene(s) for s in SCENES]
    cpp_bridge.install()
    vn = cpp_bridge.vncore
    vn.set_gpu(False)
    cpu = run(names, scenes)
    vn.set_gpu(True)
    gpu = run(names, scenes)
    worst, rows = 0.0, {}
    for sc in cpu:
        for n in names:
            d = {k: round(gpu[sc][n][k] - v, 4) for k, v in cpu[sc][n].items() if k != "sec_4k"}
            worst = max([worst] + [abs(v) for v in d.values()])
            rows.setdefault(sc, {})[n] = {"cpu": cpu[sc][n], "gpu": gpu[sc][n], "diff": d}
            print(f"{sc:6s} {n:15s} 차이 {d}  시간 4K CPU {cpu[sc][n]['sec_4k']}s GPU {gpu[sc][n]['sec_4k']}s", flush=True)
    with open(f"{OUT}/gpu_accept.json", "w") as f:
        json.dump(rows, f, indent=1, ensure_ascii=False)
    print(f"가장 큰 점수 차 {worst:.4f} (허용 {TOL}) → {'통과' if worst <= TOL else '실패'}")
    return worst <= TOL


if __name__ == "__main__":
    sys.exit(0 if main(sys.argv[1:] or DEFAULT_METHODS) else 1)
