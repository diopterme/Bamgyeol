"""RAW 베이어 → 색 평면 나누기(검증 도구가 고장 점 C++ ↔ 파이썬 비교에 씀). RAW 현상은 제품(rust/)에만 있음."""
import numpy as np


def _split(mosaic, pattern, desc, black, white):
    planes, where = {}, {}
    for dy in (0, 1):
        for dx in (0, 1):
            idx = int(pattern[dy, dx])
            name = desc[idx] if desc[idx] not in planes else desc[idx] + "2"
            planes[name] = (mosaic[dy::2, dx::2].astype(np.float32) - black[idx]) / (white - black[idx])
            where[name] = (dy, dx, idx)
    return planes, where

