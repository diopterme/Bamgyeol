"""잔상 섞기 자체 검사. 실행: ../.venv/bin/python check_echo.py"""
import numpy as np

import pipeline
import stack
from jobs import validate

OFFS = [-6, -5, -4, -3, -2, -1]   # 잔상 이웃 = 지나간 6장


def moving_dot(decay, clean, lights=True):
    """오른쪽으로 한 칸씩 가는 점 7장(마지막 = 이 장) → 결과 한 줄 밝기."""
    rng = np.random.default_rng(1)
    dots = [np.full((96, 96, 3), 0.1, np.float32) + rng.normal(0, 1e-3, (96, 96, 3)).astype(np.float32) for _ in range(7)]
    for k, f in enumerate(dots):
        f[48, 40 + k] = 1
    s = validate({"stack": "echo", "echo_decay": decay, "echo_clean": clean, "echo_lights": lights, "align": "none", "window": 7, "spatial": "none"})
    out, _ = pipeline.merge(dots[6], dots[:6], s, offsets=OFFS)
    return out[48, 40:47, 0] - 0.1


def main():
    # 밝은 것만 남기기(기본): 지금 장 그대로 + 지나간 장 decay^k 배 중 자리마다 가장 밝은 것(바탕 0.1 은 지금 장 그대로)
    for decay in (0.5, 0.7):
        row = moving_dot(decay, False, lights=False)
        want = [max(0.1, decay ** (6 - k)) - 0.1 for k in range(7)]
        assert np.allclose(row, want, atol=0.01), (decay, row)
    assert validate({"stack": "echo"})["echo_lights"] is False
    # 밝은 부분만(echo_lights): 지금 장 = 100%, 지나간 장 = decay, decay², … decay⁶ (꼬리 7장)
    for decay in (0.5, 0.7):
        for clean in (False, True):
            row = moving_dot(decay, clean)
            want = [decay ** (6 - k) * 0.9 for k in range(7)]
            assert np.allclose(row, want, atol=0.01), (decay, clean, row)
    # 창 = 지금 장 + 지나간 6장, 앞으로 올 장 없음
    s = validate({"stack": "echo", "window": 7})
    assert pipeline.reach(s) == 6 and pipeline.ahead(s) == 0
    assert pipeline.neighbor_index([np.full((8, 8, 3), k, np.float32) for k in range(20)], 10, s) == list(range(4, 10))
    # 움직이는 것이 없으면: 켬 = 지금 장 그대로(섬세 모드면 섬세하게와 같음), 끔도 지금 장 그대로
    rng = np.random.default_rng(0)
    still = [np.float32(0.3) + rng.normal(0, 0.01, (96, 96, 3)).astype(np.float32) for _ in range(7)]
    s = validate({"stack": "echo", "echo_lights": True, "align": "none", "window": 7, "spatial": "none"})
    out, _ = pipeline.merge(still[6], still[:6], s, offsets=OFFS)
    assert np.mean(np.abs(out - still[6])) < 1e-4
    s = dict(s, echo_clean=True)
    out, _ = pipeline.merge(still[6], still[:6], s, offsets=OFFS)
    base, _ = pipeline.merge(still[6], still[:6], dict(s, stack="similar"), offsets=OFFS)
    assert np.mean(np.abs(out - base)) < 1e-4
    off, _ = pipeline.merge(still[6], still[:6], dict(s, echo_lights=False, echo_clean=False), offsets=OFFS)
    assert np.mean(np.abs(off - still[6])) < 1e-3
    # 자리 안 주면 지나간 장으로 봄 → 같은 결과
    same, _ = pipeline.merge(still[6], still[:6], s)
    assert np.allclose(same, out)
    # 서서히 어두워지는 곳(걷히는 안개): 지나간 장이 문턱을 살짝 넘어도 결과가 지금 장에서 툭 뛰면 안 됨
    # (예전엔 문턱 넘은 화소만 창 가운데 값으로 올라가 화소마다 갈림 = 자글자글, 삼동재 596번 2026-11-26)
    rng = np.random.default_rng(2)
    fog = [np.float32(0.5 - 0.012 * k) + rng.normal(0, 0.01, (96, 96, 3)).astype(np.float32) for k in range(7)]
    out = stack.echo(fog[6], [fog[6]] + fog[:6], [0] + OFFS, 0.6, np.full((96, 96, 3), 0.01, np.float32))
    assert np.mean(np.abs(out - fog[6])[..., 0]) < 0.002, np.mean(np.abs(out - fog[6])[..., 0])
    print("잔상 섞기 OK")


if __name__ == "__main__":
    main()
