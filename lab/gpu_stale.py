"""GPU 판 겹치기 통계 재사용(stack.h ST_STATS_EVERY, 지금은 한 장 노이즈 상한 표만) 시험: 평가대 장면 가운데 장을
(가) 그 장에서 잰 통계로 겹친 것 vs (나) 7장 앞 장에서 잰 통계(재사용 중 가장 오래된 것)로 겹친 것 — 점수 차(±0.5 허용).
실행: ../.venv/bin/python gpu_stale.py   결과 out/round4/gpu_stale.json"""
import json
import sys

import cpp_bridge
import pipeline
from cpp_accept import TOL
from eval_scenes import OUT, REACH, SCENES, SCENES5, Scene, score
from jobs import DEFAULTS

AGE = 7   # 기억한 통계가 이만큼 장 앞에서 잰 것(8장마다 다시 재므로 최악 7)


def window_at(sc, c, half):
    return [sc.aligned[k] for k in range(c - half, c + half + 1) if k != c]


def main():
    names = sys.argv[1:] or list(SCENES) + list(SCENES5)
    scenes = [Scene(n) for n in names]   # 캐시 없으면 파이썬으로 만듦(C++ 끼우기 전에)
    cpp_bridge.install()
    vn = cpp_bridge.vncore
    vn.set_gpu(True)
    s = dict(DEFAULTS, align="sky")
    half = s["window"] // 2
    worst, rows = 0.0, {}
    for name, sc in zip(names, scenes):
        ref, nb = sc.window(half)
        fresh, _ = vn.merge(ref, nb, s)
        cache = vn.SimilarCache()
        old = REACH - AGE
        vn.merge(sc.aligned[old], window_at(sc, old, half), s, cache=cache)   # 이때 통계를 잼
        stale, _ = vn.merge(ref, nb, s, cache=cache)                           # 기억한 것을 씀
        for tag, a, b in (("겹치기만", fresh, stale),
                          ("+다듬기", pipeline.spatial(fresh, s), pipeline.spatial(stale, s))):
            fa, fb = score(a, sc), score(b, sc)
            d = {k: round(fb[k] - v, 4) for k, v in fa.items()}
            worst = max([worst] + [abs(v) for v in d.values()])
            rows.setdefault(name, {})[tag] = {"fresh": fa, "stale": fb, "diff": d}
            print(f"{name:9s} {tag:6s} 차이 {d}", flush=True)
    with open(f"{OUT}/gpu_stale.json", "w") as f:
        json.dump(rows, f, indent=1, ensure_ascii=False)
    print(f"가장 큰 점수 차 {worst:.4f} (허용 {TOL}) → {'통과' if worst <= TOL else '실패'}")


if __name__ == "__main__":
    main()
