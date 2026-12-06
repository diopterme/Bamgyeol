"""C++ 코어 4K 속도(단계별, 스레드 1·8). 파이썬 기준 out/round4/speed_baseline.json 과 같은 단계.
실행: ../.venv/bin/python cpp_speed.py [스레드 …]"""
import json
import os
import sys
import time

import numpy as np

from cpp_bridge import vncore  # vncore 빌드 폴더(VN_BUILD)는 cpp_bridge 가 찾음

from jobs import DEFAULTS
from media_in import probe_video, read_video
from samples import video_path

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out", "round4")


def stages(frames):
    rec, s = {}, dict(DEFAULTS)
    t = time.perf_counter()

    def tick(key):
        nonlocal t
        rec[key] = round(time.perf_counter() - t, 2)
        t = time.perf_counter()
    sky = vncore.find_sky(frames, 2)
    tick("find_sky")
    others = vncore.aligned_neighbors(frames, 2, s, sky)
    tick("align_4_neighbors")
    # 영상 렌더처럼 별 자리를 장마다 한 번만 찾아 두는 경우: 새 장 하나의 별 찾기 + 맞추기 4장
    pts = [vncore.star_points(f[..., 0]) for f in frames]
    t = time.perf_counter()
    vncore.star_points(frames[2][..., 0])
    tick("star_points_1")
    vncore.aligned_neighbors(frames, 2, s, sky, pts)
    tick("align_4_cached")
    t = time.perf_counter()
    merged, _ = vncore.merge(frames[2], others, s)
    tick("similar_merge")
    vncore.spatial(merged, s)
    tick("spatial_pyramid")
    rec["total_per_frame"] = round(rec["align_4_neighbors"] + rec["similar_merge"] + rec["spatial_pyramid"], 2)
    rec["render_per_frame"] = round(rec["star_points_1"] + rec["align_4_cached"] + rec["similar_merge"]
                                    + rec["spatial_pyramid"], 2)
    return rec


def main(threads):
    path = video_path("maebang")
    frames = list(read_video(path, start=610, count=5, info=probe_video(path)))
    res = {}
    for n in threads:
        vncore.set_threads(n)
        res[f"threads_{n}"] = stages(frames)
        print(n, res[f"threads_{n}"], flush=True)
    with open(f"{OUT}/cpp_speed.json", "w") as f:
        json.dump(res, f, indent=1)


if __name__ == "__main__":
    main([int(a) for a in sys.argv[1:]] or [1, 8])
