"""평가대(eval_scenes) 방법 표: 설정을 바꾼 겹치기·다듬기 방법들의 품질 + 4K 장당 시간(조각 시간 × 9).
cpp_accept·gpu_accept 가 이 표의 방법을 파이썬 ↔ C++ ↔ GPU 로 돌려 비교함.
실행: ../.venv/bin/python eval_methods.py [방법 이름 ...]   (없으면 전부, 결과 out/round4/noise.json)
"""
import json
import os
import sys

import pipeline
from eval_scenes import OUT, SCENES, Scene, score, timed
from jobs import DEFAULTS


def run_settings(extra, half=None):
    s = dict(DEFAULTS, **extra)
    h = half if half is not None else s["window"] // 2

    def fn(sc):
        ref, nb = sc.window(h)
        merged, _ = pipeline.merge(ref, nb, s)
        return pipeline.spatial(merged, s) if s["spatial"] != "none" else merged
    return fn


METHODS = {
    "input": lambda sc: sc.ref_frame,
    "spatial_only": run_settings({"stack": "none"}),
    "base": run_settings({}),
    "base_nospatial": run_settings({"spatial": "none"}),
    "w3": run_settings({"window": 3}),
    "w7": run_settings({"window": 7}),
    "w9": run_settings({"window": 9}),
    "strength3": run_settings({"strength": 3.0}),
    "ghost": run_settings({"ghost": True}),
    "mean": run_settings({"stack": "mean"}),
    "echo": run_settings({"stack": "echo"}),
    "echo_lights": run_settings({"stack": "echo", "echo_lights": True}),
    "mean_nospatial": run_settings({"stack": "mean", "spatial": "none"}),
    "reject": run_settings({"stack": "reject"}),
    "luma05": run_settings({"luma_amount": 0.5}),
    "chroma2": run_settings({"chroma_amount": 2.0}),
    "ghost_nospatial": run_settings({"ghost": True, "spatial": "none"}),
}


def main(names):
    path = f"{OUT}/noise.json"
    report = json.load(open(path)) if os.path.isfile(path) else {}
    for scene in os.environ.get("R4_SCENES", ",".join(SCENES)).split(","):
        sc = Scene(scene)
        for name in names:
            out, sec, sec4k = timed(METHODS[name], sc)
            report.setdefault(scene, {})[name] = dict(score(out, sc), sec_4k=round(sec4k, 1))
            print(scene, name, report[scene][name], flush=True)
            with open(path, "w") as f:
                json.dump(report, f, indent=1)


if __name__ == "__main__":
    main(sys.argv[1:] or list(METHODS))
