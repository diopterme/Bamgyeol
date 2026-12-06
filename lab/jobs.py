"""설정 한 곳: DEFAULTS·CHOICES·RANGES(gen_settings.py 가 cpp/src/settings.h·app/src/schema.json 을 만듦) + 검사,
설정 저장·불러오기(프리셋), 멈췄다가 이어하기."""
import json
import os

import numpy as np

DEFAULTS = {
    # 겹칠 장 수: 7 은 5보다 자글·색 얼룩이 줄고 시간은 조금 늘어남
    "window": 7,
    "chroma_window": 0,           # 색만 더 많은 장 섞기(0 = 밝기와 같게). 색 노이즈는 줄지만 장당 시간이 크게 늘어 기본 끔
    "align": "sky", "stack": "similar", "strength": 2.0, "dust": False,
    # 불빛 잔상 끊기(섬세하게에서 '같다' 범위의 이 배수 넘게 다르면 아예 안 섞음), 0=끔, 고급 손잡이
    # (켜면 화면 값 2, 차 불빛 장면용). 켜 두면 한 장에만 비친 불빛 가장자리에 색 얼룩이 생겨 기본 끔.
    "ghost_cut": 0.0,
    # 섬세하게 자글자글 줄이기(구름 경계·호수처럼 화소마다 섞음/안 섞음이 갈리는 곳). 둘 다 섬세하게에서만.
    # light_match = 섞기 전 이웃 밝기를 이 픽셀 칸마다 이 장에 맞춤(블록마다 맞춘 뒤 누적), 0=끔.
    # even_denoise = 한 장 다듬기를 구역마다 남은 노이즈에 맞춰 최대 이 배까지 세게, 0=끔.
    # light_match 기본 끔: 다듬기만 켠 쪽이 구름 가장자리가 가장 매끈하고, 켜면 희미한 별이 흐려짐
    "light_match": 0, "even_denoise": 3.0,
    # 6짝 고급 손잡이. reject_k = 강하게: 노이즈 크기의 이 배수보다 튄 값을 깎음(예전 고정 3).
    # local_reach = 움직임 정렬 찾는 거리(화소), 0 = 자동(겹칠 장 수 따라, align.local_reach_for). local_still = 움직임 정렬
    # 가만히 두는 정도(%): 안 움직임이 최선보다 이만큼 안쪽으로 나쁘면 안 밂(예전 고정 3%).
    "reject_k": 3.0, "local_reach": 0, "local_still": 3.0,
    # sky_hold = 별 정렬 하늘 움직임 한 번 재서 고정: 준비 탭 단추로 잰 값(없으면 분석이 하늘 지도 기준 장에서 잼)을
    # 영상 내내 간격만큼 늘려 씀 — 구름·해 질 녘·새벽에도 옮기고 '옮긴 게 더 나쁘면 안 옮김' 검사도 끔. 끔 = 장마다 맞추기.
    # 기본 = 고정: 장마다 맞추기는 검사에 걸린 장이 안 옮겨져 정렬이 풀림.
    "sky_hold": True,
    # 잔상(stack = "echo"): 지금 장 + 지나간 window − 1 장, 한 장 앞설수록 불빛 이 배.
    # echo_clean = 바탕을 섬세하게로 지움(끔 = 지금 장 원본 그대로, 기본 끔).
    # echo_lights = 밝은 부분만 떼어 겹침(끔 = 지금 장 그대로 + 지나간 장 decay^k 배 중 자리마다 가장 밝은 것만).
    "echo_decay": 0.6, "echo_clean": False, "echo_lights": False,
    "dust_mode": "careful",       # careful=꼼꼼하게(짝마다 확인) / fast=빠르게(가운데 값 한 번). 꼼꼼하게가 시간 같고 오탐이 줄어 기본
    # 화면 전체 깜빡임 창 15장: 출렁임을 가르는 것은 창 길이(9장보다 눈에 보이는 출렁임이 줄고, 깜빡임 없는 원본 망침은 거의 같음).
    # 부분 깜빡임 켬, 진짜 변화 기준·한 장 제한은 기본 끔(켜면 화면이 처음 내놓을 값 = 0.10).
    # 진짜 변화 끔 = 가로등이 켜지면 앞뒤 ±12장에 걸쳐 서서히 밝아짐. 구름도 고르게·깜빡임 허용량·잔상 막기는 효과가 없어 뺌.
    "flicker": True, "flicker_local": True, "flicker_window": 15, "real_change": 0.0,
    "flicker_cells": 30,          # 부분 깜빡임 가로 칸 수(세로는 화면 비율로, 16:9 → 17×30). 10 넘으면 두 단계(pipeline.local_flicker)
    # 깜빡임 한 번 더 잡기(기본 끔): 완성본 전체에서 깜빡임을 다시 재 고침(vn-render 두 번째 단계, 파이썬 판 없음)
    "flicker_again": False,
    "flicker_limit": 0.0,         # 한 장 제한: 이웃 한 장이 기준을 끌 수 있는 최대량, 0=끔(켜면 차 불빛이 하늘을 덜 망침)
    "spatial": "pyramid", "luma_amount": 1.0, "chroma_amount": 1.0, "amount": 1.0, "by_size": [1.0, 1.0, 1.0],
    "edges": 0.0, "sharpen": 0.0, "grain": 0.0, "star_keep": 0.0, "deband": True,
    "dark_fill": 0.0,             # 어두운 점 메우기 0=끔(기본 끔, 손잡이). 화면 값 보통 3 / 세게 2.5
    "star_boost": 1.0,            # 별 밝게 1=끔(켜면 바탕 노이즈도 조금 늘어남)
    # JXL 사진 저장 꼼꼼함(cjxl 노력, 손잡이). 낮을수록 빠르고 저장 오차 큼. 4 는 5보다 빠르고 눈으로 차이 없음.
    "jxl_effort": 4,
    # 형식별 사진 저장 화질(형식 맞춰 보이는 손잡이).
    # jxl_distance 는 작을수록 좋음(0 = 손실 없음), avif_crf 도 작을수록 좋음, avif_speed 는 클수록 빠르고 덜 꼼꼼.
    # avif_speed 6 = 1보다 훨씬 빠르고 크기·화질은 거의 같음. jxl_distance 2 = 1보다 파일이 크게 줄고 눈으로 차이 없음.
    "jpg_quality": 95, "heic_quality": 90, "avif_crf": 8, "avif_speed": 6, "jxl_distance": 2.0,
    # 계산 장치(기본 GPU, "둘 다"는 손잡이로만). gpu = GPU 있으면 GPU(없으면 자동 CPU) / cpu / both =
    # 동시에 도는 조각 중 하나는 GPU·나머지는 CPU(GPU 둘보다 느림).
    "device": "gpu",
}
CHOICES = {"align": {"sky", "local", "none"}, "stack": {"similar", "reject", "mean", "echo", "none"}, "dust_mode": {"fast", "careful"},
           "spatial": {"pyramid", "patch", "none"}, "device": {"gpu", "cpu", "both"}}
