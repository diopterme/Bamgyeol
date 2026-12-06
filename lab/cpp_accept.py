"""C++ 코어 수락 시험: 평가대(eval_scenes) 세 장면에서 파이썬 ↔ C++ 점수 비교(±0.5점).
실행: ../.venv/bin/python cpp_accept.py [방법 …]   결과 out/round4/cpp_accept.json"""
import json
import sys

import cpp_bridge
import eval_methods as rn
from eval_scenes import OUT, SCENES, Scene, score, timed

TOL = 0.5
DEFAULT_METHODS = ["base", "base_nospatial", "reject", "mean", "echo", "echo_lights", "w9", "spatial_only", "chroma2"]


def run(names, scenes):
    return {sc.name: {n: dict(score(o, sc), sec_4k=round(s4, 1))
                      for n in names for o, _, s4 in [timed(rn.METHODS[n], sc)]} for sc in scenes}


def main(names):
    scenes = [Scene(s) for s in SCENES]
    py = run(names, scenes)
    cpp_bridge.install()
    cc = run(names, scenes)
    worst, rows = 0.0, {}
    for sc in py:
        for n in names:
            d = {k: round(cc[sc][n][k] - v, 4) for k, v in py[sc][n].items() if k != "sec_4k"}
            worst = max([worst] + [abs(v) for v in d.values()])
            rows.setdefault(sc, {})[n] = {"python": py[sc][n], "cpp": cc[sc][n], "diff": d}
            print(f"{sc:6s} {n:15s} 차이 {d}  시간 4K 파이썬 {py[sc][n]['sec_4k']}s C++ {cc[sc][n]['sec_4k']}s", flush=True)
    with open(f"{OUT}/cpp_accept.json", "w") as f:
        json.dump(rows, f, indent=1, ensure_ascii=False)
    print(f"가장 큰 점수 차 {worst:.4f} (허용 {TOL}) → {'통과' if worst <= TOL else '실패'}")
    return worst <= TOL


if __name__ == "__main__":
    sys.exit(0 if main(sys.argv[1:] or DEFAULT_METHODS) else 1)