# window 위 199 = 없앤 "전부 합쳐 한 장" 때 정한 끝(바꾸면 settings.h·schema.json 검사값도 바뀜). 화면 손잡이는 3~15 (app knobdefs)
RANGES = {"window": (1, 199), "chroma_window": (0, 15), "strength": (0.5, 6.0), "ghost_cut": (0.0, 6.0), "light_match": (0, 64), "even_denoise": (0.0, 5.0),
          "reject_k": (1.5, 6.0), "echo_decay": (0.1, 1.0), "local_reach": (0, 124), "local_still": (0.0, 10.0), "flicker_window": (3, 31), "real_change": (0.0, 1.0),
          "flicker_cells": (2, 64), "flicker_limit": (0.0, 0.5),
          "luma_amount": (0.0, 3.0), "chroma_amount": (0.0, 3.0), "amount": (0.0, 1.0), "by_size": (0.0, 3.0), "edges": (0.0, 1.0),
          "sharpen": (0.0, 1.0), "grain": (0.0, 1.0), "star_keep": (0.0, 1.0), "star_boost": (1.0, 3.0),
          "dark_fill": (0.0, 5.0), "jxl_effort": (1, 9),
          "jpg_quality": (1, 100), "heic_quality": (1, 100), "avif_crf": (0, 63), "avif_speed": (0, 8), "jxl_distance": (0.0, 15.0)}
SAVE_KEYS = ("jpg_quality", "heic_quality", "avif_crf", "avif_speed", "jxl_distance")
INT_KEYS = ("light_match", "local_reach", "jxl_effort", "jpg_quality", "heic_quality", "avif_crf", "avif_speed")
# 한 장 다듬기 세기는 원본 종류에 따라 자동. RAW 한 장은 너무 매끈해져서 약하게.
SOURCE_LUMA_AMOUNT = {"raw": 0.5, "photo": 1.0, "video": 1.0}


def validate(settings):
    """모르는 이름·범위 밖 값은 바로 알려 줌. 돌려줌: 기본값을 채운 새 설정."""
    out = dict(DEFAULTS)
    for key, val in settings.items():
        if key not in DEFAULTS:
            raise ValueError(f"모르는 설정: {key}")
        if key in CHOICES and val not in CHOICES[key]:
            raise ValueError(f"{key}는 {sorted(CHOICES[key])} 중 하나여야 합니다: {val}")
        if key == "by_size" and (not isinstance(val, (list, tuple)) or len(val) != 3):
            raise ValueError(f"by_size는 숫자 3개여야 합니다: {val}")
        if key in RANGES and not all(RANGES[key][0] <= v <= RANGES[key][1] for v in (val if key == "by_size" else [val])):
            raise ValueError(f"{key}는 {RANGES[key][0]}~{RANGES[key][1]} 사이여야 합니다: {val}")
        out[key] = val
    for key in INT_KEYS:
        if not isinstance(out[key], int) or isinstance(out[key], bool):
            raise ValueError(f"{key}는 {RANGES[key][0]}~{RANGES[key][1]} 정수여야 합니다: {out[key]}")
    if out["window"] % 2 == 0:
        raise ValueError("겹칠 장 수는 홀수여야 합니다(가운데 장 기준)")
    if out["chroma_window"] and out["chroma_window"] % 2 == 0:
        raise ValueError("색 겹칠 장 수는 0 이거나 홀수여야 합니다")
    return out


def for_source(kind, settings=None):
    """원본 종류(raw/photo/video)에 맞춘 설정. 사용자가 직접 준 값은 그대로 둔다."""
    if kind not in SOURCE_LUMA_AMOUNT:
        raise ValueError(f"모르는 원본 종류: {kind}")
    given = dict(settings or {})
    given.setdefault("luma_amount", SOURCE_LUMA_AMOUNT[kind])
    return validate(given)


def save_preset(path, name, settings):
    with open(path, "w") as f:
        json.dump({"name": name, "settings": validate(settings)}, f, indent=1, ensure_ascii=False)


def load_preset(path):
    with open(path) as f:
        data = json.load(f)
    return data["name"], validate(data["settings"])


# ---------- 멈췄다가 이어하기 ----------

class Interrupted(Exception):
    pass


def run_resumable(n_frames, chunk, work_dir, analyze, encode_chunk, stop_after=None):
    """영상을 chunk장씩 따로 저장하고 상태 파일에 적어 둠. 다시 부르면 끝난 조각은 건너뜀.
    analyze() → 전체 분석 결과(깜빡임 곡선 등, JSON 가능) — 처음 한 번만, 상태 파일에 저장.
    encode_chunk(start, stop, analysis, path) → 그 조각 파일 저장."""
    os.makedirs(work_dir, exist_ok=True)
    state_path = os.path.join(work_dir, "state.json")
    if os.path.isfile(state_path):
        with open(state_path) as f:
            state = json.load(f)
    else:
        state = {"n_frames": n_frames, "chunk": chunk, "done": [], "analysis": analyze()}
        _save_state(state_path, state)
    if (state["n_frames"], state["chunk"]) != (n_frames, chunk):
        raise ValueError("이어하기 상태가 지금 작업과 다릅니다(장 수·조각 크기)")
    ran = 0
    for start in range(0, n_frames, chunk):
        if start in state["done"]:
            continue
        if stop_after is not None and ran >= stop_after:
            raise Interrupted(f"{start}번째 장에서 멈춤")
        path = os.path.join(work_dir, f"chunk_{start:06d}.mov")
        part = path.replace(".mov", ".part.mov")
        encode_chunk(start, min(start + chunk, n_frames), state["analysis"], part)
        os.replace(part, path)                # 다 쓴 조각만 이름을 바꿈 → 반쯤 쓴 파일은 다시 만듦
        state["done"].append(start)
        _save_state(state_path, state)
        ran += 1
    return [os.path.join(work_dir, f"chunk_{s:06d}.mov") for s in range(0, n_frames, chunk)]


def _save_state(path, state):
    tmp = path + ".tmp"
    with open(tmp, "w") as f:
        json.dump(state, f, default=lambda o: o.tolist() if isinstance(o, np.ndarray) else str(o))
    os.replace(tmp, path)

